#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks that assignments and compound assignments keep the place's type, and that a discard takes anything
TEST_CASE("Sema: assignments", "[sema]") {
    CHECK(semaErrors("let x :: mut <- 1; x <- 2;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; x <- true;") == 1);
    CHECK(semaErrors("let x :: mut <- 1; x +<- 2;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; x +<- 2.0;") == 1);
    CHECK(semaErrors("let x :: mut <- 1.0; x <<<- 2;") == 1);
    CHECK(semaErrors("let x :: mut <- 1; x **<- 2;") == 1);
    CHECK(semaErrors("_ <- 1 + 2;") == 0);
    CHECK(semaErrors("let x <- _ + 1;") == 1);
}

// checks that only mut bindings and parameters can be assigned to, and that uninitialized bindings have to be mut
TEST_CASE("Sema: mutability", "[sema]") {
    CHECK(semaErrors("let x <- 1; x <- 2;") == 1);
    CHECK(semaErrors("let x <- 1; x +<- 2;") == 1);
    CHECK(semaErrors("let (n :: i64) -> f -> () { n <- 2; }") == 1);
    CHECK(semaErrors("let (n :: mut i64) -> f -> () { n <- 2; }") == 0);
    CHECK(semaErrors("let () -> f -> () { } f <- 2;") == 1);
    CHECK(semaErrors("let x :: i64 <- _;") == 1);
    CHECK(semaErrors("let x :: mut i64 <- _; x <- 5;") == 0);
    CHECK(semaErrors("let x :: mut <- 1; { x <- 2; }") == 0);
    CHECK(semaErrors("let (n :: Point) -> f -> () { n <- 2; }") == 2);
}

// checks that a value can't be dropped without an explicit discard
TEST_CASE("Sema: discards", "[sema]") {
    const std::string fns = "let (a :: i64) -> inc -> (r :: i64) { a + 1 -| } let () -> tick -> () { } ";
    CHECK(semaErrors(fns + "inc(1);") == 1);
    CHECK(semaErrors(fns + "_ <- inc(1);") == 0);
    CHECK(semaErrors(fns + "tick();") == 0);
    CHECK(semaErrors(fns + "1 + 2;") == 1);
    CHECK(semaErrors(fns + "1 |> inc;") == 1);
    CHECK(semaErrors(fns + "y;") == 1);
}

