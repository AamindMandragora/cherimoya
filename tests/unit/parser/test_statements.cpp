#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks every binding form
TEST_CASE("Parser: bindings", "[parser][stmt]") {
    CHECK(stmtDump("let x <- 5;") == "(let x <- 5)");
    CHECK(stmtDump("let x :: i64 <- 5;") == "(let x :: i64 <- 5)");
    CHECK(stmtDump("let x :: mut i64 <- 5;") == "(let x :: (mut@value i64) <- 5)");
    CHECK(stmtDump("let buf :: unscoped <- arr[mut T](n);") == "(let buf :: (unscoped) <- (call (type (arr (mut@elems T))) n))");
    CHECK(stmtDump("let v :: mut arr[16, ascii] <- _;") == "(let v :: (mut@handle (arr [16] ascii)) <- _)");
    CHECK(stmtDump("let [q, r] <- divmod(17, 5);") == "(let (pack q r) <- (call divmod 17 5))");
    CHECK(stmtDump("let [q :: mut, r :: i8] <- divmod(17, 5);") == "(let (pack q:(mut@value) r:i8) <- (call divmod 17 5))");
    CHECK(stmtDump("let [[a, _], c] <- nested;") == "(let (pack (pack a _) c) <- nested)");
    CHECK(stmtDump("let n0 :: wit <- node_count(g);") == "(let n0 :: (wit) <- (call node_count g))");
    CHECK(stmtDump("let count :: mut <- list_new[i64u]();") == "(let count :: (mut@value) <- (call (index list_new (type i64u))))");
    CHECK(stmtDump("let ages :: Map[string, i64] <- [[\"ada\", 36], [\"alan\", 41]];") == "(let ages :: (Map string i64) <- (pack (pack \"ada\" 36) (pack \"alan\" 41)))");
    CHECK(stmtDump("let x :: i64 {x > 0} <- 5;") == "(let x :: (refine i64 (chain x > 0)) <- 5)");
    CHECK(stmtErrors("let x;") == 1);
    CHECK(stmtErrors("let x :: i64;") == 1);
}

// checks that a statement is an assignment when <- or a compound follows its expression
TEST_CASE("Parser: assignment and expression statements", "[parser][stmt]") {
    CHECK(stmtDump("x <- 5;") == "(<- x 5)");
    CHECK(stmtDump("xs <- [1, 2];") == "(<- xs (pack 1 2))");
    CHECK(stmtDump("p <- Point <- [1, 2];") == "(<- p (<- Point (pack 1 2)))");
    CHECK(stmtDump("a.b <- 1;") == "(<- (. a b) 1)");
    CHECK(stmtDump("p[] <- v;") == "(<- (index p) v)");
    CHECK(stmtDump("_ <- write(1, s, s.len());") == "(<- _ (call write 1 s (call (. s len))))");
    CHECK(stmtDump("count +<- 1;") == "(+<- count 1)");
    CHECK(stmtDump("xs[i] *<- 2;") == "(*<- (index xs i) 2)");
    CHECK(stmtDump("counts[hash(k) % n] +<- 1;") == "(+<- (index counts (% (call hash k) n)) 1)");
    CHECK(stmtDump("p **<- 2;") == "(**<- p 2)");
    CHECK(stmtDump("v <+><- w;") == "(<+><- v w)");
    // <-| binds or assigns a Some's value and passes a None on, in every form <- has
    CHECK(stmtDump("let bytes <-| named(path);") == "(let bytes <-| (call named path))");
    CHECK(stmtDump("let [a, b] :: [i64, i64] <-| pair();") == "(let (pack a b) :: (tuple i64 i64) <-| (call pair))");
    CHECK(stmtDump("x <-| f();") == "(<-| x (call f))");
    CHECK(stmtDump("_ <-| close(fd);") == "(<-| _ (call close fd))");
    CHECK(stmtDump("total +<-| parse(line);") == "(+<-| total (call parse line))");
    CHECK(stmtErrors("let x <-| f();") == 0);
    CHECK(stmtDump("check(5);") == "(expr (call check 5))");
    CHECK(stmtDump("swap(a, b);") == "(expr (call swap a b))");
    CHECK(stmtDump("let old_v <- replace(slot, v);") == "(let old_v <- (call replace slot v))");
    CHECK(stmtDump("let e <- take(xs[i]);") == "(let e <- (call take (index xs i)))");
    CHECK(stmtErrors("f(x) <- 1;") == 1);
    CHECK(stmtErrors("a + b <- 1;") == 1);
    CHECK(stmtErrors("x <- 1") == 1);
    CHECK(stmtErrors("x <- y <- 1;") == 1);
}

