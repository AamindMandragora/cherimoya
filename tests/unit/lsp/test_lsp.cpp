#include <catch2/catch_test_macros.hpp>

#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "server.hpp"

// the offset of the nth occurrence of a piece of text, counting from 0, which is how the tests point at a name
static size_t offsetOf(const std::string& text, const std::string& piece, size_t nth = 0) {
    size_t at = text.find(piece);
    for (size_t i = 0; i < nth; i++) at = text.find(piece, at + 1);
    REQUIRE(at != std::string::npos);
    return at;
}

// a string field of a JSON object, or "" if it isn't there
static std::string stringOf(const Value& value, const std::string& key) {
    auto* object = value.getAsObject();
    return object && object->getString(key) ? object->getString(key)->str() : "";
}

// frames messages the way an editor sends them, each with its Content-Length header
static std::string framed(const std::vector<std::string>& messages) {
    std::string out;
    for (auto& message : messages) out += "Content-Length: " + std::to_string(message.size()) + "\r\n\r\n" + message;
    return out;
}

// runs a server over a whole session and returns every message it sent back, in order, with its exit code
struct Session {
    std::vector<Value> sent;
    int exitCode;
};
static Session serve(const std::vector<std::string>& messages) {
    std::istringstream in(framed(messages));
    std::ostringstream out;
    int exitCode = Server(in, out).run();
    Session session{{}, exitCode};
    std::istringstream replies(out.str());
    while (auto body = readMessage(replies)) {
        auto parsed = llvm::json::parse(*body);
        REQUIRE(bool(parsed));
        session.sent.push_back(std::move(*parsed));
    }
    return session;
}

// checks that positions count lines from 0 and columns in UTF-16 code units, and that converting back gives the same offset
TEST_CASE("LSP: positions", "[lsp]") {
    std::string text = "ab\nc\xC3\xA9" "d\n\xF0\x9F\x98\x80x";
    LineIndex lines(text);
    CHECK(lines.position(0).line == 0);
    CHECK(lines.position(4).line == 1);
    CHECK(lines.position(4).character == 1);
    // é is two bytes and one unit, and the emoji is four bytes and two units
    CHECK(lines.position(6).character == 2);
    CHECK(lines.position(12).character == 2);
    for (size_t offset : {0, 1, 3, 4, 6, 7, 8, 12, 13}) CHECK(lines.offset(lines.position(offset)) == offset);
    // a column past a line's end is that line's end, and a line past the last is the end of the text
    CHECK(lines.offset({0, 99}) == 2);
    CHECK(lines.offset({9, 0}) == text.size());
}

// checks that each diagnostic carries its range, its severity, its code, and its notes
TEST_CASE("LSP: diagnostics", "[lsp]") {
    Document document("file:///t.moya", "let x <- 1; let x <- 2;\nlet y <- z;");
    auto result = diagnostics(document);
    REQUIRE(result.size() == 2);
    auto& clash = *result[0].getAsObject();
    CHECK(clash.getInteger("severity") == 1);
    CHECK(clash.getString("code")->str() == codes::namesDistinct.id);
    CHECK(clash.getArray("relatedInformation")->size() == 1);
    auto& undeclared = *result[1].getAsObject();
    CHECK(undeclared.getObject("range")->getObject("start")->getInteger("line") == 1);
    Document warned("file:///w.moya", "let () -> f -> () { -| f let y <- 1; }");
    CHECK(diagnostics(warned)[0].getAsObject()->getInteger("severity") == 2);
}

// checks that tokens come five numbers each, sorted and relative, with names colored by what they mean
TEST_CASE("LSP: semantic tokens", "[lsp]") {
    std::string text = "# a comment\nlet (n :: i64) -> f -> (r :: i64) { let x :: mut <- n; x -| }";
    Document document("file:///t.moya", text);
    auto data = semanticTokens(document);
    REQUIRE(data.size() % 5 == 0);
    // the comment comes first, on line 0, as long as the comment
    CHECK(data[0].getAsInteger() == 0);
    CHECK(data[2].getAsInteger() == 11);
    CHECK(data[3].getAsInteger() == static_cast<int64_t>(TokenType::Comment));
    // finds the token that starts at an offset and returns its type and modifiers
    auto tokenAt = [&](size_t offset) {
        Position target = document.lines->position(offset);
        Position at{0, 0};
        for (size_t i = 0; i < data.size(); i += 5) {
            at.line += static_cast<uint32_t>(*data[i].getAsInteger());
            at.character = (data[i].getAsInteger() == 0 ? at.character : 0) + static_cast<uint32_t>(*data[i + 1].getAsInteger());
            if (at.line == target.line && at.character == target.character) return std::make_pair(*data[i + 3].getAsInteger(), *data[i + 4].getAsInteger());
        }
        return std::make_pair(int64_t(-1), int64_t(-1));
    };
    CHECK(tokenAt(offsetOf(text, "let")) == std::make_pair(int64_t(TokenType::Keyword), int64_t(0)));
    CHECK(tokenAt(offsetOf(text, "i64")) == std::make_pair(int64_t(TokenType::Type), int64_t(0)));
    CHECK(tokenAt(offsetOf(text, "f ->")) == std::make_pair(int64_t(TokenType::Function), int64_t(Declaration)));
    CHECK(tokenAt(offsetOf(text, "n ::")) == std::make_pair(int64_t(TokenType::Parameter), int64_t(Declaration | Readonly)));
    CHECK(tokenAt(offsetOf(text, "n;")) == std::make_pair(int64_t(TokenType::Parameter), int64_t(Readonly)));
    CHECK(tokenAt(offsetOf(text, "x -|")) == std::make_pair(int64_t(TokenType::Variable), int64_t(0)));
    CHECK(tokenAt(offsetOf(text, "<-")) == std::make_pair(int64_t(TokenType::Operator), int64_t(0)));
    // a ## comment is marked as documentation
    std::string grouped = "## a group\nlet a <- 1;";
    Document groupedDocument("file:///t.moya", grouped);
    auto groupedData = semanticTokens(groupedDocument);
    CHECK(groupedData[3].getAsInteger() == static_cast<int64_t>(TokenType::Comment));
    CHECK(groupedData[4].getAsInteger() == static_cast<int64_t>(Documentation));
}