// checks handles: arrays on the heap and pointers, how they're made, indexed, dereferenced, compared, and what mut means on them
TEST_CASE("Sema: handles", "[sema]") {
    // a length the program only knows at run time, which makes an array on the heap
    const std::string K = "let k :: mut i64u <- 3; ";
    CHECK(symbolType(K + "let xs <- arr[k, mut i64]();", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let xs <- arr[k, i8](1);", "xs") == "arr[i8]");
    CHECK(symbolType(K + "let xs <- arr[i64]([1, 2, 3]);", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let p <- ptr[i64](5);", "p") == "ptr[i64]");
    CHECK(symbolType(K + "let m <- arr[k, mut arr[i64]](arr[i64]([1]));", "m") == "arr[arr[i64]]");
    CHECK(symbolType(K + "let n :: mut i8u <- 3; let xs <- arr[n, i64]();", "xs") == "arr[i64]");
    CHECK(symbolType(K + "let xs <- [1, 2] |> arr[i64];", "xs") == "arr[i64]");
    // a length the program knows when it compiles makes a fixed array
    CHECK(symbolType("let xs <- arr[3, i64](7);", "xs") == "arr[3, i64]");
    CHECK(symbolType("let N <- 2 + 2; let xs <- arr[N, i64]();", "xs") == "arr[4, i64]");
    CHECK(semaErrors("let xs <- arr[3, mut i64](_); xs[0] <- 1;") == 0);
    CHECK(semaErrors("let xs <- arr[3, i64](); xs[0] <- 1;") == 1);
    // making them wrong
    CHECK(semaErrors("let n :: mut <- 3; let xs <- arr[n, i64]();") == 1);
    CHECK(semaErrors("let xs <- arr[true, i64]();") == 1);
    CHECK(semaErrors(K + "let xs <- arr[mut i64](k, 0);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64](true);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64]();") == 1);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](2, 3);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](true);") == 1);
    CHECK(semaErrors(K + "let ys <- [1, 2]; let xs <- arr[i8](ys);") == 1);
    CHECK(semaErrors(K + "let xs <- arr[i64]([1, 2], 0);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](1, 2);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](true);") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](v <- 1);") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]]();") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]](ptr[i64](1));") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, mut i64](_);") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](_);") == 1);
    CHECK(semaErrors(K + "let ps <- arr[k, mut ptr[i64]](_);") == 1);
    CHECK(semaErrors(K + "let p :: ptr[A, i64] <- ptr[i64](1);") == 1);
    // using them
    CHECK(symbolType(K + "let xs <- arr[k, i64](); let a <- xs[2];", "a") == "i64");
    CHECK(symbolType(K + "let xs <- arr[k, i64](); let n <- xs.len();", "n") == "i64u");
    CHECK(symbolType(K + "let p <- ptr[i64](5); let v <- p[];", "v") == "i64");
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); let a <- xs[9];") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); let a <- xs[];") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](5); let a <- p[0];") == 1);
    CHECK(semaErrors(K + "let p <- ptr[i64](5); let n <- p.len();") == 1);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i64](); let s <- a = b; let d <- a == b;") == 0);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i64](); let s <- a < b;") == 0);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- arr[k, i8](); let s <- a = b;") == 1);
    // mut sits where it says, and a binding left to inference writes what the call says
    CHECK(semaErrors(K + "let xs <- arr[k, mut i64](); xs[0] <- 1;") == 0);
    CHECK(semaErrors(K + "let xs <- arr[k, i64](); xs[0] <- 1;") == 1);
    CHECK(semaErrors(K + "let xs :: arr[i64] <- arr[k, mut i64](); xs[0] <- 1;") == 1);
    CHECK(semaErrors(K + "let p <- ptr[mut i64](1); p[] <- 2;") == 0);
    CHECK(semaErrors(K + "let p <- ptr[i64](1); p[] <- 2;") == 1);
    CHECK(semaErrors(K + "let p :: mut ptr[i64] <- ptr[i64](1); p <- ptr[i64](2);") == 0);
    CHECK(semaErrors(K + "let p <- ptr[i64](1); p <- ptr[i64](2);") == 1);
    CHECK(semaErrors(K + "let m <- arr[k, mut arr[mut i64]](arr[k, mut i64]()); m[0][1] <- 3;") == 0);
    CHECK(semaErrors(K + "let m <- arr[k, mut arr[i64]](arr[k, i64]()); m[0][1] <- 3;") == 1);
    // nothing proves an uninitialized handle is written before it's freed yet
    CHECK(semaErrors(K + "let xs :: mut arr[i64] <- _;") == 1);
    CHECK(semaErrors(K + "let ps :: arr[2, mut ptr[i64]] <- _;") == 1);
}

