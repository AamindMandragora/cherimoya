#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks if literals and identifiers parse correctly
TEST_CASE("Parser: literals and identifiers", "[parser]") {
    CHECK(parseDump("42") == "42");
    CHECK(parseDump("0xFF") == "0xFF");
    CHECK(parseDump("0o17") == "0o17");
    CHECK(parseDump("0b1010") == "0b1010");
    CHECK(parseDump("3.14") == "3.14");
    CHECK(parseDump("0b101.11") == "0b101.11");
    CHECK(parseDump("0xdead.beef") == "0xdead.beef");
    CHECK(parseDump("true") == "true");
    CHECK(parseDump("false") == "false");
    CHECK(parseDump("\"hello\"") == "\"hello\"");
    CHECK(parseDump("'a'") == "'a'");
    CHECK(parseDump("foo") == "foo");
    CHECK(parseDump("_") == "_");
    CHECK(parseKind("\"hello\"") == ExprKind::StringLiteral);
    CHECK(parseKind("'a'") == ExprKind::CharLiteral);
    CHECK(parseKind("_") == ExprKind::Wildcard);
}

// checks if binding orders follow the levels in the operator table
TEST_CASE("Parser: binding orders", "[parser]") {
    CHECK(parseDump("a + b * c") == "(+ a (* b c))");
    CHECK(parseDump("a * b + c") == "(+ (* a b) c)");
    CHECK(parseDump("a + b = c") == "(= (+ a b) c)");
    CHECK(parseDump("a < b = c > d") == "(= (chain a < b) (chain c > d))");
    CHECK(parseDump("a = b && c != d") == "(&& (= a b) (!= c d))");
    CHECK(parseDump("a == b && c !== d") == "(&& (== a b) (!== c d))");
    CHECK(parseDump("a && b || c") == "(|| (&& a b) c)");
    CHECK(parseDump("a && b ^^ c") == "(^^ (&& a b) c)");
    CHECK(parseDump("a << b + c") == "(<< a (+ b c))");
    CHECK(parseDump("a | b ^ c & d") == "(| a (^ b (& c d)))");
    CHECK(parseDump("-a ** b") == "(pre:- (** a b))");
    CHECK(parseDump("a ** -b") == "(** a (pre:- b))");
    CHECK(parseDump("a * b ** c") == "(* a (** b c))");
}

// checks if associativity is as expected
TEST_CASE("Parser: associativity", "[parser]") {
    CHECK(parseDump("a - b - c") == "(- (- a b) c)");
    CHECK(parseDump("a * b / c") == "(/ (* a b) c)");
    CHECK(parseDump("a ** b ** c") == "(** a (** b c))");
    CHECK(parseDump("a ** b *** c") == "(** a (*** b c))");
    CHECK(parseDump("a =<< b =<< c") == "(=<< a (=<< b c))");
    CHECK(parseDump("a >>= b >>= c") == "(>>= (>>= a b) c)");
    CHECK(parseDump("a * b <*> c") == "(<*> (* a b) c)");
}

// checks prefix operators along with old and addr
TEST_CASE("Parser: prefix operators along with old and addr", "[parser]") {
    CHECK(parseDump("-a") == "(pre:- a)");
    CHECK(parseDump("!a") == "(pre:! a)");
    CHECK(parseDump("~a") == "(pre:~ a)");
    CHECK(parseDump("! !a") == "(pre:! (pre:! a))");
    CHECK(parseDump("-!a") == "(pre:- (pre:! a))");
    CHECK(parseDump("-a.b") == "(pre:- (. a b))");
    CHECK(parseDump("!a = b") == "(= (pre:! a) b)");
    CHECK(parseDump("old g") == "(old g)");
    CHECK(parseDump("old p.x") == "(old (. p x))");
    CHECK(parseDump("old a + b") == "(+ (old a) b)");
    CHECK(parseDump("node_count(g) = node_count(old g)") == "(= (call node_count g) (call node_count (old g)))");
    CHECK(parseDump("addr x") == "(addr x)");
    CHECK(parseDump("addr xs[0]") == "(addr (index xs 0))");
    CHECK(parseDump("addr p[]") == "(addr (index p))");
    CHECK(parseDump("addr a = addr b") == "(= (addr a) (addr b))");
    CHECK(parseDump("addr a < addr b") == "(chain (addr a) < (addr b))");
    CHECK(stmtErrors("let a :: addr[3, i64] <- b;") == 1);
    CHECK(parseKind("--a") == ExprKind::Error);
}

