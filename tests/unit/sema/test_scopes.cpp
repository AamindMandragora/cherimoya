#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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

// checks chunks, which yield like blocks and can be named
TEST_CASE("Sema: chunk", "[sema]") {
    CHECK(symbolType("let x <- chunk { 4 -| };", "x") == "i64");
    CHECK(semaErrors("let x <- chunk scratch { { 4 -| scratch } };") == 0);
    CHECK(semaErrors("chunk { let y <- 1; }") == 0);
}
