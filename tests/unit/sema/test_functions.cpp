#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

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

// checks the passes over a list of statements: functions are visible before they're defined, function bodies see every name around them, and lets elsewhere are only visible after
TEST_CASE("Sema: functions and the three passes over a statement list", "[sema]") {
    CHECK(symbolType("let (a :: i64, b :: i64) -> f -> (r :: bool) { a < b -| }", "f") == "(i64, i64) : bool");
    CHECK(symbolType("let () -> f -> () { }", "f") == "() : []");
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
    // a function that yields never can't finish, and a call to one fits anywhere and ends its path
    using Codes = std::vector<std::string>;
    const std::string fail = "let (why :: arr[i8u]) -> fail -> never { repeat { } } ";
    CHECK(semaCodes(fail + "let (n :: i64) -> f -> (r :: i64) { let x <- match (n > 0) { true -> { n -| } false -> { fail(\"no\") -| } }; x -| } let () -> g -> (r :: i64) { fail(\"no\"); }").empty());
    CHECK(semaCodes("let () -> f -> never { }") == Codes{"S165"});
    CHECK(semaCodes("let (n :: i64) -> f -> never { n -| }") == Codes{"S165"});
    CHECK(semaCodes(fail + "let () -> f -> never { fail(\"no\"); }").empty());
    CHECK(semaCodes("let never <- 1;") != Codes{});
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

TEST_CASE("Sema: overloading", "[sema]") {
    const std::string shapes = "type C <- [r :: f64]; type R <- [w :: f64]; let (c :: C) -> area -> (a :: f64) { c.r -| } let (r :: R) -> area -> (a :: f64) { r.w -| } ";
    // a name can be defined for other inputs, and a call picks the one its arguments fit, by their types, their count, or what's expected when there are none
    CHECK(semaErrors(shapes + "let (c :: C, r :: R) -> f -> (a :: f64) { area(c) + area(r) + (r |> area) -| }") == 0);
    CHECK(symbolType("let (n :: i64) -> twice -> (r :: i64) { n -| } let (x :: f64) -> twice -> (r :: f64) { x -| } let a <- twice(3); let b <- twice(1.5);", "b") == "f64");
    CHECK(semaErrors("let (n :: i64) -> g -> (r :: i64) { n -| } let (n :: i64, m :: i64) -> g -> (r :: i64) { m -| } let a <- g(1) + g(1, 2);") == 0);
    CHECK(semaErrors("let () -> zero -> (r :: i64) { 0 -| } let () -> zero -> (r :: f64) { 0.0 -| } let a :: f64 <- zero(); let b :: i64 <- zero();") == 0);
    // one that isn't generic beats a generic
    CHECK(symbolType("let [T] (x :: T) -> h -> (r :: bool) { true -| } let (x :: i64) -> h -> (r :: i64) { x -| } let a <- h(5); let b <- h(1.5);", "a") == "i64");
    // the same inputs twice, a call none fits, and a call more than one fits are errors
    CHECK(semaCodes(shapes + "let (c :: C) -> area -> (a :: f64) { 0.0 -| }") == std::vector<std::string>{"S139"});
    CHECK(firstMessage(shapes + "let (n :: i64) -> f -> (a :: f64) { area(n) -| }") == "cherimoya expected arguments one of the functions named 'area' takes, got [i64] instead");
    CHECK(semaCodes("let () -> zero -> (r :: i64) { 0 -| } let () -> zero -> (r :: f64) { 0.0 -| } let () -> f -> () { let z <- zero(); }") == std::vector<std::string>{"S146"});
    // a string goes to an overload borrowing an arr[ascii] by being lent, as it does to one function
    CHECK(semaErrors("let (t :: arr[ascii], b :: i64) -> g -> (r :: i64) { b -| } let (a :: i64) -> g -> (r :: i64) { a -| } let x <- g(\"x\", 7) + g(1);") == 0);
    // a construction without its parentheses is reported as it is without overloading
    CHECK(semaCodes(shapes + "let (s :: f64) -> f -> (a :: f64) { area(R <- [w <- s]) -| }") == std::vector<std::string>{"S121"});
}

// <-| binds a Some's value and passes a None on, as it is, made by a fromError, or with no reason, and checks the match it stands for
TEST_CASE("Sema: passing a None on with <-|", "[sema]") {
    using Codes = std::vector<std::string>;
    const std::string sums =
        "type Why <- Odd | Big; "
        "type Bad <- Wrapped[why :: Why] | Unknown; "
        "let (n :: i64) -> half -> (r :: Maybe[i64, Why]) { (None <- [Odd]) -| } "
        "let (n :: i64) -> bare -> (r :: Maybe[i64]) { None -| } "
        "let (n :: i64) -> check -> (r :: Maybe[[], Why]) { Some -| } ";
    const std::string converts = "let (w :: Why) -> fromError -> (b :: Bad) { (Wrapped <- [why <- w]) -| } ";
    // let, assignment, a compound, discarding a Maybe[[], E], and a destructuring
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Why]) { let h <-| half(n); let t :: mut <- 0; t <-| half(h); t +<-| half(t); _ <-| check(n); (Some <- [t]) -| }").empty());
    CHECK(semaCodes(sums + "let () -> pair -> (r :: Maybe[[i64, i64], Why]) { (Some <- [[1, 2]]) -| } let () -> f -> (r :: Maybe[i64, Why]) { let [a, b] <-| pair(); (Some <- [a + b]) -| }").empty());
    // the binding has the Some's type, which a written one has to match
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Why]) { let h :: i64 <-| half(n); (Some <- [h]) -| }").empty());
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Why]) { let h :: bool <-| half(n); (Some <- [1]) -| }") != Codes{});
    // no reason passes on into no reason, a fromError converts one, and start takes any
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64]) { let h <-| bare(n); (Some <- [h]) -| }").empty());
    CHECK(semaCodes(sums + converts + "let (n :: i64) -> f -> (r :: Maybe[i64, Bad]) { let h <-| half(n); (Some <- [h]) -| }").empty());
    CHECK(semaCodes(sums + "let () -> start -> (c :: i64) { let h <-| half(2); let b <-| bare(2); 0 -| }").empty());
    // inside a loop or an arm, a None still leaves the function
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Why]) { repeat (i) <- [0, ..., <n] { match (i > 2) { true -> { let h <-| half(i); } false -> { } } } (Some <- [n]) -| }").empty());
    // what doesn't fit, and where it can't go
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64]) { let x <-| n; (Some <- [x]) -| }") == Codes{"S166"});
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: i64) { let x <-| half(n); x -| }") == Codes{"S167"});
    CHECK(semaCodes(sums + "let g <-| half(2);") == Codes{"S167"});
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Why]) { let x <-| bare(n); (Some <- [x]) -| }") == Codes{"S168"});
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64]) { let x <-| half(n); (Some <- [x]) -| }") == Codes{"S168"});
    CHECK(semaCodes(sums + "let (n :: i64) -> f -> (r :: Maybe[i64, Bad]) { let x <-| half(n); (Some <- [x]) -| }") == Codes{"S169"});
    // a fromError is a protocol's function, so a generic can ask for one
    CHECK(semaCodes(sums + converts + "let [E, T :: ErrorExpressible[E]] (e :: E) -> lift -> (r :: T) { fromError(e) -| } let b :: Bad <- lift(Odd);").empty());
}