// checks which handles go on the stack: a binding in a function made with a size the program knows, up to 4 KiB, that never moves or is replaced
TEST_CASE("Sema: handles on the stack", "[sema]") {
    auto isStacked = [](const std::string& input, std::string_view name) {
        Checked checked(input);
        for (auto& symbol : checked.sema.allSymbols()) {
            if (symbol.name == name) return checked.sema.isOnStack(&symbol);
        }
        return false;
    };
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 3; ";
    CHECK(isStacked(body + "let xs <- arr[i64]([1, 2, 3]); }", "xs"));
    CHECK(isStacked(body + "let p <- ptr[i64](1); }", "p"));
    CHECK(isStacked(body + "let big <- arr[512, i64](); let xs <- arr[i64](big); }", "xs"));
    CHECK(!isStacked(body + "let big <- arr[513, i64](); let xs <- arr[i64](big); }", "xs"));
    CHECK(!isStacked(body + "let xs <- arr[k, i64](); }", "xs"));
    CHECK(!isStacked(body + "let xs <- arr[i64]([1, 2]); let ys <- xs; }", "xs"));
    CHECK(!isStacked(body + "let xs :: mut <- arr[i64]([1, 2]); xs <- arr[i64]([3]); }", "xs"));
    CHECK(!isStacked("let () -> f -> (r :: arr[i64]) { let xs <- arr[i64]([1]); xs -| }", "xs"));
    CHECK(!isStacked("let xs <- arr[i64]([1]);", "xs"));
    // what a view can replace whole might be freed through it, so it stays on the heap
    CHECK(!isStacked("let (r :: peek mut arr[i64]) -> renew -> () { } " + body + "let xs :: mut <- arr[i64]([1]); renew(xs); }", "xs"));
    CHECK(!isStacked(body + "let xs :: mut <- arr[i64]([1]); let v :: peek mut <- xs; }", "xs"));
    CHECK(isStacked(body + "let xs <- arr[i64]([1]); let v :: peek <- xs; }", "xs"));
}

// checks ownership: bindings own what they hold and moving hands it on, inputs borrow unless they're unscoped, which have to hand it on, and matches and loops agree on what moved
TEST_CASE("Sema: ownership", "[sema]") {
    const std::string K = "let k :: mut i64u <- 3; ";
    const std::string body = "let () -> f -> () { ";
    // moves and uses after them
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let b <- a; }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let b <- a; let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + body + "let a :: mut <- arr[k, i64](); let b <- a; a <- arr[k, i64](); let n <- a.len(); }") == 0);
    CHECK(semaErrors(K + body + "let a <- ptr[i64](1); let ps <- [a, a]; }") == 1);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let p <- ptr[arr[i64]](a); let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + body + "let x <- 1; let y <- x; let z <- x; }") == 0);
    CHECK(semaErrors(K + body + "let xs <- arr[k, i64](); let a <- xs[0]; let b <- xs[1]; }") == 0);
    // what can't move
    CHECK(semaErrors(K + body + "let ps <- arr[k, mut ptr[i64]](ptr[i64](1)); let p <- ps[0]; }") == 1);
    CHECK(semaErrors(K + body + "let p <- ptr[ptr[i64]](ptr[i64](1)); let q <- p[]; }") == 1);
    CHECK(semaErrors(K + "let table <- arr[k, i64](); let () -> f -> () { let t <- table; }") == 1);
    CHECK(semaErrors(K + "let a <- arr[k, i64](); let b <- a;") == 1);
    // inputs borrow, unscoped ones take over and have to hand it on, and outputs move out
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> total -> (r :: i64u) { xs.len() -| } " + body + "let a <- arr[k, i64](); _ <- total(a); _ <- total(a); }") == 0);
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> keep -> (r :: arr[i64]) { xs -| }") == 1);
    CHECK(semaErrors(K + "let (xs :: arr[i64]) -> keep -> () { let b <- xs; }") == 1);
    CHECK(semaErrors(K + "let (xs :: mut arr[i64]) -> swap -> () { xs <- arr[k, i64](); }") == 1);
    CHECK(semaErrors(K + "let (xs :: arr[mut i64]) -> zero -> () { xs[0] <- 0; }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> drop -> () { let given <- xs; }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> lose -> () { }") == 1);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| } " + body + "let a :: mut <- arr[k, i64](); a <- keep(a); let n <- a.len(); }") == 0);
    CHECK(semaErrors(K + "let (xs :: unscoped arr[i64]) -> keep -> (r :: arr[i64]) { xs -| } " + body + "let a <- arr[k, i64](); _ <- keep(a); let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + "let (n :: unscoped i64) -> f -> () { }") == 1);
    CHECK(semaErrors(K + "let xs :: unscoped arr[i64] <- arr[k, i64]();") == 1);
    CHECK(semaErrors(K + "let () -> make -> (r :: arr[i64]) { arr[k, i64]() -| }") == 0);
    CHECK(semaErrors(K + "let () -> make -> (r :: unscoped arr[i64]) { arr[k, i64]() -| }") == 0);
    // a move in some arms of a match is a move after it, which an unscoped input can't have
    CHECK(semaErrors(K + "let (c :: bool) -> f -> () { let a <- arr[k, i64](); match (c) { true -> { let b <- a; } false -> { } } }") == 0);
    CHECK(semaErrors(K + "let (c :: bool) -> f -> () { let a <- arr[k, i64](); match (c) { true -> { let b <- a; } false -> { } } let n <- a.len(); }") == 1);
    CHECK(semaErrors(K + "let (c :: bool, xs :: unscoped arr[i64]) -> f -> (r :: arr[i64]) { match (c) { true -> { xs -| f } false -> { } } arr[k, i64]() -| }") == 1);
    CHECK(semaErrors(K + "let (c :: bool, xs :: unscoped arr[i64]) -> f -> (r :: arr[i64]) { match (c) { true -> { xs -| f } false -> { xs -| f } } }") == 0);
    // a binding from outside a loop has to hold a value at the end of every iteration
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let i :: mut <- 0; repeat (i < 3) { let b <- a; i +<- 1; } }") == 1);
    CHECK(semaErrors(K + body + "let a :: mut <- arr[k, i64](); let i :: mut <- 0; repeat (i < 3) { let b <- a; a <- arr[k, i64](); i +<- 1; } }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); repeat { let b <- a; -| repeat } }") == 0);
    // a binder borrows the subject, until it's moved out, which moves the subject into the arm's names on that arm's path alone
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); match (a) { b -> { let c <- b; } } }") == 0);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); match (a) { b -> { let c <- b; _ <- a.len(); } } }") == 1);
    CHECK(semaErrors(K + body + "let a <- arr[k, i64](); let n <- [a, 1]; match (n) { [b, 1] -> { let c <- b; } [_, _] -> { } } }") == 0);
    CHECK(semaErrors(K + "let (a :: arr[i64]) -> f -> () { match (a) { b -> { let c <- b; } } }") == 1);
}

