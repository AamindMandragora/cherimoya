#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

TEST_CASE("Sema: operator definitions", "[sema]") {
    const std::string vec = "type V <- [x :: f64]; type B <- [xs :: arr[i64]]; ";
    // a definition takes what the operator goes between or before, and a use on those types calls it
    CHECK(semaErrors(vec + "let (a :: V, b :: V) -> + -> (r :: V) { [x <- a.x + b.x] -| } let (a :: V) -> - -> (r :: V) { a -| } let (a :: V, k :: f64) -> * -> (r :: V) { a -| } let (v :: V) -> f -> (r :: V) { -(v + v * 2.0) -| }") == 0);
    CHECK(firstMessage(vec + "let (a :: V) -> + -> (r :: V) { a -| }") == "cherimoya requires a definition of '+' to take 2 inputs, please change its inputs, since it goes between two values");
    CHECK(firstMessage(vec + "let (a :: V, b :: V) -> ! -> (r :: V) { a -| }") == "cherimoya requires a definition of '!' to take 1 input, please change its inputs, since it goes before a value");
    CHECK(semaCodes(vec + "let () -> - -> (r :: V) { [x <- 1.0] -| }") == std::vector<std::string>{"S136"});
    // it's for types the operator doesn't already work on, once for each, and yields a value
    CHECK(firstMessage("let (a :: i64, b :: i64) -> + -> (r :: i64) { a -| }") == "cherimoya requires a definition of '+' to be for types it doesn't already work on, please define it for a type of your own, since it's built in for 'i64' and 'i64'");
    CHECK(semaCodes(vec + "let (a :: V, b :: V) -> + -> (r :: V) { a -| } let (c :: V, d :: V) -> + -> (r :: V) { c -| }") == std::vector<std::string>{"S139"});
    CHECK(semaCodes(vec + "let (a :: V, b :: V) -> + -> () { }") == std::vector<std::string>{"S140"});
    // an extra operator means only what's defined, for any types
    CHECK(semaErrors("let (a :: i64, b :: i64) -> <+> -> (r :: i64) { a -| } let x <- 1 <+> 2;") == 0);
    CHECK(firstMessage("let x <- 1 <+> 2;") == "cherimoya requires '<+>' to be defined for 'i64' and 'i64' to use it, please define it, like 'let (a :: i64, b :: i64) -> <+> -> (r :: i64) { ... }'");
    CHECK(semaCodes("let () -> f -> () { let x :: mut <- 1; x <+><- 2; }") == std::vector<std::string>{"S138"});
    // an operator not defined for a type still asks for what it's built in for
    CHECK(semaCodes(vec + "let (a :: V, b :: V) -> - -> (r :: V) { a -| } let (v :: V) -> f -> (r :: V) { v + v -| }") == std::vector<std::string>{"S047"});
    // a compound assignment calls the definition, on a type that owns memory too, which it has to own to replace
    CHECK(semaErrors(vec + "let (a :: V, b :: V) -> + -> (r :: V) { a -| } let (v :: V) -> f -> () { let w :: mut <- v; w +<- v; }") == 0);
    CHECK(semaErrors(vec + "let (a :: B, b :: B) -> + -> (r :: B) { [xs <- arr[i64]([1])] -| } let () -> g -> () { let b :: mut B <- [xs <- arr[i64]([2])]; b +<- b; }") == 0);
    CHECK(semaCodes(vec + "let (a :: B, b :: B) -> + -> (r :: B) { [xs <- arr[i64]([1])] -| } let () -> g -> () { let b :: mut B <- [xs <- arr[i64]([2])]; let v :: peek <- b.xs; b +<- b; _ <- v[0]; }") == std::vector<std::string>{"S086"});
    CHECK(semaCodes(vec + "let (a :: B, b :: B) -> + -> (r :: B) { [xs <- arr[i64]([1])] -| } let (b :: unscoped B) -> eat -> (r :: B) { b -| } let () -> g -> () { let b :: mut B <- [xs <- arr[i64]([2])]; _ <- eat(b); b +<- [xs <- arr[i64]([2])]; }") == std::vector<std::string>{"S083"});
    CHECK(semaErrors(vec + "let [T] (a :: V, b :: arr[T]) -> + -> (r :: i64u) { b.len() -| }") == 0);
    // its operands are passed like any call's, so one an unscoped input takes over moves
    CHECK(semaCodes(vec + "let (a :: unscoped B, b :: B) -> + -> (r :: B) { a -| } let () -> g -> () { let b :: B <- [xs <- arr[i64]([2])]; let c :: B <- [xs <- arr[i64]([3])]; let d <- b + c; let e <- b + c; }") == std::vector<std::string>{"S083"});
}

TEST_CASE("Sema: Ordered and Order", "[sema]") {
    const std::string types = "type P <- [x :: i64, y :: i64]; type E <- A | B; type H <- [p :: ptr[i64]]; type N <- [x :: f64n]; ";
    // Order is the prelude's, whose variants a program names alone, and a program's own Order shadows it
    CHECK(semaErrors("let o :: Order <- Less; let n <- match (o) { Less -> { 0 -| } Same -> { 1 -| } More -> { 2 -| } };") == 0);
    CHECK(semaErrors("type Order <- Up | Down; let o :: Order <- Up;") == 0);
    // records, tuples, enums, sums, arrays, and bools are ordered by what they're made of, and cmp gives an Order, as a function or a method
    CHECK(semaErrors(types + "let (a :: P, b :: P) -> f -> (r :: bool) { a < b && A < B && [1, true] <= [1, false] && true > false -| }") == 0);
    CHECK(semaErrors(types + "let (a :: P, b :: P) -> f -> (o :: Order) { cmp(a, b) -| } let (a :: P, b :: P) -> g -> (o :: Order) { a.cmp(b) -| } let (a :: P, b :: P) -> h -> (o :: Order) { a |> .cmp(b) -| }") == 0);
    CHECK(symbolType("let o <- cmp(1, 2);", "o") == "Order");
    // what holds a ptr has no order, while a NaN-carrying float has the total order, and so does what holds one
    CHECK(firstMessage(types + "let (a :: H, b :: H) -> f -> (r :: bool) { a < b -| }") == "cherimoya requires 'H' to be ordered to compare it with '<', please write a cmp for it, or a partialCmp if only some of its values compare, like 'let (a :: H, b :: H) -> cmp -> (o :: Order) { ... }', since it holds a 'ptr[i64]', which has no order");
    CHECK(semaCodes(types + "let (a :: H, b :: H) -> f -> (o :: Order) { cmp(a, b) -| }") == std::vector<std::string>{"S142"});
    CHECK(semaErrors(types + "let (a :: N, b :: N) -> f -> (o :: Order) { cmp(a, b) -| } let (a :: N, b :: N) -> g -> (r :: bool) { a < b -| } let (a :: f64n, b :: f64n) -> h -> (o :: Order) { a.cmp(b) -| }") == 0);
    CHECK(semaWarnings(types + "let (a :: N, b :: N) -> f -> (r :: bool) { a < b -| }") == 0);
    // a cmp a program writes takes two of one type and yields an Order, isn't for a built-in order, is written once, and orders what holds it too, while one that doesn't take two of one type is a function like any other
    CHECK(semaErrors(types + "type Held <- [h :: H, n :: i64]; let (a :: H, b :: H) -> cmp -> (o :: Order) { Same -| } let (a :: Held, b :: Held) -> f -> (r :: bool) { a.h < b.h && a < b -| }") == 0);
    CHECK(semaCodes(types + "let (a :: P, b :: P) -> cmp -> (o :: i64) { 0 -| }") == std::vector<std::string>{"S143"});
    CHECK(semaErrors(types + "let (a :: P, b :: i64) -> cmp -> (o :: i64) { b -| } let (n :: i64) -> cmp -> (o :: i64) { n -| } let x <- cmp(1) + cmp([x <- 1, y <- 2], 3); let o :: Order <- cmp(1, 2);") == 0);
    CHECK(semaCodes("let (a :: i64, b :: i64) -> cmp -> (o :: Order) { Less -| }") == std::vector<std::string>{"S137"});
    CHECK(semaCodes(types + "let (a :: P, b :: P) -> cmp -> (o :: Order) { Less -| } let (c :: P, d :: P) -> cmp -> (o :: Order) { More -| }") == std::vector<std::string>{"S139"});
    // cmp compares two values of one type, and a type parameter is ordered by a bound
    CHECK(semaCodes(types + "let (a :: P) -> f -> (o :: Order) { cmp(a, 1) -| }") == std::vector<std::string>{"S049"});
    CHECK(semaCodes("let [T] (a :: T, b :: T) -> less -> (r :: bool) { a < b -| }") == std::vector<std::string>{"S142"});
}