// checks that hover shows a name as it's declared, that definition jumps there, and that references find every use
TEST_CASE("LSP: hover, definition, and references", "[lsp]") {
    std::string text = "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| }\nlet () -> start -> (code :: i64) { let x :: mut <- add(1, 2); x <- add(x, 3); x -| }";
    Document document("file:///t.moya", text);
    auto shown = [&](size_t offset) { return stringOf(*hover(document, offset).getAsObject()->get("contents"), "value"); };
    CHECK(shown(offsetOf(text, "add(1")) == "```cherimoya\nlet (a :: i64, b :: i64) -> add -> (r :: i64)\n```");
    CHECK(shown(offsetOf(text, "x <-")) == "```cherimoya\nlet x :: mut i64\n```");
    CHECK(shown(offsetOf(text, "a +")) == "```cherimoya\na :: i64\n```");
    CHECK(hover(document, offsetOf(text, "{")).kind() == Value::Null);
    // a built-in type or keyword shows what it means
    CHECK(shown(offsetOf(text, "i64")) == "```cherimoya\ni64\n```\nA 64-bit signed integer that traps on overflow.");
    CHECK(shown(offsetOf(text, "let")) == "```cherimoya\nlet\n```\nDeclares a binding, `let x <- 5;`, or a function, `let (n :: i64) -> f -> (r :: i64) { ... }`.");
    // range is a name, not a keyword, and hovers with what it means too
    Document ranged("file:///r.moya", "let r :: range[i64] <- [0, ..., 5];");
    CHECK(stringOf(*hover(ranged, 10).getAsObject()->get("contents"), "value").rfind("```cherimoya\nrange\n```\nA range of integers", 0) == 0);
    // Maybe and its variants show as the prelude declares them, with what it says about them, and open there
    const std::string maybes = "let m :: Maybe[i64] <- None; let k :: Maybe[i64] <- (Some <- [1]);";
    Document maybe("file:///m.moya", maybes);
    auto onMaybe = [&](size_t offset) { return stringOf(*hover(maybe, offset).getAsObject()->get("contents"), "value"); };
    CHECK(onMaybe(offsetOf(maybes, "Maybe")).rfind("```cherimoya\ntype Maybe[T <- [], E <- []] <- None[E] | Some[T]\n```\nA value that may be missing", 0) == 0);
    CHECK(onMaybe(offsetOf(maybes, "None")).rfind("```cherimoya\nMaybe[T, E].None[E]\n```\nThe variant of a `Maybe` with no value", 0) == 0);
    CHECK(onMaybe(offsetOf(maybes, "Some")).rfind("```cherimoya\nMaybe[T, E].Some[T]\n```\nThe variant of a `Maybe` that holds a value", 0) == 0);
    auto opened = definition(maybe, offsetOf(maybes, "None"));
    REQUIRE(opened.getAsObject());
    CHECK(stringOf(opened, "uri") == "file://" + preludePath());
    CHECK(*opened.getAsObject()->getObject("range")->getObject("start")->getInteger("line") == 10);
    // so do Order and its variants, which a program uses without declaring them
    const std::string orders = "let o :: Order <- Less;";
    Document order("file:///o.moya", orders);
    auto onOrder = [&](size_t offset) { return stringOf(*hover(order, offset).getAsObject()->get("contents"), "value"); };
    CHECK(onOrder(offsetOf(orders, "Order")).rfind("```cherimoya\ntype Order <- Less | Same | More\n```\nWhat comparing two values gives", 0) == 0);
    CHECK(onOrder(offsetOf(orders, "Less")).rfind("```cherimoya\nOrder.Less\n```\n`a` comes before `b`.", 0) == 0);
    CHECK(stringOf(definition(order, offsetOf(orders, "Less")), "uri") == "file://" + preludePath());
    // and so do Equatable and Ordered, which a type follows without declaring them
    const std::string follows = "type P <- [x :: i64];\nwit {P :: Ordered};";
    Document follow("file:///f.moya", follows);
    CHECK(stringOf(*hover(follow, offsetOf(follows, "Ordered")).getAsObject()->get("contents"), "value").find("type Ordered[T :: Equatable & PartiallyOrdered]") != std::string::npos);
    CHECK(stringOf(definition(follow, offsetOf(follows, "Ordered")), "uri") == "file://" + preludePath());
    // a generic shows its type parameters, a type parameter its name, and its copies add nothing, so its references are the ones written
    const std::string generic = "let [T] (a :: unscoped T) -> id -> (r :: T) { a -| }\nlet () -> start -> (code :: i64) { let s <- id(arr[i64]([1])); id(5) + id[i64](2) -| }";
    Document generics("file:///g.moya", generic);
    auto onGeneric = [&](size_t offset) { return stringOf(*hover(generics, offset).getAsObject()->get("contents"), "value"); };
    CHECK(onGeneric(offsetOf(generic, "id(5")) == "```cherimoya\nlet [T] (a :: unscoped T) -> id -> (r :: T)\n```");
    CHECK(onGeneric(offsetOf(generic, "T) ->")) == "```cherimoya\nT\n```");
    CHECK(onGeneric(offsetOf(generic, "a -|")) == "```cherimoya\na :: unscoped T\n```");
    CHECK(references(generics, offsetOf(generic, "id(5"), true).size() == 4);
    Document scoped("file:///s.moya", "let (xs :: scoped arr[i64]) -> f -> (r :: i64) { xs[0] -| }");
    CHECK(stringOf(*hover(scoped, 49).getAsObject()->get("contents"), "value") == "```cherimoya\nxs :: scoped arr[i64]\n```");
    CHECK(stringOf(*hover(scoped, 13).getAsObject()->get("contents"), "value").rfind("```cherimoya\nscoped\n```\nAn input that takes over what it's given", 0) == 0);
    CHECK(references(generics, offsetOf(generic, "T) ->"), true).size() == 3);
    CHECK(generics.engine.errorCount() == 0);
    Document shadowed("file:///n.moya", "let None <- 5; let x <- None;");
    CHECK(stringOf(*hover(shadowed, 25).getAsObject()->get("contents"), "value") == "```cherimoya\nlet None :: i64\n```");
    CHECK(typeHelp("i8uw") == "An 8-bit unsigned integer that wraps on overflow, keeping the low bits like the hardware does.");
    CHECK(typeHelp("i128u") == "A 128-bit unsigned integer that traps on overflow.");
    CHECK(typeHelp("f16n") == "IEEE half precision, which can hold a NaN and orders it below every number.");
    CHECK(typeHelp("f8") == typeHelp("f8e4m3"));
    CHECK(typeHelp("ascii") == "One ASCII character, 0 to 7F, held in a byte.");
    CHECK(typeHelp("tool").rfind("`true`, `false`, or `indet`", 0) == 0);
    CHECK(typeHelp("fool").find("fuzzy boolean") != std::string::npos);
    CHECK(builtinHelp("add").empty());
    auto jump = definition(document, offsetOf(text, "add(x"));
    CHECK(jump.getAsObject()->getObject("range")->getObject("start")->getInteger("character") == 28);
    CHECK(references(document, offsetOf(text, "add(1"), true).size() == 3);
    CHECK(references(document, offsetOf(text, "add(1"), false).size() == 2);
    CHECK(references(document, offsetOf(text, "x <-"), true).size() == 4);
    // an input that takes over what it's given says it's unscoped, and its output doesn't
    std::string owning = "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| }";
    Document taken("file:///t.moya", owning);
    auto onTaken = [&](size_t offset) { return stringOf(*hover(taken, offset).getAsObject()->get("contents"), "value"); };
    CHECK(onTaken(offsetOf(owning, "xs -|")) == "```cherimoya\nxs :: unscoped arr[i64]\n```");
    CHECK(onTaken(offsetOf(owning, "keep")) == "```cherimoya\nlet (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64])\n```");
    // a variant shows its sum and what it holds, and is found where it's made and matched
    std::string sums = "type Shape <- Circle[r :: f64] | Dot;\nlet (s :: Shape) -> f -> (r :: f64) { match (s) { Circle[x] -> { x -| } Dot -> { 0.0 -| } } -| }\nlet () -> g -> (s :: Shape) { (Circle <- [1.0]) -| }";
    Document summed("file:///s.moya", sums);
    auto onSums = [&](size_t offset) { return stringOf(*hover(summed, offset).getAsObject()->get("contents"), "value"); };
    CHECK(onSums(offsetOf(sums, "Circle[x]")) == "```cherimoya\nShape.Circle[r :: f64]\n```");
    CHECK(onSums(offsetOf(sums, "Dot ->")) == "```cherimoya\nShape.Dot\n```");
    CHECK(references(summed, offsetOf(sums, "Circle <-"), true).size() == 3);
}