// checks views: what they view, writing through them, the paths they keep in place while they're live, and returning them
TEST_CASE("Sema: views", "[sema]") {
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 2; ";
    // a view is of a place, writes only what that place lets it, and reads as what it views
    CHECK(semaErrors(body + "let x :: mut <- 1; let v :: peek mut <- x; v <- v + 1; }") == 0);
    CHECK(semaErrors(body + "let x <- 1; let v :: peek mut <- x; }") == 1);
    CHECK(semaErrors(body + "let x <- 1; let v :: peek <- x; v <- 2; }") == 1);
    CHECK(semaErrors(body + "let v :: peek <- 1 + 2; }") == 1);
    CHECK(semaErrors(body + "let v :: peek i64 <- _; }") == 1);
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let v :: peek <- xs; let n <- v.len(); }") == 0);
    CHECK(symbolType(body + "let xs <- arr[k, i64](); let v :: peek <- xs[1]; }", "v") == "i64");
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let v :: peek <- xs; let ys <- v; }") == 1);
    // inputs that are views, written or of an owning type, and the mutability what's passed needs
    const std::string bump = "let (n :: peek mut i64) -> bump -> () { n +<- 1; } ";
    CHECK(semaErrors(bump + body + "let x :: mut <- 1; bump(x); }") == 0);
    CHECK(semaErrors(bump + body + "let x <- 1; bump(x); }") == 1);
    CHECK(semaErrors(bump + body + "bump(1); }") == 0);
    const std::string zero = "let (xs :: arr[mut i64]) -> zero -> () { xs[0] <- 0; } ";
    CHECK(semaErrors(zero + body + "let xs <- arr[k, mut i64](); zero(xs); }") == 0);
    CHECK(semaErrors(zero + body + "let xs <- arr[k, i64](); zero(xs); }") == 1);
    CHECK(semaErrors(zero + body + "zero(arr[k, i64]()); }") == 0);
    // nothing a live view points into can be freed or moved, where only memory going away matters
    const std::string grid = body + "let g <- arr[k, mut arr[mut i64]](arr[k, mut i64](1)); ";
    CHECK(semaErrors(grid + "let row :: peek <- g[1]; let ys <- g; let n <- row.len(); }") == 1);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; g[1] <- arr[k, mut i64](2); let n <- e + 1; }") == 1);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; g[0] <- arr[k, mut i64](2); let n <- e + 1; }") == 0);
    CHECK(semaErrors(grid + "let i :: mut i64u <- 0; let e :: peek <- g[i][0]; g[0] <- arr[k, mut i64](2); let n <- e + 1; }") == 1);
    // a view of the place itself follows whatever's put there, so replacing it is fine
    CHECK(semaErrors(grid + "let row :: peek <- g[1]; g[1] <- arr[k, mut i64](2); let n <- row.len(); }") == 0);
    CHECK(semaErrors(grid + "let row :: peek mut <- g[1]; row[0] <- 5; g[1][0] <- 6; let n <- row.len(); }") == 0);
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; let n <- e + 1; g[1] <- arr[k, mut i64](2); }") == 0);
    CHECK(semaErrors(grid + "let whole :: peek <- g; g[1] <- arr[k, mut i64](2); let n <- whole.len(); }") == 0);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let v :: peek <- xs; xs <- arr[k, i64](); let n <- v.len(); }") == 0);
    CHECK(semaErrors(body + "let p :: mut <- ptr[arr[i64]](arr[k, i64]()); let v :: peek <- p[]; p <- ptr[arr[i64]](arr[k, i64]()); let n <- v.len(); }") == 1);
    const std::string replace = "let (g :: arr[mut arr[i64]]) -> renew -> () { } ";
    CHECK(semaErrors(replace + grid + "let e :: peek <- g[1][0]; renew(g); let n <- e + 1; }") == 1);
    CHECK(semaErrors(replace + grid + "let e :: peek <- g[1][0]; renew(g); }") == 0);
    // a loop keeps a view from before it live all the way round
    CHECK(semaErrors(grid + "let e :: peek <- g[1][0]; let i :: mut <- 0; repeat (i < 2) { let n <- e + 1; g[1] <- arr[k, mut i64](2); i +<- 1; } }") == 1);
    // a function yields a view of one of its inputs, which keeps the arguments in place at the call
    const std::string longest = "let (a :: arr[i64], b :: arr[i64]) -> longest -> (r :: peek arr[i64]) { match (a.len() >= b.len()) { true -> { a -| longest } false -> { b -| longest } } } ";
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let b <- arr[k, i64](); let l :: peek <- longest(a, b); let n <- l.len(); }") == 0);
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let b <- arr[k, i64](); let l :: peek <- longest(a, b); let c <- b; let n <- l.len(); }") == 1);
    CHECK(semaErrors(longest + body + "let a <- arr[k, i64](); let l :: peek <- longest(a, arr[k, i64]()); }") == 1);
    CHECK(semaErrors("let () -> own -> (r :: peek arr[i64]) { let k :: mut i64u <- 2; let xs <- arr[k, i64](); xs -| }") == 1);
    // an unscoped binding has to be moved before its scope ends, and can't be at the top
    CHECK(semaErrors(body + "let buf :: unscoped arr[i64] <- arr[k, i64](); let kept <- buf; }") == 0);
    CHECK(semaErrors(body + "let buf :: unscoped arr[i64] <- arr[k, i64](); }") == 1);
    CHECK(semaErrors(body + "let n :: unscoped i64 <- 1; }") == 1);
    // a view is only made in a function, since a top-level one would outlive what any function can free
    CHECK(semaErrors("let g <- 1; let v :: peek <- g;") == 1);
}