TEST_CASE("Sema: Equatable", "[sema]") {
    const std::string name = "type Name <- [text :: arr[ascii], key :: i64]; ";
    // == can be written for a type of a program's own, which takes two of it and says whether they're equal
    CHECK(semaErrors(name + "let (a :: Name, b :: Name) -> == -> (r :: bool) { a.key = b.key -| } let (a :: Name, b :: Name) -> f -> (r :: bool) { a == b && a !== b -| }") == 0);
    CHECK(semaCodes(name + "let (a :: Name, k :: i64) -> == -> (r :: bool) { true -| }") == std::vector<std::string>{"S144"});
    CHECK(semaCodes(name + "let (a :: Name, b :: Name) -> == -> (r :: i64) { 0 -| }") == std::vector<std::string>{"S144"});
    CHECK(firstMessage("let (a :: i64, b :: i64) -> == -> (r :: bool) { true -| }") == "cherimoya requires a definition of '==' to be for a type of your own, please define it for one, since it's built in for 'i64'");
}

TEST_CASE("Sema: declaring and following protocols", "[sema]") {
    const std::string shapes = "type Shape[T] <- [let (s :: T) -> area -> (a :: f64), let (s :: T) -> sides -> (n :: i64)]; type C <- [r :: f64]; let (c :: C) -> area -> (a :: f64) { c.r -| } ";
    // a type follows a protocol by having a function for each of its signatures, where what's missing is written out for it
    CHECK(semaErrors(shapes + "let (c :: C) -> sides -> (n :: i64) { 0 -| } wit {C :: Shape};") == 0);
    CHECK(firstMessage(shapes + "wit {C :: Shape};") == "cherimoya requires 'C' to follow 'Shape', please define 'sides' for it, like 'let (s :: C) -> sides -> (n :: i64) { ... }'");
    // each input is taken the same way, and a protocol's other type parameters are given in its brackets
    CHECK(semaCodes("type Bump[T] <- [let (s :: peek mut T) -> bump -> ()]; type C <- [r :: f64]; let (c :: peek C) -> bump -> () { } wit {C :: Bump};") == std::vector<std::string>{"S148"});
    CHECK(semaErrors("type Holds[T, E] <- [let (h :: T) -> first -> (e :: E)]; let (a :: arr[i64]) -> first -> (e :: i64) { 0 -| } wit {arr[i64] :: Holds[i64]};") == 0);
    // a protocol takes its type first, what follows :: in a wit is one, one isn't a type yet, and a type parameter follows what it's bounded by
    CHECK(semaCodes("type Shows <- [let (a :: i64) -> show -> (r :: i64)];") == std::vector<std::string>{"S147"});
    CHECK(semaCodes("type C <- [r :: f64]; wit {C :: C};") == std::vector<std::string>{"S149"});
    CHECK(semaCodes(shapes + "let (s :: Shape) -> f -> () { }") == std::vector<std::string>{"N044"});
    CHECK(semaCodes(shapes + "let [T] (s :: T) -> f -> () { wit {T :: Shape}; }") == std::vector<std::string>{"S148"});
    CHECK(semaErrors(shapes + "let [T :: Shape] (s :: T) -> f -> () { wit {T :: Shape}; }") == 0);
    // the prelude's Equatable holds for every value, and its Ordered for every type whose values all compare, NaN-carrying floats too
    const std::string types = "type P <- [x :: i64, y :: i64]; type N <- [x :: f64n]; type H <- [p :: ptr[i64]]; ";
    CHECK(semaErrors(types + "wit {P :: Equatable}; wit {N :: Equatable}; wit {H :: Equatable}; wit {P :: Ordered}; wit {i64 :: Ordered}; wit {arr[i64] :: Ordered}; wit {f64 :: Ordered}; wit {N :: Ordered}; wit {f64n :: Ordered};") == 0);
    CHECK(semaCodes(types + "wit {H :: Ordered};") == std::vector<std::string>{"S148"});
    CHECK(semaErrors(types + "let (a :: H, b :: H) -> cmp -> (o :: Order) { Same -| } wit {H :: Ordered};") == 0);
}

