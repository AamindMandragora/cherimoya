#include <map>
#include <catch2/catch_test_macros.hpp>
#include "helpers.hpp"

// checks /src/main.moya with the files given, by their paths, and gives the codes it reports
static std::vector<std::string> moduleCodes(const std::string& main, std::map<std::string, std::string> files = {}, std::string* first = nullptr) {
    SourceManager manager;
    DiagnosticEngine engine(manager, nullptr);
    Program program;
    program.load(engine, "/src/main.moya", main, [&](const std::string& path) -> std::optional<std::string> {
        auto found = files.find(path);
        return found == files.end() ? std::nullopt : std::optional<std::string>(found->second);
    });
    Sema sema(engine);
    sema.check(program.units(), Role::Module);
    std::vector<std::string> codes;
    for (auto& diagnostic : engine.all()) {
        if (codes.empty() && first) *first = diagnostic.message;
        codes.push_back(std::string(diagnostic.code.id));
    }
    return codes;
}

using Codes = std::vector<std::string>;

TEST_CASE("Sema: imports and exports", "[sema]") {
    const std::string vec = "export [Vec[x, y], Temp, warm, size, +, Kind]; type Vec <- [x :: i64, y :: i64]; type Temp <- [deg :: i64, unit :: i64 <- 1]; type Kind <- Round | Flat; let size <- 3; let hidden <- 4; "
        "let (d :: i64) -> warm -> (t :: Temp) { [deg <- d] -| } let (a :: Vec, b :: Vec) -> + -> (r :: Vec) { [a.x + b.x, a.y] -| } let (a :: Vec, b :: Vec) -> - -> (r :: Vec) { a -| } let (a :: Vec, b :: Vec) -> cmp -> (o :: Order) { Same -| }";
    std::map<std::string, std::string> files{{"/src/geo/vec.moya", vec}};
    CHECK(moduleCodes("import [Vec, size, Kind, warm] <- geo.vec; let a :: Vec <- [1, 2]; let b <- a + a; let c <- a < b; let d <- a.x; let e :: arr[size, i64] <- [1, 2, 3]; let k :: Kind <- Flat; let t <- warm(2);", files).empty());
    // what isn't exported stays in its module, a type's fields too
    CHECK(moduleCodes("import [hidden] <- geo.vec; let x <- hidden + 1;", files) == Codes{"S154"});
    CHECK(moduleCodes("import [warm] <- geo.vec; let x <- warm(2).deg;", files) == Codes{"S154"});
    CHECK(moduleCodes("import [Temp] <- geo.vec; let x :: Temp <- [deg <- 2];", files) == Codes{"S154"});
    CHECK(moduleCodes("import [Temp] <- geo.vec; let x :: Temp <- [2, 3];", files) == Codes{"S154"});
    CHECK(moduleCodes("import [Vec] <- geo.vec; let a :: Vec <- [1, 2]; let b <- a - a;", files) == Codes{"S154"});
    std::string message;
    CHECK(moduleCodes("import [Vec] <- geo.none; let a :: Vec <- [1, 2];", files, &message) == Codes{"S153"});
    CHECK(message == "cherimoya requires a module to exist to import it, please create '/src/geo/none.moya' or name another");
    CHECK(moduleCodes("export [nothing];") == Codes{"S155"});
    CHECK(moduleCodes("let () -> f -> () { import [Vec] <- geo.vec; }", files) == Codes{"S157"});
    CHECK(moduleCodes("import [Vec[x]] <- geo.vec;", files) == Codes{"S158"});
    // a name of the module's own can't be an import's, but hides a variant that came with one
    CHECK(moduleCodes("import [Vec] <- geo.vec; type Vec <- i64;", files) == Codes{"S082"});
    CHECK(moduleCodes("import [Kind] <- geo.vec; let Flat <- 3; let x <- Flat + 1;", files).empty());
    // a function by the same name for other inputs overloads the imported one, and an import can be passed on
    CHECK(moduleCodes("import [warm] <- geo.vec; let (b :: bool) -> warm -> (t :: i64) { 1 -| } let x <- warm(true); let y <- warm(3);", files).empty());
    files["/src/all.moya"] = "import [Vec] <- geo.vec; export [Vec];";
    CHECK(moduleCodes("import [Vec] <- all; let a :: Vec <- [1, 2]; let x <- a.x;", files).empty());
}

