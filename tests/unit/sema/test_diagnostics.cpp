#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks that what sema can't check yet is reported once and poisons silently from there
TEST_CASE("Sema: unsupported forms", "[sema]") {
    CHECK(semaErrors("type Shows <- [let (a :: i64) -> show -> (r :: i64)];") == 1);
    CHECK(semaErrors("import [List] <- list;") == 1);
    CHECK(semaErrors("type Small[T] <- T {s : s < 10};") == 1);
    CHECK(semaErrors("let x <- 0; repeat (i) <- x { }") == 1);
    CHECK(semaErrors("let (a :: i64, b :: i64) -> + -> (r :: i64) { a -| }") == 1);
    // a keyword as a function's name is the parser's one error, which names it as a keyword, while and, or, and not are plain names
    Checked keyword("let () -> wit -> () { }");
    REQUIRE(keyword.diag.errorCount() == 1);
    CHECK(keyword.diag.all()[0].message == "cherimoya expected a function name (an identifier or an overloadable operator) in 'let (inputs) -> name -> (outputs) { body }', got the keyword 'wit' instead");
    CHECK(semaErrors("let () -> and -> () { } let () -> or -> () { } let () -> not -> () { }") == 0);
}

// checks that other languages' type names and the old ones get cherimoya's name, and the protocols that aren't here yet say so
TEST_CASE("Sema: type habits", "[sema]") {
    CHECK(firstMessage("let n :: int <- 5;") == "cherimoya uses 'i64' for a 64-bit signed integer instead of 'int' as follows: 'let n :: i64 <- 5;'");
    CHECK(firstMessage("let x <- float(3);") == "cherimoya uses 'f64' for a 64-bit float instead of 'float' as follows: 'f64(3)'");
    CHECK(firstMessage("let (c :: char) -> f -> () { }") == "cherimoya uses 'ascii' for an ASCII character instead of 'char' as follows: 'c :: ascii'");
    CHECK(firstMessage("let () -> f -> (w :: boolf) { 0.5 -| }") == "cherimoya uses 'fool' for a fuzzy boolean instead of 'boolf' as follows: 'w :: fool'");
    CHECK(firstMessage("let xs :: arr[3, u8] <- [1, 2, 3];") == "cherimoya uses 'i8u' for an 8-bit unsigned integer instead of 'u8' as follows: 'let xs :: arr[3, i8u] <- [1, 2, 3];'");
    CHECK(firstMessage("let n :: size_t <- 5;") == "cherimoya uses 'i64u' for a 64-bit unsigned integer instead of 'size_t' as follows: 'let n :: i64u <- 5;'");
    CHECK(firstMessage("let s :: string <- \"hi\";") == "cherimoya uses 'arr[i8u]' for a string of UTF-8 bytes instead of 'string' as follows: 'let s :: arr[i8u] <- \"hi\";'");
    // the habit is the only error, since it stands for the type it meant
    CHECK(semaCodes("let n :: long <- 5; let m :: i64 <- n + 1;") == std::vector<std::string>{"S102"});
    CHECK(semaCodes("let d :: double <- 1.5;") == std::vector<std::string>{"S102"});
    CHECK(semaCodes("let b :: boolean <- true;") == std::vector<std::string>{"S102"});
    // a name the program declares is its own
    CHECK(semaErrors("let (x :: i64) -> int -> (r :: i64) { x -| } let y <- int(2);") == 0);
    CHECK(firstMessage("let t :: tool <- indet; repeat (t) { }") == "cherimoya requires a loop's condition to be a bool, please match the tool to decide what 'indet' does");
    CHECK(firstMessage("let n :: Int <- 5;") == "cherimoya doesn't support 'Int' as a type yet, which will take any signed integer, please bound a type parameter by it, like '[T :: Int]', or use a type like 'i64'");
    CHECK(firstMessage("let c :: Char <- 'a';") == "cherimoya doesn't support 'Char' as a type yet, which will take 'ascii' or 'rune', please bound a type parameter by it, like '[T :: Char]', or use a type like 'ascii'");
    CHECK(semaCodes("let s :: String <- \"hi\";") == std::vector<std::string>{"N039"});
    CHECK(semaCodes("let n :: Unsigned <- 5;") == std::vector<std::string>{"N039"});
}

