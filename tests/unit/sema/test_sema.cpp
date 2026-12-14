#include <catch2/catch_test_macros.hpp>

#include <string>

#include "parser.hpp"
#include "sema.hpp"

// lexes, parses, and checks one input as a whole file, a module unless the role says otherwise, owning everything the symbols and types point into
struct Checked {
    SourceManager sm;
    DiagnosticEngine diag{sm};
    std::vector<Token> tokens;
    std::vector<std::unique_ptr<Stmt>> program;
    Sema sema{diag};
    explicit Checked(const std::string& input, Role role = Role::Module) {
        sm.loadString(input);
        tokens = Lexer(diag).lex();
        program = Parser(tokens, diag).parseProgram();
        sema.check(program, role);
    }
};

// checks input as a whole program and returns how many errors lexing, parsing, and sema reported
static size_t semaErrors(const std::string& input) {
    return Checked(input).diag.errorCount();
}

// checks input as a whole program and returns the code of every diagnostic it reported, in order
static std::vector<std::string> semaCodes(const std::string& input) {
    Checked checked(input);
    std::vector<std::string> codes;
    for (auto& diagnostic : checked.diag.all()) codes.emplace_back(diagnostic.code.id);
    return codes;
}

// checks input as a whole program and returns how many warnings sema reported
static size_t semaWarnings(const std::string& input) {
    return Checked(input).diag.warningCount();
}

// checks input as a whole program that will run, so it also needs a start, and returns how many diagnostics it produced
static size_t entryErrors(const std::string& input) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm);
    Lexer lexer(diag);
    auto tokens = lexer.lex();
    Parser parser(tokens, diag);
    auto program = parser.parseProgram();
    Sema sema(diag);
    sema.check(program, Role::Program);
    return diag.errorCount();
}

// checks input as a whole program and returns the type of the last symbol named name, or "" if there isn't one
static std::string symbolType(const std::string& input, std::string_view name) {
    Checked checked(input);
    std::string type;
    for (auto& symbol : checked.sema.allSymbols()) if (symbol.name == name) type = symbol.type->toString();
    return type;
}

// checks input as a .toya file and describes every test it found, as its name, then the text its trap has to hold and its timeout when it has them
static std::vector<std::string> testsIn(const std::string& input) {
    Checked checked(input, Role::Tests);
    std::vector<std::string> found;
    for (auto& test : checked.sema.allTests()) {
        found.push_back(test.name + (test.traps ? " traps " + *test.traps : "") + (test.timeout ? " timeout " + std::to_string(*test.timeout) : ""));
    }
    return found;
}

// checks input as a .toya file and returns how many errors it reported
static size_t testErrors(const std::string& input) {
    return Checked(input, Role::Tests).diag.errorCount();
}

// checks tests: @test marks them apart from helpers, with a trap's text and a timeout, nested ones are named after the functions around them and come back in the order they're written, and everything @test can get wrong is an error
TEST_CASE("Sema: tests", "[sema]") {
    CHECK(testsIn("@test let () -> a -> () { } let () -> helper -> () { }") == std::vector<std::string>{"a"});
    CHECK(testsIn("@test(traps <- \"overflowed\", timeout <- 3) let () -> b -> () { }") == std::vector<std::string>{"b traps overflowed timeout 3"});
    CHECK(testsIn("@test(traps <- \"\\u{3BB} \\x41\") let () -> c -> () { }") == std::vector<std::string>{"c traps \u03bb A"});
    CHECK(testsIn("let () -> outer -> () { @test let () -> inner -> () { } } @test let () -> z -> () { }") == std::vector<std::string>{"outer.inner", "z"});
    for (const char* bad : {"@test(5)", "@test(flaky <- 1)", "@test(traps <- 3)", "@test(timeout <- 0)", "@test(timeout <- 1.5)", "@test(timeout <- 1, timeout <- 2)"}) {
        CHECK(testErrors(std::string(bad) + " let () -> t -> () { }") == 1);
    }
    CHECK(testErrors("@test let (n :: i64) -> t -> () { }") == 1);
    CHECK(testErrors("@test let () -> t -> (r :: i64) { 0 -| }") == 1);
    CHECK(testErrors("@test let x <- 1;") == 1);
    CHECK(testErrors("@test let () -> t -> () { } let () -> start -> (code :: i64) { 0 -| }") == 1);
    // a test is only a test in a .toya file, and a .toya file without any gets a warning
    CHECK(semaErrors("@test let () -> t -> () { }") == 1);
    CHECK(Checked("let x <- 1;", Role::Tests).diag.warningCount() == 1);
    CHECK(Checked("@test let () -> t -> () { }", Role::Tests).diag.warningCount() == 0);
}

// checks that bindings take their type from the annotation or the initializer, and that the two have to agree
TEST_CASE("Sema: binding types", "[sema]") {
    CHECK(symbolType("let x <- 5;", "x") == "i64");
    CHECK(symbolType("let x <- 2.5;", "x") == "f64");
    CHECK(symbolType("let x <- true;", "x") == "bool");
    CHECK(symbolType("let x :: i64 <- 5;", "x") == "i64");
    CHECK(symbolType("let x :: i64 <- 5;", "x") == "i64");
    CHECK(symbolType("let x :: f64 <- 1.0;", "x") == "f64");
    CHECK(symbolType("let x :: mut <- 5;", "x") == "i64");
    CHECK(symbolType("let x :: mut i64 <- _;", "x") == "i64");
    CHECK(symbolType("let x <- 5; let y <- x;", "y") == "i64");
    CHECK(semaErrors("let x :: bool <- 5;") == 1);
    CHECK(semaErrors("let x <- _;") == 1);
    CHECK(semaErrors("let x :: i64 <- 2.5;") == 1);
}

// checks that every name resolves, that one scope can't declare a name twice, and that inner scopes can shadow
TEST_CASE("Sema: name resolution and lexical scopes", "[sema]") {
    CHECK(semaErrors("let x <- y;") == 1);
    CHECK(semaErrors("let x <- 1; let x <- 2;") == 1);
    CHECK(semaErrors("let x <- 1; { let x <- true; let y :: bool <- x; }") == 0);
    CHECK(semaErrors("{ let y <- 1; } let z <- y;") == 1);
    CHECK(symbolType("let x <- 1; { let x <- true; let y <- x; }", "y") == "bool");
}

// checks the passes over a list of statements: functions are visible before they're defined, function bodies see every name around them, and lets elsewhere are only visible after
TEST_CASE("Sema: functions and the three passes over a statement list", "[sema]") {
    CHECK(symbolType("let (a :: i64, b :: i64) -> f -> (r :: bool) { a < b -| }", "f") == "(i64, i64) : bool");
    CHECK(symbolType("let () -> f -> () { }", "f") == "() : void");
    CHECK(symbolType("let (a :: i64) -> f -> (r :: i64) { let y <- a; y -| }", "y") == "i64");
    CHECK(semaErrors("let () -> f -> () { h(); } let () -> h -> () { }") == 0);
    CHECK(semaErrors("let () -> f -> () { let y <- LIMIT; } let LIMIT <- 4;") == 0);
    CHECK(semaErrors("let y <- LIMIT; let LIMIT <- 4;") == 1);
    CHECK(semaErrors("let (a) -> f -> () { }") == 1);
    CHECK(semaErrors("let () -> f -> () { } let () -> f -> () { }") == 1);
    CHECK(semaErrors("let () -> f -> (r :: i64) { let y <- r; 0 -| }") == 1);
    // a signature is resolved once, so each of its mistakes is reported once
    CHECK(semaErrors("let (x :: Point) -> f -> (r :: Point) { }") == 2);
    CHECK(semaErrors("let () -> f -> (a :: i64, b :: i64) { }") == 1);
    CHECK(semaErrors("let () -> f -> (r) { }") == 1);
}

// checks that nested functions are hoisted in their block but can't reach the locals of the function around them
TEST_CASE("Sema: nested functions", "[sema]") {
    CHECK(semaErrors("let () -> f -> () { g(); let () -> g -> () { } }") == 0);
    CHECK(semaErrors("let (n :: i64) -> f -> () { let () -> g -> () { let y <- n; } }") == 1);
    CHECK(semaErrors("let N <- 3; let () -> f -> () { let () -> g -> () { let y <- N; } }") == 0);
    CHECK(semaErrors("let () -> f -> () { let () -> g -> () { h(); } let () -> h -> () { } }") == 0);
}

// checks that predicates in refinements, obligations, and assertions resolve their names and are bools
TEST_CASE("Sema: refinements and contracts", "[sema]") {
    CHECK(semaErrors("let (a :: i64 {a >= 0}) -> f -> () { }") == 0);
    CHECK(semaErrors("let (a :: i64 {b >= 0}) -> f -> () { }") == 1);
    CHECK(semaErrors("let (a :: i64 {a}) -> f -> () { }") == 1);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64 {r >= a}) { a -| }") == 0);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) wit {r >= a} { a -| }") == 0);
    CHECK(semaErrors("let x :: i64 {p : p > 0} <- 5;") == 0);
    CHECK(semaErrors("let x :: i64 {x > 0} <- 5;") == 0);
    CHECK(semaErrors("assert (true);") == 0);
    CHECK(semaErrors("assert (1);") == 1);
}

// checks that operators take the core types they're defined on, and that both sides have to agree
TEST_CASE("Sema: operators", "[sema]") {
    CHECK(symbolType("let x <- 1 + 2 * 3;", "x") == "i64");
    CHECK(symbolType("let x <- 1.5 / 2.0;", "x") == "f64");
    CHECK(symbolType("let x <- 7.5 % 2.0;", "x") == "f64");
    CHECK(symbolType("let x <- -3;", "x") == "i64");
    CHECK(symbolType("let x <- 1 < 2;", "x") == "bool");
    CHECK(symbolType("let x <- 0 <= 1 < 2;", "x") == "bool");
    CHECK(symbolType("let x <- true = false;", "x") == "bool");
    CHECK(symbolType("let x <- 1.0 !== 2.0;", "x") == "bool");
    CHECK(symbolType("let x <- 6 & 3 | 1 << 2;", "x") == "i64");
    CHECK(symbolType("let x <- ~0;", "x") == "i64");
    CHECK(symbolType("let x <- !true && false ^^ true || false;", "x") == "bool");
    CHECK(symbolType("let x <- 1 + 2.5;", "x") == "f64");
    CHECK(semaErrors("let x <- 1 + true;") == 1);
    CHECK(semaErrors("let x <- 1.0 & 2.0;") == 1);
    CHECK(semaErrors("let x <- 1 && 2;") == 1);
    CHECK(semaErrors("let x <- true < false;") == 1);
    CHECK(semaErrors("let x <- 0 <= 1.5 < 2;") == 0);
    CHECK(semaErrors("let x <- -true;") == 1);
    CHECK(semaErrors("let x <- !1;") == 1);
    CHECK(semaErrors("let x <- y + 1 + 2.5;") == 1);
    CHECK(semaErrors("let x <- 1 <+> 2;") == 1);
}

// checks calls and pipes against the called function's signature
TEST_CASE("Sema: calls and pipes", "[sema]") {
    const std::string fns = "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| } let (a :: i64) -> inc -> (r :: i64) { a + 1 -| } let () -> tick -> () { } ";
    CHECK(symbolType(fns + "let x <- add(1, 2);", "x") == "i64");
    CHECK(symbolType(fns + "let x <- 1 |> inc |> inc;", "x") == "i64");
    CHECK(symbolType(fns + "let x <- inc <| inc <| 1 + 2;", "x") == "i64");
    CHECK(semaErrors(fns + "let x <- add(1);") == 1);
    CHECK(semaErrors(fns + "let x <- inc(1, 2, 3);") == 1);
    CHECK(semaErrors(fns + "let x <- add(1, true);") == 1);
    CHECK(semaErrors(fns + "let x <- tick();") == 1);
    CHECK(semaErrors(fns + "tick();") == 0);
    CHECK(semaErrors(fns + "let x <- 5; x(1);") == 1);
    CHECK(semaErrors(fns + "let g <- inc;") == 1);
    CHECK(symbolType(fns + "let x <- 2 |> add(1);", "x") == "i64");
    CHECK(semaErrors(fns + "let x <- 2 |> add(a <- 1);") == 2);
    CHECK(semaErrors(fns + "let x <- f64(1);") == 0);
}

// checks named arguments, which go after the unnamed ones and name an input once, and defaults, which see the inputs before them, have to fit their input, and only go on inputs
TEST_CASE("Sema: named arguments and defaults", "[sema]") {
    const std::string fns = "let (a :: i64, b :: i64 <- 10, c :: i64 <- a + b) -> f -> (r :: i64) { a + b + c -| } ";
    for (const char* call : {"f(1)", "f(1, 2)", "f(1, 2, 3)", "f(1, c <- 3)", "f(c <- 3, a <- 1)", "f(a <- 1)", "1 |> f(c <- 3)", "f(b <- 2) <| 1", "1 |> f"}) {
        CHECK(semaErrors(fns + "let x <- " + call + ";") == 0);
    }
    CHECK(symbolType(fns + "let x <- f(c <- 3, a <- 1);", "x") == "i64");
    CHECK(semaErrors(fns + "let x <- f();") == 1);
    CHECK(semaErrors(fns + "let x <- f(b <- 1);") == 1);
    CHECK(semaErrors(fns + "let x <- f(1, d <- 1);") == 1);
    CHECK(semaErrors(fns + "let x <- f(a <- 1, 2);") == 1);
    CHECK(semaErrors(fns + "let x <- f(1, a <- 2);") == 1);
    CHECK(semaErrors(fns + "let x <- f(1, 2, 3, 4);") == 1);
    CHECK(semaErrors(fns + "let x <- f(1, b <- true);") == 1);
    CHECK(semaErrors(fns + "let x <- 1 |> f(a <- 2);") == 1);
    CHECK(semaErrors("let (a :: i64 <- true) -> g -> () { }") == 1);
    CHECK(semaErrors("let (a :: i64 <- b, b :: i64) -> g -> () { }") == 1);
    CHECK(semaErrors("let (a :: i64 <- { 1 -| g }) -> g -> () { }") == 1);
    CHECK(semaErrors("let () -> g -> (r :: i64 <- 1) { 1 -| }") == 1);
    CHECK(semaErrors("let x <- i32(v <- 1);") == 1);
}

// checks array literals, which take their elements' type the way an operator takes its operands', sizes known when the program compiles, including constants declared anywhere in a signature's scope, indexing by unsigned integers, len, and comparing arrays
TEST_CASE("Sema: arrays", "[sema]") {
    CHECK(symbolType("let xs <- [1, 2, 3];", "xs") == "arr[3, i64]");
    CHECK(symbolType("let xs <- [1, 2.5];", "xs") == "[i64, f64]");
    CHECK(symbolType("let xs :: arr[2, f64] <- [1, 2.5];", "xs") == "arr[2, f64]");
    CHECK(symbolType("let x :: i8 <- 1; let xs <- [1, x];", "xs") == "[i64, i8]");
    CHECK(symbolType("let x :: i8 <- 1; let xs <- [x, x];", "xs") == "arr[2, i8]");
    CHECK(symbolType("let m <- [[1, 2], [3, 4], [5, 6]];", "m") == "arr[3, arr[2, i64]]");
    CHECK(semaErrors("let xs :: arr[3, i8] <- [1, 2, 3];") == 0);
    CHECK(semaErrors("let xs :: arr[3, i64] <- [1, 2];") == 1);
    CHECK(semaErrors("let xs <- [];") == 1);
    CHECK(semaErrors("let xs :: arr[0, i64] <- [];") == 0);
    // sizes
    CHECK(semaErrors("let N <- 2 + 1; let xs :: arr[N, i64] <- [1, 2, 3];") == 0);
    CHECK(semaErrors("let (xs :: arr[N, i64]) -> first -> (r :: i64) { xs[0] -| } let N <- 2;") == 0);
    CHECK(semaErrors("let n :: mut <- 3; let xs :: arr[n, mut i64] <- _;") == 1);
    CHECK(semaErrors("let xs :: arr[2 - 3, i64] <- _;") == 1);
    // indexing and len
    CHECK(symbolType("let xs <- [1, 2]; let a <- xs[1];", "a") == "i64");
    CHECK(symbolType("let m <- [[1, 2]]; let a <- m[0][1];", "a") == "i64");
    CHECK(symbolType("let xs <- [1, 2]; let n <- xs.len();", "n") == "i64u");
    CHECK(semaErrors("let xs <- [1, 2]; let i :: i8u <- 1; let a <- xs[i];") == 0);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs[2];") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let N <- 2; let a <- xs[N];") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let i <- 1; let a <- xs[i];") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs[0.5];") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs[0, 1];") == 1);
    CHECK(semaErrors("let a <- 5[0];") == 1);
}