TEST_CASE("Sema: defaults and methods", "[sema]") {
    const std::string same = "type Same[T] <- [let (a :: T, b :: T) -> same -> (r :: bool), let (a :: T, b :: T) -> differs -> (r :: bool) { !a.same(b) -| }]; type C <- [r :: f64]; type R <- [w :: f64]; let (a :: C, b :: C) -> same -> (r :: bool) { true -| } ";
    // a default is a function every type following the protocol has, unless it defines its own, and calls the protocol's members on its type
    CHECK(semaErrors(same + "let (c :: C) -> f -> (b :: bool) { differs(c, c) && (c |> differs(c)) -| } wit {C :: Same};") == 0);
    CHECK(semaErrors(same + "let (a :: R, b :: R) -> same -> (r :: bool) { true -| } let (a :: R, b :: R) -> differs -> (r :: bool) { false -| } let (r :: R) -> f -> (b :: bool) { differs(r, r) -| }") == 0);
    CHECK(firstMessage(same + "let (r :: R) -> f -> (b :: bool) { differs(r, r) -| }") == "cherimoya requires 'R' to follow 'Same', please define 'same' for it, like 'let (a :: R, b :: R) -> same -> (r :: bool) { ... }'");
    // a default is checked once, where the protocol's members are what its type has, and an operator's waits
    CHECK(semaCodes("type Bad[T] <- [let (a :: T) -> g -> (r :: i64) { a + 1 -| }];") == std::vector<std::string>{"S148"});
    CHECK(semaErrors("type Joins[T] <- [let (a :: T, b :: T) -> + -> (r :: T), let (a :: T) -> twice -> (r :: T) { a + a -| }];") == 0);
    // a protocol's members are methods of the types following it, as x.m(y) or x |> .m(y), and a function that isn't one is called as a function
    CHECK(semaErrors(same + "let (c :: C) -> f -> (b :: bool) { c.same(c) && c.differs(c) && (c |> .differs(c)) -| }") == 0);
    CHECK(semaCodes(same + "let (r :: R) -> f -> (b :: bool) { r.differs(r) -| }") == std::vector<std::string>{"S069"});
    CHECK(firstMessage("type C <- [r :: f64]; let (c :: C) -> area -> (a :: f64) { 1.0 -| } let (c :: C) -> f -> (a :: f64) { c.area() -| }") == "cherimoya requires a method to come from a protocol its type follows, please call 'area' as a function, like 'area(c)', since 'C' follows none with it");
}

TEST_CASE("Sema: partial orders", "[sema]") {
    const std::string spans = "type Span <- [lo :: i64, hi :: i64]; let (a :: Span, b :: Span) -> partialCmp -> (o :: Maybe[Order]) { None -| } type T <- [s :: Span]; ";
    // a partialCmp orders a type partly, which < asks, and partialCmp gives a Maybe[Order], for every type ordered even partly
    CHECK(semaErrors(spans + "let (a :: Span, b :: Span) -> f -> (r :: bool) { a < b && a >= b -| } let (a :: T, b :: T) -> g -> (r :: bool) { a <= b -| }") == 0);
    CHECK(symbolType("let o <- partialCmp(1, 2);", "o") == "Maybe[Order]");
    CHECK(semaErrors(spans + "let (a :: T, b :: T) -> f -> (o :: Maybe[Order]) { a.partialCmp(b) -| } let (a :: i64, b :: i64) -> g -> (o :: Maybe[Order]) { a |> .partialCmp(b) -| }") == 0);
    // it leaves the type, and what holds it, with no cmp, unless one is written
    CHECK(firstMessage(spans + "let (a :: T, b :: T) -> f -> (o :: Order) { cmp(a, b) -| }") == "cherimoya requires 'T' to be ordered to compare it with cmp, please write a cmp for it, like 'let (a :: T, b :: T) -> cmp -> (o :: Order) { ... }', since it holds a 'Span', whose partialCmp orders it only partly, so two of them may not compare");
    CHECK(semaErrors(spans + "let (a :: Span, b :: Span) -> cmp -> (o :: Order) { Same -| } let (a :: T, b :: T) -> f -> (o :: Order) { cmp(a, b) -| }") == 0);
    // every ordered type is partially ordered, and one with only a partialCmp isn't ordered
    CHECK(semaErrors(spans + "wit {Span :: PartiallyOrdered}; wit {T :: PartiallyOrdered}; wit {i64 :: PartiallyOrdered}; wit {f64n :: PartiallyOrdered};") == 0);
    CHECK(semaCodes(spans + "wit {Span :: Ordered}; wit {T :: Ordered};") == std::vector<std::string>{"S148", "S148"});
    // a partialCmp takes two values of one type and yields a Maybe[Order], for a type of the program's own
    CHECK(semaCodes("type Q <- [n :: i64]; let (a :: Q, b :: Q) -> partialCmp -> (o :: Order) { Same -| }") == std::vector<std::string>{"S150"});
    CHECK(semaCodes("let (a :: f64n, b :: f64n) -> partialCmp -> (o :: Maybe[Order]) { None -| }") == std::vector<std::string>{"S137"});
}

TEST_CASE("Sema: the prelude gives way", "[sema]") {
    // whatever a program declares, or will import, by a name the prelude has is the one it means
    CHECK(semaErrors("type Order <- Up | Down; let o :: Order <- Up; let c <- cmp(1, 2);") == 0);
    CHECK(semaErrors("type Ordered <- [n :: i64]; let x :: Ordered <- [n <- 1]; let Less <- 3; let y <- Less + 1;") == 0);
    CHECK(semaErrors("type Maybe[T] <- Nothing | Just[T]; let m :: Maybe[i64] <- Just <- [1];") == 0);
    CHECK(semaCodes("type Maybe[T] <- Nothing | Just[T]; type Some <- [n :: i64];") == std::vector<std::string>{"W006", "W006"});
    CHECK(semaErrors("type Some <- [n :: i64]; let s :: Some <- [n <- 1]; let m :: Maybe[i64] <- 3;") == 0);
    CHECK(semaErrors("type Opt <- None | One; let o :: Opt <- None;") == 0);
    // a cmp that doesn't take two values of one type is a function like any other, and a call with two of one type is still Ordered's
    CHECK(semaErrors("let (a :: i64) -> cmp -> (r :: i64) { a -| } let (t :: arr[ascii], b :: i64) -> cmp -> (r :: i64) { b -| } let x <- cmp(1) + cmp(\"x\", 2); let o :: Order <- cmp(1, 2);") == 0);
}