// checks that calls are postfix and chain onto their results
TEST_CASE("Parser: calls are postfix", "[parser]") {
    CHECK(parseDump("f()") == "(call f)");
    CHECK(parseDump("f(a)") == "(call f a)");
    CHECK(parseDump("f(a, b, c)") == "(call f a b c)");
    // a name and <- in front of an argument name it, so a construction in a call goes in parentheses, the way it does in a pack
    CHECK(parseDump("f(a, c <- 2, b <- g(x))") == "(call f a c<-2 b<-(call g x))");
    CHECK(parseDump("f(Point <- [0, 0])") == "(call f Point<-(pack 0 0))");
    CHECK(parseDump("x |> clamp(hi <- 10)") == "(|> x (call clamp hi<-10))");
    CHECK(parseDump("xs |> .len") == "(|> xs (. len))");
    CHECK(parseDump(".len <| xs") == "(<| (. len) xs)");
    CHECK(parseDump("xs.len()") == "(call (. xs len))");
    CHECK(parseDump("f(g(x))") == "(call f (call g x))");
    CHECK(parseDump("xs.len() - 1") == "(- (call (. xs len)) 1)");
    CHECK(parseDump("-f(x)") == "(pre:- (call f x))");
    CHECK(parseDump("f(x)[0]") == "(index (call f x) 0)");
    CHECK(parseDump("slot(xs, i)[]") == "(index (call slot xs i))");
    CHECK(parseDump("get(l, i).name") == "(. (call get l i) name)");
    CHECK(parseDump("f(a)(b)") == "(call (call f a) b)");
    CHECK(parseDump("geo.cmp(a, b)") == "(call (. geo cmp) a b)");
}

// checks indexing, slicing, dereference, and generic arguments
TEST_CASE("Parser: indexing", "[parser]") {
    CHECK(parseDump("a[i]") == "(index a i)");
    CHECK(parseDump("a[i][j]") == "(index (index a i) j)");
    CHECK(parseDump("a[i + 1]") == "(index a (+ i 1))");
    CHECK(parseDump("p[]") == "(index p)");
    CHECK(parseDump("p[].x") == "(. (index p) x)");
    CHECK(parseDump("xs[a, ..., <b]") == "(index xs (range a ... <b))");
    CHECK(parseDump("Map[K, V]") == "(index Map K V)");
    CHECK(parseDump("alloc[T](n)") == "(call (index alloc T) n)");
    CHECK(parseDump("(x)[0]") == "(index x 0)");
}

// checks if member access parses correctly
TEST_CASE("Parser: member access", "[parser]") {
    CHECK(parseDump("a.b") == "(. a b)");
    CHECK(parseDump("a.b.c") == "(. (. a b) c)");
}

// checks construction from a pack at the postfix level
TEST_CASE("Parser: construction", "[parser]") {
    CHECK(parseDump("Point <- [1.0, 2.0]") == "(<- Point (pack 1.0 2.0))");
    CHECK(parseDump("Point <- [y <- 2.0, x <- 1.0]") == "(<- Point (pack y<-2.0 x<-1.0))");
    CHECK(parseDump("Some <- [x]") == "(<- Some (pack x))");
    CHECK(parseDump("Vec2 <- [1.0, 2.0] <+> Vec2 <- [3.0, 4.0]") == "(<+> (<- Vec2 (pack 1.0 2.0)) (<- Vec2 (pack 3.0 4.0)))");
    CHECK(parseDump("Vec2 <- [1.0, 2.0].x") == "(. (<- Vec2 (pack 1.0 2.0)) x)");
    CHECK(parseDump("Opt[T] <- [x]") == "(<- (index Opt T) (pack x))");
    CHECK(parseKind("Point <- [1.0, 2.0]") == ExprKind::Construct);
    CHECK(parseErrors("x <- 5") == 1);
}