// checks ranges: their elements' type, picked like a pack's, what each kind of element allows, a stride and markers that agree with each other, ranges of floats with no stride, which are intervals, and what a range can do
TEST_CASE("Sema: ranges", "[sema]") {
    // types
    CHECK(symbolType("let n <- 5; let r <- [0, ..., <n];", "r") == "range[i64]");
    CHECK(symbolType("let n :: i8u <- 5; let r <- [0, ..., n];", "r") == "range[i8u]");
    CHECK(symbolType("let r <- ['a', ..., 'z'];", "r") == "range[ascii]");
    CHECK(symbolType("let r <- [0, ..., 2.5];", "r") == "range[f64]");
    CHECK(symbolType("let r :: range[fool] <- [0, ..., 1];", "r") == "range[fool]");
    CHECK(symbolType("let r :: range[rune] <- ['a', ..., 'z'];", "r") == "range[rune]");
    CHECK(symbolType("let r <- [0, ...];", "r") == "range[i64]");
    CHECK(symbolType("let r <- [..., <0];", "r") == "range[i64]");
    CHECK(semaErrors("let (r :: range[i32]) -> f -> (x :: i32) { r[i64u(0)] -| }") == 0);
    // what a range can hold, and its elements having one type
    CHECK(semaCodes("let r <- [true, ..., false];") == std::vector<std::string>{"S088"});
    CHECK(semaCodes("let r :: range[bool] <- [true, ..., false];") == std::vector<std::string>{"S088"});
    CHECK(semaCodes("let r :: range[i64, i64] <- [0, ..., 5];") == std::vector<std::string>{"S093"});
    CHECK(semaCodes("let a :: i32 <- 1; let b <- 2; let r <- [b, ..., a];") == std::vector<std::string>{"S089"});
    CHECK(semaCodes("let a :: i32 <- 1; let r :: range[i64] <- [0, ..., a];") == std::vector<std::string>{"S025"});
    // strides and markers the program knows when it compiles
    CHECK(semaCodes("let r <- [3, 3, ..., 10];") == std::vector<std::string>{"S090"});
    CHECK(semaCodes("let r <- [10, 8, ..., <0];") == std::vector<std::string>{"S091"});
    CHECK(semaCodes("let r <- [0, 2, ..., >10];") == std::vector<std::string>{"S091"});
    CHECK(semaCodes("let r <- [>10, 8, ..., 0];") == std::vector<std::string>{"S091"});
    CHECK(semaCodes("let r <- [>0, ..., >10];") == std::vector<std::string>{"S091"});
    CHECK(semaCodes("let r :: mut <- [0, ..., 5]; r[0] <- 3;") == std::vector<std::string>{"S095"});
    CHECK(semaCodes("let r <- [0, ..., 5]; r[0] <- 3;") == std::vector<std::string>{"S095"});
    CHECK(semaCodes("let rs :: arr[1, mut range[i64]] <- [[0, ..., 5]]; rs[0][1] <- 3;") == std::vector<std::string>{"S095"});
    CHECK(semaErrors("let r <- [10, 8, ..., >0];") == 0);
    CHECK(semaErrors("let r <- [<10, 8, ..., >0];") == 0);
    CHECK(semaErrors("let r <- [5, ..., 0];") == 0);
    CHECK(semaErrors("let r <- [5, ..., <0];") == 0);
    CHECK(semaErrors("let a :: mut <- 3; let r <- [a, a, ..., 10];") == 0);
    // a length as wide as the elements
    CHECK(symbolType("let r <- [0, ..., 5]; let k <- r.len();", "k") == "i64u");
    CHECK(symbolType("let r :: range[i8] <- [0, ..., 5]; let k <- r.len();", "k") == "i8u");
    CHECK(symbolType("let r <- ['a', ..., 'z']; let k <- r.len();", "k") == "i8u");
    CHECK(symbolType("let r :: range[rune] <- ['a', ..., 'z']; let k <- r.len();", "k") == "i32u");
    CHECK(symbolType("let r :: range[fool] <- [0, ..., 1]; let k <- r.len();", "k") == "i8u");
    CHECK(symbolType("let r :: range[f32] <- [0.0, 0.5, ..., 1.0]; let k <- r.len();", "k") == "i32u");
    CHECK(symbolType("let r <- [0.0, 0.5, ..., 1.0]; let k <- r |> .len;", "k") == "i64u");
    // indexing, has, and equality
    CHECK(symbolType("let r :: range[i16] <- [0, ..., 5]; let x <- r[i64u(1)];", "x") == "i16");
    CHECK(symbolType("let r <- [0, ..., 5]; let h <- r.has(3);", "h") == "bool");
    CHECK(semaErrors("let r :: range[i8] <- [0, ..., 5]; let h <- r.has(3);") == 0);
    CHECK(semaErrors("let r <- [0, ..., 5]; let h <- r.has(0.5);") == 1);
    CHECK(semaErrors("let r <- [0, ..., 5]; let h <- r.has();") == 1);
    CHECK(semaErrors("let r <- [0, ..., 5]; let x <- r[1];") == 0);
    CHECK(semaErrors("let r <- [0, ..., 5]; let i <- 1; let x <- r[i];") == 1);
    CHECK(semaErrors("let r <- [0, ..., 5]; let s <- [0, 1, ..., 5]; let e <- r = s; let f <- r == s;") == 0);
    CHECK(semaErrors("let r <- [0, ..., 5]; let s <- [0, 1, ..., 5]; let e <- r < s;") == 1);
    CHECK(semaErrors("let r <- [0, ..., 5]; let k <- r.len;") == 1);
    // a range of floats with no stride is an interval, which says what it holds but can't be counted or indexed, and one passed in is checked when the program runs
    CHECK(semaErrors("let r <- [0.0, ..., 1.0]; let h <- r.has(0.5);") == 0);
    CHECK(semaCodes("let r <- [0.0, ..., 1.0]; let k <- r.len();") == std::vector<std::string>{"S092"});
    CHECK(semaCodes("let r <- [0.0, ..., 1.0]; let x <- r[i64u(0)];") == std::vector<std::string>{"S092"});
    CHECK(semaCodes("let k <- [0.0, ...].len();") == std::vector<std::string>{"S092"});
    CHECK(semaErrors("let r <- [0.0, 0.5, ..., 1.0]; let k <- r.len();") == 0);
    CHECK(semaErrors("let (r :: range[f64]) -> f -> (k :: i64u) { r.len() -| }") == 0);
    // Python's range is a range
    CHECK(semaCodes("let r <- range(10);") == std::vector<std::string>{"S094"});
    CHECK(semaErrors("let (n :: i64) -> range -> (r :: i64) { n -| } let a <- range(5);") == 0);
}

// checks methods, which only protocols give a type, where the only one so far is Sized's len, called on its object or piped into with its dot, and never called like a function, which is a function of that name if there is one
TEST_CASE("Sema: methods", "[sema]") {
    CHECK(symbolType("let xs <- [1, 2]; let n <- xs.len();", "n") == "i64u");
    CHECK(symbolType("let xs <- [1, 2]; let n <- xs |> .len;", "n") == "i64u");
    CHECK(symbolType("let xs <- [1, 2]; let n <- .len <| xs;", "n") == "i64u");
    CHECK(symbolType("let m <- [[1, 2]]; let n <- m[0].len();", "n") == "i64u");
    CHECK(symbolType("let (xs :: arr[2, i64]) -> len -> (r :: i64) { 0 -| } let n <- len([1, 2]);", "n") == "i64");
    CHECK(semaErrors("let (n :: i64) -> len -> (r :: i64) { n -| } let a <- len(5);") == 0);
    CHECK(semaCodes("let xs <- [1, 2]; let n <- len(xs);") == std::vector<std::string>{"S087"});
    CHECK(semaCodes("let xs <- [1, 2]; let n <- xs |> len;") == std::vector<std::string>{"S087"});
    CHECK(semaCodes("let a <- len(5);") == std::vector<std::string>{"S087"});
    CHECK(semaErrors("let xs <- [1, 2]; let n <- xs.len;") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let n <- xs.len(1);") == 1);
    CHECK(semaErrors("let x <- 5; let n <- x.len();") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let n <- xs.size();") == 1);
    CHECK(semaCodes("let xs <- [1, 2]; let n <- xs.length;") == std::vector<std::string>{"S069"});
    CHECK(semaErrors("let n <- .len;") == 1);
    CHECK(semaErrors("let x <- 5; let n <- x.field;") == 1);
    // = and == compare arrays, and nothing orders them
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs = [1, 2] && xs !== [2, 1];") == 0);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs < xs;") == 1);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs = [1, 2, 3];") == 1);
}

// checks where mut sits on an array: on its elements, they can be written, in front, the whole array can be replaced, a bare mut on an inferred type allows both at every level, and an uninitialized array needs one of them
TEST_CASE("Sema: array mutability", "[sema]") {
    CHECK(semaErrors("let xs :: arr[2, mut i64] <- [1, 2]; xs[0] <- 3; xs[1] +<- 1;") == 0);
    CHECK(semaErrors("let xs :: arr[2, mut i64] <- [1, 2]; xs <- [3, 4];") == 1);
    CHECK(semaErrors("let xs :: mut arr[2, i64] <- [1, 2]; xs <- [3, 4];") == 0);
    CHECK(semaErrors("let xs :: mut arr[2, i64] <- [1, 2]; xs[0] <- 3;") == 1);
    CHECK(semaErrors("let m :: mut <- [[1, 2], [3, 4]]; m[0][1] <- 5; m[1] <- [0, 0]; m <- m;") == 0);
    CHECK(semaErrors("let m :: arr[2, mut arr[2, i64]] <- [[1, 2], [3, 4]]; m[1] <- [0, 0];") == 0);
    CHECK(semaErrors("let m :: arr[2, mut arr[2, i64]] <- [[1, 2], [3, 4]]; m[0][1] <- 5;") == 1);
    CHECK(semaErrors("let (xs :: arr[2, mut i64]) -> f -> () { xs[0] <- 1; }") == 0);
    CHECK(semaErrors("let (xs :: arr[2, i64]) -> f -> () { xs[0] <- 1; }") == 1);
    CHECK(semaErrors("let v :: arr[4, mut i64] <- _; v[0] <- 1;") == 0);
    CHECK(semaErrors("let v :: arr[4, i64] <- _;") == 1);
    CHECK(semaErrors("let () -> f -> () { [1, 2][0] <- 3; }") == 1);
}

// checks that assignments and compound assignments keep the place's type, and that a discard takes anything
TEST_CASE("Sema: assignments", "[sema]") {
    CHECK(semaErrors("let x :: mut <- 1; x <- 2;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; x <- true;") == 1);
    CHECK(semaErrors("let x :: mut <- 1; x +<- 2;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; x +<- 2.0;") == 1);
    CHECK(semaErrors("let x :: mut <- 1.0; x <<<- 2;") == 1);
    CHECK(semaErrors("let x :: mut <- 1; x **<- 2;") == 1);
    CHECK(semaErrors("_ <- 1 + 2;") == 0);
    CHECK(semaErrors("let x <- _ + 1;") == 1);
}

// checks that only mut bindings and parameters can be assigned to, and that uninitialized bindings have to be mut
TEST_CASE("Sema: mutability", "[sema]") {
    CHECK(semaErrors("let x <- 1; x <- 2;") == 1);
    CHECK(semaErrors("let x <- 1; x +<- 2;") == 1);
    CHECK(semaErrors("let (n :: i64) -> f -> () { n <- 2; }") == 1);
    CHECK(semaErrors("let (n :: mut i64) -> f -> () { n <- 2; }") == 0);
    CHECK(semaErrors("let () -> f -> () { } f <- 2;") == 1);
    CHECK(semaErrors("let x :: i64 <- _;") == 1);
    CHECK(semaErrors("let x :: mut i64 <- _; x <- 5;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; { x <- 2; }") == 0);
    CHECK(semaErrors("let (n :: Point) -> f -> () { n <- 2; }") == 2);
}

// checks that a value can't be dropped without an explicit discard
TEST_CASE("Sema: discards", "[sema]") {
    const std::string fns = "let (a :: i64) -> inc -> (r :: i64) { a + 1 -| } let () -> tick -> () { } ";
    CHECK(semaErrors(fns + "inc(1);") == 1);
    CHECK(semaErrors(fns + "_ <- inc(1);") == 0);
    CHECK(semaErrors(fns + "tick();") == 0);
    CHECK(semaErrors(fns + "1 + 2;") == 1);
    CHECK(semaErrors(fns + "1 |> inc;") == 1);
    CHECK(semaErrors(fns + "y;") == 1);
}

// checks handles: arrays on the heap and pointers, how they're made, indexed, dereferenced, compared, and what mut means on them
TEST_CASE("Sema: handles", "[sema]") {
    // a length the program only knows at run time, which makes an array on the heap
    const std::string K = "let k :: mut i64u <- 3; ";
    CHECK(symbolType(K + "let xs <- arr[k, mut i64]();", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let xs <- arr[k, i8](1);", "xs") == "arr[i8]");
    CHECK(symbolType(K + "let xs <- arr[i64]([1, 2, 3]);", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let p <- ptr[i64](5);", "p") == "ptr[i64]");
    CHECK(symbolType(K + "let m <- arr[k, mut arr[i64]](arr[i64]([1]));", "m") == "arr[arr[i64]]");
    CHECK(symbolType(K + "let n :: mut i8u <- 3; let xs <- arr[n, i64]();", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let xs <- [1, 2] |> arr[i64];", "xs") == "arr[i64]");
    // a length the program knows when it compiles makes a fixed array
    CHECK(symbolType("let xs <- arr[3, i64](7);", "xs") == "arr[3, i64]");
    CHECK(symbolType("let N <- 2 + 2; let xs <- arr[N, i64]();", "xs") == "arr[4, i64]");
    CHECK(semaErrors("let xs <- arr[3, mut i64](_); xs[0] <- 1;") == 0);
    CHECK(semaErrors("let xs <- arr[3, i64](); xs[0] <- 1;") == 1);
    // making them wrong
    CHECK(semaErrors("let n :: mut <- 3; let xs <- arr[n, i64]();") == 1);
    CHECK(semaErrors("let xs <- arr[true, i64]();") == 1);
    CHECK(semaErrors(K + "let xs <- arr[mut i64](k, 0);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64](true);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64]();") == 1);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](2, 3);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](true);") == 1);
    CHECK(semaErrors(K + "let ys <- [1, 2]; let xs <- arr[i8](ys);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64]([1, 2], 0);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](1, 2);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](true);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](v <- 1);") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]]();") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]](ptr[i64](1));") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, mut i64](_);") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](_);") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]](_);") == 1);
    CHECK(semaErrors(K + "let p :: ptr[A, i64] <- ptr[i64](1);") == 1);
    // using them
    CHECK(symbolType(K + "let xs <- arr[k, i64](); let a <- xs[2];", "a") == "i64");
    CHECK(symbolType(K + "let xs <- arr[k, i64](); let n <- xs.len();", "n") == "i64u");
    CHECK(symbolType(K + "let p <- ptr[i64](5); let v <- p[];", "v") == "i64");
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); let a <- xs[9];") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); let a <- xs[];") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](5); let a <- p[0];") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](5); let n <- p.len();") == 1);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i64](); let s <- a = b; let d <- a == b;") == 0);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i64](); let s <- a < b;") == 1);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i8](); let s <- a = b;") == 1);
    // mut sits where it says, and a binding left to inference writes what the call says
    CHECK(semaErrors(K + "let xs <- arr[k, mut i64](); xs[0] <- 1;") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); xs[0] <- 1;") == 1);
    CHECK(semaErrors(K + "let xs :: arr[i64] <- arr[k, mut i64](); xs[0] <- 1;") == 1);
    CHECK(semaErrors(K + "let p <- ptr[mut i64](1); p[] <- 2;") == 0);
    CHECK(semaErrors(K + "let p <- ptr[i64](1); p[] <- 2;") == 1);
    CHECK(semaErrors(K + "let p :: mut ptr[i64] <- ptr[i64](1); p <- ptr[i64](2);") == 0);
    CHECK(semaErrors(K + "let p <- ptr[i64](1); p <- ptr[i64](2);") == 1);
    CHECK(semaErrors(K + "let m <- arr[k, mut arr[mut i64]](arr[k, mut i64]()); m[0][1] <- 3;") == 0);
    CHECK(semaErrors(K + "let m <- arr[k, mut arr[i64]](arr[k, i64]()); m[0][1] <- 3;") == 1);
    // nothing proves an uninitialized handle is written before it's freed yet
    CHECK(semaErrors(K + "let xs :: mut arr[i64] <- _;") == 1);
    CHECK(semaErrors(K + "let ps :: arr[2, mut ptr[i64]] <- _;") == 1);
}

// checks strings: a literal is its UTF-8 bytes as a fixed array, any fixed array is lent to an input that borrows an arr[T], arrays compare across lengths, and a match compares a string by its bytes
TEST_CASE("Sema: strings", "[sema]") {
    // a literal is chars when it's ASCII, bytes when it isn't, and whatever kind of string its context wants
    CHECK(symbolType("let s <- \"hello\";", "s") == "arr[5, ascii]");
    CHECK(symbolType("let s <- \"h\u{E9}\";", "s") == "arr[3, i8u]");
    CHECK(symbolType("let s <- \"\";", "s") == "arr[0, ascii]");
    CHECK(symbolType("let s <- \"ab\"; let c <- s[1];", "c") == "ascii");
    CHECK(symbolType("let s :: arr[2, i8u] <- \"ab\";", "s") == "arr[2, i8u]");
    CHECK(symbolType("let s :: arr[5, rune] <- \"h\u{E9}llo\";", "s") == "arr[5, rune]");
    CHECK(semaErrors("let s :: arr[6, i8u] <- \"h\u{E9}llo\";") == 0);
    CHECK(semaErrors("let s :: arr[5, ascii] <- \"h\u{E9}llo\";") == 1);
    // chars are bytes already, so they widen into bytes, but nothing else widens
    CHECK(semaErrors("let c <- \"ab\"; let b :: arr[2, i8u] <- c;") == 0);
    CHECK(semaErrors("let b :: arr[2, i8u] <- \"ab\"; let c :: arr[2, ascii] <- b;") == 1);
    CHECK(semaErrors("let b :: arr[2, rune] <- \"ab\"; let c :: arr[2, i8u] <- b;") == 1);
    CHECK(semaErrors("let c <- \"ab\"; let b :: arr[2, i8u] <- \"ab\"; let same <- c == b;") == 0);
    CHECK(semaErrors("let (s :: arr[i8u]) -> f -> () { } let () -> g -> () { f(\"ab\"); let c <- \"cd\"; f(c); }") == 0);
    CHECK(semaErrors("let (s :: arr[mut i8u]) -> f -> () { } let () -> g -> () { let c :: arr[2, mut ascii] <- \"cd\"; f(c); }") == 1);
    // the written conversions between kinds of string
    CHECK(symbolType("let s <- \"h\u{E9}\"; let r <- arr[rune](s);", "r") == "arr[rune]");
    CHECK(symbolType("let r :: arr[2, rune] <- \"h\u{E9}\"; let b <- arr[i8u](r);", "b") == "arr[i8u]");
    CHECK(symbolType("let b :: arr[2, i8u] <- \"hi\"; let c <- arr[ascii](b);", "c") == "arr[ascii]");
    CHECK(symbolType("let c <- \"hi\"; let b <- arr[i8u](c);", "b") == "arr[i8u]");
    CHECK(semaErrors("let c <- \"hi\"; let r <- arr[rune](c, 1);") == 1);
    CHECK(semaErrors("let n <- [1, 2]; let r <- arr[rune](n);") == 1);
    CHECK(symbolType("let s <- \"ab\"; let n <- s.len();", "n") == "i64u");
    // lending a fixed array to an input that borrows an arr[T], and not to one that takes it over
    const std::string count = "let (s :: arr[i8u]) -> count -> (r :: i64u) { s.len() -| } ";
    CHECK(semaErrors(count + "let n <- count(\"hi\");") == 0);
    CHECK(semaErrors(count + "let w <- \"hi\"; let n <- w |> count;") == 0);
    CHECK(semaErrors("let (xs :: arr[i8]) -> f -> () { } let () -> g -> () { f([1, 2]); }") == 0);
    CHECK(semaErrors("let (xs :: arr[i64]) -> f -> () { } let () -> g -> () { f(\"hi\"); }") == 1);
    CHECK(semaErrors("let (xs :: arr[rune]) -> f -> () { } let () -> g -> () { f(\"h\u{E9}\"); }") == 0);
    CHECK(semaErrors("let (xs :: unscoped arr[i8u]) -> f -> () { let t <- xs; } let () -> g -> () { f(\"hi\"); }") == 1);
    // arrays compare across lengths, a heap one with a fixed one
    CHECK(semaErrors("let k :: mut i64u <- 2; let a <- arr[k, i8u](); let b <- a == \"go\"; let c <- \"go\" = a;") == 0);
    CHECK(semaErrors("let b <- \"go\" == \"stop\";") == 1);
    CHECK(semaErrors("let b <- \"go\" < \"stop\";") == 1);
    // string patterns, which need a catch-all, and never match a fixed subject of another length
    const std::string code = "let (cmd :: arr[i8u]) -> code -> (r :: i64) { match (cmd) { \"go\" -> { 1 -| code } _ -> { 0 -| code } } } ";
    CHECK(semaErrors(code) == 0);
    CHECK(semaErrors("let (cmd :: arr[i8u]) -> code -> () { match (cmd) { \"go\" -> { } } }") == 1);
    CHECK(semaWarnings("let w <- \"abc\"; match (w) { \"go\" -> { } _ -> { } }") == 1);
}