// checks addresses: what they're of, their types, comparing them, and where they can go
TEST_CASE("Sema: addresses", "[sema]") {
    const std::string body = "let () -> f -> () { let k :: mut i64u <- 2; ";
    // an address is of a place, and a handle's is what it holds, through every pointer
    CHECK(symbolType(body + "let n <- 1; let a <- addr n; }", "a") == "addr[i64]");
    CHECK(symbolType(body + "let xs <- arr[k, i64](); let a <- addr xs; }", "a") == "addr[arr[i64]]");
    CHECK(symbolType(body + "let p <- ptr[ptr[i64]](ptr[i64](1)); let a <- addr p; }", "a") == "addr[i64]");
    CHECK(symbolType(body + "let xs <- [1, 2]; let a <- addr xs[1]; }", "a") == "addr[i64]");
    CHECK(semaErrors(body + "let a <- addr 5; }") == 1);
    CHECK(semaErrors(body + "let a :: addr[ptr[i64]] <- _; }") >= 1);
    // addresses compare and order, and nothing else
    CHECK(semaErrors(body + "let n <- 1; let m <- 2; let same <- addr n = addr m; let less <- addr n < addr m; }") == 0);
    CHECK(semaErrors(body + "let n <- 1; let a <- addr n + addr n; }") == 1);
    CHECK(semaErrors(body + "let n <- 1; let xs <- arr[k, i64](); let same <- addr n = addr xs; }") == 1);
    // an address names one place for as long as it's used, so it's never mut, and never at the top
    CHECK(semaErrors(body + "let n <- 1; let a :: mut <- addr n; }") == 1);
    CHECK(semaErrors("let g <- 1; let a <- addr g;") == 1);
    // nothing an address names can be freed or moved while it's used, where an array's address names its elements
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let a <- addr xs; xs <- arr[k, i64](); let b <- a = a; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let a <- addr xs; let b <- a = a; xs <- arr[k, i64](); }") == 0);
    CHECK(semaErrors(body + "let xs <- arr[k, i64](); let a <- addr xs; let ys <- xs; let b <- a = a; }") == 1);
    CHECK(semaErrors(body + "let x :: mut <- 1; let a <- addr x; x <- 2; let b <- a = a; }") == 0);
    CHECK(semaErrors(body + "let ys <- arr[k, i64](); let both <- [addr ys, addr ys]; let zs <- ys; let b <- both[0] = both[1]; }") == 1);
    // a handle holding addresses names what it was made from, so nothing it names moves while it's used
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let hs <- arr[k, addr[i64]](addr xs[0]); xs <- arr[k, i64](); let b <- hs[0] = hs[1]; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let p <- addr xs[0] |> ptr[addr[i64]]; xs <- arr[k, i64](); let b <- p[] = p[]; }") == 1);
    CHECK(semaErrors(body + "let xs :: mut <- arr[k, i64](); let hs <- arr[addr[i64]]([addr xs[0]]); let b <- hs[0] = hs[0]; xs <- arr[k, i64](); }") == 0);
    CHECK(semaErrors(body + "let n <- 1; let hs :: mut <- arr[k, addr[i64]](addr n); }") == 1);
    CHECK(semaErrors("let g <- 1; let p <- ptr[addr[i64]](addr g);") >= 1);
    // an address goes into a function and back out only when it names one of the inputs
    const std::string head = "let (xs :: arr[i64]) -> head -> (a :: addr[i64]) { addr xs[0] -| head } ";
    CHECK(semaErrors(head + body + "let xs <- arr[k, i64](); let a <- head(xs); let b <- a = a; }") == 0);
    CHECK(semaErrors(head + body + "let xs <- arr[k, i64](); let a <- head(xs); let ys <- xs; let b <- a = a; }") == 1);
    CHECK(semaErrors("let () -> own -> (a :: addr[i64]) { let n <- 1; addr n -| own }") == 1);
    CHECK(semaErrors("let (n :: i64) -> copy -> (a :: addr[i64]) { addr n -| copy }") == 1);
    CHECK(semaErrors("let (a :: addr[i64]) -> same -> (r :: addr[i64]) { a -| same }") == 0);
    const std::string keep = "let (a :: addr[i64]) -> keep -> (r :: ptr[addr[i64]]) { ptr[addr[i64]](a) -| keep } ";
    CHECK(semaErrors(keep + body + "let xs :: mut <- arr[k, i64](); let p <- keep(addr xs[0]); xs <- arr[k, i64](); let b <- p[] = p[]; }") == 1);
    CHECK(semaErrors("let () -> own -> (r :: ptr[addr[i64]]) { let n <- 1; ptr[addr[i64]](addr n) -| own }") == 1);
}