// checks that a declaration's documentation is the comments right above it and the one at the end of its line, and that hover, completion, and signature help show it
TEST_CASE("LSP: documentation comments", "[lsp]") {
    std::string text =
        "# not the docs, since a blank line follows\n"
        "\n"
        "# adds two numbers\n"
        "#   and gives their sum\n"
        "let (\n"
        "    a :: i64,  # the first\n"
        "    b :: i64\n"
        ") -> add -> (r :: i64) { a + b -| }\n"
        "let limit <- 4096;  # bytes per chunk\n"
        "let (n :: i64) -> f -> (r :: i64) { n -| }  # the identity\n"
        "let plain <- 1;\n"
        "let () -> start -> (code :: i64) { add(limit, ) -| }";
    Document document("file:///t.moya", text);
    auto shown = [&](size_t offset) { return stringOf(*hover(document, offset).getAsObject()->get("contents"), "value"); };
    CHECK(shown(offsetOf(text, "add ->")) == "```cherimoya\nlet (a :: i64, b :: i64) -> add -> (r :: i64)\n```\nadds two numbers\n  and gives their sum");
    CHECK(shown(offsetOf(text, "a ::")) == "```cherimoya\na :: i64\n```\nthe first");
    CHECK(shown(offsetOf(text, "b ::")) == "```cherimoya\nb :: i64\n```");
    CHECK(shown(offsetOf(text, "limit <-")) == "```cherimoya\nlet limit :: i64\n```\nbytes per chunk");
    // the identity is f's, since n is declared before f on that line
    CHECK(shown(offsetOf(text, "f ->")) == "```cherimoya\nlet (n :: i64) -> f -> (r :: i64)\n```\nthe identity");
    CHECK(shown(offsetOf(text, "n ::")) == "```cherimoya\nn :: i64\n```");
    CHECK(shown(offsetOf(text, "plain")) == "```cherimoya\nlet plain :: i64\n```");
    // completion and signature help carry the same documentation
    std::string completed;
    for (auto& item : completion(document, offsetOf(text, "limit, )"))) {
        if (stringOf(item, "label") == "limit") completed = stringOf(*item.getAsObject()->get("documentation"), "value");
    }
    CHECK(completed == "bytes per chunk");
    auto help = signatureHelp(document, offsetOf(text, ", )") + 2);
    auto& signature = *(*help.getAsObject()->getArray("signatures"))[0].getAsObject();
    CHECK(stringOf(*signature.get("documentation"), "value") == "adds two numbers\n  and gives their sum");
    auto& parameters = *signature.getArray("parameters");
    CHECK(stringOf(*parameters[0].getAsObject()->get("documentation"), "value") == "the first");
    CHECK(parameters[1].getAsObject()->get("documentation") == nullptr);
}