// checks which handles go on the stack: a binding in a function made with a size the program knows, up to 4 KiB, that never moves or is replaced
TEST_CASE("Sema: handles on the stack", "[sema]") {
    auto isStacked = [](const std::string& input, std::string_view name) {
        Checked checked(input);
        for (auto& symbol : checked.sema.allSymbols()) {
            if (symbol.name == name) return checked.sema.isOnStack(&symbol);
        }
        return false;
    };
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 3; ";
    CHECK(isStacked(body + "let xs <- arr[i64]([1, 2, 3]); }", "xs"));
    CHECK(isStacked(body + "let p <- ptr[i64](1); }", "p"));
    CHECK(isStacked(body + "let big <- arr[512, i64](); let xs <- arr[i64](big); }", "xs"));
    CHECK(!isStacked(body + "let big <- arr[513, i64](); let xs <- arr[i64](big); }", "xs"));
    CHECK(!isStacked(body + "let xs <- arr[k, i64](); }", "xs"));
    CHECK(!isStacked(body + "let xs <- arr[i64]([1, 2]); let ys <- xs; }", "xs"));
    CHECK(!isStacked(body + "let xs :: mut <- arr[i64]([1, 2]); xs <- arr[i64]([3]); }", "xs"));
    CHECK(!isStacked("let () -> f -> (r :: arr[i64]) { let xs <- arr[i64]([1]); xs -| }", "xs"));
    CHECK(!isStacked("let xs <- arr[i64]([1]);", "xs"));
    // what a view can replace whole might be freed through it, so it stays on the heap
    CHECK(!isStacked("let (r :: peek mut arr[i64]) -> renew -> () { } " + body + "let xs :: mut <- arr[i64]([1]); renew(xs); }", "xs"));
    CHECK(!isStacked(body + "let xs :: mut <- arr[i64]([1]); let v :: peek mut <- xs; }", "xs"));
    CHECK(isStacked(body + "let xs <- arr[i64]([1]); let v :: peek <- xs; }", "xs"));
}

// checks ownership: bindings own what they hold and moving hands it on, inputs borrow unless they're unscoped, which have to hand it on, and matches and loops agree on what moved
TEST_CASE("Sema: ownership", "[sema]") {
    const std::string K = "let k :: mut i64u <- 3; ";
    const std::string body = "let () -> f -> () { ";
    // moves and uses after them
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let b <- a; }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let b <- a; let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + body + "let a :: mut <- arr[k, i64](); let b <- a; a <- arr[k, i64](); let n <- a.len(); }") == 0);
    CHECK(semaErrors(K + body + "let a <- ptr[i64](1); let ps <- [a, a]; }") == 1);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let p <- ptr[arr[i64]](a); let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + body + "let x <- 1; let y <- x; let z <- x; }") == 0);
    CHECK(semaErrors(K + body + "let xs <- arr[k, i64](); let a <- xs[0]; let b <- xs[1]; }") == 0);
    // what can't move
    CHECK(semaErrors(K + body + "let ps <- arr[k, mut ptr[i64]](ptr[i64](1)); let p <- ps[0]; }") == 1);
    CHECK(semaErrors(K + body + "let p <- ptr[ptr[i64]](ptr[i64](1)); let q <- p[]; }") == 1);
    CHECK(semaErrors(K + "let table <- arr[k, i64](); let () -> f -> () { let t <- table; }") == 1);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- a;") == 1);
    // inputs borrow, unscoped ones take over and have to hand it on, and outputs move out
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> total -> (r :: i64u) { xs.len() -| } " + body + "let a <- arr[k, i64](); _ <- total(a); _ <- total(a); }") == 0);
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> keep -> (r :: arr[i64]) { xs -| }") == 1);
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> keep -> () { let b <- xs; }") == 1);
    CHECK(semaErrors(K + "let (xs :: mut arr[i64]) -> swap -> () { xs <- arr[k, i64](); }") == 1);
    CHECK(semaErrors(K + "let (xs :: arr[mut i64]) -> zero -> () { xs[0] <- 0; }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> drop -> () { let given <- xs; }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> lose -> () { }") == 1);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| } " + body + "let a :: mut <- arr[k, i64](); a <- keep(a); let n <- a.len(); }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| } " + body + "let a <- arr[k, i64](); _ <- keep(a); let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + "let (n :: unscoped i64) -> f -> () { }") == 1);
    CHECK(semaErrors(K + "let xs :: unscoped arr[i64] <- arr[k, i64]();") == 1);
    CHECK(semaErrors(K + "let () -> make -> (r :: arr[i64]) { arr[k, i64]() -| }") == 0);
    CHECK(semaErrors(K + "let () -> make -> (r :: unscoped arr[i64]) { arr[k, i64]() -| }") == 0);
    // a move in some arms of a match is a move after it, which an unscoped input can't have
    CHECK(semaErrors(K + "let (c :: bool) -> f -> () { let a <- arr[k, i64](); match (c) { true -> { let b <- a; } false -> { } } }") == 0);
    CHECK(semaErrors(K + "let (c :: bool) -> f -> () { let a <- arr[k, i64](); match (c) { true -> { let b <- a; } false -> { } } let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + "let (c :: bool, xs :: unscoped arr[i64]) -> f -> (r :: arr[i64]) { match (c) { true -> { xs -| f } false -> { } } arr[k, i64]() -| }") == 1);
    CHECK(semaErrors(K + "let (c :: bool, xs :: unscoped arr[i64]) -> f -> (r :: arr[i64]) { match (c) { true -> { xs -| f } false -> { xs -| f } } }") == 0);
    // a binding from outside a loop has to hold a value at the end of every iteration
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let i :: mut <- 0; repeat (i < 3) { let b <- a; i +<- 1; } }") == 1);
    CHECK(semaErrors(K + body + "let a :: mut <- arr[k, i64](); let i :: mut <- 0; repeat (i < 3) { let b <- a; a <- arr[k, i64](); i +<- 1; } }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); repeat { let b <- a; -| repeat } }") == 0);
    // a binder borrows the subject, until it's moved out, which moves the subject into the arm's names on that arm's path alone
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); match (a) { b -> { let c <- b; } } }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); match (a) { b -> { let c <- b; _ <- a.len(); } } }") == 1);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let n <- [a, 1]; match (n) { [b, 1] -> { let c <- b; } [_, _] -> { } } }") == 0);
    CHECK(semaErrors(K + "let (a :: arr[i64]) -> f -> () { match (a) { b -> { let c <- b; } } }") == 1);
}

// checks views: what they view, writing through them, the paths they keep in place while they're live, and returning them
TEST_CASE("Sema: views", "[sema]") {
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 2; ";
    // a view is of a place, writes only what that place lets it, and reads as what it views
    CHECK(semaErrors(body + "let x :: mut <- 1; let v :: peek mut <- x; v <- v + 1; }") == 0);
    CHECK(semaErrors(body + "let x <- 1; let v :: peek mut <- x; }") == 1);
    CHECK(semaErrors(body + "let x <- 1; let v :: peek <- x; v <- 2; }") == 1);
    CHECK(semaErrors(body + "let v :: peek <- 1 + 2; }") == 1);
    CHECK(semaErrors(body + "let v :: peek i64 <- _; }") == 1);
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let v :: peek <- xs; let n <- v.len(); }") == 0);
    CHECK(symbolType(body + "let xs <- arr[k, i64](); let v :: peek <- xs[1]; }", "v") == "i64");
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let v :: peek <- xs; let ys <- v; }") == 1);
    // inputs that are views, written or of an owning type, and the mutability what's passed needs
    const std::string bump = "let (n :: peek mut i64) -> bump -> () { n +<- 1; } ";
    CHECK(semaErrors(bump + body + "let x :: mut <- 1; bump(x); }") == 0);
    CHECK(semaErrors(bump + body + "let x <- 1; bump(x); }") == 1);
    CHECK(semaErrors(bump + body + "bump(1); }") == 0);
    const std::string zero = "let (xs :: arr[mut i64]) -> zero -> () { xs[0] <- 0; } ";
    CHECK(semaErrors(zero + body + "let xs <- arr[k, mut i64](); zero(xs); }") == 0);
    CHECK(semaErrors(zero + body + "let xs <- arr[k, i64](); zero(xs); }") == 1);
    CHECK(semaErrors(zero + body + "zero(arr[k, i64]()); }") == 0);
    // nothing a live view points into can be freed or moved, where only memory going away matters
    const std::string grid = body + "let g <- arr[k, mut arr[mut i64]](arr[k, mut i64](1)); ";
    CHECK(semaErrors(grid + "let row :: peek <- g[1]; let ys <- g; let n <- row.len(); }") == 1);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; g[1] <- arr[k, mut i64](2); let n <- e + 1; }") == 1);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; g[0] <- arr[k, mut i64](2); let n <- e + 1; }") == 0);
    CHECK(semaErrors(grid + "let i :: mut i64u <- 0; let e :: peek <- g[i][0]; g[0] <- arr[k, mut i64](2); let n <- e + 1; }") == 1);
    // a view of the place itself follows whatever's put there, so replacing it is fine
    CHECK(semaErrors(grid + "let row :: peek <- g[1]; g[1] <- arr[k, mut i64](2); let n <- row.len(); }") == 0);
    CHECK(semaErrors(grid + "let row :: peek mut <- g[1]; row[0] <- 5; g[1][0] <- 6; let n <- row.len(); }") == 0);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; let n <- e + 1; g[1] <- arr[k, mut i64](2); }") == 0);
    CHECK(semaErrors(grid + "let whole :: peek <- g; g[1] <- arr[k, mut i64](2); let n <- whole.len(); }") == 0);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let v :: peek <- xs; xs <- arr[k, i64](); let n <- v.len(); }") == 0);
    CHECK(semaErrors(body + "let p :: mut <- ptr[arr[i64]](arr[k, i64]()); let v :: peek <- p[]; p <- ptr[arr[i64]](arr[k, i64]()); let n <- v.len(); }") == 1);
    const std::string replace = "let (g :: arr[mut arr[i64]]) -> renew -> () { } ";
    CHECK(semaErrors(replace + grid + "let e :: peek <- g[1][0]; renew(g); let n <- e + 1; }") == 1);
    CHECK(semaErrors(replace + grid + "let e :: peek <- g[1][0]; renew(g); }") == 0);
    // a loop keeps a view from before it live all the way round
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; let i :: mut <- 0; repeat (i < 2) { let n <- e + 1; g[1] <- arr[k, mut i64](2); i +<- 1; } }") == 1);
    // a function yields a view of one of its inputs, which keeps the arguments in place at the call
    const std::string longest = "let (a :: arr[i64], b :: arr[i64]) -> longest -> (r :: peek arr[i64]) { match (a.len() >= b.len()) { true -> { a -| longest } false -> { b -| longest } } } ";
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let b <- arr[k, i64](); let l :: peek <- longest(a, b); let n <- l.len(); }") == 0);
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let b <- arr[k, i64](); let l :: peek <- longest(a, b); let c <- b; let n <- l.len(); }") == 1);
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let l :: peek <- longest(a, arr[k, i64]()); }") == 1);
    CHECK(semaErrors("let () -> own -> (r :: peek arr[i64]) { let k :: mut i64u <- 2; let xs <- arr[k, i64](); xs -| }") == 1);
    // an unscoped binding has to be moved before its scope ends, and can't be at the top
    CHECK(semaErrors(body + "let buf :: unscoped arr[i64] <- arr[k, i64](); let kept <- buf; }") == 0);
    CHECK(semaErrors(body + "let buf :: unscoped arr[i64] <- arr[k, i64](); }") == 1);
    CHECK(semaErrors(body + "let n :: unscoped i64 <- 1; }") == 1);
    // a view is only made in a function, since a top-level one would outlive what any function can free
    CHECK(semaErrors("let g <- 1; let v :: peek <- g;") == 1);
}

// checks addresses: what they're of, their types, comparing them, and where they can go
TEST_CASE("Sema: addresses", "[sema]") {
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 2; ";
    // an address is of a place, and a handle's is what it holds, through every pointer
    CHECK(symbolType(body + "let n <- 1; let a <- addr n; }", "a") == "addr[i64]");
    CHECK(symbolType(body + "let xs <- arr[k, i64](); let a <- addr xs; }", "a") == "addr[arr[i64]]");
    CHECK(symbolType(body + "let p <- ptr[ptr[i64]](ptr[i64](1)); let a <- addr p; }", "a") == "addr[i64]");
    CHECK(symbolType(body + "let xs <- [1, 2]; let a <- addr xs[1]; }", "a") == "addr[i64]");
    CHECK(semaErrors(body + "let a <- addr 5; }") == 1);
    CHECK(semaErrors(body + "let a :: addr[ptr[i64]] <- _; }") >= 1);
    // addresses compare and order, and nothing else
    CHECK(semaErrors(body + "let n <- 1; let m <- 2; let same <- addr n = addr m; let less <- addr n < addr m; }") == 0);
    CHECK(semaErrors(body + "let n <- 1; let a <- addr n + addr n; }") == 1);
    CHECK(semaErrors(body + "let n <- 1; let xs <- arr[k, i64](); let same <- addr n = addr xs; }") == 1);
    // an address names one place for as long as it's used, so it's never mut, and never at the top
    CHECK(semaErrors(body + "let n <- 1; let a :: mut <- addr n; }") == 1);
    CHECK(semaErrors("let g <- 1; let a <- addr g;") == 1);
    // nothing an address names can be freed or moved while it's used, where an array's address names its elements
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let a <- addr xs; xs <- arr[k, i64](); let b <- a = a; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let a <- addr xs; let b <- a = a; xs <- arr[k, i64](); }") == 0);
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let a <- addr xs; let ys <- xs; let b <- a = a; }") == 1);
    CHECK(semaErrors(body + "let x :: mut <- 1; let a <- addr x; x <- 2; let b <- a = a; }") == 0);
    CHECK(semaErrors(body + "let ys <- arr[k, i64](); let both <- [addr ys, addr ys]; let zs <- ys; let b <- both[0] = both[1]; }") == 1);
    // a handle holding addresses names what it was made from, so nothing it names moves while it's used
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let hs <- arr[k, addr[i64]](addr xs[0]); xs <- arr[k, i64](); let b <- hs[0] = hs[1]; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let p <- addr xs[0] |> ptr[addr[i64]]; xs <- arr[k, i64](); let b <- p[] = p[]; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let hs <- arr[addr[i64]]([addr xs[0]]); let b <- hs[0] = hs[0]; xs <- arr[k, i64](); }") == 0);
    CHECK(semaErrors(body + "let n <- 1; let hs :: mut <- arr[k, addr[i64]](addr n); }") == 1);
    CHECK(semaErrors("let g <- 1; let p <- ptr[addr[i64]](addr g);") >= 1);
    // an address goes into a function and back out only when it names one of the inputs
    const std::string head = "let (xs :: arr[i64]) -> head -> (a :: addr[i64]) { addr xs[0] -| head } ";
    CHECK(semaErrors(head + body + "let xs <- arr[k, i64](); let a <- head(xs); let b <- a = a; }") == 0);
    CHECK(semaErrors(head + body + "let xs <- arr[k, i64](); let a <- head(xs); let ys <- xs; let b <- a = a; }") == 1);
    CHECK(semaErrors("let () -> own -> (a :: addr[i64]) { let n <- 1; addr n -| own }") == 1);
    CHECK(semaErrors("let (n :: i64) -> copy -> (a :: addr[i64]) { addr n -| copy }") == 1);
    CHECK(semaErrors("let (a :: addr[i64]) -> same -> (r :: addr[i64]) { a -| same }") == 0);
    const std::string keep = "let (a :: addr[i64]) -> keep -> (r :: ptr[addr[i64]]) { ptr[addr[i64]](a) -| keep } ";
    CHECK(semaErrors(keep + body + "let xs :: mut <- arr[k, i64](); let p <- keep(addr xs[0]); xs <- arr[k, i64](); let b <- p[] = p[]; }") == 1);
    CHECK(semaErrors("let () -> own -> (r :: ptr[addr[i64]]) { let n <- 1; ptr[addr[i64]](addr n) -| own }") == 1);
}

// checks that what sema can't check yet is reported once and poisons silently from there
TEST_CASE("Sema: unsupported forms", "[sema]") {
    CHECK(semaErrors("type Shows <- [let (a :: i64) -> show -> (r :: i64)];") == 1);
    CHECK(semaErrors("import [List] <- list;") == 1);
    CHECK(semaErrors("type Small[T] <- T {s : s < 10};") == 1);
    CHECK(semaErrors("let x <- 0; repeat (i) <- x { }") == 1);
    CHECK(semaErrors("let (a :: i64, b :: i64) -> + -> (r :: i64) { a -| }") == 1);
    // a keyword as a function's name is the parser's one error, which names it as a keyword, while and, or, and not are plain names
    Checked keyword("let () -> wit -> () { }");
    REQUIRE(keyword.diag.errorCount() == 1);
    CHECK(keyword.diag.all()[0].message == "cherimoya expected a function name (an identifier or an overloadable operator) in 'let (inputs) -> name -> (outputs) { body }', got the keyword 'wit' instead");
    CHECK(semaErrors("let () -> and -> () { } let () -> or -> () { } let () -> not -> () { }") == 0);
}

// checks function results: every yield has to match the output, and every path has to yield
TEST_CASE("Sema: function results", "[sema]") {
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { a -| }") == 0);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { }") == 1);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { true -| }") == 1);
    CHECK(semaErrors("let () -> f -> () { -| }") == 0);
    CHECK(semaErrors("let () -> f -> () { 5 -| }") == 1);
    CHECK(semaErrors("let () -> f -> (r :: i64) { -| }") == 1);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { { a -| f } }") == 0);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { { true -| f } 0 -| }") == 1);
    CHECK(semaErrors("let (a :: i64) -> f -> (r :: i64) { y -| }") == 1);
    // control never gets past an operand or argument that yields, so the operator or call is never too
    CHECK(semaErrors("let () -> f -> (r :: i64) { let b <- { 1 -| f } + 1; }") == 0);
    CHECK(semaErrors("let (n :: i64) -> h -> (r :: i64) { n -| } let () -> g -> (r :: i64) { _ <- h({ 2 -| g }); }") == 0);
}

