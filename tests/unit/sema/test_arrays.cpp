#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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
    CHECK(semaErrors("let r <- [0, ..., 5]; let s <- [0, 1, ..., 5]; let e <- r < s; let o <- partialCmp(r, s);") == 0);
    CHECK(semaCodes("let r <- [0, ..., 5]; let o <- cmp(r, r);") == std::vector<std::string>{"S142"});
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
    // = and == compare arrays, and < orders them by their elements
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs = [1, 2] && xs !== [2, 1];") == 0);
    CHECK(semaErrors("let xs <- [1, 2]; let a <- xs < xs;") == 0);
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
    CHECK(semaErrors("let t <- [1, true]; let x <- t < t;") == 0);
    // several outputs yield a tuple
    CHECK(symbolType("let (a :: i64, b :: i64) -> divmod -> (q :: i64, r :: i64) { [a / b, a % b] -| } let t <- divmod(17, 5);", "t") == "arr[2, i64]");
    CHECK(symbolType("let (n :: i64) -> half -> (h :: i64, isOdd :: bool) { [n / 2, n % 2 = 1] -| } let t <- half(5);", "t") == "[i64, bool]");
    CHECK(semaErrors("let (n :: i64) -> half -> (h :: i64, isOdd :: bool) { n -| }") == 1);
}