// checks that a ## documents every declaration below it at its level up to a blank line, joined with the # right above each, and that a declaration's comments reach over its attributes
TEST_CASE("LSP: group documentation comments", "[lsp]") {
    std::string text =
        "## lengths the program\n"
        "## only knows at run time\n"
        "# the smallest\n"
        "let two <- 2;\n"
        "let three <- 3;\n"
        "## big enough for a table\n"
        "let four <- 4;\n"
        "\n"
        "let five <- 5;\n"
        "## helpers that read numbers\n"
        "let (n :: i64) -> twice -> (r :: i64) {\n"
        "    let doubled <- n * 2;\n"
        "    doubled -|\n"
        "}\n"
        "# checks twice\n"
        "@test\n"
        "let () -> checks -> () { assert (twice(1) = 2); }";
    Document document("file:///t.toya", text);
    auto docAt = [&](size_t offset) {
        std::string shown = stringOf(*hover(document, offset).getAsObject()->get("contents"), "value");
        size_t end = shown.find("\n```", 3);
        return end + 4 >= shown.size() ? std::string() : shown.substr(end + 5);
    };
    CHECK(docAt(offsetOf(text, "two")) == "lengths the program\nonly knows at run time\n\nthe smallest");
    CHECK(docAt(offsetOf(text, "three")) == "lengths the program\nonly knows at run time");
    CHECK(docAt(offsetOf(text, "four")) == "lengths the program\nonly knows at run time\n\nbig enough for a table");
    // a blank line ends the group, and a ## over a function isn't its inputs' or its locals'
    CHECK(docAt(offsetOf(text, "five")).empty());
    CHECK(docAt(offsetOf(text, "twice ->")) == "helpers that read numbers");
    CHECK(docAt(offsetOf(text, "n ::")).empty());
    CHECK(docAt(offsetOf(text, "doubled <-")).empty());
    // a test's comment reaches over its @test, and the group reaches over the body before it
    CHECK(docAt(offsetOf(text, "checks ->")) == "helpers that read numbers\n\nchecks twice");
    // an attribute has help of its own
    CHECK(stringOf(*hover(document, offsetOf(text, "test\n")).getAsObject()->get("contents"), "value").find("```cherimoya\n@test\n```\nMarks a function") == 0);
}

// checks that a diagnostic's fixes come back as quick fixes on the range it touches, where a diagnostic's only fix is preferred and one with two choices has neither preferred
TEST_CASE("LSP: quick fixes", "[lsp]") {
    std::string text = "let () -> g -> () { let x <- 1; x <- 2; }\nlet a <- 1; let b <- 2; let c <- 3; let y <- a = b != c;";
    Document document("file:///t.moya", text);
    auto at = [&](const std::string& what) {
        size_t offset = offsetOf(text, what);
        return codeActions(document, Span{offset, offset});
    };
    auto mut = at("x <- 2");
    REQUIRE(mut.size() == 1);
    auto& action = *mut[0].getAsObject();
    CHECK(stringOf(mut[0], "title") == "Make 'x' mutable");
    CHECK(stringOf(mut[0], "kind") == "quickfix");
    CHECK(action.getBoolean("isPreferred") == true);
    auto& edits = *action.getObject("edit")->getObject("changes")->getArray("file:///t.moya");
    REQUIRE(edits.size() == 1);
    CHECK(stringOf(edits[0], "newText") == " :: mut");
    CHECK(edits[0].getAsObject()->getObject("range")->getObject("start")->getInteger("character") == 25);
    auto mixed = at("!= c");
    REQUIRE(mixed.size() == 2);
    CHECK(mixed[0].getAsObject()->getBoolean("isPreferred") == false);
    CHECK(at("let () ->").empty());
}

// checks that a .toya document is checked as tests, with a Run test lens on each test's name that names its document and the test, and that a .moya one gets no lenses, since a test there is an error
TEST_CASE("LSP: test lenses", "[lsp]") {
    std::string text = "let (n :: i64) -> double -> (r :: i64) { n * 2 -| }\n@test\nlet () -> doubles -> () { assert (double(2) = 4); }\n";
    Document tests("file:///t.toya", text);
    CHECK(tests.engine.errorCount() == 0);
    auto lenses = codeLenses(tests);
    REQUIRE(lenses.size() == 1);
    auto& lens = *lenses[0].getAsObject();
    CHECK(lens.getObject("range")->getObject("start")->getInteger("line") == 2);
    CHECK(lens.getObject("range")->getObject("start")->getInteger("character") == 10);
    auto& command = *lens.getObject("command");
    CHECK(command.getString("title")->str() == "Run test");
    CHECK(command.getString("command")->str() == "cherimoya.runTest");
    CHECK((*command.getArray("arguments"))[1].getAsString()->str() == "doubles");
    Document module("file:///t.moya", text);
    CHECK(module.engine.errorCount() == 1);
    CHECK(codeLenses(module).empty());
}