// checks yields with and without values and targets
TEST_CASE("Parser: yields", "[parser][stmt]") {
    CHECK(stmtDump("count -|") == "(-| count)");
    CHECK(stmtDump("-| i") == "(-| to:i)");
    CHECK(stmtDump("-|") == "(-|)");
    CHECK(stmtDump("100 -| early") == "(-| 100 to:early)");
    CHECK(stmtDump("-| outer") == "(-| to:outer)");
    CHECK(stmtDump("-| repeat") == "(-| to:repeat)");
    CHECK(stmtDump("x -| match") == "(-| x to:match)");
    CHECK(stmtDump("[q, r] -|") == "(-| (pack q r))");
    CHECK(stmtDump("[a / b, a % b] -|") == "(-| (pack (/ a b) (% a b)))");
    CHECK(stmtDump("-| ()") == "(-| to:())");
    CHECK(stmtDump("-| outer ()") == "(-| to:outer to:())");
}

// checks wit and assert
TEST_CASE("Parser: wit and assert", "[parser][stmt]") {
    CHECK(stmtDump("wit {i <= n};") == "(wit (chain i <= n))");
    CHECK(stmtDump("wit {T :: Ordered};") == "(wit T :: Ordered)");
    CHECK(stmtDump("wit {i64 :: Ordered};") == "(wit (type i64) :: Ordered)");
    CHECK(stmtDump("assert (total = 220);") == "(assert (= total 220))");
    CHECK(stmtDump("assert (q = 3 && r = 2);") == "(assert (&& (= q 3) (= r 2)))");
    CHECK(stmtErrors("assert total = 220;") > 0);
}

// checks plain and named blocks, which are always their own statement
TEST_CASE("Parser: blocks", "[parser][stmt]") {
    CHECK(stmtDump("{ x <- 1; }") == "(expr (block (<- x 1)))");
    CHECK(stmtDump("{ }") == "(expr (block))");
    CHECK(stmtDump("outer { -| outer }") == "(expr (block:outer (-| to:outer)))");
    CHECK(stmtDump("{ x -| } -|") == "(-| (block (-| x)))");
    CHECK(stmtDump("let x <- { 5 -| };") == "(let x <- (block (-| 5)))");
    CHECK(stmtErrors("{ x <- 1; } { y <- 2; }") == 0);
}

// checks both forms of match, names, and match as an expression
TEST_CASE("Parser: match", "[parser][stmt]") {
    CHECK(stmtDump("match (n) { [..., <0] -> { 0 -| } [0, ..., 100] -> { n -| } [>100, ...] -> { 100 -| } } -|")
        == "(-| (match n ((range ... <0) -> (block (-| 0))) ((range 0 ... 100) -> (block (-| n))) ((range >100 ...) -> (block (-| 100)))))");
    CHECK(stmtDump("match (s) { Circle[r] -> { 3.14159 * r * r -| } Rect[w, h] -> { w * h -| } }")
        == "(expr (match s ((Circle r) -> (block (-| (* (* 3.14159 r) r)))) ((Rect w h) -> (block (-| (* w h))))))");
    CHECK(stmtDump("match ([x, y]) { [true, true] -> { 3 -| } [false, _] -> { 0 -| } }")
        == "(expr (match (pack x y) ((pack true true) -> (block (-| 3))) ((pack false _) -> (block (-| 0)))))");
    CHECK(stmtDump("match { (xs[i] < 0) -> { -| i } }") == "(expr (match ((guard (chain (index xs i) < 0)) -> (block (-| to:i)))))");
    CHECK(stmtDump("match { (a < b && ready) -> { 1 -| } _ -> { 2 -| } }")
        == "(expr (match ((guard (&& (chain a < b) ready)) -> (block (-| 1))) (_ -> (block (-| 2)))))");
    CHECK(stmtDump("match name (x) { _ -> { -| name } }") == "(expr (match:name x (_ -> (block (-| to:name)))))");
    CHECK(stmtDump("match name { _ -> { } }") == "(expr (match:name (_ -> (block))))");
    CHECK(stmtDump("match (=, x) { 0 -> { } _ -> { } }") == "(expr (match (eq =) x (0 -> (block)) (_ -> (block))))");
    CHECK(stmtDump("match name (==, f(x)) { _ -> { } }") == "(expr (match:name (eq ==) (call f x) (_ -> (block))))");
    CHECK(stmtErrors("match (<, x) { _ -> { } }") == 1);
    CHECK(stmtDump("let p <- match (n % 2) { 0 -> { 1 -| } _ -> { 2 -| } };")
        == "(let p <- (match (% n 2) (0 -> (block (-| 1))) (_ -> (block (-| 2)))))");
    CHECK(stmtDump("match (x) { [x : x % 2 = 0] -> { } }") == "(expr (match x ((set x (= (% x 2) 0)) -> (block))))");
    CHECK(stmtDump("match (x) { [x :: mut : x > 0] -> { } }") == "(expr (match x ((set x:(mut@value) (chain x > 0)) -> (block))))");
    // an arm's name says its own type, as a pack's names do, and nan is a float literal
    CHECK(stmtDump("match (x) { n :: mut -> { } [a :: peek, _] -> { } nan -> { } }") == "(expr (match x (n:(mut@value) -> (block)) ((pack a:(peek) _) -> (block)) (nan -> (block))))");
    CHECK(stmtErrors("match { x -> { } }") == 1);
    CHECK(stmtErrors("match (x) { 1 { } }") > 0);
}

