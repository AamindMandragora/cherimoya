#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks packs, named packs, and that :: and -> don't belong in them
TEST_CASE("Parser: packs", "[parser]") {
    CHECK(parseDump("[]") == "(pack)");
    CHECK(parseDump("[a, b, c]") == "(pack a b c)");
    CHECK(parseDump("[1, 2.0]") == "(pack 1 2.0)");
    CHECK(parseDump("[x <- 1.0, y <- 2.0]") == "(pack x<-1.0 y<-2.0)");
    CHECK(parseDump("[[1, 2], [3, 4]]") == "(pack (pack 1 2) (pack 3 4))");
    CHECK(parseDump("[a + b, f(c)]") == "(pack (+ a b) (call f c))");
    CHECK(parseDump("[x <- [1, 2]]") == "(pack x<-(pack 1 2))");
    CHECK(parseDump("pair(1, 2)[1]") == "(index (call pair 1 2) 1)");
    CHECK(parseKind("[a, b]") == ExprKind::Pack);
    CHECK(parseErrors("[x :: 1.0]") > 0);
}

// checks ranges and their endpoints, strides, and one-sided forms
TEST_CASE("Parser: ranges", "[parser]") {
    CHECK(parseDump("[0, ..., n]") == "(range 0 ... n)");
    CHECK(parseDump("[0, ..., <n]") == "(range 0 ... <n)");
    CHECK(parseDump("[>0, ..., n]") == "(range >0 ... n)");
    CHECK(parseDump("[>0, ..., <n]") == "(range >0 ... <n)");
    CHECK(parseDump("[0, 2, ..., <n]") == "(range 0 2 ... <n)");
    CHECK(parseDump("[n, n - 1, ..., >0]") == "(range n (- n 1) ... >0)");
    CHECK(parseDump("[0, ...]") == "(range 0 ...)");
    CHECK(parseDump("[..., <0]") == "(range ... <0)");
    CHECK(parseDump("[>100, ...]") == "(range >100 ...)");
    CHECK(parseDump("['a', ..., 'z']") == "(range 'a' ... 'z')");
    CHECK(parseDump("[0, ..., < -1]") == "(range 0 ... <(pre:- 1))");
    CHECK(parseKind("[0, ..., n]") == ExprKind::Range);
    CHECK(parseErrors("[0, ..., n]") == 0);
    CHECK(parseErrors("[...]") == 1);
    CHECK(parseErrors("[0, ..., 5, ...]") == 1);
    CHECK(parseErrors("[0, 1, 2, ..., n]") == 1);
    CHECK(parseErrors("[0, ..., n, m]") == 1);
    CHECK(parseErrors("[0, >1, ..., n]") == 1);
    CHECK(parseErrors("[n, n - 1, ..., >0]") == 0);
    CHECK(parseDump("[<n, n - 1, ..., >0]") == "(range <n (- n 1) ... >0)");
    CHECK(parseErrors("[<n, n - 1, ..., >0]") == 0);
    CHECK(parseErrors("[a, <b]") == 1);
    // another language's ranges are reported once and read as the range they most likely mean, so nothing after them reports again
    CHECK(parseDump("0..n") == "(range 0 ... <n)");
    CHECK(parseDump("0..<n") == "(range 0 ... <n)");
    CHECK(parseDump("0..=n") == "(range 0 ... n)");
    CHECK(parseDump("0...n") == "(range 0 ... n)");
    CHECK(parseDump("[0..n]") == "(range 0 ... <n)");
    CHECK(parseDump("xs[2..]") == "(index xs (range 2 ...))");
    CHECK(parseDump("a + 1..b * 2 |> f") == "(|> (range (+ a 1) ... <(* b 2)) f)");
    CHECK(parseDump("a || b..c") == "(range (|| a b) ... <c)");
    CHECK(parseErrors("0..n") == 1);
    CHECK(parseErrors("[0..n]") == 1);
    CHECK(parseErrors("0...n") == 1);
    CHECK(parseErrors("xs.len()") == 0);
}

// checks comprehensions, where <- after the colon starts a membership clause
TEST_CASE("Parser: comprehensions", "[parser]") {
    CHECK(parseDump("[x * x : x <- xs]") == "(compr (* x x) (in x xs))");
    CHECK(parseDump("[x * x : x <- xs && x % 2 = 0]") == "(compr (* x x) (in x xs) (= (% x 2) 0))");
    CHECK(parseDump("[x : x <- [1, ..., 10]]") == "(compr x (in x (range 1 ... 10)))");
    CHECK(parseDump("[[x, y] : x <- xs && y <- ys]") == "(compr (pack x y) (in x xs) (in y ys))");
    CHECK(parseDump("[x + y : [x, y] <- zip(xs, ys)]") == "(compr (+ x y) (in (pack x y) (call zip xs ys)))");
    CHECK(parseDump("[d : Some[d] <- xs]") == "(compr d (in (Some d) xs))");
    CHECK(parseDump("[[xs[i], ys[i]] : 0 <= i < n]") == "(compr (pack (index xs i) (index ys i)) (chain 0 <= i < n))");
    CHECK(parseDump("[o : o <- orders && o.status = Paid]") == "(compr o (in o orders) (= (. o status) Paid))");
    CHECK(parseDump("[v : v <- [o : o <- os && f(o)]]") == "(compr v (in v (compr o (in o os) (call f o))))");
    CHECK(parseDump("[p : p <- ps && p = Point <- [0, 0]]") == "(compr p (in p ps) (in <error-pattern> (pack 0 0)))");
    CHECK(parseDump("[p : p <- ps && f((Point <- [0, 0]))]") == "(compr p (in p ps) (call f (<- Point (pack 0 0))))");
    CHECK(parseDump("[x : x <- xs && (a || b)]") == "(compr x (in x xs) (|| a b))");
    CHECK(parseKind("[x : x <- xs]") == ExprKind::Compr);
    CHECK(parseErrors("[x : x <- xs && a || b]") > 0);
}