// checks every kind of inlay hint: an inferred type with the edit that writes it in, parameter names but not for an argument that's already the parameter's name, a named argument, or a pipe's argument, the defaults a call leaves out, the type of each step of a pipe spread over lines but not its last, and labels on a long function's closing brace but not a short one's
TEST_CASE("LSP: inlay hints", "[lsp]") {
    std::string text =
        "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| }\n"
        "let (n :: i64) -> double -> (r :: i64) { n * 2 -| }\n"
        "let () -> start -> (code :: i64) {\n"
        "    let a <- 1;\n"
        "    let total :: i64 <- add(a, double(2));\n"
        "    let piped <- total\n"
        "        |> double  # twice\n"
        "        |> double;\n"
        "    let flat <- piped |> double;\n"
        "\n"
        "\n"
        "    flat -|\n"
        "}\n";
    Document document("file:///t.moya", text);
    auto hints = inlayHints(document, Span{0, text.size()});
    std::vector<std::string> labels;
    for (auto& hint : hints) labels.push_back(stringOf(hint, "label"));
    CHECK(labels == std::vector<std::string>{":: i64", "b <-", "n <-", ":: i64", ":: i64", ":: i64", ":: i64", "# start"});
    // the first hint is a's type, right after its name, with the edit that writes it in
    auto& first = *hints[0].getAsObject();
    CHECK(first.getInteger("kind") == 1);
    CHECK(first.getObject("position")->getInteger("line") == 3);
    CHECK(first.getObject("position")->getInteger("character") == 9);
    CHECK(stringOf((*first.getArray("textEdits"))[0], "newText") == " :: i64");
    CHECK(hints[1].getAsObject()->getInteger("kind") == 2);
    // the steps are total, at the end of its line, and the first double, before its comment
    CHECK(hints[4].getAsObject()->getObject("position")->getInteger("line") == 5);
    CHECK(hints[5].getAsObject()->getObject("position")->getInteger("line") == 6);
    CHECK(hints[5].getAsObject()->getObject("position")->getInteger("character") == 17);
    CHECK(hints[7].getAsObject()->getObject("position")->getInteger("line") == 12);
    // a range only gets the hints inside it
    CHECK(inlayHints(document, Span{0, offsetOf(text, "let () -> start")}).empty());
    // a named argument gets no hint, only the last unnamed argument's hint writes itself in, and the defaults a call leaves out go before its ), which a pipe of a bare name doesn't have
    std::string named =
        "let (a :: i64, b :: i64 <- 10, c :: i64 <- a + b) -> f -> (r :: i64) { a + b + c -| }\n"
        "let x <- f(1, 2);\n"
        "let y <- f(c <- 3, a <- 1);\n"
        "let z <- 4 |> f;\n"
        "let w <- 5 |> f(c <- 1);\n";
    Document defaults("file:///t.moya", named);
    auto defaultHints = inlayHints(defaults, Span{0, named.size()});
    std::vector<std::string> defaultLabels;
    for (auto& hint : defaultHints) defaultLabels.push_back(stringOf(hint, "label"));
    CHECK(defaultLabels == std::vector<std::string>{":: i64", "a <-", "b <-", ", c <- a + b", ":: i64", ", b <- 10", ":: i64", ":: i64", ", b <- 10"});
    CHECK(defaultHints[1].getAsObject()->getArray("textEdits") == nullptr);
    CHECK(stringOf((*defaultHints[2].getAsObject()->getArray("textEdits"))[0], "newText") == "b <- ");
    CHECK(defaultHints[3].getAsObject()->getObject("position")->getInteger("character") == 15);
    // the match a <-| stands for binds and calls what isn't written, which gets no hints, while what it binds gets its type
    std::string passing =
        "type Why <- Odd | Big;\n"
        "type Bad <- Wrapped[why :: Why] | Unknown;\n"
        "let (w :: Why) -> fromError -> (b :: Bad) { (Wrapped <- [why <- w]) -| }\n"
        "let (n :: i64) -> half -> (r :: Maybe[i64, Why]) { (None <- [Odd]) -| }\n"
        "let (n :: i64) -> q -> (r :: Maybe[i64, Bad]) { let h <-| half(n); (Some <- [h]) -| }\n";
    Document passed("file:///t.moya", passing);
    std::vector<std::string> passedLabels;
    for (auto& hint : inlayHints(passed, Span{offsetOf(passing, "let (n :: i64) -> q"), passing.size()})) passedLabels.push_back(stringOf(hint, "label"));
    CHECK(passedLabels == std::vector<std::string>{":: i64"});
}

// checks that rename edits every use, and refuses a non-name, a clash in one scope, and a rename that would change what a use means
TEST_CASE("LSP: rename", "[lsp]") {
    std::string text = "let (n :: i64) -> f -> (r :: i64) { let x <- n; let y <- 2; { let z <- x; } x + y -| }";
    Document document("file:///t.moya", text);
    std::string error;
    auto edit = rename(document, offsetOf(text, "x <-"), "total", error);
    CHECK(error.empty());
    CHECK(edit.getAsObject()->getObject("changes")->getArray("file:///t.moya")->size() == 3);
    for (const char* bad : {"let", "i64", "_", "two words", "1x"}) {
        error.clear();
        rename(document, offsetOf(text, "x <-"), bad, error);
        CHECK_FALSE(error.empty());
    }
    error.clear();
    rename(document, offsetOf(text, "x <-"), "y", error);
    CHECK(error == "'y' is already declared in the same scope");
    // z is declared further in and visible where x is used inside the block, so x can't become z
    error.clear();
    rename(document, offsetOf(text, "x <-"), "z", error);
    CHECK(error == "renaming would make a use of 'x' mean the other 'z' instead");
    // the other way round, z can't become x, since z's block would then hide the outer x from the use beside it
    std::string shadow = "let () -> f -> () { let x <- 1; { let z <- 2; let w <- x + z; } }";
    Document other("file:///s.moya", shadow);
    error.clear();
    rename(other, offsetOf(shadow, "z <-"), "x", error);
    CHECK(error == "renaming would make a use of 'x' mean the renamed 'z' instead");
}