// checks that bare yields go to the innermost scope, labels name an enclosing one, and nothing crosses a function
TEST_CASE("Sema: yield targets and labels", "[sema]") {
    CHECK(symbolType("let x <- { 5 -| };", "x") == "i64");
    CHECK(symbolType("let x <- { outer { { 5 -| outer } } -| };", "x") == "i64");
    CHECK(symbolType("let x <- { { 5 -| } -| };", "x") == "i64");
    CHECK(semaErrors("let x <- { };") == 1);
    CHECK(semaErrors("let x <- { 5 -| outer };") == 1);
    CHECK(semaErrors("-| ;") == 2);
    CHECK(semaErrors("5 -|") == 1);
    CHECK(semaErrors("let x <- { 5 -| } ;") == 0);
    CHECK(semaErrors("let x <- { outer { { 5 -| outer } true -| } -| };") == 1);
    CHECK(semaErrors("let () -> f -> () { let () -> g -> () { -| f } }") == 1);
    CHECK(semaErrors("let x :: mut <- 0; let f <- 1; let () -> f2 -> () { f { x <- 1; -| f } }") == 0);
}

// checks that a scope used as a value has to yield on every path, and that every yield to it agrees
TEST_CASE("Sema: scope values", "[sema]") {
    CHECK(semaErrors("let x <- { 5 -| };") == 0);
    CHECK(semaErrors("let x <- { b { { 5 -| b } let y <- 1; } -| };") == 0);
    CHECK(semaWarnings("let x <- { b { { 5 -| b } let y <- 1; } -| };") == 1);
    CHECK(semaErrors("let x <- { b { { 5 -| b } true -| } -| };") == 1);
    CHECK(semaErrors("{ 5 -| }") == 1);
    CHECK(semaErrors("_ <- { 5 -| };") == 0);
}

// checks the warning for statements that can never run, which doesn't count as an error
TEST_CASE("Sema: unreachable statements", "[sema]") {
    CHECK(semaErrors("let () -> f -> () { -| let x <- 1; }") == 0);
    CHECK(semaWarnings("let () -> f -> () { -| let x <- 1; let y <- 2; }") == 1);
    CHECK(semaWarnings("let () -> f -> () { { -| f } let x <- 1; }") == 1);
    CHECK(semaWarnings("let () -> f -> () { let x <- 1; -| }") == 0);
}

// checks matches: arm values join into the match's type, patterns fit the subject, and the arms cover what they need to
TEST_CASE("Sema: match", "[sema]") {
    CHECK(symbolType("let n <- 3; let x <- match (n) { 0 -> { 10 -| } _ -> { 20 -| } };", "x") == "i64");
    CHECK(symbolType("let b <- true; let x <- match (b) { true -> { 1.0 -| } false -> { 2.0 -| } };", "x") == "f64");
    CHECK(symbolType("let n <- 3; let x <- match (n) { -1 -> { false -| } m -> { m > 0 -| } };", "x") == "bool");
    CHECK(symbolType("let n <- 3; let x <- match { (n < 0) -> { 0 -| } _ -> { n -| } };", "x") == "i64");
    CHECK(symbolType("let n <- 3; let x <- match (=, n) { 0 -> { 1 -| } _ -> { 2 -| } };", "x") == "i64");
    CHECK(symbolType("let f <- 0.5; let x <- match (f) { 0.5 -> { 1 -| } _ -> { 2 -| } };", "x") == "i64");
    CHECK(semaErrors("let n <- 3; let x <- match (n) { 0 -> { 10 -| } _ -> { true -| } };") == 1);
    CHECK(semaErrors("let n <- 3; let x <- match (n) { true -> { 1 -| } _ -> { 2 -| } };") == 1);
    CHECK(semaErrors("let n <- 3; match (n) { 0 -> { } }") == 1);
    CHECK(semaErrors("let b <- true; match (b) { true -> { } }") == 0);
    CHECK(semaErrors("let b <- true; let x <- match (b) { true -> { 1 -| } };") == 1);
    CHECK(semaErrors("let n <- 3; match { (n < 0) -> { } }") == 0);
    CHECK(semaErrors("let n <- 3; let x <- match { (n < 0) -> { 0 -| } };") == 1);
    CHECK(semaErrors("let n <- 3; match { (n) -> { } }") == 1);
    CHECK(semaErrors("let n <- 3; let x <- match (n) { m -> { m -| } }; let y <- m;") == 1);
    CHECK(semaWarnings("let n <- 3; match (n) { _ -> { } 0 -> { } }") == 1);
    CHECK(semaWarnings("let b <- true; match (b) { true -> { } false -> { } _ -> { } }") == 1);
    // a pattern sema can't check yet doesn't count as a catch-all, so the arm after it isn't unreachable
    CHECK(semaErrors("let (x :: i64) -> f -> () { match (x) { Some[v] -> { } _ -> { } } }") == 1);
    CHECK(semaWarnings("let (x :: i64) -> f -> () { match (x) { Some[v] -> { } _ -> { } } }") == 0);
}

// checks yields that leave a match, from an arm or past it, and the paths that do or don't yield
TEST_CASE("Sema: yields through match", "[sema]") {
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { 0 -> { 1 -| f } _ -> { 2 -| f } } }") == 0);
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match { (n > 100) -> { 100 -| f } } n -| }") == 0);
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match { (n > 100) -> { 100 -| f } } }") == 1);
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { 0 -> { 1 -| } _ -> { 2 -| } } -| }") == 0);
    CHECK(semaErrors("let n <- 3; let x <- match (n) { 0 -> { { 5 -| match } } _ -> { 6 -| } };") == 0);
    CHECK(semaErrors("let n <- 3; let x <- { match { (n > 0) -> { 1 -| } } 2 -| };") == 1);
    CHECK(semaWarnings("let (n :: i64) -> f -> () { match (n) { 0 -> { -| f } _ -> { -| f } } let y <- 1; }") == 1);
}

// checks loops: conditions are bools, a loop without one takes its exit's type, and a loop with one can't yield a value yet
TEST_CASE("Sema: repeat", "[sema]") {
    CHECK(semaErrors("let x :: mut <- 0; repeat (x < 10) { x +<- 1; }") == 0);
    CHECK(semaErrors("let x :: mut <- 0; repeat (x) { }") == 1);
    CHECK(semaErrors("let x :: mut <- 0; repeat (x < 10) wit {x >= 0} { x +<- 1; }") == 0);
    CHECK(symbolType("let x <- repeat { 1 -| };", "x") == "i64");
    CHECK(symbolType("let x :: mut <- 0; let y <- repeat { x +<- 1; match { (x > 5) -> { x -| repeat } } };", "y") == "i64");
    CHECK(semaErrors("let x :: mut <- 0; repeat (x < 10) { -| repeat }") == 0);
    CHECK(semaErrors("let x :: mut <- 0; repeat (x < 10) { 5 -| repeat }") == 1);
    CHECK(semaErrors("let x :: mut <- 0; repeat outer (x < 10) { repeat { -| outer } }") == 0);
    CHECK(semaErrors("-| repeat") == 1);
    CHECK(semaWarnings("let () -> f -> () { repeat { } let y <- 1; }") == 1);
    CHECK(semaErrors("let () -> f -> (r :: i64) { repeat { } }") == 0);
    // a header loop that yields a value gives a Maybe of it, None when its header ends it
    CHECK(semaErrors("let q :: mut <- 0; let s <- repeat (q < 3) { 5 -| }; let t :: Maybe[i64] <- s;") == 0);
    CHECK(semaErrors("let q :: mut <- 0; let s <- repeat (q < 3) { 5 -| }; let t :: i64 <- s;") == 1);
}

// checks slices: views of part of an array, their ends, and what they can't be yet
TEST_CASE("Sema: slices", "[sema]") {
    CHECK(symbolType("let () -> f -> () { let xs <- [1, 2, 3]; let ys <- xs[0, ..., <2]; }", "ys") == "arr[i64]");
    CHECK(semaErrors("let () -> f -> () { let xs :: arr[3, mut i64] <- [1, 2, 3]; let ys <- xs[1, ...]; ys[0] <- 5; }") == 0);
    CHECK(semaErrors("let () -> f -> () { let xs <- [1, 2, 3]; let ys <- xs[0, 1, ..., <2]; }") == 0);
    CHECK(semaCodes("let () -> f -> () { let xs <- [1, 2, 3]; let ys <- xs[0, ..., <2]; ys[0] <- 5; }") == std::vector<std::string>{"S038"});
    CHECK(semaCodes("let () -> f -> () { let xs <- [1, 2, 3]; _ <- xs[0, 2, ..., <3]; }") == std::vector<std::string>{"N036"});
    CHECK(semaCodes("let () -> f -> () { let xs <- [1, 2, 3]; _ <- xs[2, ..., 0]; }") == std::vector<std::string>{"N036"});
    CHECK(semaCodes("let () -> f -> () { let xs <- [1, 2, 3]; _ <- xs[2, ..., >0]; }") == std::vector<std::string>{"N036"});
    CHECK(semaCodes("let r <- [0, ..., 5]; let s <- r[1, ..., 2];") == std::vector<std::string>{"N037"});
    CHECK(semaCodes("let (xs :: arr[i64]) -> f -> (r :: peek arr[i64]) { xs[0, ..., <1] -| }") == std::vector<std::string>{"N038"});
    CHECK(semaCodes("let (xs :: arr[i64]) -> f -> (r :: peek arr[i64]) { let ys <- xs[0, ..., <1]; ys -| }") == std::vector<std::string>{"N038"});
    CHECK(semaCodes("let (xs :: arr[i64]) -> f -> () { let i :: i64 <- 0; _ <- xs[i, ...]; }") == std::vector<std::string>{"S001"});
    CHECK(semaCodes("let (xs :: arr[i64]) -> f -> () { _ <- xs[-1]; }") == std::vector<std::string>{"S100"});
    CHECK(semaCodes("let (xs :: arr[i64]) -> f -> () { xs[0, ..., <1] <- 1; }").front() == "S039");
    // a slice lives as long as what it views can't be freed or moved
    CHECK(semaCodes("let () -> f -> () { let xs :: mut <- arr[i64]([1, 2]); let ys <- xs[0, ...]; xs <- arr[i64]([3]); _ <- ys.len(); }") == std::vector<std::string>{"S086"});
    // an arm's name borrows memory its subject owns, so the subject can't be replaced while the name is still used, but can once it's used for the last time
    CHECK(semaCodes("let () -> f -> (r :: i64) { let b :: mut <- [arr[i64]([1, 2]), 0]; match (b) { [xs, _] -> { b <- [arr[i64]([3]), 0]; xs[0] -| } } -| }") == std::vector<std::string>{"S086"});
    CHECK(semaErrors("let () -> f -> (r :: i64) { let b :: mut <- [arr[i64]([1, 2]), 0]; match (b) { [xs, _] -> { let n <- xs[0]; b <- [arr[i64]([3]), 0]; n -| } } -| }") == 0);
}

// checks for-each loops over arrays and ranges, their binders, and going on to the next pass
TEST_CASE("Sema: for-each", "[sema]") {
    CHECK(semaErrors("let s :: mut <- 0; repeat (i) <- [0, ..., <10] { s +<- i; }") == 0);
    CHECK(semaErrors("let xs <- [1, 2, 3]; let s :: mut <- 0; repeat (x) <- xs { s +<- x; }") == 0);
    CHECK(semaErrors("let () -> f -> () { let xs :: arr[3, mut i64] <- [1, 2, 3]; repeat (x :: mut) <- xs { x *<- 2; } }") == 0);
    CHECK(semaErrors("repeat (_) <- [0, ..., 3] { }") == 0);
    CHECK(semaErrors("repeat (c) <- ['a', ..., 'z'] { let d :: ascii <- c; }") == 0);
    CHECK(semaCodes("repeat (i) <- 5 { }") == std::vector<std::string>{"S096"});
    CHECK(semaCodes("repeat (x) <- [0.0, ..., 1.0] { }") == std::vector<std::string>{"S092"});
    CHECK(semaCodes("repeat (i :: mut) <- [0, ..., 3] { i <- 1; }") == std::vector<std::string>{"S097"});
    CHECK(semaCodes("let () -> f -> () { let xs <- [1, 2]; repeat (x :: mut) <- xs { } }") == std::vector<std::string>{"S038"});
    CHECK(semaCodes("repeat (i) <- [0, ..., 3] { i <- 1; }") == std::vector<std::string>{"S040"});
    CHECK(semaCodes("let () -> f -> () { let xs :: mut <- [1, 2]; repeat (x) <- xs { xs <- [3, 4]; } }") == std::vector<std::string>{"S098"});
    CHECK(semaErrors("let () -> f -> () { let xs :: mut <- [1, 2]; repeat (x) <- xs { xs[0] <- 3; } xs <- [3, 4]; }") == 0);
    CHECK(semaCodes("let x :: i64 <- 0; repeat (i) <- [0, ..., 3] { x -| i }") == std::vector<std::string>{"S099"});
    CHECK(semaErrors("repeat (i) <- [0, ..., 3] { -| i }") == 0);
    CHECK(semaErrors("let k :: mut <- 0; repeat (k < 3) { k +<- 1; -| () }") == 0);
    CHECK(semaErrors("repeat outer (i) <- [0, ..., 3] { repeat (j) <- [0, ..., 3] { -| outer () } }") == 0);
    CHECK(semaErrors("repeat outer (i) <- [0, ..., 3] { repeat (j) <- [0, ..., 3] { -| i } }") == 0);
    CHECK(semaCodes("-| ()") == std::vector<std::string>{"S029"});
    CHECK(semaCodes("{ -| missing () }") == std::vector<std::string>{"S029"});
    // a for-each that yields a value gives a Maybe of it, whose yields take the type the Maybe wants
    CHECK(semaErrors("let v :: Maybe[i64] <- repeat (i) <- [0, ..., 3] { i -| };") == 0);
    CHECK(semaErrors("let v :: Maybe[i8] <- repeat (i) <- [0, ..., 3] { 1 -| };") == 0);
    // the binder is gone once the loop ends
    CHECK(semaCodes("repeat (i) <- [0, ..., 3] { } let j <- i;") == std::vector<std::string>{"S036"});
}

// checks chunks, which yield like blocks and can be named
TEST_CASE("Sema: chunk", "[sema]") {
    CHECK(symbolType("let x <- chunk { 4 -| };", "x") == "i64");
    CHECK(semaErrors("let x <- chunk scratch { { 4 -| scratch } };") == 0);
    CHECK(semaErrors("chunk { let y <- 1; }") == 0);
}

// checks that a program that will run has a top-level start shaped the way the runtime calls it
TEST_CASE("Sema: entry point", "[sema]") {
    CHECK(entryErrors("let () -> start -> (code :: i64) { 0 -| }") == 0);
    CHECK(entryErrors("let LIMIT <- 4; let () -> start -> (code :: i64) { LIMIT -| }") == 0);
    CHECK(entryErrors("let () -> main -> (code :: i64) { 0 -| }") == 1);
    CHECK(entryErrors("let (a :: i64) -> start -> (code :: i64) { a -| }") == 1);
    CHECK(entryErrors("let () -> start -> () { }") == 1);
    CHECK(entryErrors("let () -> start -> (code :: bool) { true -| }") == 1);
    CHECK(entryErrors("let start <- 5;") == 1);
    CHECK(entryErrors("let () -> f -> () { let () -> start -> (code :: i64) { 0 -| } }") == 1);
    CHECK(semaErrors("let () -> main -> (code :: i64) { 0 -| }") == 0);
}

// checks that every integer type resolves, and that integers of different types never mix without a conversion
TEST_CASE("Sema: integer types", "[sema]") {
    CHECK(symbolType("let x :: i8 <- 1;", "x") == "i8");
    CHECK(symbolType("let x :: i128uw <- 1;", "x") == "i128uw");
    CHECK(symbolType("let x :: i64 <- 1;", "x") == "i64");
    CHECK(symbolType("let x :: i32u <- 1; let y <- x + x;", "y") == "i32u");
    CHECK(symbolType("let x :: i16w <- 1; let y <- x << x & ~x;", "y") == "i16w");
    CHECK(symbolType("let x :: i8 <- 1; let y <- x < x;", "y") == "bool");
    CHECK(semaErrors("let x :: i8 <- 1; let y :: i16 <- 2; let z <- x + y;") == 1);
    CHECK(semaErrors("let x :: i8 <- 1; let y :: i8u <- 2; let z <- x = y;") == 1);
    CHECK(semaErrors("let x :: u64 <- 1;") == 1);
}

// checks that a literal takes the type its context wants, and has to fit there
TEST_CASE("Sema: literal adaptation", "[sema]") {
    CHECK(symbolType("let x :: i8 <- 127;", "x") == "i8");
    CHECK(symbolType("let x :: i8 <- -128;", "x") == "i8");
    CHECK(symbolType("let x :: i8u <- ~5;", "x") == "i8u");
    CHECK(symbolType("let x :: i8u <- 255;", "x") == "i8u");
    CHECK(symbolType("let x :: i8u <- 0xFF;", "x") == "i8u");
    CHECK(symbolType("let x :: i128u <- 0xFFFF_FFFF_FFFF_FFFF_FFFF_FFFF_FFFF_FFFF;", "x") == "i128u");
    CHECK(semaErrors("let x :: i8 <- 128;") == 1);
    CHECK(semaErrors("let x :: i8 <- -129;") == 1);
    CHECK(semaErrors("let x :: i8u <- 256;") == 1);
    CHECK(semaErrors("let x :: i8uw <- 256;") == 1);
    CHECK(semaErrors("let x <- 9223372036854775808;") == 1);
    CHECK(semaErrors("let x :: i128u <- 0x1_0000_0000_0000_0000_0000_0000_0000_0000;") == 1);
    CHECK(symbolType("let x :: i8 <- 1; let y <- x + 2;", "y") == "i8");
    CHECK(symbolType("let x :: i8 <- 1; let y <- 2 * x;", "y") == "i8");
    CHECK(symbolType("let x :: i8 <- 1; let y <- 0 < x <= 100;", "y") == "bool");
    CHECK(semaErrors("let x :: i8 <- 1; let y <- x + 200;") == 1);
    CHECK(symbolType("let y :: i16 <- 1 + 2 * 3;", "y") == "i16");
    CHECK(semaErrors("let x :: mut i8 <- 0; x <- 100; x +<- 27;") == 0);
    CHECK(semaErrors("let x :: mut i8 <- 0; x +<- 128;") == 1);
    CHECK(semaErrors("let (a :: i8) -> f -> (r :: i8) { a + 1 -| } let y <- f(5);") == 0);
    CHECK(semaErrors("let (a :: i8) -> f -> (r :: i8) { 300 -| }") == 1);
    CHECK(semaErrors("let (n :: i8u) -> f -> () { match (n) { 255 -> { } _ -> { } } }") == 0);
}

// checks negation, which only signed and wrapping integers allow
TEST_CASE("Sema: integer negation", "[sema]") {
    CHECK(semaErrors("let x :: i32 <- 1; let y <- -x;") == 0);
    CHECK(semaErrors("let x :: i32uw <- 1; let y <- -x;") == 0);
    CHECK(semaErrors("let x :: i32u <- 1; let y <- -x;") == 1);
    CHECK(semaErrors("let x :: i32u <- -1;") == 1);
}