// checks folds, including bare operator reducers and how the sequence is unwrapped
TEST_CASE("Parser: folds", "[parser]") {
    CHECK(parseDump("(+, 0)[x * x : x <- xs && x % 2 = 0]") == "(fold (op +) 0 (compr (* x x) (in x xs) (= (% x 2) 0)))");
    CHECK(parseDump("(*, 1)[1, ..., n]") == "(fold (op *) 1 (range 1 ... n))");
    CHECK(parseDump("(max, MIN_INT)[scores]") == "(fold max MIN_INT scores)");
    CHECK(parseDump("(&&, true)[x > 0 : x <- xs]") == "(fold (op &&) true (compr (chain x > 0) (in x xs)))");
    CHECK(parseDump("(||, false)[x < 0 : x <- xs]") == "(fold (op ||) false (compr (chain x < 0) (in x xs)))");
    CHECK(parseDump("(<+>, zero)[vs]") == "(fold (op <+>) zero vs)");
    CHECK(parseDump("(moments, [0.0, 0.0])[xs]") == "(fold moments (pack 0.0 0.0) xs)");
    CHECK(parseDump("(+, 0)[[1, 2, 3]]") == "(fold (op +) 0 (pack 1 2 3))");
    CHECK(parseDump("inc((+, 0)[xs])") == "(call inc (fold (op +) 0 xs))");
    CHECK(parseDump("(+, 0)[xs] / n") == "(/ (fold (op +) 0 xs) n)");
    CHECK(parseKind("(+, 0)[xs]") == ExprKind::Fold);
    CHECK(parseErrors("(+, 0, 1)[xs]") == 1);
}

// checks the prefix ( scan for everything that isn't a fold or a grouping
TEST_CASE("Parser: grouping and malformed parentheses", "[parser]") {
    CHECK(parseDump("(a + b) * c") == "(* (+ a b) c)");
    CHECK(parseDump("((a))") == "a");
    CHECK(parseErrors("(a + b) * c") == 0);
    CHECK(parseErrors("(a, b)") == 1);
    CHECK(parseErrors("()") == 1);
    CHECK(parseErrors("(+)") == 1);
    CHECK(parseErrors("(<+>)") == 1);
    CHECK(parseErrors("(") == 2);
    CHECK(parseErrors("(+") == 2);
}

// checks golden dumps of pairs and packs
TEST_CASE("Parser: golden pairs and packs", "[parser]") {
    CHECK(parseDump("[[\"ada\", 36], [\"alan\", 41]]") == "(pack (pack \"ada\" 36) (pack \"alan\" 41))");
    CHECK(parseDump("[acc[0] + 1.0, acc[1] + x, acc[2] + x * x]") == "(pack (+ (index acc 0) 1.0) (+ (index acc 1) x) (+ (index acc 2) (* x x)))");
    CHECK(parseDump("m[2] / m[0] - mean * mean") == "(- (/ (index m 2) (index m 0)) (* mean mean))");
    CHECK(parseDump("(+, 0)[1 : x <- xs && y <- ys]") == "(fold (op +) 0 (compr 1 (in x xs) (in y ys)))");
    CHECK(parseDump("(+, 0)[x + y : [x, y] <- zip(xs, ys)]") == "(fold (op +) 0 (compr (+ x y) (in (pack x y) (call zip xs ys))))");
    CHECK(parseDump("[i, x]") == "(pack i x)");
    CHECK(parseDump("t[0]") == "(index t 0)");
}

// checks that -> isn't a key/value separator
TEST_CASE("Parser: -> isn't a map's separator", "[parser]") {
    CHECK(parseErrors("[\"ada\" -> 36]") == 1);
    CHECK(parseErrors("[\"ada\" -> 36, \"alan\" -> 41]") == 2);
}

// checks that <-1 at the end of a range is a flow token
TEST_CASE("Parser: a negative range end needs a space", "[parser]") {
    CHECK(parseErrors("[0, ..., <-1]") == 1);
    CHECK(parseErrors("[0, ..., < -1]") == 0);
}

// checks slices, and other languages' xs[a:b], read as the slice it means after one error
TEST_CASE("Parser: slices", "[parser][expr]") {
    CHECK(parseDump("xs[1, ..., <3]") == "(index xs (range 1 ... <3))");
    CHECK(parseDump("xs[1:3]") == "(index xs (range 1 ... <3))");
    CHECK(parseDump("xs[1:]") == "(index xs (range 1 ...))");
    CHECK(parseDump("xs[:3]") == "(index xs (range ... <3))");
    CHECK(parseDump("xs[:]") == "(index xs (range 0 ...))");
    CHECK(parseErrors("xs[1:3]") == 1);
    CHECK(parseErrors("xs[::2]") == 1);
    CHECK(parseErrors("xs[0:4:2]") == 1);
    CHECK(parseErrors("m[i][1:]") == 1);
}