TEST_CASE("Sema: bounds", "[sema]") {
    const std::string shapes = "type Shape[T] <- [let (s :: T) -> area -> (a :: f64), let (s :: T) -> big -> (b :: bool) { s.area() > 10.0 -| }]; type Sq <- [w :: f64]; let (s :: Sq) -> area -> (a :: f64) { s.w * s.w -| } ";
    const std::string holds = "type Holds[C, E] <- [let (c :: C, e :: E) -> has -> (r :: bool)]; type Bag <- [n :: i64]; let (c :: Bag, e :: i64) -> has -> (r :: bool) { c.n = e -| } ";
    const std::string least = "let [T :: Ordered] (a :: T, b :: T) -> least -> (r :: bool) { a < b && cmp(a, b) = Less && a.cmp(b) = Less -| } ";
    // a bounded parameter has its protocol's members, methods, and defaults, and what the protocol requires, so an Ordered one is partly ordered and equatable too
    CHECK(semaErrors(least + "let x <- least(1, 2) && least(\"a\", \"b\") && least(1.5, 2.5);") == 0);
    CHECK(semaErrors("let [T :: Ordered] (a :: T, b :: T) -> f -> (r :: bool) { partialCmp(a, b) = None && a == b -| }") == 0);
    CHECK(semaErrors(shapes + "let [T :: Shape] (s :: T) -> f -> (b :: bool) { s.big() && big(s) && s.area() > area(s) -| } let q :: Sq <- [w <- 4.0]; let x <- f(q);") == 0);
    CHECK(semaErrors(holds + "let [C :: Holds[i64]] (c :: C) -> f -> (r :: bool) { c.has(3) && has(c, 3) -| } let b :: Bag <- [n <- 3]; let x <- f(b);") == 0);
    CHECK(semaErrors("let [T :: PartiallyOrdered] (a :: T, b :: T) -> f -> (r :: bool) { a < b && partialCmp(a, b) = None -| } let x <- f([1, ..., 2], [0, ..., 9]);") == 0);
    // an operator built in for a type follows a protocol's member, and one a type defines does too
    CHECK(semaErrors("type Add[T] <- [let (a :: T, b :: T) -> + -> (r :: T)]; type V <- [x :: i64]; let (a :: V, b :: V) -> + -> (r :: V) { [x <- a.x + b.x] -| } let [T :: Add] (a :: T, b :: T) -> sum -> (r :: T) { a + b -| } let x <- sum(2, 3) + sum(1, 1); let y <- sum(0.5, 0.25); let a :: V <- [x <- 1]; let v <- sum(a, a);") == 0);
    CHECK(semaCodes("type Add[T] <- [let (a :: T, b :: T) -> + -> (r :: T)]; let [T :: Add] (a :: T, b :: T) -> sum -> (r :: T) { a + b -| } let x <- sum(true, false);") == std::vector<std::string>{"S148"});
    // without a bound, a parameter is unordered, and has no members
    CHECK(semaCodes("let [T] (a :: T, b :: T) -> f -> (r :: Order) { cmp(a, b) -| }") == std::vector<std::string>{"S142"});
    CHECK(semaCodes("let [T :: PartiallyOrdered] (a :: T, b :: T) -> f -> (r :: Order) { cmp(a, b) -| }") == std::vector<std::string>{"S142"});
    CHECK(semaCodes(shapes + "let [T] (s :: T) -> f -> (a :: f64) { s.area() -| }") == std::vector<std::string>{"S069"});
    // == holds for every type, bounded or not
    CHECK(semaErrors("let [T] (a :: T, b :: T) -> f -> (r :: bool) { a == b -| } let [T :: Equatable] (a :: T, b :: T) -> g -> (r :: bool) { a == b && f(a, b) -| }") == 0);
    // a call gives each bounded parameter a type that follows its bounds, which a caller's own parameter does by its bounds
    CHECK(semaCodes(least + "let x <- least([1, ..., 2], [3, ..., 4]);") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(shapes + "let [T :: Shape] (s :: T) -> f -> (a :: f64) { s.area() -| } let x <- f(3);") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(least + "let [U] (a :: U) -> g -> (r :: bool) { least(a, a) -| }") == std::vector<std::string>{"S148"});
    CHECK(semaErrors(least + "let [U :: Ordered] (a :: U) -> g -> (r :: bool) { least(a, a) -| }") == 0);
    // a bound names a protocol, given its other type parameters
    CHECK(semaCodes("type R <- [n :: i64]; let [T :: R] (a :: unscoped T) -> f -> (r :: T) { a -| }") == std::vector<std::string>{"S149"});
    CHECK(semaCodes(holds + "let [C :: Holds] (c :: C) -> f -> (r :: bool) { true -| }") == std::vector<std::string>{"S131"});
    // a generic type's bounds hold for every type it's given, which a generic using it says by its own
    const std::string tree = "type Tree[K :: Ordered, V] <- [k :: K, v :: V]; ";
    CHECK(semaErrors(tree + "let t :: Tree[i64, bool] <- [k <- 1, v <- true]; let [K :: Ordered, V] (t :: Tree[K, V]) -> f -> (r :: bool) { t.k < t.k -| } let b <- f(t);") == 0);
    CHECK(semaCodes(tree + "let u :: Tree[range[i64], bool] <- [k <- [1, ..., 2], v <- true];") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(tree + "let [K, V] (t :: Tree[K, V]) -> f -> (r :: bool) { true -| }") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(tree + "type Wrap[K :: Ordered] <- [t :: Tree[K, i64]]; type Bad[K] <- [t :: Tree[K, i64]];") == std::vector<std::string>{"S148"});
    // following Ordered asks for what it requires first
    CHECK(semaCodes("type P <- [n :: i64]; let (a :: P, b :: P) -> partialCmp -> (o :: Maybe[Order]) { None -| } wit {P :: Ordered};") == std::vector<std::string>{"S148"});
}

TEST_CASE("Sema: a generic type's bounds wait for what's around it", "[sema]") {
    // a cmp written anywhere in the same statements counts, and what doesn't follow is reported once wherever it's written
    const std::string tree = "type Tree[K :: Ordered] <- [k :: K]; type P <- [p :: ptr[i64]]; ";
    const std::string cmp = "let (a :: P, b :: P) -> cmp -> (o :: Order) { Same -| } ";
    CHECK(semaErrors(tree + "type X <- [t :: Tree[P]]; " + cmp) == 0);
    CHECK(semaErrors(tree + "let (t :: Tree[P]) -> f -> (r :: bool) { true -| } " + cmp) == 0);
    const std::string box = "type Shape[T] <- [let (s :: T) -> area -> (a :: f64)]; type Box[K :: Shape] <- [k :: K]; ";
    CHECK(semaErrors(box + "type Good[K :: Shape] <- [t :: Box[K]];") == 0);
    CHECK(semaCodes(box + "type X <- [t :: Box[i64]];") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(box + "type Bad[K] <- [t :: Box[K]];") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(box + "let (t :: Box[i64]) -> f -> (r :: bool) { true -| }") == std::vector<std::string>{"S148"});
}

