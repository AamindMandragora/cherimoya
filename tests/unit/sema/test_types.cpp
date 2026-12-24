#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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
    // Maybe takes at most two types, and Some one
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Maybe[i64, bool, i8]) { n -| }") == std::vector<std::string>{"S123"});
    CHECK(semaCodes("let (n :: i64) -> f -> (r :: Some[i64, bool]) { n -| }") == std::vector<std::string>{"S123"});
    // either side of a Maybe can hold nothing, [], which is what it holds when it isn't written, so a bare Some is whether it worked, and Maybe alone is Some | None
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: Maybe[[], bool]) { match (n > 0) { true -> { (None <- [true]) -| f } false -> { } } Some -| }") == 0);
    CHECK(semaErrors("let (n :: i64) -> f -> (r :: Maybe) { match (n > 0) { true -> { None -| f } false -> { } } Some -| }") == 0);
    CHECK(firstMessage("let m :: Maybe[[], bool] <- 5;") == "cherimoya expected a value of type 'Maybe[[], bool]', got 'i64' instead");
    CHECK(semaCodes("let (m :: Maybe[[], bool]) -> f -> (r :: i64) { match (m) { Some[v] -> { 1 -| } None[_] -> { 0 -| } } -| }") == std::vector<std::string>{"S127"});
    // '_' ignores nothing too, so a generic's Some[_] fits a Maybe whose T is []
    CHECK(semaErrors("let [T] (m :: Maybe[T, bool]) -> isOk -> (r :: bool) { match (m) { Some[_] -> { true -| } None[_] -> { false -| } } -| } let m :: Maybe[[], bool] <- Some; let b <- isOk(m);") == 0);
    // and so does any variant whose type parameters are given only [], which is then made alone
    const std::string boxes = "type Box[T] <- Full[T] | Empty; let [T] (b :: Box[T]) -> has -> (r :: bool) { match (b) { Full[_] -> { true -| } Empty -> { false -| } } -| } ";
    CHECK(semaErrors(boxes + "let e :: Box[[]] <- Full; let b <- has(e); let n <- match (e) { Full -> { 1 -| } Empty -> { 0 -| } };") == 0);
    CHECK(semaCodes(boxes + "let e :: Box[[]] <- Full; let n <- match (e) { Full[v] -> { 1 -| } Empty -> { 0 -| } };") == std::vector<std::string>{"S127"});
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

TEST_CASE("Sema: a record whose fields all take their defaults", "[sema]") {
    CHECK(semaErrors("type P <- [v :: i64 <- 7]; let a :: P <- []; let b <- P <- [];") == 0);
    CHECK(semaErrors("type D[T :: Int] <- [v :: T <- 7]; let a :: D[i8] <- [];") == 0);
    CHECK(semaCodes("type P <- [v :: i64 <- 7, w :: i64]; let a :: P <- [];") == std::vector<std::string>{"S115"});
    CHECK(semaCodes("type D[T :: Int] <- [v :: T <- 7]; let a <- D <- [];") == std::vector<std::string>{"S130"});
}
