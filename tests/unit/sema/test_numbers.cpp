#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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
    CHECK(semaErrors("let x <- true < false;") == 0);
    CHECK(semaErrors("let x <- 0 <= 1.5 < 2;") == 0);
    CHECK(semaErrors("let x <- -true;") == 1);
    CHECK(semaErrors("let x <- !1;") == 1);
    CHECK(semaErrors("let x <- y + 1 + 2.5;") == 1);
    CHECK(semaErrors("let x <- 1 <+> 2;") == 1);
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
