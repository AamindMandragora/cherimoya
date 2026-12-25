#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks functions: generics, refinements, wit obligations, operator names, externs, and nesting
TEST_CASE("Parser: functions", "[parser][decl]") {
    CHECK(stmtDump("let () -> start -> (code :: i64) { 0 -| }") == "(fn-decl start () -> (code:i64) (block (-| 0)))");
    CHECK(stmtDump("let (x :: i64) -> inc -> (r :: i64) { x + 1 -| }") == "(fn-decl inc (x:i64) -> (r:i64) (block (-| (+ x 1))))");
    CHECK(stmtDump("let (a :: i64, b :: i64 <- a + 1) -> f -> () { }") == "(fn-decl f (a:i64 b:i64<-(+ a 1)) -> () (block))");
    CHECK(stmtDump("let (a :: i64 {a >= 0}, b :: i64 {b > 0}) -> divmod -> (q :: i64, r :: i64 {0 <= r < b && a = q * b + r}) { [a / b, a % b] -| }")
        == "(fn-decl divmod (a:(refine i64 (chain a >= 0)) b:(refine i64 (chain b > 0))) -> (q:i64 r:(refine i64 (&& (chain 0 <= r < b) (= a (+ (* q b) r))))) (block (-| (pack (/ a b) (% a b)))))");
    CHECK(stmtDump("let [T :: Ordered] (a :: T, b :: T) -> max -> (m :: T) { }") == "(fn-decl max [T::Ordered] (a:T b:T) -> (m:T) (block))");
    CHECK(stmtDump("let [T, A :: Allocator & Default <- Global] () -> list_new -> (l :: List[T, A]) { }")
        == "(fn-decl list_new [T A::Allocator&Default<-Global] () -> (l:(List T A)) (block))");
    CHECK(stmtDump("let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }")
        == "(fn-decl + (a:Vec2 b:Vec2) -> (r:Vec2) (block (-| (pack (+ (. a x) (. b x)) (+ (. a y) (. b y))))))");
    CHECK(stmtDump("let (a :: Vec2) -> - -> (r :: Vec2) { [-a.x, -a.y] -| }") == "(fn-decl - (a:Vec2) -> (r:Vec2) (block (-| (pack (pre:- (. a x)) (pre:- (. a y))))))");
    CHECK(stmtDump("let (a :: Vec2, b :: Vec2) -> <+> -> (r :: Vec2) { a + b -| }") == "(fn-decl <+> (a:Vec2 b:Vec2) -> (r:Vec2) (block (-| (+ a b))))");
    CHECK(stmtDump("let (a :: T, b :: T) -> == -> (r :: bool) { }") == "(fn-decl == (a:T b:T) -> (r:bool) (block))");
    // never in place of the outputs, after any effects, and a reserved word
    CHECK(stmtDump("let (code :: i64) -> exit -> io never { }") == "(fn-decl exit (code:i64) -> never (block))");
    CHECK(stmtDump("let (code :: i64) -> exit -> never;") == "(fn-decl exit (code:i64) -> never no-body)");
    CHECK(stmtDump("let (g :: peek mut Graph) -> grow -> () wit {node_count(g) >= node_count(old g)} { }")
        == "(fn-decl grow (g:(peek (mut@value Graph))) -> () (wit (chain (call node_count g) >= (call node_count (old g)))) (block))");
    CHECK(stmtDump("let (fd :: i32, buf :: peek arr[ascii], n :: i64u) -> write -> (r :: i64);") == "(fn-decl write (fd:i32 buf:(peek (arr ascii)) n:i64u) -> (r:i64) no-body)");
    CHECK(stmtDump("let (s :: peek Shape) -> area -> (a :: f64) { let (r :: f64) -> sq -> (o :: f64) { r * r -| } 0.0 -| }")
        == "(fn-decl area (s:(peek Shape)) -> (a:f64) (block (fn-decl sq (r:f64) -> (o:f64) (block (-| (* r r)))) (-| 0.0)))");
    CHECK(stmtErrors("let (a :: i64) -> f -> (r :: i64) { a -| }") == 0);
    CHECK(stmtErrors("let (a :: i64) -> 5 -> (r :: i64) { }") == 1);
    CHECK(stmtErrors("let (a :: i64) -> && -> (r :: i64) { }") == 1);
    CHECK(stmtErrors("let (a :: i64) -> f -> r :: i64 { }") > 0);
}