// checks that a defined type is a name like any other: it hovers with its definition, jumps to it, is found where it's used, colored as a type, renamed apart from values, and listed in the outline
TEST_CASE("LSP: type definitions", "[lsp]") {
    std::string text = "type Point <- [x :: f64, y :: f64];\ntype NodeId <- i64u;\nlet (p :: Point) -> f -> (r :: NodeId) { let q <- Point <- [x <- p.x, y <- 0.0]; NodeId(1) -| }";
    Document document("file:///t.moya", text);
    auto shown = [&](size_t offset) { return stringOf(*hover(document, offset).getAsObject()->get("contents"), "value"); };
    CHECK(shown(offsetOf(text, "Point", 1)) == "```cherimoya\ntype Point <- [x :: f64, y :: f64]\n```");
    CHECK(shown(offsetOf(text, "NodeId(")) == "```cherimoya\ntype NodeId <- i64u\n```");
    auto jump = definition(document, offsetOf(text, "Point <- ["));
    CHECK(jump.getAsObject()->getObject("range")->getObject("start")->getInteger("character") == 5);
    CHECK(references(document, offsetOf(text, "Point"), true).size() == 3);
    CHECK(references(document, offsetOf(text, "NodeId"), true).size() == 3);
    // a type can take a value's name, since they're named apart, but not another type's
    std::string error;
    auto edit = rename(document, offsetOf(text, "Point"), "p", error);
    CHECK(error.empty());
    CHECK(edit.getAsObject()->getObject("changes")->getArray("file:///t.moya")->size() == 3);
    rename(document, offsetOf(text, "Point"), "NodeId", error);
    CHECK(error == "'NodeId' is already declared in the same scope");
    auto outline = documentSymbols(document);
    REQUIRE(outline.size() == 3);
    CHECK(stringOf(outline[0], "name") == "Point");
    CHECK(outline[0].getAsObject()->getInteger("kind") == 23);
}

// checks that the outline has every top-level function and binding, with nested functions under theirs
TEST_CASE("LSP: outline", "[lsp]") {
    Document document("file:///t.moya", "let LIMIT <- 3;\nlet () -> f -> () { let () -> g -> () { } }\n@inline let () -> h -> () { }");
    auto outline = documentSymbols(document);
    REQUIRE(outline.size() == 3);
    CHECK(stringOf(outline[0], "name") == "LIMIT");
    CHECK(outline[0].getAsObject()->getInteger("kind") == 13);
    CHECK(stringOf(outline[1], "name") == "f");
    CHECK(stringOf(outline[1], "detail") == "let () -> f -> ()");
    REQUIRE(outline[1].getAsObject()->getArray("children")->size() == 1);
    CHECK(stringOf((*outline[1].getAsObject()->getArray("children"))[0], "name") == "g");
    CHECK(stringOf(outline[2], "name") == "h");
    // a destructuring puts each of its names in the outline
    Document destructured("file:///t.moya", "let [q, [r, _]] <- [1, [true, 2.5]];");
    auto names = documentSymbols(destructured);
    REQUIRE(names.size() == 2);
    CHECK(stringOf(names[0], "name") == "q");
    CHECK(stringOf(names[1], "name") == "r");
}

// checks that each name a destructuring binds without a type gets its type as a hint, right after it
TEST_CASE("LSP: destructured hints", "[lsp]") {
    std::string text = "let [q, r :: i8, [isOn, _]] <- [1, 2, [true, 'a']];";
    Document document("file:///t.moya", text);
    auto hints = inlayHints(document, Span{0, text.size()});
    std::vector<std::string> labels;
    for (auto& hint : hints) labels.push_back(stringOf(hint, "label"));
    CHECK(labels == std::vector<std::string>{":: i64", ":: bool"});
    CHECK(hints[1].getAsObject()->getObject("position")->getInteger("character") == static_cast<int64_t>(offsetOf(text, "isOn") + 4));
    // an arm's names get one too, unless they say their type
    std::string arms = "let (t :: [i64, bool]) -> f -> () { match (t) { [n, b :: bool] -> { } } }";
    Document matched("file:///t.moya", arms);
    labels.clear();
    for (auto& hint : inlayHints(matched, Span{0, arms.size()})) labels.push_back(stringOf(hint, "label"));
    CHECK(labels == std::vector<std::string>{":: i64"});
}

// checks that completion offers only what's visible, with names of the type the position wants first
TEST_CASE("LSP: completion", "[lsp]") {
    std::string text = "let (b :: bool, n :: i64) -> f -> (r :: i64) { let later <- 1; { let inner <- 2; } n -| }\nlet () -> g -> (r :: bool) { true -| }";
    Document document("file:///t.moya", text);
    // finds an item by its label, or returns null
    auto items = completion(document, offsetOf(text, "n -|"));
    auto item = [&](const std::string& label) -> const Object* {
        for (auto& candidate : items) if (stringOf(candidate, "label") == label) return candidate.getAsObject();
        return nullptr;
    };
    REQUIRE(item("n"));
    REQUIRE(item("b"));
    CHECK(item("later"));
    CHECK_FALSE(item("inner"));
    CHECK(item("f"));
    CHECK(item("let"));
    CHECK(item("i8"));
    // the yield wants f's output, an integer, so n and f come before b and g
    CHECK(item("n")->getString("sortText")->str() == "0n");
    CHECK(item("f")->getString("sortText")->str() == "0f");
    CHECK(item("b")->getString("sortText")->str() == "1b");
    CHECK(item("g")->getString("sortText")->str() == "1g");
    CHECK(item("let")->getString("sortText")->str() == "2let");
    CHECK(item("i8")->getObject("documentation")->getString("value")->str() == "An 8-bit signed integer that traps on overflow.");
}