TEST_CASE("Sema: the operators' protocols", "[sema]") {
    const std::string vec = "type V <- [x :: f64]; let (a :: V, s :: f64) -> * -> (r :: V) { [x <- a.x * s] -| } let (a :: V, b :: V) -> * -> (r :: f64) { a.x * b.x -| } let v :: V <- [x <- 1.0]; ";
    const std::string times = "let [A :: Multipliable[B, R], B, R] (a :: A, b :: B) -> times -> (r :: R) { a * b -| } ";
    const std::string twice = "let [T :: Multipliable[f64]] (a :: T) -> twice -> (r :: T) { a * 2.0 -| } ";
    // the right side and the result are the type itself unless they're written, and an operator that's built in counts
    CHECK(semaErrors("let [T :: Addable] (a :: T, b :: T) -> sum -> (r :: T) { a + b -| } let x :: i64 <- sum(1, 2); let y :: f64 <- sum(0.5, 1.5);") == 0);
    CHECK(semaErrors("let [T :: Negatable & Subtractable] (a :: T) -> f -> (r :: T) { -a - a -| } let x <- f(3);") == 0);
    CHECK(semaErrors(vec + twice + "let a :: V <- twice(v); let b :: f64 <- twice(1.5);") == 0);
    // what one gives is worked out from the operator that takes both sides
    CHECK(semaErrors(vec + times + "let a :: V <- times(v, 2.0); let b :: f64 <- times(v, v); let c :: i64 <- times(3, 4);") == 0);
    CHECK(semaErrors(times + "let [U :: Multipliable] (u :: U) -> sq -> (r :: U) { times(u, u) -| } let x <- sq(4);") == 0);
    // a type the operator isn't for is told the definition to write, and a bare parameter the bound
    CHECK(firstMessage(twice + "let x <- twice(3);") == "cherimoya requires 'i64' to follow 'Multipliable[f64]', please define '*' for it, like 'let (a :: i64, b :: f64) -> * -> (r :: i64) { ... }'");
    CHECK(semaCodes(times + "let x <- times(true, 1);") == std::vector<std::string>{"S148"});
    CHECK(firstMessage("let [U] (u :: U) -> f -> (r :: U) { u + u -| }") == "cherimoya requires 'U' to follow 'Addable' to use '+' on it, please bound it, like '[U :: Addable]'");
    CHECK(semaCodes("let [U] (u :: U) -> f -> (r :: U) { -u -| }") == std::vector<std::string>{"S148"});
    // a program's own protocol by the name is the one it means
    CHECK(semaErrors("type Addable[T] <- [let (a :: T, b :: T) -> + -> (r :: T)]; let [T :: Addable] (a :: T) -> f -> (r :: T) { a + a -| } let x <- f(1);") == 0);
}

TEST_CASE("Sema: defaults, sizes, and bundles", "[sema]") {
    const std::string types = "type E <- A | B; type Pos <- i64 {n : n > 0}; type R <- [p :: ptr[i64]]; type D <- [n :: i64 <- 7, m :: bool]; ";
    // numbers, a Maybe, an empty array, and what's made of them have a default, and one can be written
    CHECK(semaErrors(types + "let a :: i64 <- default(); let b :: Maybe[E] <- default(); let c :: arr[E] <- default(); let d :: D <- default(); let e <- arr[3, D](); let f :: [i64, bool] <- default();") == 0);
    CHECK(semaErrors(types + "let () -> default -> (r :: E) { B -| } let a :: E <- default(); let b <- arr[2, E](); let c :: i64 <- default();") == 0);
    // a sum, a refinement, and what holds a pointer have none, so nothing invalid is made
    CHECK(semaCodes(types + "let a <- arr[3, E]();") == std::vector<std::string>{"S057"});
    CHECK(semaCodes(types + "let a <- arr[3, Pos]();") == std::vector<std::string>{"S057"});
    CHECK(semaCodes(types + "let a <- arr[3, R]();") == std::vector<std::string>{"S057"});
    CHECK(semaCodes(types + "let a :: E <- default();") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(types + "let a :: Maybe[i64, bool] <- default();") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("let a <- default();") == std::vector<std::string>{"S130"});
    // a type parameter has one, or a length, by its bounds
    CHECK(semaErrors(types + "let [T :: Default] () -> make -> (r :: T) { default() -| } let a :: D <- make();") == 0);
    CHECK(semaCodes("let [T] () -> f -> (r :: arr[2, T]) { arr[2, T]() -| }") == std::vector<std::string>{"S057"});
    CHECK(semaErrors("let [T :: Sized] (xs :: T) -> f -> (n :: i64u) { xs.len() -| } let a <- f([1, 2]); let b <- f(\"hi\");") == 0);
    CHECK(semaCodes("let [T :: Sized] (xs :: T) -> f -> (n :: i64u) { xs.len() -| } let a <- f(3);") == std::vector<std::string>{"S148"});
    // a bundle is followed by what follows everything in it, which can be given types of its own
    CHECK(semaErrors("let [T :: Numeric] (a :: T, b :: T) -> f -> (r :: bool) { a + b * a < b -| } let x <- f(1, 2) && f(0.5, 1.5);") == 0);
    CHECK(semaErrors("type Scales[V, K] <- Addable & Multipliable[K]; let [V :: Scales[f64]] (v :: V) -> f -> (r :: V) { v * 2.0 + v -| } let x <- f(1.5);") == 0);
    CHECK(semaCodes("let [T :: Numeric] (a :: T) -> f -> (r :: T) { a + a -| } let x <- f(true);") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("type B <- Addable & Ordered;") == std::vector<std::string>{"S147"});
    CHECK(semaCodes("type B[T] <- Addable & E; type E <- A | C;") == std::vector<std::string>{"S149"});
}

