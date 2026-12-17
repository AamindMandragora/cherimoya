#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

// checks named, handle, mode, tuple, and record types
TEST_CASE("Parser: types", "[parser][type]") {
    CHECK(typeDump("i64") == "i64");
    CHECK(typeDump("Node") == "Node");
    CHECK(typeDump("std.mem.Allocator") == "std.mem.Allocator");
    CHECK(typeDump("List[i64]") == "(List i64)");
    CHECK(typeDump("Map[K, V]") == "(Map K V)");
    CHECK(typeDump("List[T, A]") == "(List T A)");
    CHECK(typeDump("Maybe[unscoped ptr[Expr]]") == "(Maybe (unscoped (ptr Expr)))");
    CHECK(typeDump("Fn[F, [S, T], S]") == "(Fn F (tuple S T) S)");
    CHECK(typeDump("ptr[T]") == "(ptr T)");
    CHECK(typeDump("arr[T]") == "(arr T)");
    CHECK(typeDump("addr[T]") == "(addr T)");
    CHECK(typeDump("addr[arr[i64]]") == "(addr (arr i64))");
    CHECK(typeDump("arr[16, T]") == "(arr [16] T)");
    CHECK(typeDump("arr[A, T]") == "(arr [A] T)");
    CHECK(typeDump("arr[Chunk, mut T]") == "(arr [Chunk] (mut@elems T))");
    CHECK(typeDump("arr[N * 2, T]") == "(arr [(* N 2)] T)");
    // a type spelling called on something in brackets is a conversion, a value
    CHECK(typeDump("arr[i64u(n), T]") == "(arr [(call (type i64u) n)] T)");
    CHECK(typeDump("arr[xs.len(), T]").find("call") != std::string::npos);
    CHECK(typeDump("arr[std.mem.A, T]").find("call") == std::string::npos);
    CHECK(typeDump("[i64, f64]") == "(tuple i64 f64)");
    CHECK(typeDump("[x :: f64, y :: f64]") == "(record x:f64 y:f64)");
    CHECK(typeDump("[data :: arr[A, mut T], count :: i64u]") == "(record data:(arr [A] (mut@elems T)) count:i64u)");
}

// checks that where mut sits decides what it applies to, and the modes
TEST_CASE("Parser: qualifiers and modes", "[parser][type]") {
    CHECK(typeDump("mut i64") == "(mut@value i64)");
    CHECK(typeDump("mut arr[T]") == "(mut@handle (arr T))");
    CHECK(typeDump("arr[mut T]") == "(arr (mut@elems T))");
    CHECK(typeDump("mut arr[mut T]") == "(mut@handle (arr (mut@elems T)))");
    CHECK(typeDump("mut ptr[T]") == "(mut@handle (ptr T))");
    CHECK(typeDump("peek arr[ascii]") == "(peek (arr ascii))");
    CHECK(typeDump("peek mut S") == "(peek (mut@value S))");
    CHECK(typeDump("peek arr[mut i64u]") == "(peek (arr (mut@elems i64u)))");
    CHECK(typeDump("unscoped ptr[Expr]") == "(unscoped (ptr Expr))");
    CHECK(typeDump("unscoped") == "(unscoped)");
    CHECK(typeDump("mut") == "(mut@value)");
    CHECK(typeDump("wit") == "(wit)");
}

// checks refinements with and without a named binder
TEST_CASE("Parser: refinements", "[parser][type]") {
    CHECK(typeDump("i64 {p : 0 <= p <= 100}") == "(refine i64 p : (chain 0 <= p <= 100))");
    CHECK(typeDump("i64 {a >= 0}") == "(refine i64 (chain a >= 0))");
    CHECK(typeDump("i64 {0 <= r < b && a = q * b + r}") == "(refine i64 (&& (chain 0 <= r < b) (= a (+ (* q b) r))))");
    CHECK(typeDump("[x :: f64, y :: f64] {p : p.x >= 0.0}") == "(refine (record x:f64 y:f64) p : (chain (. p x) >= 0.0))");
    CHECK(typeDump("Graph {node_count(g) = node_count(old g)}") == "(refine Graph (= (call node_count g) (call node_count (old g))))");
    CHECK(typeDump("+") == "<error-type>");
}

// checks every pattern form
TEST_CASE("Parser: patterns", "[parser][pattern]") {
    CHECK(patternDump("0") == "0");
    CHECK(patternDump("-1") == "(pre:- 1)");
    CHECK(patternDump("'a'") == "'a'");
    CHECK(patternDump("true") == "true");
    CHECK(patternDump("_") == "_");
    CHECK(patternDump("n") == "n");
    CHECK(patternDump("None") == "None");
    CHECK(patternDump("Some[d]") == "(Some d)");
    CHECK(patternDump("Rect[w, h]") == "(Rect w h)");
    CHECK(patternDump("Some[['0', ..., '9']]") == "(Some (range '0' ... '9'))");
    CHECK(patternDump("Some[Rect[_, h]]") == "(Some (Rect _ h))");
    CHECK(patternDump("Rect[w -> a, ...]") == "(Rect w->a ...)");
    CHECK(patternDump("Dir.N") == "(Dir.N)");
    CHECK(patternDump("Shape.Circle[r]") == "(Shape.Circle r)");
    CHECK(patternDump("[true, _]") == "(pack true _)");
    CHECK(patternDump("[x, y]") == "(pack x y)");
    CHECK(patternDump("[x -> 0, y -> py]") == "(pack x->0 y->py)");
    CHECK(patternDump("[x -> 0, ...]") == "(pack x->0 ...)");
    CHECK(patternDump("[x -> 0, y -> _, ...]") == "(pack x->0 y->_ ...)");
    CHECK(parseDump("[x -> 0, y <- 1]") == "(pack x->0 y<-1)");
    {
        // a record pattern's field written with <- is reported, and still taken as the field
        Parsing parsed("[x <- 0, ...]");
        CHECK(dumpPattern(*parsed.parser->parsePattern()) == "(pack x->0 ...)");
        CHECK(parsed.diag.errorCount() == 1);
    }
    // a rest after unnamed elements is a range, and a name's field is a variant of the sum it names, which sema checks
    CHECK(patternDump("[0, ...]") == "(range 0 ...)");
    CHECK(patternDump("[x -> 0, p.y]") == "(pack x->0 (p.y))");
    CHECK(patternDump("[..., <0]") == "(range ... <0)");
    CHECK(patternDump("[0, ..., 100]") == "(range 0 ... 100)");
    CHECK(patternDump("[>100, ...]") == "(range >100 ...)");
    CHECK(patternDump("[x : x % 2 = 0]") == "(set x (= (% x 2) 0))");
    CHECK(patternDump("[x : x > 0 && x < 10]") == "(set x (chain x > 0) (chain x < 10))");
    CHECK(patternDump("a + b") == "<error-pattern>");
    {
        // a call is another language's variant pattern, reported and taken as the variant, Some(n) as Some[n]
        Parsing parsed("Some(n)");
        CHECK(dumpPattern(*parsed.parser->parsePattern()) == "(Some n)");
        CHECK(parsed.diag.errorCount() == 1);
    }
    CHECK(patternDump("[x : x <- xs]") == "<error-pattern>");
}
