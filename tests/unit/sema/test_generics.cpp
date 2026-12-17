#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

TEST_CASE("Sema: generic functions", "[sema]") {
    const std::string id = "let [T] (a :: unscoped T) -> id -> (r :: T) { a -| } ";
    const std::string none = "let [T] () -> none -> (m :: Maybe[T]) { None -| } ";
    // a body only does with T what every type allows, and T might own memory, so it moves and a borrowed one can't be given away
    CHECK(semaCodes("let [T] (a :: T, b :: T) -> less -> (r :: bool) { a < b -| }") == std::vector<std::string>{"S142"});
    CHECK(semaCodes("let [T] (a :: T) -> give -> (r :: T) { a -| }") == std::vector<std::string>{"S003"});
    CHECK(semaCodes("let [T] (a :: unscoped T) -> dup -> (p :: [T, T]) { [a, a] -| }") == std::vector<std::string>{"S083"});
    CHECK(semaCodes("let [T] () -> make -> (r :: T) { (T <- [1]) -| }") == std::vector<std::string>{"S116"});
    CHECK(semaErrors("let [T] (xs :: arr[T]) -> head -> (r :: peek T) { xs[0] -| } let [A, B] (a :: unscoped A, b :: unscoped B) -> pair -> (p :: [A, B]) { [a, b] -| }") == 0);
    // a bound is a protocol, a default is what a parameter is when nothing says, over the ones before it, and a parameter is named once, which is reported once
    CHECK(semaErrors("let [T :: Ordered] (a :: unscoped T) -> keep -> (r :: T) { a -| }") == 0);
    CHECK(semaErrors("let [T <- i64] () -> none -> (m :: Maybe[T]) { None -| } let m <- none(); let n :: Maybe[i64] <- m; let b :: Maybe[bool] <- none();") == 0);
    CHECK(semaErrors("type Pair[A, B <- A] <- [a :: A, b :: B]; let (p :: Pair[i64]) -> f -> (r :: i64) { p.a + p.b -| } let q :: Pair[i64, bool] <- [a <- 1, b <- true];") == 0);
    CHECK(semaErrors("type Buf[T, N :: i64u <- 3] <- [xs :: arr[N, T]]; let b :: Buf[i64] <- [xs <- [1, 2, 3]];") == 0);
    CHECK(semaCodes("type Q[A <- B, B <- i64] <- [a :: A];") == std::vector<std::string>{"S132"});
    CHECK(semaCodes("type Pair[A, B <- A] <- [a :: A, b :: B]; let (p :: Pair) -> f -> () { }") == std::vector<std::string>{"S131"});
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
    CHECK(semaCodes("let [T] (a :: unscoped T) -> bad -> (r :: T) { a + 1 -| } let x <- bad(1); let y <- bad(arr[i64]([1]));") == std::vector<std::string>{"S148", "S084"});
    // a mode on a type parameter was checked for every type, so a copy for an i64 takes it
    CHECK(semaErrors("let [T] (a :: unscoped T) -> keep -> (r :: T) { let b :: unscoped T <- a; b -| } let x <- keep(5); let s <- keep(arr[i64]([1]));") == 0);
    CHECK(semaErrors("let [T] (m :: scoped Maybe[T], f :: scoped T) -> orElse -> (r :: T) { match (m) { Some[x] -> { x -| } None -> { f -| } } -| } let a <- orElse(None, 7); let b <- orElse(None, arr[i64]([1])); let n :: i8 <- orElse(3, 4);") == 0);
    // generics call generics, themselves, and ones nested in them, and a copy's view input is passed as its type is
    CHECK(semaErrors(id + "let [T] (a :: unscoped T) -> wrap -> (m :: Maybe[T]) { id(a) -| } let [T] (n :: i64, a :: unscoped T) -> keep -> (r :: T) { match (n = 0) { true -> { a -| keep } false -> { } } keep(n - 1, a) -| } let () -> f -> (r :: i64) { let [U] (u :: unscoped U) -> mine -> (r :: U) { id(u) -| } let w <- wrap(arr[i64]([1])); keep(2, mine(3)) -| }") == 0);
}

TEST_CASE("Sema: comptime integers", "[sema]") {
    const std::string sum = "let [N :: i64u] (xs :: arr[N, i64]) -> sum -> (s :: i64) { let total :: mut <- 0; repeat (i) <- [0, ..., <N] { total +<- xs[i]; } total -| } ";
    const std::string shifted = "let [K :: i8] () -> shifted -> (r :: i8) { K * 2 -| } ";
    // a parameter whose bound is an integer type is a comptime integer, read as a value, where any other bound is a protocol
    CHECK(semaErrors("let [T, N :: i64u] (a :: T) -> f -> (r :: i64u) { N -| }") == 0);
    CHECK(semaErrors("let [T :: Ordered & Equatable] (a :: unscoped T) -> h -> (r :: T) { a -| }") == 0);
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
    // it holds itself only through a handle and only with its own parameters
    CHECK(firstMessage("type Loop[T] <- [x :: T, next :: Loop[T]];") == "cherimoya requires a type to hold itself only through a handle, please hold it as 'ptr[Loop[T]]' or 'arr[Loop[T]]', since 'Loop[T]' would never end");
    CHECK(semaCodes("type Nest[T] <- Leaf[T] | Deeper[ptr[Nest[arr[T]]]];") == std::vector<std::string>{"N040"});
    CHECK(semaCodes("type A[T] <- [x :: ptr[B[arr[T]]]]; type B[T] <- [y :: ptr[A[arr[T]]]]; let (a :: A[i64]) -> f -> () {}") == std::vector<std::string>{"N040"});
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