TEST_CASE("Sema: number protocols", "[sema]") {
    const std::string far = "let [T :: Int] (a :: T) -> far -> (r :: T) { a + 300 -| } let x :: i8 <- 5; ";
    // a call picks the narrowest type that holds its arguments and the generic's literals, wherever the generic is declared
    CHECK(semaErrors(far + "let a :: i16 <- far(x); let b :: i64 <- far(5); let c :: i32 <- far((7 :: i32));") == 0);
    CHECK(semaErrors("let x :: i8 <- 5; let a :: i16 <- far(x); let [T :: Int] (a :: T) -> far -> (r :: T) { a + 300 -| }") == 0);
    CHECK(semaErrors(far + "let [T :: Int] (a :: T) -> g -> (r :: T) { far(a) * 2 -| } let a :: i16 <- g(x);") == 0);
    CHECK(semaErrors("let [T :: Int] (a :: T, b :: T) -> h -> (r :: T) { a + b -| } let x :: i8 <- 1; let y :: i32 <- 2; let a :: i32 <- h(x, y); let b :: i16 <- h(x, 300);") == 0);
    CHECK(semaErrors("let [T :: Int] (n :: T) -> f -> (r :: T) { n + 170141183460469231731687303715884105727 -| } let a :: i128 <- f(1);") == 0);
    // two generics calling each other need each other's literals
    CHECK(semaErrors("let [T :: Int] (n :: T) -> f -> (r :: T) { match (n < 2) { true -> { n -| } _ -> { g(n - 1) -| } } -| } let [T :: Int] (n :: T) -> g -> (r :: T) { f(n) + 300 -| } let x :: i8 <- 5; let a :: i16 <- f(x); let b :: i16 <- g(x);") == 0);
    // a type that's written, expected, or part of another stays, and a wrapping one never widens
    CHECK(firstMessage(far + "let a <- far[i8](x);") == "cherimoya requires 300 to fit in 'i8' to call 'far' with it, please use a wider type, since 'far' uses it");
    CHECK(semaCodes(far + "let a :: i8 <- far(5);") == std::vector<std::string>{"S151"});
    CHECK(semaCodes("let [T :: Int] (xs :: arr[T]) -> f -> (r :: T) { xs[0] + 300 -| } let xs :: arr[2, i8] <- [1, 2]; let a <- f(xs);") == std::vector<std::string>{"S151"});
    CHECK(semaCodes("let [T :: IntW] (a :: T) -> f -> (r :: T) { a + 300 -| } let x :: i8w <- 5; let a <- f(x);") == std::vector<std::string>{"S151"});
    // only a built-in type of its kind follows one, and only the type of its width one with a width
    CHECK(semaErrors("wit {i64 :: Int}; wit {i64 :: Int[64]}; wit {i8uw :: Integer}; wit {f16n :: FloatN}; wit {rune :: Char};") == 0);
    CHECK(semaCodes("wit {i32 :: IntU};") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("wit {i64 :: Int[32]};") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("type Id <- i64; wit {Id :: Int};") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("let [T :: Int[12]] (a :: T) -> f -> (r :: T) { a -| }") == std::vector<std::string>{"S152"});
    CHECK(semaCodes("let [T :: Char[8]] (a :: T) -> f -> (r :: T) { a -| }") == std::vector<std::string>{"S152"});
    // a literal nothing it could be holds is reported where it's written, and one on an unbounded type says the bound
    CHECK(semaCodes("let [T :: Int[8]] (a :: T) -> f -> (r :: T) { a + 300 -| }") == std::vector<std::string>{"S043"});
    CHECK(semaCodes("let [T :: IntU] (a :: T) -> f -> (r :: T) { a * -1 -| }") == std::vector<std::string>{"S043"});
    CHECK(semaCodes("let [T :: IntU] (a :: T) -> f -> (r :: T) { -a -| }") == std::vector<std::string>{"S148"});
    CHECK(semaCodes("let [T :: Float] (a :: T) -> f -> (r :: bool) { a = nan -| }") == std::vector<std::string>{"S107"});
    CHECK(firstMessage("let [T :: Numeric] (a :: T) -> f -> (r :: T) { a + 1 -| }") == "cherimoya requires 'T' to follow 'IntExpressible' to use 1 as one, please bound it, like '[T :: IntExpressible]'");
    // a number copies, converts, counts, and is part of a bundle or a string
    CHECK(semaErrors("let [T :: Int, U :: Float] (a :: T) -> f -> (r :: U) { let b <- a; U(a + b) -| } let x :: f32 <- f(2);") == 0);
    CHECK(semaErrors("let [T :: Int] (n :: T) -> f -> (r :: T) { let t :: mut T <- 0; repeat (i) <- [1, ..., n] { t <- t + i; } t -| } let x <- f(4);") == 0);
    CHECK(semaErrors("type Mine[T] <- Int & Default; let [T :: Mine] (a :: T) -> f -> (r :: T) { a + 300 -| } let x :: i8 <- 5; let a :: i16 <- f(x);") == 0);
    CHECK(semaErrors("let [C :: Char] (s :: arr[C]) -> f -> (r :: bool) { s = \"hi\" -| } let a <- f(\"hi\");") == 0);
    // a program's own type by one of their names is the one it means
    CHECK(semaErrors("type Integer <- i64; let x :: Integer <- 5;") == 0);
    CHECK(semaCodes("let x :: Int <- 5;") == std::vector<std::string>{"N039"});
}

TEST_CASE("Sema: ranges of a type parameter", "[sema]") {
    const std::string q = "let x :: i8 <- 5; let [T :: Int] (n :: T) -> f -> ";
    // a length is an unsigned integer of its own, which takes literals and converts, and what it holds counts where a call picks its type
    CHECK(semaErrors(q + "(r :: i64) { let q <- [1, ..., n]; i64(q.len() * 2 + 1) -| } let a <- f(x);") == 0);
    CHECK(semaErrors(q + "(r :: T) { T([1, ..., n].len()) -| } let a :: i8 <- f(x);") == 0);
    CHECK(firstMessage(q + "(r :: bool) { [1, ..., n].len() > 300 -| } let a <- f(x); let b <- f[i8](x);") == "cherimoya requires 300 to fit in 'i8u' to call 'f' with it, please use a wider type, since 'f' uses it");
    CHECK(semaCodes(q + "(r :: bool) { g(n) -| } let [T :: Int] (n :: T) -> g -> (r :: bool) { [1, ..., n].len() > 300 -| } let a <- f(x); let b <- f[i8](x);") == std::vector<std::string>{"S151"});
    // it doesn't mix with the parameter, isn't negated, and holds nothing below zero
    CHECK(semaCodes(q + "(r :: T) { n + [1, ..., n].len() -| }") == std::vector<std::string>{"S049"});
    CHECK(semaCodes(q + "(r :: i64) { i64(-[1, ..., n].len()) -| }") == std::vector<std::string>{"S048"});
    CHECK(semaCodes(q + "(r :: i64) { i64([1, ..., n].len() * -1) -| }") == std::vector<std::string>{"S043"});
    // a range of floats needs a stride to be counted or looped over, like any other
    CHECK(semaErrors("let [T :: Float] (n :: T) -> f -> (r :: T) { let t :: mut T <- 0; repeat (i) <- [0, 0.5, ..., n] { t <- t + i; } t -| } let y :: f32 <- 1.0; let a <- f(y); let b <- f(2.0);") == 0);
    CHECK(semaCodes("let [T :: Float] (n :: T) -> f -> (r :: T) { repeat (i) <- [0, ..., n] { } n -| }") == std::vector<std::string>{"S092"});
}

