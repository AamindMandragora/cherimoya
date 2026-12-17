#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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