// checks every form of repeat
TEST_CASE("Parser: repeat", "[parser][stmt]") {
    CHECK(stmtDump("repeat (x) <- xs { f(x); }") == "(expr (repeat (for x xs) (block (expr (call f x)))))");
    CHECK(stmtDump("repeat (n > 0) { n -<- 1; }") == "(expr (repeat (while (chain n > 0)) (block (-<- n 1))))");
    CHECK(stmtDump("repeat { }") == "(expr (repeat (block)))");
    CHECK(stmtDump("repeat (step) <- [0, ...] { }") == "(expr (repeat (for step (range 0 ...)) (block)))");
    CHECK(stmtDump("repeat outer (i) <- [0, ..., <n] { -| outer }") == "(expr (repeat:outer (for i (range 0 ... <n)) (block (-| to:outer))))");
    CHECK(stmtDump("repeat (i) <- xs wit {i <= n} { }") == "(expr (repeat (for i xs) (wit (chain i <= n)) (block)))");
    CHECK(stmtDump("repeat (ok) wit {inv} { }") == "(expr (repeat (while ok) (wit inv) (block)))");
    CHECK(stmtDump("repeat ([i, x]) <- enumerate(xs) { }") == "(expr (repeat (for (pack i x) (call enumerate xs)) (block)))");
    CHECK(stmtDump("repeat (i) <- [0, 2, ..., <xs.len()] { xs[i] *<- 2; }") == "(expr (repeat (for i (range 0 2 ... <(call (. xs len)))) (block (*<- (index xs i) 2))))");
    CHECK(stmtDump("let v <- repeat { 1 -| };") == "(let v <- (repeat (block (-| 1))))");
    CHECK(stmtDump("repeat { x -| repeat } -|") == "(-| (repeat (block (-| x to:repeat))))");
    CHECK(stmtDump("repeat (x :: mut) <- xs { x <- 0; }") == "(expr (repeat (for x :: (mut@value) xs) (block (<- x 0))))");
    CHECK(stmtDump("repeat (x) <- xs { -| x }") == "(expr (repeat (for x xs) (block (-| to:x))))");
}

// checks other languages' loops, read as the loops they mean after one error each
TEST_CASE("Parser: loop habits", "[parser][stmt]") {
    CHECK(stmtDump("for x in xs { f(x); }") == "(expr (repeat (for x xs) (block (expr (call f x)))))");
    CHECK(stmtErrors("for x in xs { f(x); }") == 1);
    CHECK(stmtErrors("for (x in xs) { }") == 1);
    CHECK(stmtErrors("for (const x of xs) { }") == 1);
    CHECK(stmtErrors("for (auto& x : xs) { }") == 1);
    CHECK(stmtErrors("for (i = 0; i < n; i++) { f(i); }") == 1);
    CHECK(stmtErrors("for (i64 i = 0; i < n; i += 1) { }") == 1);
    CHECK(stmtDump("while (n > 0) { n -<- 1; }") == "(expr (repeat (while (chain n > 0)) (block (-<- n 1))))");
    CHECK(stmtErrors("while (n > 0) { n -<- 1; }") == 1);
    CHECK(stmtDump("repeat (x in xs) { }") == "(expr (repeat (for x xs) (block)))");
    CHECK(stmtErrors("repeat (x in xs) { }") == 1);
    CHECK(stmtErrors("repeat (x : xs) { }") == 1);
    CHECK(stmtDump("repeat (x) <- xs { break; }") == "(expr (repeat (for x xs) (block (-| to:repeat))))");
    CHECK(stmtDump("repeat (x) <- xs { continue; }") == "(expr (repeat (for x xs) (block (-| to:x))))");
    CHECK(stmtDump("repeat (ok) { continue; }") == "(expr (repeat (while ok) (block (-| to:()))))");
    CHECK(stmtErrors("repeat (x) <- xs { break; }") == 1);
    CHECK(stmtErrors("repeat (ok) { continue; }") == 1);
    // outside a loop, break is only a name
    CHECK(stmtErrors("break;") == 0);
}