// checks that signature help shows the call the cursor is in and which parameter it's at
TEST_CASE("LSP: signature help", "[lsp]") {
    std::string text = "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| }\nlet () -> start -> (code :: i64) { add(1, 2) -| }";
    Document document("file:///t.moya", text);
    auto help = signatureHelp(document, offsetOf(text, "1,") + 1);
    REQUIRE(help.kind() == Value::Object);
    auto& signature = *(*help.getAsObject()->getArray("signatures"))[0].getAsObject();
    CHECK(signature.getString("label")->str() == "let (a :: i64, b :: i64) -> add -> (r :: i64)");
    auto& second = *(*signature.getArray("parameters"))[1].getAsObject()->getArray("label");
    CHECK(second[0].getAsInteger() == 15);
    CHECK(second[1].getAsInteger() == 23);
    CHECK(help.getAsObject()->getInteger("activeParameter") == 0);
    CHECK(signatureHelp(document, offsetOf(text, "2)")).getAsObject()->getInteger("activeParameter") == 1);
    CHECK(signatureHelp(document, offsetOf(text, "a +")).kind() == Value::Null);
    // a named argument highlights the input it names, the signature shows defaults, and between arguments it's the first input nothing before has gone to
    std::string named = "let (a :: i64, b :: i64 <- 10, c :: i64 <- a + b) -> f -> (r :: i64) { a + b + c -| }\nlet x <- f(c <- 3, a <- 1);";
    Document defaults("file:///t.moya", named);
    auto inNamed = signatureHelp(defaults, offsetOf(named, "3,"));
    CHECK(stringOf((*inNamed.getAsObject()->getArray("signatures"))[0], "label") == "let (a :: i64, b :: i64 <- 10, c :: i64 <- a + b) -> f -> (r :: i64)");
    CHECK(inNamed.getAsObject()->getInteger("activeParameter") == 2);
    CHECK(signatureHelp(defaults, offsetOf(named, " a <- 1")).getAsObject()->getInteger("activeParameter") == 0);
    CHECK(signatureHelp(defaults, offsetOf(named, "1);")).getAsObject()->getInteger("activeParameter") == 0);
    // hovering over an input shows its default
    auto onInput = hover(defaults, offsetOf(named, "b ::"));
    CHECK(onInput.getAsObject()->getObject("contents")->getString("value")->str().find("b :: i64 <- 10") != std::string::npos);
}

// checks a whole session: the server says what it can do, publishes diagnostics for an opened document, applies incremental changes, answers a request, and exits cleanly after a shutdown
TEST_CASE("LSP: a session", "[lsp]") {
    std::string open = R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///t.moya","languageId":"cherimoya","version":1,"text":"let x <- y;"}}})";
    // replaces y with 5, which fixes the error
    std::string change = R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///t.moya","version":2},"contentChanges":[{"range":{"start":{"line":0,"character":9},"end":{"line":0,"character":10}},"text":"5"}]}})";
    std::string hoverRequest = R"({"jsonrpc":"2.0","id":2,"method":"textDocument/hover","params":{"textDocument":{"uri":"file:///t.moya"},"position":{"line":0,"character":4}}})";
    auto session = serve({
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})",
        R"({"jsonrpc":"2.0","method":"initialized","params":{}})",
        open, change, hoverRequest,
        R"({"jsonrpc":"2.0","id":3,"method":"textDocument/unknown","params":{}})",
        R"({"jsonrpc":"2.0","id":4,"method":"shutdown"})",
        R"({"jsonrpc":"2.0","method":"exit"})",
    });
    CHECK(session.exitCode == 0);
    REQUIRE(session.sent.size() == 6);
    auto& capabilities = *session.sent[0].getAsObject()->getObject("result")->getObject("capabilities");
    CHECK(capabilities.getObject("textDocumentSync")->getInteger("change") == 2);
    CHECK(capabilities.getBoolean("inlayHintProvider") == true);
    CHECK(capabilities.getObject("codeLensProvider") != nullptr);
    CHECK(capabilities.getObject("semanticTokensProvider")->getObject("legend")->getArray("tokenTypes")->size() == tokenTypes.size());
    CHECK(stringOf(session.sent[1], "method") == "textDocument/publishDiagnostics");
    CHECK(session.sent[1].getAsObject()->getObject("params")->getArray("diagnostics")->size() == 1);
    CHECK(session.sent[2].getAsObject()->getObject("params")->getArray("diagnostics")->size() == 0);
    CHECK(stringOf(*session.sent[3].getAsObject()->getObject("result")->get("contents"), "value") == "```cherimoya\nlet x :: i64\n```");
    REQUIRE(session.sent[4].getAsObject()->getObject("error"));
    CHECK(session.sent[4].getAsObject()->getObject("error")->getInteger("code") == -32601);
    CHECK(session.sent[5].getAsObject()->get("result")->kind() == Value::Null);
    // exiting without a shutdown is exit code 1, as the protocol says
    CHECK(serve({R"({"jsonrpc":"2.0","method":"exit"})"}).exitCode == 1);
}

TEST_CASE("LSP: the prelude", "[lsp]") {
    // the prelude declares Maybe the way the compiler builds it in: a T and an E that are each nothing, [], when they aren't written, and Some[T] | None[E]
    const Document& prelude = preludeDocument();
    const TypeDecl* maybe = nullptr;
    for (auto& stmt : prelude.program) {
        if (stmt->kind != StmtKind::Decl) continue;
        auto& decl = *static_cast<DeclStmt&>(*stmt).decl;
        if (decl.kind == DeclKind::Type && static_cast<TypeDecl&>(decl).name.text == "Maybe") maybe = &static_cast<TypeDecl&>(decl);
    }
    REQUIRE(maybe);
    REQUIRE(maybe->generics.size() == 2);
    CHECK(maybe->generics[0].name.text == "T");
    CHECK(maybe->generics[1].name.text == "E");
    for (auto& generic : maybe->generics) {
        REQUIRE(generic.fallback);
        REQUIRE(generic.fallback->type);
        CHECK(generic.fallback->type->span.length() == 2);
    }
    REQUIRE(maybe->variants.size() == 2);
    CHECK(maybe->variants[0].name.text == "None");
    CHECK(maybe->variants[1].name.text == "Some");
    // it's only declarations, and cheri reports nothing in it
    std::vector<std::string> codes;
    for (auto& d : prelude.engine.all()) codes.push_back(std::string(d.code.id) + " " + d.message);
    CHECK(codes == std::vector<std::string>{});
    // a binding of a prelude name is its own, so it hovers as itself
    const std::string shadowed = "let None <- 5; let x <- None + 1;";
    Document own("file:///s.moya", shadowed);
    CHECK(stringOf(*hover(own, offsetOf(shadowed, "None + 1")).getAsObject()->get("contents"), "value") == "```cherimoya\nlet None :: i64\n```");
}