TEST_CASE("Sema: generic operators", "[sema]") {
    const std::string box = "type Box[T] <- [v :: T]; type Q <- [z :: bool]; let a :: Box[i64] <- [v <- 1]; let c :: Box[i8] <- [v <- 1]; let q :: Box[Q] <- [v <- [z <- true]]; ";
    const std::string plus = "let [T :: Addable] (a :: Box[T], b :: Box[T]) -> + -> (r :: Box[T]) { [v <- a.v + b.v] -| } ";
    const std::string times = "let [T :: Int] (a :: Box[T], k :: T) -> * -> (r :: Box[T]) { [v <- a.v * k] -| } ";
    const std::string twice = "let [U :: Addable] (u :: U) -> twice -> (r :: U) { u + u -| } ";
    // what it's used on says its types, and a literal takes the type the other side decides
    CHECK(semaErrors(box + plus + "let x <- a + a; let y :: Box[i8] <- c + c + c;") == 0);
    CHECK(semaErrors(box + times + "let x <- a * 300; let y :: Box[i8] <- c * 2;") == 0);
    CHECK(semaErrors(box + "let [T :: Negatable] (a :: Box[T]) -> - -> (r :: Box[T]) { [v <- -a.v] -| } let x <- -a;") == 0);
    CHECK(semaErrors("let [N :: i64u, T :: Addable] (a :: arr[N, T], b :: arr[N, T]) -> + -> (r :: T) { a[0] + b[0] -| } let x :: arr[2, i8] <- [1, 2]; let y :: i8 <- x + x;") == 0);
    // a type it's for follows the operator's protocol, so it goes where that's a bound, and inside another generic
    CHECK(semaErrors(box + plus + twice + "wit {Box[i64] :: Addable}; let x <- twice(a); let y <- twice[Box[i64]](a);") == 0);
    CHECK(semaErrors(box + plus + "let [U :: Addable] (u :: Box[U]) -> f -> (r :: Box[U]) { u + u -| } let x <- f(a);") == 0);
    // its bounds hold for what it's used on, the types match, and one literal has to fit
    CHECK(firstMessage(box + plus + "let x <- q + q;") == "cherimoya requires 'Q' to follow 'Addable', please define '+' for it, like 'let (a :: Q, b :: Q) -> + -> (r :: Q) { ... }'");
    CHECK(semaCodes(box + plus + twice + "let x <- twice(q);") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(box + plus + "let [U] (u :: Box[U]) -> f -> (r :: Box[U]) { u + u -| }") == std::vector<std::string>{"S148"});
    CHECK(semaCodes(box + plus + "let x <- a + c;") == std::vector<std::string>{"S047"});
    CHECK(semaCodes(box + times + "let x <- c * 300;") == std::vector<std::string>{"S047"});
    CHECK(semaCodes(box + "let [T :: Int] (a :: Box[T], b :: Box[T]) -> + -> (r :: T) { a.v + 300 -| } let x <- c + c;") == std::vector<std::string>{"S151"});
    // one for a type alone is for every type, and one that can't be worked out is never usable
    CHECK(semaCodes("let [T] (a :: T, b :: T) -> + -> (r :: T) { a -| }") == std::vector<std::string>{"S137"});
    CHECK(semaCodes(box + "let [T, U] (a :: Box[T]) -> ~ -> (r :: i64) { 1 -| }") == std::vector<std::string>{"S130"});
    // one written for the types comes first, and two generic ones that fit are a mistake
    CHECK(semaErrors(box + plus + "let (a :: Box[i8], b :: Box[i8]) -> + -> (r :: bool) { true -| } let x :: bool <- c + c;") == 0);
    CHECK(semaCodes(box + plus + "let [T :: Ordered] (a :: Box[T], b :: Box[T]) -> + -> (r :: bool) { true -| } let x <- a + a;") == std::vector<std::string>{"S146"});
    // == and cmp can be generic too, which what holds the type uses
    CHECK(semaErrors(box + "let [T :: Equatable] (a :: Box[T], b :: Box[T]) -> == -> (r :: bool) { a.v == b.v -| } let x <- [a, a] == [a, a];") == 0);
    CHECK(semaErrors(box + "let [T :: Ordered] (a :: Box[T], b :: Box[T]) -> cmp -> (o :: Order) { cmp(b.v, a.v) -| } let x <- a < a; wit {Box[i64] :: Ordered};") == 0);
    CHECK(semaCodes(box + "let [T] (a :: Box[T], b :: Box[T]) -> == -> (r :: i64) { 1 -| }") == std::vector<std::string>{"S144"});
}

TEST_CASE("Sema: default bodies for operators", "[sema]") {
    const std::string joins = "type Joins[T] <- [let (a :: T, b :: T) -> + -> (r :: T), let (a :: T) -> - -> (r :: T), let (a :: T, b :: T) -> - -> (r :: T) { a + -b -| }]; type V <- [x :: i64]; let v :: V <- [x <- 1]; ";
    const std::string plus = "let (a :: V, b :: V) -> + -> (r :: V) { [x <- a.x + b.x] -| } ";
    const std::string minus = "let (a :: V) -> - -> (r :: V) { [x <- -a.x] -| } ";
    // a type with the rest gets the default, which counts for other protocols and in a generic
    CHECK(semaErrors(joins + plus + minus + "let d <- v - v; wit {V :: Joins}; wit {V :: Subtractable};") == 0);
    CHECK(semaErrors(joins + plus + minus + "let [T :: Joins] (a :: T, b :: T) -> f -> (r :: T) { a - b - b -| } let d <- f(v, v); let e <- f(5, 2);") == 0);
    CHECK(semaErrors(joins + plus + minus + "let (a :: V, b :: V) -> - -> (r :: bool) { true -| } let d :: bool <- v - v;") == 0);
    CHECK(semaCodes(joins + plus + "let d <- v - v;") == std::vector<std::string>{"S047"});
    // two that need each other give nothing to a type with neither
    CHECK(semaCodes("type P[T] <- [let (a :: T, b :: T) -> + -> (r :: T) { a - b -| }, let (a :: T, b :: T) -> - -> (r :: T)]; type R[T] <- [let (a :: T, b :: T) -> - -> (r :: T) { a + b -| }, let (a :: T, b :: T) -> + -> (r :: T)]; type V <- [x :: i64]; let v :: V <- [x <- 1]; let z <- v + v;") == std::vector<std::string>{"S047"});
    CHECK(semaCodes("type Op[T] <- [let (a :: T, b :: T) -> + -> (r :: T) { a * b -| }];") == std::vector<std::string>{"S148"});
}

TEST_CASE("Sema: refinements over type parameters", "[sema]") {
    const std::string small = "type Small[T :: Int] <- T {s : s < 10}; ";
    // a predicate uses what its parameters are bounded by, and a value flows in and out of it like any refinement
    CHECK(semaErrors(small + "let a :: Small[i64] <- 5; let b :: Small[i8] <- 5; let c :: i64 <- a + 1;") == 0);
    CHECK(semaErrors(small + "let [T :: Int] (x :: Small[T]) -> f -> (r :: i64) { i64(x) + i64(x + 1) -| } let b :: i8 <- 5; let c <- f(b); let d <- f(5);") == 0);
    CHECK(semaErrors(small + "let [T :: Int] (x :: T) -> f -> (r :: Small[T]) { x -| } let a <- f(5);") == 0);
    CHECK(semaErrors("type Span[T :: Ordered] <- [lo :: T, hi :: T] {s : s.lo <= s.hi}; let a :: Span[i64] <- [lo <- 1, hi <- 2]; let b :: Span[arr[ascii]] <- [lo <- arr[ascii](\"a\"), hi <- arr[ascii](\"b\")];") == 0);
    CHECK(semaErrors("type Below[N :: i64u] <- i64u {i : i < N}; let a :: Below[4] <- 3;") == 0);
    CHECK(semaErrors("type D[T :: Int] <- [v :: T <- 7, w :: T]; let a :: D[i8] <- [w <- 1];") == 0);
    // it's checked once, over its parameters
    CHECK(firstMessage("type Small[T] <- T {s : s < 10};") == "cherimoya requires 'T' to follow 'IntExpressible' to use 10 as one, please bound it, like '[T :: IntExpressible]'");
    CHECK(semaCodes("type Small[T :: Int] <- T {s : s + 1};") == std::vector<std::string>{"S007"});
    CHECK(semaCodes(small + "let a :: Small[f64] <- 5.0;") == std::vector<std::string>{"S148"});
    // a literal it uses has to fit what it's given
    CHECK(firstMessage("type Small[T :: Int] <- T {s : s < 300}; let b :: Small[i8] <- 5;") == "cherimoya requires 300 to fit in 'i8' to make a 'Small[i8]', please use a wider type, since 'Small' uses it");
}