// checks chunk with and without a name
TEST_CASE("Parser: chunk", "[parser][stmt]") {
    CHECK(stmtDump("chunk { let scratch :: mut <- list_new[i64u](); }")
        == "(expr (chunk (block (let scratch :: (mut@value) <- (call (index list_new (type i64u)))))))");
    CHECK(stmtDump("chunk name { -| name }") == "(expr (chunk:name (block (-| to:name))))");
}

// checks a golden dump of a count_pairs body
TEST_CASE("Parser: golden count_pairs body", "[parser][stmt]") {
    const char* src =
        "{\n"
        "    let count :: mut i64u <- 0;\n"
        "    let n <- xs.len();\n"
        "    repeat outer (i) <- [0, ..., <n] {\n"
        "        match { (xs[i] < 0) -> { -| i } }                     # continue outer\n"
        "        repeat (j) <- [>i, ..., <n] {\n"
        "            match { (xs[j] < 0) -> { -| j } }                 # continue inner\n"
        "            match { (xs[i] + xs[j] = target) -> { count +<- 1; } }\n"
        "            match { (count = 1000) -> { -| outer } }          # break outer\n"
        "        }\n"
        "    }\n"
        "    count -|\n"
        "}\n";
    CHECK(stmtErrors(src) == 0);
    CHECK(stmtDump(src) ==
        "(expr (block"
        " (let count :: (mut@value i64u) <- 0)"
        " (let n <- (call (. xs len)))"
        " (expr (repeat:outer (for i (range 0 ... <n)) (block"
        " (expr (match ((guard (chain (index xs i) < 0)) -> (block (-| to:i)))))"
        " (expr (repeat (for j (range >i ... <n)) (block"
        " (expr (match ((guard (chain (index xs j) < 0)) -> (block (-| to:j)))))"
        " (expr (match ((guard (= (+ (index xs i) (index xs j)) target)) -> (block (+<- count 1)))))"
        " (expr (match ((guard (= count 1000)) -> (block (-| to:outer)))))))))))"
        " (-| count)))");
}

// checks a golden dump of a start body that uses most of the grammar
TEST_CASE("Parser: golden start body", "[parser][stmt]") {
    const char* src =
        "{\n"
        "    let rate    <- 2;\n"
        "    let xs      <- [1, 2, 3, 4];\n"
        "    let ys      <- [10, 20, 30];\n"
        "    let total   <- (+, 0)[x * x : x <- [1, ..., 10] && x % 2 = 0];\n"
        "    let pairs   <- count_pairs([3, -1, 4, 1, 5], 5);\n"
        "    let [q, r]  <- divmod(17, 5);\n"
        "    let v       <- Vec2 <- [x <- 1.0, y <- 2.0] <+> Vec2 <- [3.0, 4.0];\n"
        "    let doubled <- ((acc, x) -> { acc + x * rate -| }, 0)[[1, 2, 3]];\n"
        "    let sums    <- (+, 0)[x + y : [x, y] <- zip(xs, ys)];\n"
        "    let product <- (+, 0)[1 : x <- xs && y <- ys];\n"
        "    let mixed   <- (+, 0)[match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)];\n"
        "    let piped   <- 3 |> inc |> double;\n"
        "    let back    <- double <| inc <| 2 + 3;\n"
        "    assert (total = 220);\n"
        "    assert (q = 3 && r = 2);\n"
        "    assert (doubled = 12);\n"
        "    assert (sums = 66);\n"
        "    assert (product = 12);\n"
        "    assert (mixed = 14);\n"
        "    assert (piped = 8 && back = 12);\n"
        "    match { (pairs = 1 && v.x = 4.0) -> { 0 -| } _ -> { 1 -| } } -|\n"
        "}\n";
    CHECK(stmtErrors(src) == 0);
}

// checks if ( at statement level: one diagnostic, and the block after it doesn't cascade
TEST_CASE("Parser: if ( as a statement", "[parser][stmt]") {
    CHECK(stmtErrors("if (x < 0) { y <- 1; }") == 1);
    CHECK(stmtErrors("if (x < 0) { y <- 1; } z <- 2;") == 1);
}

// checks statement-level error recovery
TEST_CASE("Parser: statement error recovery", "[parser][stmt]") {
    CHECK(stmtErrors("x <- ; y <- 2;") == 1);
    CHECK(stmtErrors("{ x <- 1 }") == 1);
    CHECK(stmtDump("+;") == "(expr <error>)");
    // a stray closing bracket is one error, and a parenthesized pattern is an arm, not a closure
    CHECK(stmtErrors("{ ) x <- 1; }") == 1);
    CHECK(stmtErrors("match (x) { (1) -> { } _ -> { } }") == 0);
    CHECK(stmtErrors("let x :: <- 5;") == 1);
}