TEST_CASE("LSP: generic types", "[lsp]") {
    // a generic type and its variants show as they're defined, with its parameters, wherever a copy of it is used
    const std::string text = "type List[T] <- Cons[T, ptr[List[T]]] | Nil;\nlet (l :: List[i64]) -> f -> () {}\nlet n :: List[bool] <- Nil;";
    Document document("file:///l.moya", text);
    auto shown = [&](size_t offset) { return stringOf(*hover(document, offset).getAsObject()->get("contents"), "value"); };
    CHECK(shown(offsetOf(text, "List[i64]")) == "```cherimoya\ntype List[T] <- Cons[T, ptr[List[T]]] | Nil\n```");
    CHECK(shown(offsetOf(text, "Nil;", 1)) == "```cherimoya\nList[T].Nil\n```");
    CHECK(shown(offsetOf(text, "Cons")) == "```cherimoya\nList[T].Cons[T, ptr[List[T]]]\n```");
    // its references are every place its name is written, whatever it's given
    CHECK(references(document, offsetOf(text, "List[i64]"), true).size() == 4);
}

// checks that what a document imports is shown and opened in the file it's from, and that another file's own errors aren't the document's
TEST_CASE("LSP: modules", "[lsp]") {
    auto read = [](const std::string& path) -> std::optional<std::string> {
        if (path == "/p/shapes.moya") return "export [area, Circle[r]];\n\ntype Circle <- [r :: f64];\n# A circle's area.\nlet (c :: Circle) -> area -> (a :: f64) { c.r -| }\nlet wrong :: i64 <- true;";
        return std::nullopt;
    };
    std::string text = "import [area, Circle] <- shapes;\nimport [isNan] <- std.float;\nlet (c :: Circle) -> f -> (a :: f64) { area(c) -| }\nlet (x :: f64n) -> g -> (b :: bool) { isNan(x) -| }";
    Document document("file:///p/t.moya", text, read);
    CHECK(diagnostics(document).empty());
    auto opened = definition(document, offsetOf(text, "area(c)"));
    CHECK(stringOf(opened, "uri") == "file:///p/shapes.moya");
    // a module's name in an import opens its file at the start, a standard one too
    auto module = definition(document, offsetOf(text, "shapes;"));
    CHECK(stringOf(module, "uri") == "file:///p/shapes.moya");
    CHECK(module.getAsObject()->getObject("range")->getObject("start")->getInteger("line") == 0);
    CHECK(stringOf(definition(document, offsetOf(text, "float;")), "uri").find("float.moya") != std::string::npos);
    auto* start = opened.getAsObject()->getObject("range")->getObject("start");
    CHECK(start->getInteger("line") == 4);
    CHECK(start->getInteger("character") == 21);
    auto shown = hover(document, offsetOf(text, "area(c)"));
    CHECK(stringOf(*shown.getAsObject()->get("contents"), "value").find("A circle's area.") != std::string::npos);
    CHECK(references(document, offsetOf(text, "area(c)"), true).size() == 4);
    std::string error;
    rename(document, offsetOf(text, "area(c)"), "size", error);
    CHECK(error == "'area' is declared in another module, so rename it there");
    // its names complete, and only ones it can use
    std::set<std::string> offered;
    for (auto& item : completion(document, offsetOf(text, "area(c)"))) offered.insert(stringOf(item, "label"));
    CHECK(offered.count("area") == 1);
    CHECK(offered.count("isNan") == 1);
    CHECK(offered.count("wrong") == 0);
    // past the document's end is its end, not another file
    CHECK(document.offset({99, 0}) == text.size());
    CHECK(pathOf("file:///a%20b/c.moya") == "/a b/c.moya");
    CHECK(uriOf("/a b/c.moya") == "file:///a%20b/c.moya");
}

// checks that a change to one open file checks the ones that import it again
TEST_CASE("LSP: a change reaches importers", "[lsp]") {
    auto open = [](const std::string& uri, const std::string& text) {
        return R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":")" + uri + R"(","text":")" + text + R"("}}})";
    };
    auto session = serve({open("file:///nowhere/a.moya", "export [x]; let x <- 1;"), open("file:///nowhere/b.moya", "import [x] <- a; let y <- x;"), open("file:///nowhere/a.moya", "let x <- 1;")});
    REQUIRE(session.sent.size() == 4);
    auto found = [&](size_t i) { return session.sent[i].getAsObject()->getObject("params")->getArray("diagnostics")->size(); };
    CHECK(found(1) == 0);
    CHECK(found(2) == 0);
    CHECK(found(3) == 1);
}

// checks that asking about a module that didn't load answers instead of stopping the server
TEST_CASE("LSP: failed imports", "[lsp]") {
    const std::string text = "import [Vec, make] <- gone;\nimport [isNan] <- std.float;\nlet a <- make(1);\nlet (x :: f64n) -> g -> (b :: bool) { isNan(x) -| }";
    Document document("file:///p/t.moya", text);
    for (size_t i = 0; i <= text.size(); i++) {
        hover(document, i);
        definition(document, i);
        completion(document, i);
        signatureHelp(document, i);
    }
    CHECK(diagnostics(document).size() == 1);
}