TEST_CASE("Sema: which files modules are", "[sema]") {
    CHECK(moduleCodes("import [a] <- one; import [b] <- two; let x <- a + b;", {{"/src/one.moya", "import [b] <- two; export [a]; let a <- b;"}, {"/src/two.moya", "export [b]; let b <- 2;"}}).empty());
    CHECK(moduleCodes("import [a] <- one;", {{"/src/one.moya", "import [b] <- two; export [a]; let a <- 1;"}, {"/src/two.moya", "import [a] <- one; export [b]; let b <- 2;"}}) == Codes{"S156"});
    // a circle of any length is one, a module on its own included, and two modules needing the same one isn't
    CHECK(moduleCodes("import [a] <- one;", {{"/src/one.moya", "import [b] <- two; export [a]; let a <- 1;"}, {"/src/two.moya", "import [c] <- three; export [b]; let b <- 2;"}, {"/src/three.moya", "import [a] <- one; export [c]; let c <- 3;"}}) == Codes{"S156"});
    CHECK(moduleCodes("import [x] <- main; export [x]; let x <- 1;", {{"/src/main.moya", "import [x] <- main; export [x]; let x <- 1;"}}) == Codes{"S156"});
    CHECK(moduleCodes("import [a] <- one; import [b] <- two; let x <- a + b;", {{"/src/one.moya", "import [c] <- three; export [a]; let a <- c;"}, {"/src/two.moya", "import [c] <- three; export [b]; let b <- c;"}, {"/src/three.moya", "export [c]; let c <- 3;"}}).empty());
    // passing on a name that couldn't be imported is one error
    CHECK(moduleCodes("import [x, T] <- gone; export [x, T[y]];") == Codes{"S153"});
    // the nearest project file says where they're found from
    CHECK(moduleCodes("import [a] <- one;", {{"/cheri.toml", "name = \"p\"\nroot = \"lib\" # here\n"}, {"/lib/one.moya", "export [a]; let a <- 1;"}}).empty());
    CHECK(moduleCodes("import [isNan] <- std.float; let (x :: f64n) -> f -> (r :: bool) { isNan(x) -| }").empty());
    CHECK(moduleCodes("import [x] <- std.nothing;") == Codes{"S153"});
    CHECK(readProject("/p/cheri.toml", "root = src").problem == "/p/cheri.toml at line 1: cherimoya expected 'key = \"value\"', got 'root = src' instead");
    CHECK(readProject("/p/cheri.toml", "\nroot = \"src\"").root == std::filesystem::path("/p/src"));
}

TEST_CASE("Sema: generics across modules", "[sema]") {
    // a copy finds what its types have where it was asked for, through another module's generic too
    std::map<std::string, std::string> files{
        {"/src/shape.moya", "export [Shape, describe]; type Shape[T] <- [let (s :: T) -> area -> (a :: i64), let (s :: T) -> twice -> (a :: i64) { s.area() * 2 -| }]; let [S :: Shape] (s :: S) -> describe -> (r :: i64) { s.area() + area(s) + s.twice() -| }"},
        {"/src/total.moya", "import [Shape, describe] <- shape; export [total]; let [S :: Shape] (s :: S, n :: i64) -> total -> (r :: i64) { describe(s) * n -| }"},
    };
    CHECK(moduleCodes("import [total] <- total; type Sq <- [side :: i64]; let (s :: Sq) -> area -> (a :: i64) { s.side -| } let (s :: Sq) -> f -> (r :: i64) { total(s, 2) -| }", files).empty());
    CHECK(moduleCodes("import [total] <- total; type Sq <- [side :: i64]; let (s :: Sq) -> f -> (r :: i64) { total(s, 2) -| }", files) == Codes{"S148"});
    // a generic type keeps its fields in its module, which its own functions still use
    CHECK(moduleCodes("import [pile, height] <- pile; let () -> f -> (n :: i64) { height(pile(arr[i64]([1]))) -| }",
        {{"/src/pile.moya", "export [Pile, pile, height]; type Pile[T] <- [xs :: arr[T], n :: i64]; let [T] (xs :: unscoped arr[T]) -> pile -> (p :: Pile[T]) { [xs <- xs, n <- 4] -| } let [T] (p :: Pile[T]) -> height -> (n :: i64) { p.n -| }"}}).empty());
}

// checks what a drop is: one that borrows its value, in the type's own module, and that a value with one is never copied
TEST_CASE("Sema: drops", "[sema]") {
    CHECK(moduleCodes("type H <- [n :: i64]; let (h :: H) -> drop -> () { } let () -> f -> () { let h :: H <- [n <- 1]; let k <- h; }").empty());
    CHECK(moduleCodes("type H <- [n :: i64]; let (h :: H) -> drop -> () { } let (h :: H) -> f -> (k :: H) { h -| }") == Codes{"S003"});
    CHECK(moduleCodes("type H <- [n :: i64]; let (h :: H) -> drop -> () { } let hs <- arr[3, H]([n <- 1]);") == Codes{"S161"});
    CHECK(moduleCodes("type H <- [n :: i64]; let (h :: H) -> drop -> (n :: i64) { 0 -| }") == Codes{"S160"});
}