// checks comparison chains and the mixing rule
TEST_CASE("Parser: chained comparisons and mixing", "[parser]") {
    CHECK(parseDump("a < b") == "(chain a < b)");
    CHECK(parseDump("a < b <= c") == "(chain a < b <= c)");
    CHECK(parseDump("0 <= x < n + 1") == "(chain 0 <= x < (+ n 1))");
    CHECK(parseKind("a < b <= c") == ExprKind::Chain);
    CHECK(parseDump("(a <=> b) <= 0") == "(chain (<=> a b) <= 0)");
    CHECK(parseErrors("a < b <= c") == 0);
    CHECK(parseErrors("(a <=> b) <= 0") == 0);
    CHECK(parseErrors("a <=> b <= 0") == 1);
    CHECK(parseErrors("a <= b <=> 0") == 1);
    CHECK(parseErrors("a = b = c") == 1);
    CHECK(parseErrors("a = b != c") == 1);
    CHECK(parseErrors("(a = b) != c") == 0);
    CHECK(parseErrors("a >>= b =<< c") == 1);
    CHECK(parseErrors("a =<< b >>= c") == 1);
    // a tighter operator in between still leaves the mix, since the outer one is the one whose right side holds it
    CHECK(parseErrors("a $ b >>= d") == 1);
    CHECK(parseErrors("a $ b + c >>= d") == 1);
    CHECK(parseErrors("a $ b + c * e >>= d") == 1);
    CHECK(parseErrors("a $ (b + c >>= d)") == 0);
    CHECK(parseErrors("a $ b + c $ d") == 0);
    CHECK(parseErrors("a ** b *** c") == 0);
    CHECK(parseErrors("a + b <+> c") == 0);
}

// checks extra operators against the levels and associativity in the table
TEST_CASE("Parser: extra operators", "[parser]") {
    CHECK(parseKind("a <+> b") == ExprKind::ExtraBinary);
    CHECK(parseKind("a + b") == ExprKind::Binary);
    CHECK(parseDump("a <+> b <*> c") == "(<+> a (<*> b c))");
    CHECK(parseDump("a <*> b <+> c") == "(<+> (<*> a b) c)");
    CHECK(parseDump("a <+> b <+> c") == "(<+> (<+> a b) c)");
    CHECK(parseDump("a ++ b == c") == "(== (++ a b) c)");
    CHECK(parseDump("a <=> b") == "(<=> a b)");
    CHECK(parseDump("a |&| b ^ c") == "(^ (|&| a b) c)");
    CHECK(parseDump("a &&& b ||| c") == "(||| (&&& a b) c)");
    CHECK(parseDump("a <<< 2 + 1") == "(<<< a (+ 2 1))");
    CHECK(parseDump("x >>= f >>= g") == "(>>= (>>= x f) g)");
    CHECK(parseDump("a // b") == "(// a b)");
    CHECK(parseDump("a -- b") == "(-- a b)");
}

// checks both pipes and that they stay out of each other's way
TEST_CASE("Parser: pipes", "[parser]") {
    CHECK(parseDump("x |> f") == "(|> x f)");
    CHECK(parseDump("xs |> f |> g") == "(|> (|> xs f) g)");
    CHECK(parseDump("f <| x") == "(<| f x)");
    CHECK(parseDump("double <| inc <| 2 + 3") == "(<| double (<| inc (+ 2 3)))");
    CHECK(parseDump("a || b |> f") == "(|> (|| a b) f)");
    CHECK(parseDump("print <| format(a + b)") == "(<| print (call format (+ a b)))");
    CHECK(parseDump("f <| (x |> g)") == "(<| f (|> x g))");
    CHECK(parseKind("x |> f") == ExprKind::Pipe);
    CHECK(parseErrors("f <| (x |> g)") == 0);
    CHECK(parseErrors("h(x |> g) <| y") == 0);
}

