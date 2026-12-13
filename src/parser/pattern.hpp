#pragma once

#include <memory>
#include <optional>
#include <vector>
#include "token.hpp"
#include "diagnostics.hpp"

class Expr;
class RangeExpr;
class Type;
struct Symbol;

enum class PatternKind {
    Literal,
    Wildcard,
    Binder,
    Variant,
    Pack,
    Range,
    SetBuilder,
    Guard,
    Error
};

// a pattern is what a value gets matched against: match arms, let destructuring, loop binders, and membership clauses
class Pattern {
public:
    PatternKind kind;
    Span span;
    Pattern(PatternKind k, Span s) : kind(k), span(s) {}
    virtual ~Pattern() = default;
};

// literal patterns hold the literal expression, including a negated number: 0, 'a', -1
class LiteralPattern : public Pattern {
public:
    std::unique_ptr<Expr> literal;
    LiteralPattern(std::unique_ptr<Expr> l, Span s) : Pattern(PatternKind::Literal, s), literal(std::move(l)) {}
};

// wildcard patterns match anything and bind nothing: _
class WildcardPattern : public Pattern {
public:
    WildcardPattern(Span s) : Pattern(PatternKind::Wildcard, s) {}
};

// binder patterns hold a bare name, which sema resolves to a payload-free variant like None or else binds as a new name, filling in its symbol
class BinderPattern : public Pattern {
public:
    Token name;
    // the type a destructured name says it has, q :: mut, or null when it's left to what it's bound to
    std::unique_ptr<Type> type;
    Symbol* decl = nullptr;
    BinderPattern(Token n, Span s) : Pattern(PatternKind::Binder, s), name(n) {}
};

// a pack pattern element, optionally named for records: the x in [x -> 0, y -> py]
struct PackPatternElem {
    std::optional<Token> name;
    std::unique_ptr<Pattern> pattern;
};

// pack patterns hold their elements, covering tuples, decision tables, and records: [true, _], [x -> 0, y -> py]
class PackPattern : public Pattern {
public:
    std::vector<PackPatternElem> elems;
    // whether a record pattern ends with ..., matching every field it doesn't name
    bool hasRest = false;
    PackPattern(std::vector<PackPatternElem> e, Span s) : Pattern(PatternKind::Pack, s), elems(std::move(e)) {}
};

// variant patterns hold the variant's name, the sum's when it's written, Dir.N, and a pack pattern for its payload, which a variant written without brackets has none of: Some[d], Rect[w -> a, ...], Shape.Dot
class VariantPattern : public Pattern {
public:
    Token name;
    std::optional<Token> sum;
    std::unique_ptr<PackPattern> payload;
    VariantPattern(Token n, std::unique_ptr<PackPattern> p, Span s) : Pattern(PatternKind::Variant, s), name(n), payload(std::move(p)) {}
};

// range patterns hold the range they're written as, which sema checks and codegen makes like any range, and asks whether it has the value: [0, ..., 100], [..., <0], [>100, ...]
class RangePattern : public Pattern {
public:
    std::unique_ptr<RangeExpr> range;
    RangePattern(std::unique_ptr<RangeExpr> r, Span s) : Pattern(PatternKind::Range, s), range(std::move(r)) {}
};

// set-builder patterns hold the name they give the value, which can say its own type like any name a pattern binds, and the predicates it must satisfy: [x : x % 2 = 0], [x :: i8 : x > 0]
class SetBuilderPattern : public Pattern {
public:
    std::unique_ptr<BinderPattern> binder;
    std::vector<std::unique_ptr<Expr>> predicates;
    SetBuilderPattern(std::unique_ptr<BinderPattern> b, std::vector<std::unique_ptr<Expr>> p, Span s) : Pattern(PatternKind::SetBuilder, s), binder(std::move(b)), predicates(std::move(p)) {}
};

// guard patterns are the (condition) arms of a subjectless match
class GuardPattern : public Pattern {
public:
    std::unique_ptr<Expr> cond;
    GuardPattern(std::unique_ptr<Expr> c, Span s) : Pattern(PatternKind::Guard, s), cond(std::move(c)) {}
};

// error patterns don't hold anything special
class ErrorPattern : public Pattern {
public:
    ErrorPattern(Span s) : Pattern(PatternKind::Error, s) {}
};