// checks every form of type definition
TEST_CASE("Parser: type definitions", "[parser][decl]") {
    CHECK(stmtDump("type NodeId <- i64u;") == "(type NodeId newtype i64u)");
    CHECK(stmtDump("type Wrapper <- Foo[i64];") == "(type Wrapper newtype (Foo i64))");
    CHECK(stmtDump("type Percent <- i64 {p : 0 <= p <= 100};") == "(type Percent refinement (refine i64 p : (chain 0 <= p <= 100)))");
    CHECK(stmtDump("type Point <- [x :: f64, y :: f64];") == "(type Point product (record x:f64 y:f64))");
    CHECK(stmtDump("type Pos <- [x :: f64, y :: f64] {p : p.x >= 0.0};") == "(type Pos product (refine (record x:f64 y:f64) p : (chain (. p x) >= 0.0)))");
    CHECK(stmtDump("type Shape <- Circle[f64] | Rect[f64, f64];") == "(type Shape sum (Circle f64) (Rect f64 f64))");
    CHECK(stmtDump("type Dir <- N | E | S | W;") == "(type Dir enum N E S W)");
    CHECK(stmtDump("type Shape <- Circle[r :: f64] | Rect[w :: f64, h :: f64] | Dot;") == "(type Shape sum (Circle r:f64) (Rect w:f64 h:f64) Dot)");
    CHECK(stmtDump("type Wrapper <- Foo[i64];") == "(type Wrapper newtype (Foo i64))");
    CHECK(stmtDump("type Maybe[T] <- Some[T] | None;") == "(type Maybe [T] sum (Some T) None)");
    CHECK(stmtDump("type Ordered[T] <- [ let (a :: peek T, b :: peek T) -> cmp -> (r :: i64) ];")
        == "(type Ordered [T] protocol (fn-decl cmp (a:(peek T) b:(peek T)) -> (r:i64) no-body))");
    CHECK(stmtDump("type Num[T] <- [ let (a :: T, b :: T) -> + -> (r :: T), let (a :: T) -> - -> (r :: T) ];")
        == "(type Num [T] protocol (fn-decl + (a:T b:T) -> (r:T) no-body) (fn-decl - (a:T) -> (r:T) no-body))");
    CHECK(stmtDump("type Spaceship[T] <- [ let (a :: peek T, b :: peek T) -> <=> -> (r :: i64) ];")
        == "(type Spaceship [T] protocol (fn-decl <=> (a:(peek T) b:(peek T)) -> (r:i64) no-body))");
    CHECK(stmtDump("type List[T, A :: Allocator <- Global] <- [data :: arr[A, mut T], count :: i64u] {l : l.count <= l.data.len() && written(l.data) == [0, ..., <l.count]};")
        == "(type List [T A::Allocator<-Global] product (refine (record data:(arr [A] (mut@elems T)) count:i64u) l : "
           "(&& (chain (. l count) <= (call (. (. l data) len))) (== (call written (. l data)) (range 0 ... <(. l count))))))");
    CHECK(stmtDump("type Map[K :: Ordered, V] <- [keys :: arr[K], vals :: arr[V]];") == "(type Map [K::Ordered V] product (record keys:(arr K) vals:(arr V)))");
    CHECK(stmtErrors("type Bad <- Foo | std.Bar;") == 1);
    CHECK(stmtErrors("type Bad <- Foo | Bar[3];") == 1);
    CHECK(stmtErrors("type Bad <- i64") == 1);
}

// checks export and import lists, including field exports
TEST_CASE("Parser: modules", "[parser][decl]") {
    CHECK(stmtDump("export [List, list_new, push, Result[dist, prev]];") == "(export List list_new push (Result dist prev))");
    CHECK(stmtDump("export [Vec2, <+>, +];") == "(export Vec2 <+> +)");
    CHECK(stmtDump("import [List, push, len] <- list;") == "(import List push len <- list)");
    CHECK(stmtDump("import [Allocator] <- std.mem;") == "(import Allocator <- std.mem)");
    CHECK(stmtDump("import [Raw] <- std.unsafe;") == "(import Raw <- std.unsafe)");
    CHECK(stmtErrors("import [List] <- ;") > 0);
    CHECK(stmtErrors("export [1];") == 1);
}