TEST_CASE("Sema: scoped inputs", "[sema]") {
    // a scoped input takes over what it's given, so it moves on some paths and is freed on the others, and its caller's argument moves in
    CHECK(semaErrors("let (xs :: scoped arr[i64], k :: bool) -> f -> (r :: arr[i64]) { match (k) { true -> { xs -| } false -> { arr[i64]([0]) -| } } -| }") == 0);
    CHECK(semaErrors("let (xs :: scoped arr[i64]) -> f -> (r :: i64) { 0 -| }") == 0);
    CHECK(semaCodes("let (xs :: scoped arr[i64]) -> f -> (r :: i64) { 0 -| } let () -> g -> (r :: i64) { let ys <- arr[i64]([1]); let k <- f(ys); ys[0] -| }") == std::vector<std::string>{"S083"});
    CHECK(semaCodes("let (xs :: unscoped arr[i64]) -> f -> (r :: i64) { 0 -| }") == std::vector<std::string>{"S084"});
    // only an input that owns memory can be scoped, since a binding already is and an output is its caller's
    CHECK(firstMessage("let () -> f -> () { let xs :: scoped arr[i64] <- arr[i64]([1]); }") == "cherimoya requires 'scoped' to be on an input, please remove it, since a binding is already freed at the end of its scope");
    CHECK(firstMessage("let () -> f -> (r :: scoped arr[i64]) { arr[i64]([1]) -| }") == "cherimoya requires 'scoped' to be on an input, please remove it, since an output is its caller's to free");
    CHECK(firstMessage("let (n :: scoped i64) -> f -> (r :: i64) { n -| }") == "cherimoya requires a scoped input to hold an array or a pointer, please remove 'scoped'");
}