// checks what a string with values in it can show, and what an output written for a type changes
TEST_CASE("Sema: values in strings", "[sema]") {
    using Codes = std::vector<std::string>;
    CHECK(semaCodes("let (x :: i64, y :: f64, s :: arr[rune]) -> f -> (r :: arr[i8u]) { \"{x} {y} {s} {[x, 2]}\" -| }").empty());
    CHECK(semaCodes("type P <- [x :: i64]; let (p :: P) -> output -> (s :: arr[i8u]) { \"({p.x})\" -| } let (p :: P) -> f -> (r :: arr[i8u]) { p.output() -| } wit {P :: Printable};").empty());
    CHECK(semaCodes("let [T :: Printable] (x :: T) -> f -> (r :: arr[i8u]) { \"{x}\" -| }").empty());
    CHECK(semaCodes("let [T] (x :: T) -> f -> (r :: arr[i8u]) { \"{x}\" -| }") == Codes{"S159"});
    CHECK(semaCodes("let (x :: i64) -> f -> (r :: arr[i8u]) { \"{[0, ..., x]} {addr x}\" -| }").empty());
    // one built in can't be written again
    CHECK(semaErrors("let (x :: i64) -> output -> (s :: arr[i8u]) { arr[i8u](\"a\") -| }") == 1);
    // a view of something undeclared is one error
    CHECK(semaErrors("let () -> f -> () { match (s) { a :: peek mut -> { } } }") == 1);
}

// checks what a literal can make: a number, a type with a fromInt or a fromFloat, and a type parameter bound to be one
TEST_CASE("Sema: literals for any type", "[sema]") {
    using Codes = std::vector<std::string>;
    const std::string money = "type Money <- [c :: i64]; let (n :: i128) -> fromInt -> (m :: Money) { [i64(n)] -| } let (a :: Money, b :: Money) -> + -> (r :: Money) { [a.c + b.c] -| } ";
    CHECK(semaCodes(money + "let m :: Money <- 5; let b <- m + 1; let c :: Maybe[Money] <- 5; let d :: arr[2, Money] <- [1, 2]; let e :: Money <- fromInt(3);").empty());
    // a type made from whole numbers only is missing a fromFloat, one made from floats is made from whole numbers too, and one with neither is the wrong type
    CHECK(semaCodes(money + "let m :: Money <- 1.5;") == Codes{"S148"});
    CHECK(semaCodes("type Price <- [x :: f64]; let (n :: f128) -> fromFloat -> (p :: Price) { [f64(n)] -| } let p :: Price <- 2; let q :: Price <- 2.5; let r :: Price <- fromInt(3); wit {Price :: IntExpressible};").empty());
    CHECK(semaCodes("type P <- [x :: i64]; let p :: P <- 1.5;") == Codes{"S025"});
    CHECK(semaCodes(money + "wit {Money :: IntExpressible}; wit {i8 :: IntExpressible}; wit {f16 :: IntExpressible}; wit {f16 :: FloatExpressible};").empty());
    CHECK(semaCodes("wit {i64 :: FloatExpressible};") == Codes{"S148"});
    CHECK(semaCodes("let (n :: i128) -> fromInt -> (r :: i64) { 5 -| }") == Codes{"S137"});
    CHECK(semaCodes("let a <- fromInt(5);") == Codes{"S130"});
    // two types can each have one, and a fromInt of another shape is a function like any other
    CHECK(semaCodes(money + "type P <- [x :: i64]; let (n :: i128) -> fromInt -> (p :: P) { [i64(n)] -| } let p :: P <- 5; let m :: Money <- 5;").empty());
    CHECK(semaCodes("let (s :: i64) -> fromInt -> (r :: i64) { s -| } let a <- fromInt(5);").empty());
    // a generic uses a literal only when its type can be one, and what it's given has to hold it
    CHECK(semaCodes("let [T :: Addable & IntExpressible] (x :: T) -> f -> (r :: T) { x + 300 -| } let a <- f(i8(3)); let b <- f(2.5);").empty());
    CHECK(semaCodes("let [T :: Addable & IntExpressible] (x :: T) -> f -> (r :: T) { x + 300 -| } let a <- f[i8](3);") == Codes{"S151"});
    CHECK(semaCodes("let [T :: Addable & IntExpressible] (x :: T) -> f -> (r :: T) { x + 1.5 -| }") == Codes{"S148"});
    CHECK(semaCodes("let [T] (x :: T) -> f -> (r :: T) { x + 1 -| }") == Codes{"S148"});
    // String is every kind of string, and no other array
    CHECK(semaCodes("wit {arr[ascii] :: String}; wit {arr[i8u] :: String}; wit {arr[3, rune] :: String}; let [S :: String] (s :: S) -> f -> (n :: i64u) { s.len() -| } let [S :: String] (s :: S) -> g -> (n :: i64u) { f(s) -| }").empty());
    CHECK(semaCodes("wit {arr[i64] :: String};") == Codes{"S148"});
    // Scannable is what input reads, which the type expected of it says
    CHECK(semaCodes("wit {i64 :: Scannable}; wit {f32 :: Scannable}; wit {arr[rune] :: Scannable}; let a :: Maybe[i64] <- input(\"1\"); let [T :: Scannable] (s :: arr[i8u]) -> f -> (r :: Maybe[T]) { input(s) -| }").empty());
    CHECK(semaCodes("wit {[0, ..., <5] :: Scannable};") != Codes{});
    CHECK(semaCodes("type P <- [x :: i64]; wit {P :: Scannable};") == Codes{"S148"});
    CHECK(semaCodes("type P <- [x :: i64]; let (s :: arr[i8u]) -> input -> (p :: Maybe[P]) { None -| } wit {P :: Scannable}; let p :: Maybe[P] <- input(\"1\"); let n :: Maybe[i64] <- input(\"1\");").empty());
    CHECK(semaCodes("type P <- [x :: i64]; let p :: Maybe[P] <- input(\"1\");") == Codes{"S148"});
    CHECK(semaCodes("let p <- input(\"1\");") == Codes{"S130"});
    CHECK(semaCodes("let (s :: arr[i8u]) -> input -> (n :: Maybe[i64]) { None -| }") == Codes{"S137"});
    // Floating is every float, and no integer
    CHECK(semaCodes("wit {f64 :: Floating}; wit {f16n :: Floating}; let [T :: Floating] (x :: T) -> f -> (r :: T) { x * 2 + 0.5 -| } let (a :: f64n, b :: f32) -> g -> () { let c <- f(a); let d <- f(b); }").empty());
    CHECK(semaCodes("wit {i64 :: Floating};") == Codes{"S148"});
    // characters written together are a string, unless the type says they're a pack
    CHECK(semaCodes("let s :: arr[2, rune] <- ['a', 'é']; let t <- ['a', 'é']; let u :: arr[2, rune] <- t; let p :: [ascii, rune] <- ['a', 'é'];").empty());
}