// checks attributes, file-level tiers, and tier regions
TEST_CASE("Parser: attributes", "[parser][decl]") {
    CHECK(stmtDump("@tier(strict);") == "(@tier strict)");
    CHECK(stmtDump("@tier(strict) { x <- 1; }") == "(@tier strict (expr (block (<- x 1))))");
    CHECK(stmtDump("@extern(\"c\") let (fd :: i32) -> close -> (r :: i32);") == "(@extern \"c\" (fn-decl close (fd:i32) -> (r:i32) no-body))");
    CHECK(stmtDump("@global_allocator let heap <- Bump();") == "(@global_allocator (let heap <- (call Bump)))");
    CHECK(stmtDump("@a @b let x <- 1;") == "(@a (@b (let x <- 1)))");
    CHECK(stmtErrors("@ let x <- 1;") == 1);
}

// checks that a reference program using most of the language parses as a whole program
TEST_CASE("Parser: a reference program", "[parser][decl]") {
    const char* src =
        "type Percent <- i64 {p : 0 <= p <= 100};\n"
        "type Shape   <- Circle[f64] | Rect[f64, f64];\n"
        "type Vec2    <- [x :: f64, y :: f64];\n"
        "let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }\n"
        "let (a :: Vec2, b :: Vec2) -> <+> -> (r :: Vec2) { a + b -| }\n"
        "let (n :: i64) -> clamp -> (p :: Percent) {\n"
        "    match (n) {\n"
        "        [..., <0]     -> { 0 -| }\n"
        "        [0, ..., 100] -> { n -| }        # Z3 proves 0 <= n <= 100: no cast needed\n"
        "        [>100, ...]   -> { 100 -| }\n"
        "    } -|\n"
        "}\n"
        "let (s :: peek Shape) -> area -> (a :: f64) {\n"
        "    match (s) {\n"
        "        Circle[r]  -> { 3.14159 * r * r -| }\n"
        "        Rect[w, h] -> { w * h -| }\n"
        "    } -|\n"
        "}\n"
        "let (a :: i64 {a >= 0}, b :: i64 {b > 0})\n"
        "    -> divmod\n"
        "    -> (q :: i64, r :: i64 {0 <= r < b && a = q * b + r}) {\n"
        "    [a / b, a % b] -|\n"
        "}\n"
        "let (x :: bool, y :: bool) -> describe -> (code :: i64) {\n"
        "    match ([x, y]) {\n"
        "        [true,  true ] -> { 3 -| }\n"
        "        [true,  false] -> { 2 -| }\n"
        "        [false, _    ] -> { 0 -| }\n"
        "    } -|\n"
        "}\n"
        "let (x :: i64) -> inc -> (r :: i64) { x + 1 -| }\n"
        "let (x :: i64) -> double -> (r :: i64) { x * 2 -| }\n"
        "let (acc :: [f64, f64, f64], x :: f64) -> moments -> (r :: [f64, f64, f64]) {\n"
        "    [acc[0] + 1.0, acc[1] + x, acc[2] + x * x] -|\n"
        "}\n";
    CHECK(stmtErrors(src) == 0);
    auto dump = programDump(src);
    CHECK(std::count(dump.begin(), dump.end(), '\n') == 11);
    CHECK(dump.find("(fn-decl moments (acc:(tuple f64 f64 f64) x:f64) -> (r:(tuple f64 f64 f64))") != std::string::npos);
}

// checks a file with a tier, exports, imports, and an extern
TEST_CASE("Parser: a module header", "[parser][decl]") {
    const char* src =
        "@tier(strict);\n"
        "export [List, list_new, push, Result[dist, prev]];\n"
        "import [Allocator] <- std.mem;\n"
        "import [Raw] <- std.unsafe;\n"
        "@extern(\"c\") let (fd :: i32, buf :: peek arr[ascii], n :: i64u) -> write -> (r :: i64);\n"
        "let LIMIT <- 4096;\n"
        "wit {Vec2 :: Ordered};\n";
    CHECK(stmtErrors(src) == 0);
    CHECK(programDump(src) ==
        "(@tier strict)\n"
        "(export List list_new push (Result dist prev))\n"
        "(import Allocator <- std.mem)\n"
        "(import Raw <- std.unsafe)\n"
        "(@extern \"c\" (fn-decl write (fd:i32 buf:(peek (arr ascii)) n:i64u) -> (r:i64) no-body))\n"
        "(let LIMIT <- 4096)\n"
        "(wit Vec2 :: Ordered)");
}