// checks conversions between integer types
TEST_CASE("Sema: integer conversions", "[sema]") {
    CHECK(symbolType("let x :: i64 <- 5; let y <- i8(x);", "y") == "i8");
    CHECK(symbolType("let x :: i8 <- 5; let y <- i128u(x);", "y") == "i128u");
    CHECK(symbolType("let y <- i8w(300);", "y") == "i8w");
    CHECK(semaErrors("let y <- i8(true);") == 1);
    CHECK(semaErrors("let y <- i8(1, 2);") == 1);
    CHECK(semaErrors("let y <- bool(1);") == 1);
    CHECK(semaErrors("let y <- i8(1.5);") == 0);
}

// checks that every float type resolves, and that floats of different types never mix without a conversion
TEST_CASE("Sema: float types", "[sema]") {
    CHECK(symbolType("let x :: f32 <- 1.5;", "x") == "f32");
    CHECK(symbolType("let x :: f64 <- 1.5;", "x") == "f64");
    CHECK(symbolType("let x :: f64 <- 1.5;", "x") == "f64");
    CHECK(symbolType("let x :: f8 <- 1.5;", "x") == "f8");
    CHECK(symbolType("let x :: f8e4m3 <- 1.5;", "x") == "f8");
    CHECK(symbolType("let x :: f8e4m3n <- 1.5;", "x") == "f8e4m3n");
    CHECK(symbolType("let x :: f8e5m2n <- 1.5;", "x") == "f8e5m2n");
    CHECK(symbolType("let x :: f16e8m7n <- 1.5;", "x") == "f16e8m7n");
    CHECK(symbolType("let x :: f128 <- 1.5; let y <- x * x;", "y") == "f128");
    CHECK(symbolType("let x :: f16 <- 1.5; let y <- x < x;", "y") == "bool");
    CHECK(semaErrors("let x :: f32 <- 1.0; let y :: f64 <- 2.0; let z <- x + y;") == 1);
    CHECK(semaErrors("let x :: f32 <- 1.0; let y :: f32n <- 2.0; let z <- x + y;") == 1);
    CHECK(semaErrors("let x :: f8n <- 1.0;") == 1);
    CHECK(semaErrors("let x :: f8 <- 1.0; let y :: f8e5m2 <- 1.0; let z <- x + y;") == 1);
    CHECK(semaErrors("let x :: f32 <- 1.0; let y <- x & x;") == 1);
}

// checks that float literals take a float context's type and have to be within its range, and that integer literals can stand for a float when they're exact
TEST_CASE("Sema: float literals", "[sema]") {
    CHECK(symbolType("let x :: f32 <- 1.0; let y <- x * 2.5;", "y") == "f32");
    CHECK(symbolType("let x :: f16 <- 65504.0;", "x") == "f16");
    CHECK(semaErrors("let x :: f16 <- 65536.0;") == 1);
    CHECK(semaErrors("let x :: f16n <- -65504.0;") == 0);
    CHECK(semaErrors("let x :: f8 <- 448.0;") == 0);
    CHECK(semaErrors("let x :: f8 <- 449.0;") == 1);
    CHECK(semaErrors("let x :: f8e5m2 <- -57344.0;") == 0);
    CHECK(symbolType("let x :: f32 <- 0x1.8;", "x") == "f32");
    CHECK(symbolType("let x :: f32 <- 0b1.1;", "x") == "f32");
    CHECK(symbolType("let x :: f64 <- 2;", "x") == "f64");
    CHECK(symbolType("let x :: f32 <- 1.0; let y <- x * 2;", "y") == "f32");
    CHECK(symbolType("let x :: f32 <- 1.0; let y <- 2 * x;", "y") == "f32");
    CHECK(semaErrors("let x :: f16 <- 2048;") == 0);
    CHECK(semaErrors("let x :: f16 <- 2049;") == 1);
    CHECK(semaErrors("let x :: f16 <- 4096;") == 0);
    CHECK(semaErrors("let x :: f32 <- 16777217;") == 1);
    CHECK(semaErrors("let x :: f16 <- 65536;") == 1);
    CHECK(semaErrors("let x :: f8 <- 16;") == 0);
    CHECK(semaErrors("let x :: f8 <- 17;") == 1);
    CHECK(semaErrors("let x :: f8 <- 1000;") == 1);
    CHECK(semaErrors("let x :: f32 <- -3;") == 0);
    CHECK(semaErrors("let x :: i8 <- 1.5;") == 1);
    CHECK(symbolType("let y <- 0.5 < 1;", "y") == "bool");
}

// checks conversions between floats, and between floats and integers
TEST_CASE("Sema: float conversions", "[sema]") {
    CHECK(symbolType("let x :: f32 <- 1.5; let y <- f64(x);", "y") == "f64");
    CHECK(symbolType("let x :: f64n <- 1.5; let y <- f64(x);", "y") == "f64");
    CHECK(symbolType("let x :: i32 <- 7; let y <- f16(x);", "y") == "f16");
    CHECK(symbolType("let x :: i32 <- 7; let y <- f8(x);", "y") == "f8");
    CHECK(symbolType("let x :: f8e5m2 <- 1.5; let y <- f128(x);", "y") == "f128");
    CHECK(symbolType("let x <- 2.7; let y <- i32(x);", "y") == "i32");
    CHECK(symbolType("let x <- 2.7; let y <- i8uw(x);", "y") == "i8uw");
    CHECK(semaErrors("let y <- f32(true);") == 1);
    CHECK(semaErrors("let y <- bool(1.0);") == 1);
}

// checks that a char literal adapts to a char or a rune, is a char when nothing decides and a rune when it isn't ASCII, and that a char only holds ASCII
TEST_CASE("Sema: char literals", "[sema]") {
    CHECK(symbolType("let c <- 'a';", "c") == "ascii");
    CHECK(symbolType("let c <- '\\n';", "c") == "ascii");
    CHECK(symbolType("let c <- '\xC3\xA9';", "c") == "rune");
    CHECK(symbolType("let c <- '\\u{1F600}';", "c") == "rune");
    CHECK(symbolType("let c :: rune <- 'a';", "c") == "rune");
    CHECK(symbolType("let c :: ascii <- '\\x7F';", "c") == "ascii");
    CHECK(semaErrors("let c :: ascii <- '\\x80';") == 1);
    CHECK(semaErrors("let c :: ascii <- '\\u{E9}';") == 1);
    CHECK(semaErrors("let c :: i64 <- 'a';") == 1);
    CHECK(semaErrors("let c :: ascii <- 97;") == 1);
}

// checks that characters compare and match like integers, but have no arithmetic and never mix with each other or with numbers
TEST_CASE("Sema: character operators", "[sema]") {
    CHECK(symbolType("let r :: rune <- 'z'; let b <- 'a' < r;", "b") == "bool");
    CHECK(symbolType("let c <- 'q'; let b <- 'a' <= c <= 'z';", "b") == "bool");
    CHECK(symbolType("let r :: rune <- 'x'; let b <- r = 'x';", "b") == "bool");
    CHECK(semaErrors("let c <- 'a'; let r :: rune <- 'b'; let b <- c < r;") == 1);
    CHECK(semaErrors("let c <- 'a'; let b <- c < 5;") == 1);
    CHECK(semaErrors("let c <- 'a' + 'b';") == 1);
    CHECK(semaErrors("let c <- -'a';") == 1);
    CHECK(semaErrors("let c <- 'a'; let d <- !c;") == 1);
    CHECK(semaErrors("let c <- 'a'; let n <- match (c) { 'a' -> { 1 -| } 'b' -> { 2 -| } _ -> { 3 -| } };") == 0);
    CHECK(semaErrors("let r :: rune <- 'a'; let n <- match (r) { '\\u{E9}' -> { 1 -| } _ -> { 2 -| } };") == 0);
    CHECK(semaErrors("let c <- 'a'; let n <- match (c) { '\\u{E9}' -> { 1 -| } _ -> { 2 -| } };") == 1);
    CHECK(semaErrors("let c <- 'a'; match (c) { 'a' -> { } }") == 1);
}

// checks that characters convert to each other and to and from integers, but never to or from floats or bools
TEST_CASE("Sema: character conversions", "[sema]") {
    CHECK(symbolType("let c <- 'a'; let n <- i64(c);", "n") == "i64");
    CHECK(symbolType("let c <- ascii(97);", "c") == "ascii");
    CHECK(symbolType("let r <- rune(0x1F600);", "r") == "rune");
    CHECK(symbolType("let c <- 'a'; let r <- rune(c);", "r") == "rune");
    CHECK(symbolType("let r :: rune <- 'a'; let c <- ascii(r);", "c") == "ascii");
    CHECK(symbolType("let n <- 'a' |> i8u;", "n") == "i8u");
    CHECK(semaErrors("let c <- ascii(1.5);") == 1);
    CHECK(semaErrors("let f <- f32('a');") == 1);
    CHECK(semaErrors("let c <- ascii(true);") == 1);
    CHECK(semaErrors("let b <- bool('a');") == 1);
}

// checks that an annotation checks its value against the type without converting it, so a literal takes the type
TEST_CASE("Sema: annotations", "[sema]") {
    CHECK(symbolType("let x <- (5 :: i8);", "x") == "i8");
    CHECK(symbolType("let x <- (2.5 :: f32);", "x") == "f32");
    CHECK(symbolType("let r <- ('a' :: rune);", "r") == "rune");
    CHECK(symbolType("let x :: i16 <- 3; let y <- (x :: i16) + 1;", "y") == "i16");
    CHECK(symbolType("let b <- (1 :: i8u) < 2;", "b") == "bool");
    CHECK(semaErrors("let x :: i64 <- 3; let y <- (x :: i8);") == 1);
    CHECK(semaErrors("let x <- (300 :: i8);") == 1);
    CHECK(semaErrors("let x :: i8 <- (5 :: i16);") == 1);
    CHECK(semaErrors("let c <- ('\\u{E9}' :: ascii);") == 1);
}

// checks that literals from 0 to 1 and true and false become fools where one is expected, and nothing outside that range does
TEST_CASE("Sema: fool literals", "[sema]") {
    CHECK(symbolType("let x :: fool <- 0.7;", "x") == "fool");
    CHECK(symbolType("let x :: fool <- 0;", "x") == "fool");
    CHECK(symbolType("let x :: fool <- 1;", "x") == "fool");
    CHECK(symbolType("let x :: fool <- 1.0;", "x") == "fool");
    CHECK(symbolType("let x :: fool <- true;", "x") == "fool");
    CHECK(symbolType("let x <- (0.25 :: fool);", "x") == "fool");
    CHECK(symbolType("let x <- true;", "x") == "bool");
    CHECK(semaErrors("let x :: fool <- 2;") == 1);
    CHECK(semaErrors("let x :: fool <- 1.5;") == 1);
    CHECK(semaErrors("let x :: fool <- -0.5;") == 1);
    CHECK(semaErrors("let x :: fool <- -1;") == 1);
}

// checks that && || ^^ ! and * work on fools, that comparisons turn one into a bool, and that a fool is never a condition
TEST_CASE("Sema: fool operators", "[sema]") {
    CHECK(symbolType("let a :: fool <- 0.3; let b :: fool <- 0.6; let x <- a && b;", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- 0.5 || a;", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- a ^^ true;", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- !a;", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- a * 0.5;", "x") == "fool");
    CHECK(symbolType("let x :: fool <- 0.2 && 0.9;", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- a > 0.5;", "x") == "bool");
    CHECK(symbolType("let a :: fool <- 0.3; let x <- 0 < a <= 1;", "x") == "bool");
    CHECK(semaErrors("let a :: mut fool <- 0.3; a *<- 0.5; a &&<- 0.2; a ||<- true; a ^^<- 0.9; let x <- a;") == 0);
    CHECK(semaErrors("let b :: mut <- true; b &&<- 1 < 2; b ||<- false; b ^^<- true;") == 0);
    CHECK(semaErrors("let b :: mut <- true; b &&<- 0.5;") == 1);
    CHECK(semaErrors("let n :: mut <- 3; n &&<- 1;") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; let x <- a + 0.5;") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; let x <- -a;") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; let x <- a && true && (1 < 2);") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; let x <- a * 2.5;") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; match { (a) -> { } }") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; repeat (a) { }") == 1);
    CHECK(semaErrors("let a :: fool <- 0.3; match { (a > 0.5) -> { } }") == 0);
    CHECK(semaErrors("let a :: fool <- 0.3; let n <- match (a) { 0.5 -> { 1 -| } true -> { 2 -| } _ -> { 3 -| } };") == 0);
    CHECK(semaErrors("let a :: fool <- 0.3; match (a) { 0 -> { } 1 -> { } }") == 1);
}

// checks that a fool converts to and from floats and its raw byte, that a bool becomes one, and that it only becomes a bool by a cutoff
TEST_CASE("Sema: fool conversions", "[sema]") {
    CHECK(symbolType("let t :: f32 <- 0.4; let x <- fool(t);", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.4; let x <- f64(a);", "x") == "f64");
    CHECK(symbolType("let b :: i8u <- 200; let x <- fool(b);", "x") == "fool");
    CHECK(symbolType("let b :: i8uw <- 200; let x <- fool(b);", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.4; let x <- i8uw(a);", "x") == "i8uw");
    CHECK(symbolType("let x <- fool(1 < 2);", "x") == "fool");
    CHECK(symbolType("let a :: fool <- 0.4; let x <- fool(a);", "x") == "fool");
    CHECK(semaErrors("let a :: fool <- 0.4; let x <- bool(a);") == 1);
    CHECK(semaErrors("let a :: fool <- 0.4; let x <- i64(a);") == 1);
    CHECK(semaErrors("let n :: i16u <- 2; let x <- fool(n);") == 1);
    CHECK(semaErrors("let n :: i8 <- 2; let x <- fool(n);") == 1);
    CHECK(semaErrors("let x <- fool('a');") == 1);
}

// checks a tool's literals, operators, conversions, and matches, and that a condition asks for it to be matched
TEST_CASE("Sema: tool", "[sema]") {
    CHECK(symbolType("let t <- indet;", "t") == "tool");
    CHECK(symbolType("let t :: tool <- true;", "t") == "tool");
    CHECK(symbolType("let t :: tool <- indet; let x <- t && false;", "x") == "tool");
    CHECK(symbolType("let t :: tool <- indet; let x <- !t ^^ t;", "x") == "tool");
    CHECK(symbolType("let x <- false < indet;", "x") == "bool");
    CHECK(symbolType("let t :: tool <- indet; let x <- bool(t);", "x") == "bool");
    CHECK(symbolType("let t :: tool <- indet; let x <- fool(t);", "x") == "fool");
    CHECK(symbolType("let f :: fool <- 0.7; let x <- tool(f);", "x") == "tool");
    CHECK(symbolType("let x <- tool(1 < 2);", "x") == "tool");
    // a bool never mixes with a tool, and a tool never becomes a number
    CHECK(semaErrors("let t :: tool <- indet; let x <- t && (1 < 2);") == 1);
    CHECK(semaErrors("let t :: tool <- indet; let x <- i8u(t);") == 1);
    CHECK(semaErrors("let x <- tool(3);") == 1);
    CHECK(semaCodes("let t :: tool <- indet; repeat (t) { }") == std::vector<std::string>{"S007"});
    // a match on a tool covers every value with all three
    CHECK(semaErrors("let t :: tool <- indet; let x <- match (t) { true -> { 1 -| } false -> { 2 -| } indet -> { 3 -| } };") == 0);
    CHECK(semaErrors("let t :: tool <- indet; let x <- match (t) { true -> { 1 -| } false -> { 2 -| } };") == 1);
}

// the message of the first diagnostic a program gives, or "" when it gives none
static std::string firstMessage(const std::string& input) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm, nullptr);
    auto tokens = Lexer(diag).lex();
    auto program = Parser(tokens, diag).parseProgram();
    Sema sema(diag);
    sema.check(program, Role::Module);
    return diag.all().empty() ? "" : diag.all()[0].message;
}

// checks that other languages' type names and the old ones get cherimoya's name, and the protocols that aren't here yet say so
TEST_CASE("Sema: type habits", "[sema]") {
    CHECK(firstMessage("let n :: int <- 5;") == "cherimoya uses 'i64' for a 64-bit signed integer instead of 'int' as follows: 'let n :: i64 <- 5;'");
    CHECK(firstMessage("let x <- float(3);") == "cherimoya uses 'f64' for a 64-bit float instead of 'float' as follows: 'f64(3)'");
    CHECK(firstMessage("let (c :: char) -> f -> () { }") == "cherimoya uses 'ascii' for an ASCII character instead of 'char' as follows: 'c :: ascii'");
    CHECK(firstMessage("let () -> f -> (w :: boolf) { 0.5 -| }") == "cherimoya uses 'fool' for a fuzzy boolean instead of 'boolf' as follows: 'w :: fool'");
    CHECK(firstMessage("let xs :: arr[3, u8] <- [1, 2, 3];") == "cherimoya uses 'i8u' for an 8-bit unsigned integer instead of 'u8' as follows: 'let xs :: arr[3, i8u] <- [1, 2, 3];'");
    CHECK(firstMessage("let n :: size_t <- 5;") == "cherimoya uses 'i64u' for a 64-bit unsigned integer instead of 'size_t' as follows: 'let n :: i64u <- 5;'");
    CHECK(firstMessage("let s :: string <- \"hi\";") == "cherimoya uses 'arr[i8u]' for a string of UTF-8 bytes instead of 'string' as follows: 'let s :: arr[i8u] <- \"hi\";'");
    // the habit is the only error, since it stands for the type it meant
    CHECK(semaCodes("let n :: long <- 5; let m :: i64 <- n + 1;") == std::vector<std::string>{"S102"});
    CHECK(semaCodes("let d :: double <- 1.5;") == std::vector<std::string>{"S102"});
    CHECK(semaCodes("let b :: boolean <- true;") == std::vector<std::string>{"S102"});
    // a name the program declares is its own
    CHECK(semaErrors("let (x :: i64) -> int -> (r :: i64) { x -| } let y <- int(2);") == 0);
    CHECK(firstMessage("let t :: tool <- indet; repeat (t) { }") == "cherimoya requires a loop's condition to be a bool, please match the tool to decide what 'indet' does");
    CHECK(firstMessage("let n :: Int <- 5;") == "cherimoya doesn't support the 'Int' protocol yet, which will take any integer, please use a type like 'i64'");
    CHECK(firstMessage("let c :: Char <- 'a';") == "cherimoya doesn't support the 'Char' protocol yet, which will take 'ascii' or 'rune', please use one of them");
    CHECK(semaCodes("let s :: String <- \"hi\";") == std::vector<std::string>{"N039"});
    CHECK(semaCodes("let n :: Unsigned <- 5;") == std::vector<std::string>{"N039"});
}

// checks input as a whole program, then applies one fix of the first diagnostic that has any, giving the fixed text, or "" when nothing has a fix
static std::string fixed(const std::string& input, size_t which = 0, bool isEntry = false) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm, nullptr);
    auto tokens = Lexer(diag).lex();
    auto program = Parser(tokens, diag).parseProgram();
    Sema sema(diag);
    sema.check(program, isEntry ? Role::Program : Role::Module);
    for (auto& diagnostic : diag.all()) {
        if (diagnostic.fixes.size() > which) return applyEdits(input, diagnostic.fixes[which].edits);
    }
    return "";
}