// checks that each fix rewrites the source into what its diagnostic asks for
TEST_CASE("Sema: fixes", "[sema]") {
    // the lexer's spacing and the parser's shapes
    CHECK(fixed("let x <--1;") == "let x <- -1;");
    CHECK(fixed("let e <- ();") == "let e <- [];");
    CHECK(fixed("let t <- (1, 2);") == "let t <- [1, 2];");
    CHECK(fixed("let x :: mut i64;") == "let x :: mut i64 <- _;");
    CHECK(fixed("let r <- [lo <- 1, ..., 5];") == "let r <- [1, ..., 5];");
    // arrays
    CHECK(fixed("let xs <- [1, 2]; xs[0] <- 3;") == "let xs :: mut <- [1, 2]; xs[0] <- 3;");
    CHECK(fixed("let xs :: arr[2, i64] <- [1, 2]; xs[0] <- 3;") == "");
    CHECK(fixed("let xs <- [1, 2]; let i <- 1; let a <- xs[i];") == "let xs <- [1, 2]; let i <- 1; let a <- xs[i64u(i)];");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.len;") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- len(xs);") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- len(xs[0 + 0] + 1);") == "let xs <- [1, 2]; let n <- (xs[0 + 0] + 1).len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs |> len;") == "let xs <- [1, 2]; let n <- xs |> .len;");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.size();") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs.length;") == "let xs <- [1, 2]; let n <- xs.len();");
    CHECK(fixed("let xs <- [1, 2]; let n <- xs |> .count;") == "let xs <- [1, 2]; let n <- xs |> .len;");
    CHECK(fixed("let x <- 5; let n <- x.size();") == "");
    // another language's ranges
    CHECK(fixed("let n <- 5; let r <- 0..n;") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let n <- 5; let r <- 0..n;", 1) == "let n <- 5; let r <- [0, ..., n];");
    CHECK(fixed("let n <- 5; let r <- 0..<n;") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let n <- 5; let r <- 0..=n;") == "let n <- 5; let r <- [0, ..., n];");
    CHECK(fixed("let n <- 5; let r <- [0..n];") == "let n <- 5; let r <- [0, ..., <n];");
    CHECK(fixed("let r <- 0..;") == "let r <- [0, ...];");
    CHECK(fixed("let r <- range(n);") == "let r <- [0, ..., <n];");
    CHECK(fixed("let r <- range(2, n);") == "let r <- [2, ..., <n];");
    CHECK(fixed("let r <- range(0, n, 2);") == "let r <- [0, 0 + 2, ..., <n];");
    CHECK(fixed("let r <- range(n, 0, -1);") == "let r <- [n, n - 1, ..., >0];");
    CHECK(fixed("let n :: mut <- 3; let xs <- arr[n, i64]();") == "let n :: mut <- 3; let xs <- arr[i64u(n), i64]();");
    CHECK(fixed("let n :: mut i64u <- 3; let xs <- arr[mut i64](n, 0);") == "let n :: mut i64u <- 3; let xs <- arr[n, mut i64](0);");
    // arguments and defaults
    const std::string add = "let (a :: i64, b :: i64) -> add -> (r :: i64) { a + b -| } ";
    CHECK(fixed(add + "let x <- add(a <- 1, 2);") == "");
    CHECK(fixed("let x <- i32(v <- 1);") == "let x <- i32(1);");
    CHECK(fixed("let () -> g -> (r :: i64 <- 1) { 1 -| }") == "let () -> g -> (r :: i64) { 1 -| }");
    // both ways to parenthesize a mix that needs it
    CHECK(fixed("let a <- 1; let b <- 2; let c <- 3; let x <- a = b != c;") == "let a <- 1; let b <- 2; let c <- 3; let x <- (a = b) != c;");
    CHECK(fixed("let a <- 1; let b <- 2; let c <- 3; let x <- a = b != c;", 1) == "let a <- 1; let b <- 2; let c <- 3; let x <- a = (b != c);");
    CHECK(fixed("let x <- a $ b + c >>= d;") == "let x <- (a $ b + c) >>= d;");
    CHECK(fixed("let x <- a $ b + c >>= d;", 1) == "let x <- a $ (b + c >>= d);");
    // sema's discards, mutability, catch-alls, and cutoffs
    CHECK(fixed("let () -> f -> (r :: i64) { 1 -| }\nlet () -> g -> () { f(); }") == "let () -> f -> (r :: i64) { 1 -| }\nlet () -> g -> () { _ <- f(); }");
    CHECK(fixed("let () -> g -> () { let x <- 1; x <- 2; }") == "let () -> g -> () { let x :: mut <- 1; x <- 2; }");
    CHECK(fixed("let () -> g -> () { let x :: i64 <- 1; x <- 2; }") == "let () -> g -> () { let x :: mut i64 <- 1; x <- 2; }");
    CHECK(fixed("let (n :: i64) -> g -> () { n <- 2; }") == "let (n :: mut i64) -> g -> () { n <- 2; }");
    CHECK(fixed("let n <- 3; match (n) { 0 -> { } }") == "let n <- 3; match (n) { 0 -> { } _ -> { } }");
    CHECK(fixed("let n <- 3;\nmatch (n) {\n    0 -> { }\n}\n") == "let n <- 3;\nmatch (n) {\n    0 -> { }\n    _ -> { }\n}\n");
    CHECK(fixed("let a :: fool <- 0.3; match { (a) -> { } }") == "let a :: fool <- 0.3; match { (a > 0.5) -> { } }");
    CHECK(fixed("let a :: fool <- 0.3; match { (a && 0.9) -> { } }") == "let a :: fool <- 0.3; match { ((a && 0.9) > 0.5) -> { } }");
    CHECK(fixed("let a :: fool <- 0.3; let b <- bool(a);") == "let a :: fool <- 0.3; let b <- a > 0.5;");
    // code that never runs comes out whole lines at a time, leaving the functions, which are hoisted
    CHECK(fixed("let () -> f -> (r :: i64) {\n    1 -|\n    let x <- 2;\n    let y <- 3;\n}\n") == "let () -> f -> (r :: i64) {\n    1 -|\n}\n");
    CHECK(fixed("let n <- 3;\nmatch (n) {\n    _ -> { }\n    0 -> { }\n    1 -> { }\n}\n") == "let n <- 3;\nmatch (n) {\n    _ -> { }\n}\n");
    // a program with no start gets one at the end
    CHECK(fixed("let x <- 1;\n", 0, true) == "let x <- 1;\n\nlet () -> start -> (code :: i64) { 0 -| }\n");
    // a diagnostic with no single mechanical fix has none
    CHECK(fixed("let x :: i8 <- 300;").empty());
    // other languages' type names
    CHECK(fixed("let n :: int <- 5;") == "let n :: i64 <- 5;");
    CHECK(fixed("let x <- double(3);") == "let x <- f64(3);");
    CHECK(fixed("let xs :: arr[3, char] <- ['a', 'b', 'c'];") == "let xs :: arr[3, ascii] <- ['a', 'b', 'c'];");
    // other languages' slices and negative indexes
    CHECK(fixed("let xs <- [1, 2, 3];\nlet i :: i64 <- 1;\nlet ys <- xs[i, ...];\n") == "let xs <- [1, 2, 3];\nlet i :: i64 <- 1;\nlet ys <- xs[i64u(i), ...];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet ys <- xs[1:3];\n") == "let xs <- [1, 2, 3];\nlet ys <- xs[1, ..., <3];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet ys <- xs[:2];\n") == "let xs <- [1, 2, 3];\nlet ys <- xs[..., <2];\n");
    CHECK(fixed("let xs <- [1, 2, 3];\nlet y <- xs[-1];\n") == "let xs <- [1, 2, 3];\nlet y <- xs[xs.len() - 1];\n");
    // other languages' loops and their exits
    CHECK(fixed("let xs <- [1, 2];\nfor x in xs { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("let xs <- [1, 2];\nfor (const x of xs) { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("for (i = 0; i < 10; i++) { }\n") == "repeat (i) <- [0, ..., <10] { }\n");
    CHECK(fixed("for (let i = 1; i <= 10; i += 1) { }\n") == "repeat (i) <- [1, ..., 10] { }\n");
    CHECK(fixed("let ok <- true;\nwhile (ok) { }\n") == "let ok <- true;\nrepeat (ok) { }\n");
    CHECK(fixed("let xs <- [1, 2];\nrepeat (x in xs) { }\n") == "let xs <- [1, 2];\nrepeat (x) <- xs { }\n");
    CHECK(fixed("repeat (x) <- [0, ..., 3] { break; }\n") == "repeat (x) <- [0, ..., 3] { -| repeat }\n");
    CHECK(fixed("repeat (x) <- [0, ..., 3] { continue; }\n") == "repeat (x) <- [0, ..., 3] { -| x }\n");
    CHECK(fixed("let ok <- true;\nrepeat (ok) { continue; }\n") == "let ok <- true;\nrepeat (ok) { -| () }\n");
    CHECK(fixed("repeat (i :: mut) <- [0, ..., 3] { }\n") == "repeat (i) <- [0, ..., 3] { }\n");
    CHECK(fixed("let () -> f -> () {\n    let xs :: arr[2, mut i64] <- [1, 2];\n    repeat (x) <- xs { x <- 0; }\n}\n") == "let () -> f -> () {\n    let xs :: arr[2, mut i64] <- [1, 2];\n    repeat (x :: mut) <- xs { x <- 0; }\n}\n");
}