TEST_CASE("Sema: a value taken over is given once", "[sema]") {
    const std::string fns = "type B <- [xs :: arr[i64]]; let (a :: unscoped B, b :: B) -> plus -> (r :: B) { a -| } let (a :: scoped B, b :: scoped B) -> both -> (r :: i64) { 0 -| } let (a :: B, b :: B) -> views -> (r :: i64) { 0 -| } let (a :: unscoped B, xs :: arr[i64]) -> part -> (r :: B) { a -| } ";
    const std::string made = "let b :: B <- [xs <- arr[i64]([2])]; let d :: B <- [xs <- arr[i64]([3])]; ";
    // a call borrows a value as many times as it likes, or takes it over once
    CHECK(semaErrors(fns + "let () -> g -> () { " + made + "let n <- views(b, b); let c <- plus(b, d); }") == 0);
    CHECK(firstMessage(fns + "let () -> g -> () { " + made + "let c <- plus(b, b); }") == "cherimoya requires a value 'plus' takes over to be given to it once, please give it something else here, since 'plus' could free 'b' while it still has it");
    // taking it over twice, or giving a part of it too, is the same mistake, reported once
    CHECK(semaCodes(fns + "let () -> g -> () { " + made + "let n <- both(b, b); }") == std::vector<std::string>{"S141"});
    CHECK(semaCodes(fns + "let () -> g -> () { " + made + "let c <- part(b, b.xs); }") == std::vector<std::string>{"S141"});
    // an operator's operands are a call's arguments too
    CHECK(semaCodes("type B <- [xs :: arr[i64]]; let (a :: unscoped B, b :: B) -> + -> (r :: B) { a -| } let () -> g -> () { let b :: B <- [xs <- arr[i64]([2])]; let c <- b + b; }") == std::vector<std::string>{"S141"});
}