// checks that each fix rewrites the source into what its diagnostic asks for
TEST_CASE("Sema: fixes", "[sema]") {
    // the lexer's spacing and the parser's shapes
    CHECK(fixed("let x <--1;") == "let x <- -1;");
    CHECK(fixed("let e <- ();") == "let e <- [];");
    CHECK(fixed("let t <- (1, 2);") == "let t <- [1, 2];");
    CHECK(fixed("let x :: mut i64;") == "let x :: mut i64 <- _;");
    CHECK(fixed("let r <- [lo <- 1, ..., 5];") == "let r <- [1, ..., 5];");
    // arrays
    CHECK(fixed("let xs <- [1, 2]; xs[0] <- 3;") == "let xs :: mut <- [1, 2]; xs[0] <- 3;");
    CHECK(fixed("let xs :: arr[2, i64] <- [1, 2]; xs[0] <- 3;") == "");
    CHECK(fixed("let xs <- [1, 2]; let i <- 1; let a <- xs[i];") == "let xs <- [1, 2]; let i <- 1; let a <- xs[i64u(i)];");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.len;") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- len(xs);") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- len(xs[0 + 0] + 1);") == "let xs <- [1, 2]; let n <- (xs[0 + 0] + 1).len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs |> len;") == "let xs <- [1, 2]; let n <- xs |> .len;");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.size();") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.length;") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs |> .count;") == "let xs <- [1, 2]; let n <- xs |> .len;");
    CHECK(fixed("let x <- 5; let n <- x.size();") == "");
    // another language's ranges
    CHECK(fixed("let n <- 5; let r <- 0..n;") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let n <- 5; let r <- 0..n;", 1) == "let n <- 5; let r <- [0, ..., n];");
    CHECK(fixed("let n <- 5; let r <- 0..<n;") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let n <- 5; let r <- 0..=n;") == "let n <- 5; let r <- [0, ..., n];");
    CHECK(fixed("let n <- 5; let r <- [0..n];") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let r <- 0..;") == "let r <- [0, ...];");
    CHECK(fixed("let r <- range(n);") == "let r <- [0, ..., <n];");
    CHECK(fixed("let r <- range(2, n);") == "let r <- [2, ..., <n];");
    CHECK(fixed("let r <- range(0, n, 2);") == "let r <- [0, 0 + 2, ..., <n];");
    CHECK(fixed("let r <- range(n, 0, -1);") == "let r <- [n, n - 1, ..., >0];");
    CHECK(fixed("let n :: mut <- 3; let xs <- arr[n, i64]();") == "let n :: mut <- 3; let xs <- arr[i64u(n), i64]();");
    CHECK(fixed("let n :: mut i64u <- 3; let xs <- arr[mut i64](n, 0);") == "let n :: mut i64u <- 3; let xs <- arr[n, mut i64](0);");
    // arguments and defaults
    const std::string add = "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| } ";
    CHECK(fixed(add + "let x <- add(a <- 1, 2);") == "");
    CHECK(fixed("let x <- i32(v <- 1);") == "let x <- i32(1);");
    CHECK(fixed("let () -> g -> (r :: i64 <- 1) { 1 -| }") == "let () -> g -> (r :: i64) { 1 -| }");
    // both ways to parenthesize a mix that needs it
    CHECK(fixed("let a <- 1; let b <- 2; let c <- 3; let x <- a = b != c;") == "let a <- 1; let b <- 2; let c <- 3; let x <- (a = b) != c;");
    CHECK(fixed("let a <- 1; let b <- 2; let c <- 3; let x <- a = b != c;", 1) == "let a <- 1; let b <- 2; let c <- 3; let x <- a = (b != c);");
    CHECK(fixed("let x <- a $ b + c >>= d;") == "let x <- (a $ b + c) >>= d;");
    CHECK(fixed("let x <- a $ b + c >>= d;", 1) == "let x <- a $ (b + c >>= d);");
    // sema's discards, mutability, catch-alls, and cutoffs
    CHECK(fixed("let () -> f -> (r :: i64) { 1 -| }\nlet () -> g -> () { f(); }") == "let () -> f -> (r :: i64) { 1 -| }\nlet () -> g -> () { _ <- f(); }");
    CHECK(fixed("let () -> g -> () { let x <- 1; x <- 2; }") == "let () -> g -> () { let x :: mut <- 1; x <- 2; }");
    CHECK(fixed("let () -> g -> () { let x :: i64 <- 1; x <- 2; }") == "let () -> g -> () { let x :: mut i64 <- 1; x <- 2; }");
    CHECK(fixed("let (n :: i64) -> g -> () { n <- 2; }") == "let (n :: mut i64) -> g -> () { n <- 2; }");
    CHECK(fixed("let n <- 3; match (n) { 0 -> { } }") == "let n <- 3; match (n) { 0 -> { } _ -> { } }");
    CHECK(fixed("let n <- 3;\nmatch (n) {\n    0 -> { }\n}\n") == "let n <- 3;\nmatch (n) {\n    0 -> { }\n    _ -> { }\n}\n");
    CHECK(fixed("let a :: fool <- 0.3; match { (a) -> { } }") == "let a :: fool <- 0.3; match { (a > 0.5) -> { } }");
    CHECK(fixed("let a :: fool <- 0.3; match { (a && 0.9) -> { } }") == "let a :: fool <- 0.3; match { ((a && 0.9) > 0.5) -> { } }");
    CHECK(fixed("let a :: fool <- 0.3; let b <- bool(a);") == "let a :: fool <- 0.3; let b <- a > 0.5;");
    // code that never runs comes out whole lines at a time, leaving the functions, which are hoisted
    CHECK(fixed("let () -> f -> (r :: i64) {\n    1 -|\n    let x <- 2;\n    let y <- 3;\n}\n") == "let () -> f -> (r :: i64) {\n    1 -|\n}\n");
    CHECK(fixed("let n <- 3;\nmatch (n) {\n    _ -> { }\n    0 -> { }\n    1 -> { }\n}\n") == "let n <- 3;\nmatch (n) {\n    _ -> { }\n}\n");
    // a program with no start gets one at the end
    CHECK(fixed("let x <- 1;\n", 0, true) == "let x <- 1;\n\nlet () -> start -> (code :: i64) { 0 -| }\n");
    // a diagnostic with no single mechanical fix has none
    CHECK(fixed("let x :: i8 <- 300;").empty());
    // other languages' type names
    CHECK(fixed("let n :: int <- 5;") == "let n :: i64 <- 5;");
    CHECK(fixed("let x <- double(3);") == "let x <- f64(3);");
    CHECK(fixed("let xs :: arr[3, char] <- ['a', 'b', 'c'];") == "let xs :: arr[3, ascii] <- ['a', 'b', 'c'];");
    // other languages' slices and negative indexes
    CHECK(fixed("let xs <- [1, 2, 3];\nlet i :: i64 <- 1;\nlet ys <- xs[i, ...];\n") == "let xs <- [1, 2, 3];\nlet i :: i64 <- 1;\nlet ys <- xs[i64u(i), ...];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet ys <- xs[1:3];\n") == "let xs <- [1, 2, 3];\nlet ys <- xs[1, ..., <3];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet ys <- xs[:2];\n") == "let xs <- [1, 2, 3];\nlet ys <- xs[..., <2];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet y <- xs[-1];\n") == "let xs <- [1, 2, 3];\nlet y <- xs[xs.len() - 1];\n");
    // other languages' loops and their exits
    CHECK(fixed("let xs <- [1, 2];\nfor x in xs { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("let xs <- [1, 2];\nfor (const x of xs) { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("for (i = 0; i < 10; i++) { }\n") == "repeat (i) <- [0, ..., <10] { }\n");
    CHECK(fixed("for (let i = 1; i <= 10; i += 1) { }\n") == "repeat (i) <- [1, ..., 10] { }\n");
    CHECK(fixed("let ok <- true;\nwhile (ok) { }\n") == "let ok <- true;\nrepeat (ok) { }\n");
    CHECK(fixed("let xs <- [1, 2];\nrepeat (x in xs) { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("repeat (x) <- [0, ..., 3] { break; }\n") == "repeat (x) <- [0, ..., 3] { -| repeat }\n");
    CHECK(fixed("repeat (x) <- [0, ..., 3] { continue; }\n") == "repeat (x) <- [0, ..., 3] { -| x }\n");
    CHECK(fixed("let ok <- true;\nrepeat (ok) { continue; }\n") == "let ok <- true;\nrepeat (ok) { -| () }\n");
    CHECK(fixed("repeat (i :: mut) <- [0, ..., 3] { }\n") == "repeat (i) <- [0, ..., 3] { }\n");
    CHECK(fixed("let () -> f -> () {\n    let xs :: arr[2, mut i64] <- [1, 2];\n    repeat (x) <- xs { x <- 0; }\n}\n") == "let () -> f -> () {\n    let xs :: arr[2, mut i64] <- [1, 2];\n    repeat (x :: mut) <- xs { x <- 0; }\n}\n");
}

// checks tuples: a pack of different types is one, a pack of one type is an array, which a tuple type of one type is too, and an index into one is known when the program compiles
TEST_CASE("Sema: tuples", "[sema]") {
    CHECK(symbolType("let t <- [1, true];", "t") == "[i64, bool]");
    CHECK(symbolType("let t <- [7, 2.5, true];", "t") == "[i64, f64, bool]");
    CHECK(symbolType("let t <- [1, 2.5];", "t") == "[i64, f64]");
    CHECK(symbolType("let t :: [i64, i64] <- [1, 2];", "t") == "arr[2, i64]");
    CHECK(symbolType("let t :: [i8, f32] <- [1, 2];", "t") == "[i8, f32]");
    CHECK(symbolType("let t <- [[1, 'a'], true];", "t") == "[[i64, ascii], bool]");
    CHECK(symbolType("let t <- [1, true]; let x <- t[1];", "x") == "bool");
    CHECK(semaErrors("let t :: [i64, bool] <- [1, 2];") == 1);
    CHECK(semaErrors("let t :: [i64, bool] <- [1];") == 1);
    CHECK(semaCodes("let t <- [1, true]; let i :: mut i64u <- 0; let x <- t[i];") == std::vector<std::string>{"S103"});
    CHECK(semaCodes("let t <- [1, true]; let x <- t[2];") == std::vector<std::string>{"S075"});
    CHECK(semaErrors("let t <- [1, true]; let same <- t = [1, true]; let also <- t == [2, false];") == 0);
    CHECK(semaErrors("let t <- [1, true]; let x <- t < t;") == 1);
    // several outputs yield a tuple
    CHECK(symbolType("let (a :: i64, b :: i64) -> divmod -> (q :: i64, r :: i64) { [a / b, a % b] -| } let t <- divmod(17, 5);", "t") == "arr[2, i64]");
    CHECK(symbolType("let (n :: i64) -> half -> (h :: i64, isOdd :: bool) { [n / 2, n % 2 = 1] -| } let t <- half(5);", "t") == "[i64, bool]");
    CHECK(semaErrors("let (n :: i64) -> half -> (h :: i64, isOdd :: bool) { n -| }") == 1);
}

// checks destructuring: a pack pattern takes a tuple or a fixed array apart into names that own their parts, or view them with peek, where each name says its own type
TEST_CASE("Sema: destructuring", "[sema]") {
    CHECK(symbolType("let [a, b] <- [1, true];", "b") == "bool");
    CHECK(symbolType("let [[a, b], c] <- [[1, 'a'], 2.5];", "b") == "ascii");
    CHECK(symbolType("let [x, _, z] <- [1, 2, 3];", "z") == "i64");
    // the types the names say guide a pack written right there
    CHECK(symbolType("let [a :: i8, b] <- [1, true];", "a") == "i8");
    CHECK(symbolType("let [a :: f64, b] <- [1, 2];", "b") == "i64");
    CHECK(symbolType("let [[x :: i8u, y], z] <- [[200, 1], 3];", "x") == "i8u");
    CHECK(semaCodes("let [a :: i8, b] <- [300, 1];") == std::vector<std::string>{"S043"});
    CHECK(semaCodes("let t <- [1, true]; let [a :: i8, b] <- t;") == std::vector<std::string>{"S025"});
    CHECK(semaErrors("let [a :: mut, b] <- [1, true]; let () -> f -> () { a <- 2; }") == 0);
    CHECK(semaErrors("let [a, b] <- [1, true]; let () -> f -> () { a <- 2; }") == 1);
    CHECK(semaCodes("let [a, b, c] <- [1, true];") == std::vector<std::string>{"S104"});
    CHECK(semaCodes("let [a, b] <- 5;") == std::vector<std::string>{"S104"});
    CHECK(semaCodes("let [3, b] <- [3, true];") == std::vector<std::string>{"S105"});
    CHECK(semaCodes("let [a, b] :: mut <- [1, true];") == std::vector<std::string>{"S106"});
    CHECK(firstMessage("let [a, b] :: mut <- [1, true];") == "cherimoya requires each destructured name to say its own type, please write it in the pattern, like '[a :: mut, b :: mut]'");
    CHECK(firstMessage("let [a, b] :: [i8, bool] <- [1, true];") == "cherimoya requires each destructured name to say its own type, please write it in the pattern, like '[a :: i8, b :: bool]'");
    CHECK(fixed("let [a, b] :: mut <- [1, true];") == "let [a :: mut, b :: mut] <- [1, true];");
    CHECK(semaCodes("let [a, b] :: mut <- [1, true]; let () -> f -> () { a <- 2; }") == std::vector<std::string>{"S106"});
    CHECK(firstMessage("let [a, b] <- [1, true]; let () -> f -> () { a <- 2; }") == "cherimoya requires 'a' to be mutable to assign to it, please declare it as 'a :: mut' in its pattern");
    CHECK(fixed("let [a, b] <- [1, true]; let () -> f -> () { a <- 2; }") == "let [a :: mut, b] <- [1, true]; let () -> f -> () { a <- 2; }");
    // a name that says its type keeps it, made mutable in front
    CHECK(firstMessage("let [a :: i8, b] <- [1, true]; let () -> f -> () { a <- 2; }") == "cherimoya requires 'a' to be mutable to assign to it, please declare it as 'a :: mut i8' in its pattern");
    CHECK(fixed("let [a :: i8, b] <- [1, true]; let () -> f -> () { a <- 2; }") == "let [a :: mut i8, b] <- [1, true]; let () -> f -> () { a <- 2; }");
    // the whole moves into its parts, and a view's parts stay views of it
    CHECK(semaErrors("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t <- [make(2), true]; let [a, b] <- t; let c <- t; }") == 1);
    CHECK(semaErrors("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t <- [make(2), true]; let [a :: peek, b :: peek] <- t; let c <- t[1]; }") == 0);
    CHECK(semaCodes("let () -> f -> () { let t <- [1, true]; let [a :: peek mut, b :: peek] <- t; }") == std::vector<std::string>{"S023"});
    CHECK(semaErrors("let () -> f -> () { let t :: mut <- [1, true]; let [a :: peek mut, b] <- t; a <- 2; }") == 0);
    // a name beside views copies its part, which can't own anything, and peek on the whole is rewritten onto each name
    CHECK(semaCodes("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t <- [make(2), true]; let [a, b :: peek] <- t; }") == std::vector<std::string>{"N033"});
    CHECK(firstMessage("let () -> f -> () { let t :: mut <- [1, true]; let [a :: mut, b] :: peek <- t; }") == "cherimoya requires each destructured name to say its own type, please write it in the pattern, like '[a :: peek mut, b :: peek]'");
    CHECK(semaCodes("let () -> f -> () { let t :: mut <- [1, true]; let [a :: mut, b] :: peek <- t; a <- 2; }") == std::vector<std::string>{"S106"});
    // a loop's binder takes each element apart
    CHECK(semaErrors("let () -> f -> (n :: i64) { let total :: mut <- 0; repeat ([i, isOn]) <- [[1, true], [2, false]] { total +<- i; } total -| }") == 0);
    CHECK(semaCodes("let () -> f -> () { repeat ([i, c] :: mut) <- [[1, true]] { } }") == std::vector<std::string>{"S106"});
}

TEST_CASE("Sema: patterns", "[sema]") {
    // packs, ranges, strides, and nan cover what they name, and the missing value is shown as the arm to add
    CHECK(semaErrors("let (a :: bool, b :: bool) -> f -> (r :: i64) { match ([a, b]) { [true, _] -> { 1 -| } [false, true] -> { 2 -| } [false, false] -> { 3 -| } } -| }") == 0);
    CHECK(firstMessage("let (a :: bool, b :: bool) -> f -> (r :: i64) { match ([a, b]) { [true, _] -> { 1 -| } [false, true] -> { 2 -| } } -| }") == "cherimoya requires a match on 'arr[2, bool]' to cover every value, please add an arm for '[false, false]'");
    CHECK(fixed("let (b :: bool) -> f -> (r :: i64) { match (b) { true -> { 1 -| } } -| }") == "let (b :: bool) -> f -> (r :: i64) { match (b) { true -> { 1 -| } false -> { } } -| }");
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { [..., <0] -> { 0 -| } 0 -> { 1 -| } [>0, ...] -> { 2 -| } } -| }") == 0);
    CHECK(firstMessage("let (n :: i64) -> f -> (r :: i64) { match (n) { [..., <0] -> { 0 -| } [>0, ...] -> { 2 -| } } -| }") == "cherimoya requires a match on 'i64' to cover every value, please add an arm for '0'");
    CHECK(semaErrors("let (n :: i8u) -> f -> (r :: i64) { match (n) { [0, 2, ..., 254] -> { 0 -| } [1, 3, ..., 255] -> { 1 -| } } -| }") == 0);
    CHECK(firstMessage("let (n :: i8u) -> f -> (r :: i64) { match (n) { [0, 3, ..., 255] -> { 0 -| } [1, 4, ..., 255] -> { 1 -| } } -| }") == "cherimoya requires a match on 'i8u' to cover every value, please add an arm for '2'");
    CHECK(firstMessage("let (x :: f64n) -> f -> (r :: i64) { match (x) { [..., <0.0] -> { 0 -| } [0.0, ...] -> { 1 -| } } -| }") == "cherimoya requires a match on 'f64n' to cover every value, please add an arm for 'nan'");
    CHECK(semaErrors("let (x :: f64) -> f -> (r :: i64) { match (x) { [..., <0.0] -> { 0 -| } [0.0, ...] -> { 1 -| } } -| }") == 0);
    CHECK(semaCodes("let (x :: f64) -> f -> (r :: i64) { match (x) { nan -> { 0 -| } _ -> { 1 -| } } -| }") == std::vector<std::string>{"S107"});
    // single numbers alone ask for a catch-all, as they always did
    CHECK(firstMessage("let (n :: i64) -> f -> (r :: i64) { match (n) { 1 -> { 0 -| } } -| }") == "cherimoya requires a match on 'i64' to cover every value, please add a '_ -> { ... }' arm");
    // an arm the ones before it already cover is warned about on its own, with every arm after a complete match removed together
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: i64) { match (n) { [0, ..., 9] -> { 0 -| } 5 -> { 1 -| } _ -> { 2 -| } } -| }") == std::vector<std::string>{"W003"});
    CHECK(firstMessage("let (n :: i64) -> f -> (r :: i64) { match (n) { [0, ..., 9] -> { 0 -| } 5 -> { 1 -| } _ -> { 2 -| } } -| }") == "cherimoya never reaches this arm, since the arms before it match every value it does");
    CHECK(firstMessage("let (b :: bool) -> f -> (r :: i64) { match (b) { true -> { 0 -| } false -> { 1 -| } _ -> { 2 -| } } -| }") == "cherimoya never reaches this arm, since the arms before it match every value");
    // a pattern of the wrong shape or type is its own error, without a warning on top
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: i64) { match (n) { [1, 2] -> { 0 -| } true -> { 1 -| } _ -> { 2 -| } } -| }") == std::vector<std::string>{"S032", "S032"});
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: i64) { match (n) { ['a', ..., 'z'] -> { 0 -| } _ -> { 1 -| } } -| }") == std::vector<std::string>{"S025"});
    // a set-builder's predicates are bools, and its name is the subject
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { [x : x % 2 = 0] -> { x -| } _ -> { 0 -| } } -| }") == 0);
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { [x : x + 1] -> { x -| } _ -> { 0 -| } } -| }") == 1);
    // a set-builder's name says its own type like any name an arm binds
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: i64) { match (n) { [x :: mut : x > 0] -> { x +<- 1; x -| } _ -> { 0 -| } } -| }") == 0);
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: i64) { match (n) { [x : x > 0] -> { x +<- 1; x -| } _ -> { 0 -| } } -| }") == std::vector<std::string>{"S040"});
    CHECK(fixed("let (n :: i64) -> f -> () { match (n) { x -> { x <- 1; } } }") == "let (n :: i64) -> f -> () { match (n) { x :: mut -> { x <- 1; } } }");
    CHECK(fixed("let (t :: [i64, bool]) -> f -> () { match (t) { [x :: i64, _] -> { x <- 1; } } }") == "let (t :: [i64, bool]) -> f -> () { match (t) { [x :: mut i64, _] -> { x <- 1; } } }");
    CHECK(semaCodes("let () -> f -> () { let t <- [1, true]; match (t) { [[x :: peek mut : x > 0], _] -> { } _ -> { } } }") == std::vector<std::string>{"S023"});
    // an arm's names say their own types: peek views a place, peek mut writes through a mutable one, and mut copies what owns nothing
    CHECK(semaErrors("let () -> f -> () { let t :: mut <- [1, true]; match (t) { [n :: peek mut, _] -> { n <- 2; } } }") == 0);
    CHECK(semaCodes("let () -> f -> () { let t <- [1, true]; match (t) { [n :: peek mut, _] -> { n <- 2; } } }") == std::vector<std::string>{"S023"});
    CHECK(semaCodes("let () -> f -> () { match (5) { n :: peek -> { } } }") == std::vector<std::string>{"S015"});
    CHECK(semaErrors("let () -> f -> () { let t <- [1, true]; match (t) { [n :: mut, _] -> { n <- 2; } } }") == 0);
    CHECK(semaCodes("let () -> f -> () { let t <- [1, true]; match (t) { [n, _] -> { n <- 2; } } }") == std::vector<std::string>{"S040"});
    CHECK(semaErrors("let () -> f -> () { match (5) { n :: mut -> { n <- 2; } } }") == 0);
    CHECK(semaCodes("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t <- [make(2), 1]; match (t) { [xs :: mut, _] -> { } } }") == std::vector<std::string>{"S108"});
    CHECK(semaCodes("let () -> f -> () { match ([1, true]) { [n :: bool, _] -> { } } }") == std::vector<std::string>{"S025"});
    // a tuple's parts are as writable as the tuple, all the way in
    CHECK(semaErrors("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t :: mut <- [make(2), 1]; t[0][1] <- 2; }") == 0);
    CHECK(firstMessage("let (n :: i64u) -> make -> (xs :: arr[i64]) { arr[n, i64](0) -| } let () -> f -> () { let t <- [make(2), 1]; t[0][1] <- 2; }") == "cherimoya requires the elements of 't' to be mutable to assign to them, please declare it as 'mut [arr[i64], i64]'");
}