// checks golden dumps of calls and pipes
TEST_CASE("Parser: golden calls and pipes", "[parser]") {
    CHECK(parseDump("3 |> inc |> double") == "(|> (|> 3 inc) double)");
    CHECK(parseDump("double <| inc <| 2 + 3") == "(<| double (<| inc (+ 2 3)))");
    CHECK(parseDump("xs |> filter_pos |> sum |> print") == "(|> (|> (|> xs filter_pos) sum) print)");
    CHECK(parseDump("print <| format(a + b)") == "(<| print (call format (+ a b)))");
    CHECK(parseDump("xs.len() - 1 |> f") == "(|> (- (call (. xs len)) 1) f)");
    CHECK(parseDump("slot(xs, i)[] + get(l, i).name") == "(+ (index (call slot xs i)) (. (call get l i) name))");
    CHECK(parseDump("Ordered.cmp(a, b) = 0") == "(= (call (. Ordered cmp) a b) 0)");
    CHECK(parseDump("count_pairs([3, -1, 4, 1, 5], 5)") == "(call count_pairs (pack 3 (pre:- 1) 4 1 5) 5)");
}

// checks golden dumps of extra operators
TEST_CASE("Parser: golden extra operators", "[parser]") {
    CHECK(parseDump("Vec2 <- [x <- 1.0, y <- 2.0] <+> Vec2 <- [3.0, 4.0]") == "(<+> (<- Vec2 (pack x<-1.0 y<-2.0)) (<- Vec2 (pack 3.0 4.0)))");
    CHECK(parseDump("a ** b ** 2") == "(** a (** b 2))");
    CHECK(parseDump("(a <=> b) < 0 && c |+| d = e") == "(&& (chain (<=> a b) < 0) (= (|+| c d) e))");
    CHECK(parseDump("xs ++ ys ++ zs") == "(++ (++ xs ys) zs)");
    CHECK(parseDump("m >>= f >=> g") == "(>>= m (>=> f g))");
    CHECK(parseDump("p <$> q <|> r") == "(<$> p (<|> q r))");
    CHECK(parseDump("a <~ b") == "(<~ a b)");
    CHECK(parseDump("a < ~b") == "(chain a < (pre:~ b))");
}

// checks that the two pipes can't share a depth
TEST_CASE("Parser: pipes don't mix", "[parser]") {
    CHECK(parseErrors("x |> f <| y") == 1);
    CHECK(parseErrors("f <| x |> g") == 1);
    CHECK(parseErrors("f <| a + x |> g") == 1);
}

// checks that non-associative operators on one level need parentheses
TEST_CASE("Parser: non-associative extra operators need parentheses", "[parser]") {
    CHECK(parseErrors("a <=> b <=> c") == 1);
    CHECK(parseErrors("a <<> b <<> c") == 1);
    CHECK(parseErrors("a <<> b < c") == 1);
    CHECK(parseErrors("a |=| b = c") == 1);
}

// checks that if ( points at match, while if on its own is a name
TEST_CASE("Parser: if ( points at match", "[parser]") {
    CHECK(parseErrors("if (x < 0)") == 1);
    CHECK(parseErrors("if") == 0);
    CHECK(parseDump("if") == "if");
}

// checks if an unexpected token produces an error expression
TEST_CASE("Parser: unexpected token produces ErrorExpr", "[parser]") {
    CHECK(parseKind("+") == ExprKind::Error);
    CHECK(parseKind("") == ExprKind::Error);
    CHECK(parseKind("...") == ExprKind::Error);
    CHECK(parseKind("> a") == ExprKind::Error);
    CHECK(parseErrors("f(a") == 1);
    CHECK(parseErrors("[a, b") == 1);
    // recovery leaves a closing bracket for the code around the mistake, and a malformed token the lexer reported isn't reported again
    CHECK(parseErrors("f(1, )") == 1);
    CHECK(parseErrors("0x") == 1);
    CHECK(parseErrors("\"abc") == 1);
    CHECK(parseErrors("[x : x <- xs || y]") == 1);
}

// checks that an expression's span covers the whole string
TEST_CASE("Parser: spans cover full expression", "[parser]") {
    for (std::string src : {"a + b", "f(x)[0]", "Point <- [1, 2]", "(+, 0)[xs]", "a < b <= c", "x |> f", "old p.x", "[0, ..., <n]"}) {
        SourceManager sm;
        sm.loadString(src);
        DiagnosticEngine diag(sm);
        Lexer lexer(diag);
        auto tokens = lexer.lex();
        Parser parser(tokens, diag);
        auto expr = parser.parseExpr();
        CHECK(expr->span.start == 0);
        CHECK(expr->span.end == src.size());
    }
}