// checks type definitions: newtypes stay distinct from what they're made of, refinements flow into their base, records name their parts, and a type name nothing defines is an error once and poisons silently
TEST_CASE("Sema: type definitions", "[sema]") {
    CHECK(semaCodes("let x :: Id <- 5;") == std::vector<std::string>{"S116"});
    CHECK(semaErrors("let x :: Id <- 5; let y <- x; let z <- y;") == 1);
    CHECK(semaCodes("let x :: geo.Point <- 5;") == std::vector<std::string>{"N020"});
    // a newtype adopts a literal and keeps its own arithmetic, but never mixes with its base
    CHECK(symbolType("type NodeId <- i64u; let n :: NodeId <- 3; let m <- n + n;", "m") == "NodeId");
    CHECK(semaCodes("type NodeId <- i64u; let n :: NodeId <- 3; let m :: i64u <- n;") == std::vector<std::string>{"S025"});
    CHECK(symbolType("type NodeId <- i64u; let n <- NodeId(3);", "n") == "NodeId");
    CHECK(symbolType("type NodeId <- i64u; let n <- NodeId(3); let m <- i64u(n);", "m") == "i64u");
    // a refinement flows into its base freely, and its base into it with a check
    CHECK(symbolType("type Percent <- i64 {p : 0 <= p <= 100}; let p :: Percent <- 40; let q <- p + 1;", "q") == "i64");
    CHECK(semaErrors("type Percent <- i64 {p : 0 <= p <= 100}; let n <- 5; let p :: Percent <- n;") == 0);
    CHECK(semaCodes("let () -> f -> () { let limit <- 10; type Small <- i64 {s : s < limit}; }") == std::vector<std::string>{"S112"});
    // an operator's new value for a refinement is its base's, which is checked once it's written
    CHECK(semaErrors("type Percent <- i64 {p : 0 <= p <= 100}; let p :: mut Percent <- 50; p +<- 1;") == 0);
    // a type holds itself only through a handle
    CHECK(semaCodes("type Loop <- [next :: Loop];") == std::vector<std::string>{"S109"});
    CHECK(semaErrors("type Tree <- [children :: arr[Tree]];") == 0);
    // records name their fields, in order, and convert to and from tuples of the same types
    CHECK(symbolType("let r <- [a <- 1, b <- 2.5];", "r") == "[a :: i64, b :: f64]");
    CHECK(symbolType("let r <- [a <- 1, b <- 2.5]; let x <- r.b;", "x") == "f64");
    CHECK(semaErrors("let r :: [x :: f64, y :: f64] <- [y <- 1.0, x <- 2.0]; let t :: [f64, f64] <- r; let back :: [x :: f64, y :: f64] <- t;") == 0);
    CHECK(semaCodes("let r :: [x :: f64, y :: f64] <- [x <- 1.0, y <- 2.0]; let s :: [y :: f64, x :: f64] <- r;") == std::vector<std::string>{"S025"});
    CHECK(semaCodes("type Bad <- [x :: i64, x :: i64];") == std::vector<std::string>{"S111"});
    CHECK(semaCodes("let r :: [x :: i64 <- 1] <- [x <- 2];") == std::vector<std::string>{"S110"});
    CHECK(semaCodes("let r <- [a <- 1, b <- 2]; let x <- r.c;") == std::vector<std::string>{"S113"});
    CHECK(semaCodes("let r <- [a <- 1, 2];") == std::vector<std::string>{"S114"});
    // a product is only itself, takes its defaults for the fields a pack leaves out, and needs the rest
    CHECK(semaErrors("type Point <- [x :: f64, y :: f64 <- 0.0]; let p :: Point <- [x <- 1.0];") == 0);
    CHECK(semaCodes("type Point <- [x :: f64, y :: f64]; let p :: Point <- [x <- 1.0];") == std::vector<std::string>{"S115"});
    CHECK(semaCodes("type Point <- [x :: f64, y :: f64]; let p :: Point <- [x <- 1.0, z <- 2.0];") == std::vector<std::string>{"S113"});
    CHECK(semaCodes("type Point <- [x :: f64, y :: f64]; let p :: Point <- [x <- 1.0, y <- 2.0]; let t :: [f64, f64] <- p;") == std::vector<std::string>{"S025"});
    // a field is written like a tuple's part, through a mutable binding
    CHECK(semaErrors("let r :: mut [a :: i64] <- [a <- 1]; r.a <- 2;") == 0);
    CHECK(semaCodes("let r :: [a :: i64] <- [a <- 1]; r.a <- 2;") == std::vector<std::string>{"S038"});
}

// checks construction, which makes a defined type from a pack, and record patterns, which take a record apart by its fields' names
TEST_CASE("Sema: construction and record patterns", "[sema]") {
    CHECK(symbolType("type Point <- [x :: f64, y :: f64 <- 0.0]; let p <- Point <- [x <- 1.0];", "p") == "Point");
    CHECK(symbolType("type Point <- [x :: f64, y :: f64]; let p <- Point <- [1.0, 2.0];", "p") == "Point");
    CHECK(semaCodes("let n <- 3; let p <- n <- [1];") == std::vector<std::string>{"S117"});
    CHECK(semaCodes("let p <- Nope <- [1];") == std::vector<std::string>{"S116"});
    CHECK(semaCodes("type NodeId <- i64u; let n <- NodeId <- [3];") == std::vector<std::string>{"S118"});
    CHECK(semaCodes("type Point <- [x :: f64, y :: f64]; let (p :: Point) -> f -> () { } let () -> g -> () { f(Point <- [1.0, 2.0]); }") == std::vector<std::string>{"S121"});
    CHECK(semaErrors("type Point <- [x :: f64, y :: f64]; let (p :: Point) -> f -> () { } let () -> g -> () { f((Point <- [1.0, 2.0])); }") == 0);
    // a record pattern names every field, in any order, or ends with ...
    CHECK(symbolType("type Point <- [x :: i64, y :: i64]; let [y -> b, x -> a] <- Point <- [1, 2];", "b") == "i64");
    CHECK(semaErrors("let r <- [a <- 1, b <- true]; let [b -> t, ...] <- r;") == 0);
    CHECK(semaCodes("type Point <- [x :: i64, y :: i64]; let [x -> a] <- Point <- [1, 2];") == std::vector<std::string>{"S119"});
    CHECK(semaCodes("let [a -> x, ...] <- [1, 2];") == std::vector<std::string>{"S104"});
    CHECK(semaCodes("let r <- [x <- 1, ...];") == std::vector<std::string>{"S120"});
    CHECK(semaCodes("let r <- [a <- 1]; let [a -> x, a -> y] <- r;") == std::vector<std::string>{"S111"});
    CHECK(semaCodes("let r <- [a <- 1]; let [b -> x, ...] <- r;") == std::vector<std::string>{"S113"});
    // a field's value is given with <-, since -> is a record pattern's
    CHECK(semaCodes("let r :: [a :: i64] <- [a -> 1];") == std::vector<std::string>{"S122"});
    // a record pattern covers the fields it names, and the ones it leaves out match anything
    CHECK(semaErrors("type Point <- [x :: i64, y :: i64]; let (p :: Point) -> f -> (r :: i64) { match (p) { [x -> 0, ...] -> { 0 -| } [x -> a, y -> b] -> { a + b -| } } -| }") == 0);
    CHECK(semaCodes("type Point <- [x :: i64, y :: i64]; let (p :: Point) -> f -> (r :: i64) { match (p) { [x -> 0, ...] -> { 0 -| } } -| }") == std::vector<std::string>{"S033"});
    CHECK(semaWarnings("type Point <- [x :: i64, y :: i64]; let (p :: Point) -> f -> (r :: i64) { match (p) { [x -> a, ...] -> { a -| } [y -> 0, x -> 0] -> { 0 -| } } -| }") == 1);
    CHECK(firstMessage("type Point <- [x :: bool, y :: i64]; let (p :: Point) -> f -> (r :: i64) { match (p) { [x -> true, ...] -> { 0 -| } } -| }") == "cherimoya requires a match on 'Point' to cover every value, please add an arm for '[x -> false, y -> _]'");
    // an arm with an error in its pattern leaves what the match misses unreported
    CHECK(semaCodes("type Point <- [x :: i64, y :: i64]; let (p :: Point) -> f -> (r :: i64) { match (p) { [x -> 0] -> { 0 -| } } -| }") == std::vector<std::string>{"S119"});
}

// checks sums, Maybe, choosing a variant, variant patterns and their coverage, enum ranges, loop values, and the habits other languages bring
TEST_CASE("Sema: sums and Maybe", "[sema]") {
    const std::string sums = "type Dir <- N | E | S | W; type Pole <- N | S; type Shape <- Circle[r :: f64] | Rect[w :: f64, h :: f64] | Dot; ";
    // Maybe takes one or two types, and Some one
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Maybe[i64, bool, i8]) { n -| }") == std::vector<std::string>{"S123"});
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Some[i64, bool]) { n -| }") == std::vector<std::string>{"S123"});
    // the expected type picks a variant two sums share, and nothing expected needs the sum's name
    CHECK(semaErrors(sums + "let d :: Dir <- N; let p :: Pole <- N; let q <- Dir.N;") == 0);
    CHECK(semaCodes(sums + "let d <- N;") == std::vector<std::string>{"S124"});
    CHECK(semaCodes(sums + "let d <- Dir.Q;") == std::vector<std::string>{"S113"});
    // None needs a Maybe expected, and a Some alone is a Some of what it holds
    CHECK(semaCodes("let m <- None;") == std::vector<std::string>{"S125"});
    CHECK(semaErrors("let m <- Some <- [5]; let n :: i64 <- m + 1;") == 0);
    // a variant that holds something is made from it, and one that holds nothing alone
    CHECK(semaCodes(sums + "let s :: Shape <- Circle;") == std::vector<std::string>{"S126"});
    CHECK(semaCodes(sums + "let s :: Shape <- Dot <- [1];") == std::vector<std::string>{"S127"});
    // a value flows into a Maybe as a Some, but a Maybe never flows out into its value
    CHECK(semaErrors("let m :: Maybe[i64] <- 5; let b <- m = 5; let c <- m = None;") == 0);
    CHECK(semaCodes("let m :: Maybe[i64] <- 5; let n :: i64 <- m;") == std::vector<std::string>{"S025"});
    // a match on a sum covers every variant, which the arm it asks for names
    CHECK(semaErrors(sums + "let (s :: Shape) -> f -> (r :: f64) { match (s) { Circle[r] -> { r -| } Rect[w -> a, ...] -> { a -| } Dot -> { 0.0 -| } } -| }") == 0);
    CHECK(firstMessage(sums + "let (s :: Shape) -> f -> (r :: f64) { match (s) { Circle[r] -> { r -| } Dot -> { 0.0 -| } } -| }") == "cherimoya requires a match on 'Shape' to cover every value, please add an arm for 'Rect[w -> _, h -> _]'");
    CHECK(firstMessage("let (m :: Maybe[Maybe[i64]]) -> f -> (r :: i64) { match (m) { Some[Some[n]] -> { n -| } None -> { 0 -| } } -| }") == "cherimoya requires a match on 'Maybe[Maybe[i64]]' to cover every value, please add an arm for 'Some[None]'");
    CHECK(firstMessage(sums + "let (d :: Dir) -> f -> (r :: i64) { match (d) { [N, ..., E] -> { 1 -| } } -| }") == "cherimoya requires a match on 'Dir' to cover every value, please add an arm for '[S, ...]'");
    // a bare None on a Maybe[T, E] holds an E, so it's matched as None[_]
    CHECK(semaCodes(sums + "let (m :: Maybe[i64, Dir]) -> f -> (r :: i64) { match (m) { Some[n] -> { n -| } None -> { 0 -| } } -| }") == std::vector<std::string>{"S126"});
    CHECK(semaErrors(sums + "let (m :: Maybe[i64, Dir]) -> f -> (r :: i64) { match (m) { Some[n] -> { n -| } None[N] -> { 1 -| } None[_] -> { 0 -| } } -| }") == 0);
    // a variant pattern of the wrong sum is reported, and covers nothing, so the arms after it aren't unreachable
    CHECK(semaCodes(sums + "let (s :: Shape) -> f -> (r :: f64) { match (s) { N -> { 0.0 -| } Dir.E -> { 0.0 -| } Square[q] -> { 0.0 -| } _ -> { 1.0 -| } } -| }") == std::vector<std::string>{"S032", "S032", "S032"});
    CHECK(semaCodes(sums + "let (s :: Shape) -> f -> (r :: f64) { match (s) { Dot[_] -> { 0.0 -| } _ -> { 1.0 -| } } -| }") == std::vector<std::string>{"S127"});
    // an enum ranges by its variants' order, and a shared variant is settled by the other end
    CHECK(semaErrors(sums + "let c :: mut <- 0; repeat (d) <- [N, ..., W] { c +<- 1; }") == 0);
    CHECK(semaCodes(sums + "let r <- [N, ..., S];") == std::vector<std::string>{"S124"});
    // a loop with a header gives a Maybe of what it yields
    CHECK(semaErrors("let v :: Maybe[i64] <- repeat (i) <- [0, ..., 3] { i -| };") == 0);
    // a Maybe[T, E] is matched, never discarded, while a Maybe[T] can be
    const std::string half = "let (n :: i64) -> half -> (r :: Maybe[i64, bool]) { n -| } let (n :: i64) -> plain -> (r :: Maybe[i64]) { n -| } ";
    CHECK(semaCodes(half + "_ <- half(1);") == std::vector<std::string>{"S128"});
    CHECK(semaCodes(half + "let _ <- half(1);") == std::vector<std::string>{"S128"});
    CHECK(semaCodes(half + "half(1);") == std::vector<std::string>{"S128"});
    CHECK(semaErrors(half + "_ <- plain(1);") == 0);
    // other languages' optional and result types, null, and variants called like functions
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Option[i64]) { n -| }") == std::vector<std::string>{"S129"});
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Result[i64, bool]) { n -| }") == std::vector<std::string>{"S129"});
    CHECK(semaCodes("let m :: Maybe[i64] <- null;") == std::vector<std::string>{"S129"});
    CHECK(semaCodes("let m :: Maybe[i64] <- Some(5);") == std::vector<std::string>{"S129"});
    CHECK(firstMessage("let m :: Maybe[i64, bool] <- Err(true);") == "cherimoya uses 'None <- [true]' for making a variant instead of 'Err(true)' as follows: None <- [true]");
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: option[i64]) { n -| }") == std::vector<std::string>{"S129"});
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Nullable[i64]) { n -| }") == std::vector<std::string>{"S129"});
    // a bare Option is one error, naming the types it takes
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Option) { n -| }") == std::vector<std::string>{"S129"});
    CHECK(firstMessage("let (n :: i64) -> f -> (r :: Result) { n -| }") == "cherimoya uses 'Maybe[T, E]' for a value or why there's none instead of 'Result' as follows: Maybe[T, E]");
    // angle brackets are fixed on their own, so the habit's message shows the brackets they'll be, nested ones too
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Result<i64, Option<bool>>) { n -| }") == std::vector<std::string>{"P066", "P066", "S129", "S129"});
    CHECK(firstMessage("let (n :: i64) -> f -> (r :: Option<i64>) { n -| }") == "cherimoya uses '[...]' for a type's arguments instead of '<...>' as follows: Option[i64]");
    // a literal or a range on a Maybe matches what its Some holds, through every Maybe around it, and covers only that
    CHECK(semaErrors("let (m :: Maybe[i64]) -> f -> (r :: i64) { match (m) { 0 -> { 0 -| } [1, ..., 9] -> { 1 -| } Some[n] -> { n -| } None -> { 0 -| } } -| }") == 0);
    CHECK(semaErrors("let (m :: Maybe[Maybe[i8]]) -> f -> (r :: i64) { match (m) { 5 -> { 5 -| } Some[None] -> { 1 -| } Some[_] -> { 2 -| } None -> { 0 -| } } -| }") == 0);
    CHECK(firstMessage("let (m :: Maybe[i64]) -> f -> (r :: i64) { match (m) { 0 -> { 0 -| } None -> { 1 -| } } -| }") == "cherimoya requires a match on 'Maybe[i64]' to cover every value, please add an arm for 'Some[_]'");
    CHECK(semaCodes("let (m :: Maybe[i64]) -> f -> (r :: i64) { match (m) { 'a' -> { 0 -| } _ -> { 1 -| } } -| }").front() == "S032");
    // a payload that owns memory moves out of a match, which takes the subject on that arm's path, and a let binds what it yields
    const std::string bags = "type Bag <- Full[arr[i64]] | Empty; let () -> make -> (b :: Bag) { Empty -| } ";
    CHECK(semaErrors(bags + "let () -> f -> (r :: i64) { let xs <- match (make()) { Full[ys] -> { ys -| } Empty -> { 0 -| f } }; xs[0] -| }") == 0);
    CHECK(semaErrors(bags + "let () -> f -> (r :: arr[i64]) { let b <- make(); match (b) { Full[ys] -> { ys -| } Empty -> { arr[i64]([0]) -| } } -| }") == 0);
    // the subject is moved in the arm that takes it, and only there
    CHECK(semaCodes(bags + "let () -> f -> (r :: arr[i64]) { let b <- make(); match (b) { Full[ys] -> { _ <- b; ys -| } Empty -> { arr[i64]([0]) -| } } -| }") == std::vector<std::string>{"S083"});
    CHECK(semaErrors(bags + "let () -> f -> (r :: arr[i64]) { let b <- make(); match (b) { Full[ys] -> { ys -| } Empty -> { _ <- b; arr[i64]([0]) -| } } -| }") == 0);
    // the subject has to be something a let could move
    CHECK(firstMessage(bags + "let (b :: Bag) -> f -> (r :: arr[i64]) { match (b) { Full[ys] -> { ys -| } Empty -> { arr[i64]([0]) -| } } -| }") == "cherimoya requires 'b' to be owned to move 'ys' out of it, please declare it 'scoped' to take it over");
    CHECK(firstMessage(bags + "let () -> f -> (r :: arr[i64]) { let bs <- [make(), make()]; match (bs[0]) { Full[ys] -> { ys -| } Empty -> { arr[i64]([0]) -| } } -| }") == "cherimoya doesn't support moving 'ys' out of an element yet, which take will do");
    CHECK(semaCodes(bags + "let () -> f -> (r :: arr[i64]) { let b :: mut <- make(); match (b) { Full[ys :: peek] -> { ys -| } Empty -> { arr[i64]([0]) -| } } -| }").front() == "N041");
    // a let's pattern that can fail points at the match that takes the value apart
    CHECK(firstMessage(sums + "let (s :: Shape) -> f -> (out :: f64) { let Circle[r] <- s; 0.0 -| }") == "cherimoya requires a binding's pattern to match every value, please match the value instead, like 'let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| f } };', since a binding's pattern is names, '_', and packs of them");
}
TEST_CASE("Sema: generic functions", "[sema]") {
    const std::string id = "let [T] (a :: unscoped T) -> id -> (r :: T) { a -| } ";
    const std::string none = "let [T] () -> none -> (m :: Maybe[T]) { None -| } ";
    // a body only does with T what every type allows, and T might own memory, so it moves and a borrowed one can't be given away
    CHECK(semaCodes("let [T] (a :: T, b :: T) -> less -> (r :: bool) { a < b -| }") == std::vector<std::string>{"S047"});
    CHECK(semaCodes("let [T] (a :: T) -> give -> (r :: T) { a -| }") == std::vector<std::string>{"S003"});
    CHECK(semaCodes("let [T] (a :: unscoped T) -> dup -> (p :: [T, T]) { [a, a] -| }") == std::vector<std::string>{"S083"});
    CHECK(semaCodes("let [T] () -> make -> (r :: T) { (T <- [1]) -| }") == std::vector<std::string>{"S116"});
    CHECK(semaErrors("let [T] (xs :: arr[T]) -> head -> (r :: peek T) { xs[0] -| } let [A, B] (a :: unscoped A, b :: unscoped B) -> pair -> (p :: [A, B]) { [a, b] -| }") == 0);
    // bounds and defaults come with protocols, and a parameter is named once, which is reported once
    CHECK(semaCodes("let [T :: Ord] (a :: unscoped T) -> keep -> (r :: T) { a -| }") == std::vector<std::string>{"N043"});
    CHECK(semaCodes("let [T <- i64] (a :: unscoped T) -> keep -> (r :: T) { a -| }") == std::vector<std::string>{"N043"});
    CHECK(semaCodes("let [T, T] (a :: unscoped T) -> keep -> (r :: T) { a -| }") == std::vector<std::string>{"S082"});
    // types come from the brackets, then the arguments, then the type expected, and one nothing decides is reported
    CHECK(semaErrors(id + "let x <- id(5); let y <- id[f64](1); let s <- id(arr[i64]([1])); let n :: i64 <- x + 1;") == 0);
    CHECK(semaErrors(none + "let m :: Maybe[i64] <- none(); let k <- none[bool]();") == 0);
    CHECK(semaCodes(none + "let m <- none();") == std::vector<std::string>{"S130"});
    CHECK(firstMessage(none + "let m <- none();") == "cherimoya requires 'T' to be known to call 'none', please write it, like 'none[i64]()', since nothing given to it or expected of it says what it is");
    CHECK(semaCodes("let [T] (a :: unscoped T, b :: unscoped T) -> both -> (p :: [T, T]) { [a, b] -| } let x <- both(1, true);") == std::vector<std::string>{"S025"});
    CHECK(semaCodes(id + "let x <- id[i64](true);") == std::vector<std::string>{"S025"});
    // what's between the brackets is at most the types the generic takes, and none for one that isn't generic
    CHECK(semaCodes(id + "let x <- id[i64, bool](1);") == std::vector<std::string>{"S131"});
    CHECK(semaCodes(id + "let x <- id[5](1);") == std::vector<std::string>{"S132"});
    CHECK(firstMessage("let (a :: i64) -> plain -> (r :: i64) { a -| } let x <- plain[i64](1);") == "cherimoya requires 'plain' to be given no types, please remove '[i64]', since it isn't generic");
    // an argument already reported decides nothing, so the types it leaves unknown aren't reported again
    CHECK(semaCodes(id + "let x <- id(Circle <- [1.0]);") == std::vector<std::string>{"S063", "S066"});
    // a generic that reports an error isn't copied, so its calls report nothing more
    CHECK(semaCodes("let [T] (a :: unscoped T) -> bad -> (r :: T) { a + 1 -| } let x <- bad(1); let y <- bad(arr[i64]([1]));") == std::vector<std::string>{"S047", "S084"});
    // a mode on a type parameter was checked for every type, so a copy for an i64 takes it
    CHECK(semaErrors("let [T] (a :: unscoped T) -> keep -> (r :: T) { let b :: unscoped T <- a; b -| } let x <- keep(5); let s <- keep(arr[i64]([1]));") == 0);
    CHECK(semaErrors("let [T] (m :: scoped Maybe[T], f :: scoped T) -> orElse -> (r :: T) { match (m) { Some[x] -> { x -| } None -> { f -| } } -| } let a <- orElse(None, 7); let b <- orElse(None, arr[i64]([1])); let n :: i8 <- orElse(3, 4);") == 0);
    // generics call generics, themselves, and ones nested in them, and a copy's view input is passed as its type is
    CHECK(semaErrors(id + "let [T] (a :: unscoped T) -> wrap -> (m :: Maybe[T]) { id(a) -| } let [T] (n :: i64, a :: unscoped T) -> keep -> (r :: T) { match (n = 0) { true -> { a -| keep } false -> { } } keep(n - 1, a) -| } let () -> f -> (r :: i64) { let [U] (u :: unscoped U) -> mine -> (r :: U) { id(u) -| } let w <- wrap(arr[i64]([1])); keep(2, mine(3)) -| }") == 0);
}
TEST_CASE("Sema: scoped inputs", "[sema]") {
    // a scoped input takes over what it's given, so it moves on some paths and is freed on the others, and its caller's argument moves in
    CHECK(semaErrors("let (xs :: scoped arr[i64], k :: bool) -> f -> (r :: arr[i64]) { match (k) { true -> { xs -| } false -> { arr[i64]([0]) -| } } -| }") == 0);
    CHECK(semaErrors("let (xs :: scoped arr[i64]) -> f -> (r :: i64) { 0 -| }") == 0);
    CHECK(semaCodes("let (xs :: scoped arr[i64]) -> f -> (r :: i64) { 0 -| } let () -> g -> (r :: i64) { let ys <- arr[i64]([1]); let k <- f(ys); ys[0] -| }") == std::vector<std::string>{"S083"});
    CHECK(semaCodes("let (xs :: unscoped arr[i64]) -> f -> (r :: i64) { 0 -| }") == std::vector<std::string>{"S084"});
    // only an input that owns memory can be scoped, since a binding already is and an output is its caller's
    CHECK(firstMessage("let () -> f -> () { let xs :: scoped arr[i64] <- arr[i64]([1]); }") == "cherimoya requires 'scoped' to be on an input, please remove it, since a binding is already freed at the end of its scope");
    CHECK(firstMessage("let () -> f -> (r :: scoped arr[i64]) { arr[i64]([1]) -| }") == "cherimoya requires 'scoped' to be on an input, please remove it, since an output is its caller's to free");
    CHECK(firstMessage("let (n :: scoped i64) -> f -> (r :: i64) { n -| }") == "cherimoya requires a scoped input to hold an array or a pointer, please remove 'scoped'");
}
TEST_CASE("Sema: comptime integers", "[sema]") {
    const std::string sum = "let [N :: i64u] (xs :: arr[N, i64]) -> sum -> (s :: i64) { let total :: mut <- 0; repeat (i) <- [0, ..., <N] { total +<- xs[i]; } total -| } ";
    const std::string shifted = "let [K :: i8] () -> shifted -> (r :: i8) { K * 2 -| } ";
    // a parameter whose bound is an integer type is a comptime integer, read as a value, where any other bound waits for protocols
    CHECK(semaErrors("let [T, N :: i64u] (a :: T) -> f -> (r :: i64u) { N -| }") == 0);
    CHECK(semaCodes("let [T :: Ord & Eq] (a :: unscoped T) -> h -> (r :: T) { a -| }") == std::vector<std::string>{"N043"});
    // an unsigned one sizes an array, which a constant index past its end isn't checked against until it runs
    CHECK(semaErrors("let [T, N :: i64u] (xs :: scoped arr[N, T]) -> f -> (r :: arr[N, T]) { xs -| }") == 0);
    CHECK(semaErrors("let [N :: i64u] (xs :: arr[N, i64]) -> f -> (r :: i64) { xs[5] -| } let x <- f([1]);") == 0);
    CHECK(semaCodes("let [K :: i64] (xs :: arr[K, bool]) -> g -> (r :: i64) { K -| }") == std::vector<std::string>{"S134"});
    CHECK(firstMessage("let [K :: i64] (xs :: arr[K, bool]) -> g -> (r :: i64) { K -| }") == "cherimoya requires 'K' to be unsigned to size an array, please declare it '[K :: i64u]', since a size below 0 means nothing");
    // it's worked out from an array's size, including another generic's, and a call that can't say it is the argument's mistake
    CHECK(semaErrors(sum + "let a <- sum([1, 2, 3]); let [M :: i64u] (ys :: arr[M, i64]) -> twice -> (s :: i64) { sum(ys) * 2 -| } let b <- twice([4, 5]);") == 0);
    CHECK(firstMessage(sum + "let a <- sum(true);") == "cherimoya expected a value of type 'arr[N, i64]', got 'bool' instead");
    CHECK(semaCodes("let [N :: i64u] () -> f -> (r :: i64u) { N -| } let x <- f();") == std::vector<std::string>{"S130"});
    // a made array of exactly N is sized by it, and one of any other length using N is on the heap in the generic and its copies alike
    CHECK(semaErrors("let [N :: i64u] (xs :: arr[N, i64]) -> f -> (r :: arr[N, i64]) { let ys <- arr[N, mut i64](0); ys -| } let y <- f([1, 2]);") == 0);
    CHECK(semaErrors("let [N :: i64u] (xs :: arr[N, i64]) -> f -> (r :: arr[i64]) { let ys <- arr[N + 1, mut i64](0); ys -| } let y <- f([1, 2]);") == 0);
    // between the brackets, it's a value of its type the program knows when it compiles
    CHECK(semaErrors(shifted + sum + "let k :: i8 <- 4; let a <- shifted[-3](); let b <- shifted[k](); let c <- sum[3]([1, 2, 3]);") == 0);
    CHECK(semaCodes(shifted + "let a <- shifted[300]();") == std::vector<std::string>{"S043"});
    CHECK(semaCodes("let [N :: i64u] () -> f -> (r :: i64u) { N -| } let x <- f[-1]();") == std::vector<std::string>{"S043"});
    CHECK(firstMessage(shifted + "let a <- shifted[i64]();") == "cherimoya expected a value for 'K' between the brackets of 'shifted[...]', got the type 'i64' instead");
    CHECK(semaCodes(shifted + "let () -> g -> (r :: i8) { let k :: mut i8 <- 1; shifted[k]() -| }") == std::vector<std::string>{"S135"});
    CHECK(semaCodes(sum + "let c <- sum[3]([1, 2]);") == std::vector<std::string>{"S025"});
}

TEST_CASE("Sema: generic types", "[sema]") {
    const std::string types = "type Pair[A, B] <- [first :: A, second :: B]; type List[T] <- Cons[T, ptr[List[T]]] | Nil; type E[T, U] <- L[T] | R[U]; type Vec[N :: i64u] <- arr[N, f64]; ";
    // a generic type is written with what it's given, a type for each type parameter and a value for each comptime integer
    CHECK(semaErrors(types + "let three :: i64u <- 3; let (p :: Pair[i64, bool], l :: List[i8], v :: Vec[3], w :: Vec[three]) -> f -> () {}") == 0);
    CHECK(firstMessage(types + "let (l :: List) -> f -> () {}") == "cherimoya requires 'List[T]' to be given its parameters, please write them, like 'List[i64]'");
    CHECK(semaCodes(types + "let (l :: List[i64, bool]) -> f -> () {}") == std::vector<std::string>{"S131"});
    CHECK(firstMessage(types + "let (l :: List[5]) -> f -> () {}") == "cherimoya expected a type for 'T' between the brackets of 'List[...]', got '5' instead");
    CHECK(firstMessage(types + "let (v :: Vec[i64]) -> f -> () {}") == "cherimoya expected a value for 'N' between the brackets of 'Vec[...]', got the type 'i64' instead");
    CHECK(semaCodes("type S <- A | B; let (s :: S[i64]) -> f -> () {}") == std::vector<std::string>{"S131"});
    // it holds itself only through a handle and only with its own parameters, and a refinement over them waits for bounds
    CHECK(firstMessage("type Loop[T] <- [x :: T, next :: Loop[T]];") == "cherimoya requires a type to hold itself only through a handle, please hold it as 'ptr[Loop[T]]' or 'arr[Loop[T]]', since 'Loop[T]' would never end");
    CHECK(semaCodes("type Nest[T] <- Leaf[T] | Deeper[ptr[Nest[arr[T]]]];") == std::vector<std::string>{"N040"});
    CHECK(semaCodes("type A[T] <- [x :: ptr[B[arr[T]]]]; type B[T] <- [y :: ptr[A[arr[T]]]]; let (a :: A[i64]) -> f -> () {}") == std::vector<std::string>{"N040"});
    CHECK(semaCodes("type Small[T] <- T {s : s < 10};") == std::vector<std::string>{"N040"});
    // its value's type is worked out from what it holds, or from what's expected of it
    CHECK(semaErrors(types + "let p <- Pair <- [first <- 4, second <- true]; let q :: Pair[i8, bool] <- Pair <- [first <- 4, second <- false]; let l <- Cons <- [1, ptr[List[i64]](Nil)]; let n :: List[bool] <- Nil; let e :: E[i64, bool] <- L <- [3];") == 0);
    CHECK(firstMessage(types + "let n <- Nil;") == "cherimoya requires 'T' to be known to make 'Nil', please say which 'List[T]' it is, like '(Nil :: List[i64])', since nothing it holds or is expected to be says what it is");
    CHECK(firstMessage(types + "let e <- L <- [3];") == "cherimoya requires 'U' to be known to make 'L <- [3]', please say which 'E[T, U]' it is, like '((L <- [3]) :: E[i64, i64])', since nothing it holds or is expected to be says what it is");
    CHECK(firstMessage(types + "let l <- Cons <- [1, ptr[List[bool]](Nil)];") == "cherimoya expected a value of type 'ptr[List[i64]]', got 'ptr[List[bool]]' instead");
    CHECK(semaCodes(types + "let e :: E[i64, bool] <- L <- [true];") == std::vector<std::string>{"S025"});
    // a generic function takes one apart argument by argument, and only a copy of the same generic fits
    CHECK(semaErrors(types + "let [A] (p :: Pair[A, i64]) -> second -> (r :: i64) { p.second -| } let p :: Pair[bool, i64] <- [first <- true, second <- 2]; let x <- second(p);") == 0);
    CHECK(semaErrors(types + "let [N :: i64u] (v :: Vec[N]) -> size -> (r :: i64u) { N -| } let v :: Vec[2] <- [1.0, 2.0]; let n <- size(v);") == 0);
    CHECK(firstMessage(types + "type Box[T] <- [v :: T]; let [A] (p :: Pair[A, i64]) -> second -> (r :: i64) { p.second -| } let b :: Box[i64] <- [v <- 1]; let x <- second(b);") == "cherimoya expected a value of type 'Pair[A, i64]', got 'Box[i64]' instead");
    // a T in it is an owning type, so a field of one doesn't move out of a borrow
    CHECK(semaCodes(types + "let [A, B] (p :: Pair[A, B]) -> second -> (r :: B) { p.second -| }") == std::vector<std::string>{"N033"});
}