// checks inferred, annotated, and capture closures
TEST_CASE("Parser: closures", "[parser][expr]") {
    CHECK(parseDump("(acc, x) -> { acc + x * rate -| }") == "(fn (acc x) (block (-| (+ acc (* x rate)))))");
    CHECK(parseDump("(a :: i64, b :: i64) -> (r :: i64) { a * b -| }") == "(fn (a:i64 b:i64) -> (r:i64) (block (-| (* a b))))");
    CHECK(parseDump("() -> { }") == "(fn () (block))");
    CHECK(parseDump("(x) -> () { }") == "(fn (x) -> () (block))");
    CHECK(parseDump("[factor] (x) -> { x * factor -| }") == "(fn [factor] (x) (block (-| (* x factor))))");
    CHECK(parseDump("[(x :: i64) -> (r :: i64) { x + 1 -| }, g]") == "(pack (fn (x:i64) -> (r:i64) (block (-| (+ x 1)))) g)");
    CHECK(parseDump("((acc, x) -> { acc + x * rate -| }, 0)[[1, 2, 3]]") == "(fold (fn (acc x) (block (-| (+ acc (* x rate))))) 0 (pack 1 2 3))");
    CHECK(parseDump("(x :: i64 {x >= 0}) -> { }") == "(fn (x:(refine i64 (chain x >= 0))) (block))");
    CHECK(parseKind("(x) -> { x -| }") == ExprKind::Closure);
    CHECK(stmtDump("let step <- (acc, x) -> { acc + x * rate -| };") == "(let step <- (fn (acc x) (block (-| (+ acc (* x rate))))))");
    CHECK(parseErrors("[x <- 1] (y) -> { }") == 1);
}

// checks annotation and types in value position
TEST_CASE("Parser: annotation and types in value position", "[parser][expr]") {
    CHECK(parseDump("(p :: Ordered)") == "(:: p Ordered)");
    CHECK(parseDump("cmp((p :: Ordered), q)") == "(call cmp (:: p Ordered) q)");
    CHECK(parseDump("i32(x)") == "(call (type i32) x)");
    CHECK(parseDump("f64(x)") == "(call (type f64) x)");
    CHECK(parseDump("arr[mut T](n)") == "(call (type (arr (mut@elems T))) n)");
    CHECK(parseDump("arr[mut T](n, fill)") == "(call (type (arr (mut@elems T))) n fill)");
    CHECK(parseDump("arr[mut T](n, _)") == "(call (type (arr (mut@elems T))) n _)");
    CHECK(parseDump("arr[T](seq)") == "(call (type (arr T)) seq)");
    CHECK(parseDump("arr[i64u]([x : x <- xs])") == "(call (type (arr i64u)) (compr x (in x xs)))");
    CHECK(parseDump("ptr[T](value)") == "(call (type (ptr T)) value)");
    CHECK(parseDump("size[i32]()") == "(call (index size (type i32)))");
    CHECK(parseDump("List[peek T]") == "(index List (type (peek T)))");
    CHECK(parseDump("NodeId(3)") == "(call NodeId 3)");
    CHECK(parseDump("i64u(id) + 1") == "(+ (call (type i64u) id) 1)");
}

// checks a match as a comprehension head
TEST_CASE("Parser: scopes inside expressions", "[parser][expr]") {
    CHECK(parseDump("[match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)]")
        == "(compr (match (% i 2) (0 -> (block (-| (* x 2)))) (_ -> (block (-| x)))) (in (pack i x) (call enumerate xs)))");
    CHECK(parseDump("(+, 0)[match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)]")
        == "(fold (op +) 0 (compr (match (% i 2) (0 -> (block (-| (* x 2)))) (_ -> (block (-| x)))) (in (pack i x) (call enumerate xs))))");
}

// tests that a string with values in it holds what's written around them, and each value
TEST_CASE("Parser: values in strings", "[parser]") {
    CHECK(parseKind("\"a {x}\"") == ExprKind::Text);
    CHECK(parseDump("\"a {x + 1} b {y}\"") == "(text 'a ' (+ x 1) ' b ' y '')");
    CHECK(parseDump("\"{\"{s}\"}\"") == "(text '' (text '' s '') '')");
}
