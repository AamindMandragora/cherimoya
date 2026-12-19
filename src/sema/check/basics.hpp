#pragma once

#include "core.hpp"

inline SemaType* Sema::unsupported(Code code, std::string_view what, Span span) {
    engine.printError(code, "cherimoya doesn't support " + std::string(what) + " yet", span);
    return context.semaError;
}

// the span of a token, from where it starts to where its text ends
inline Span Sema::tokSpan(const Token& tok) {
    return {tok.loc, tok.loc + tok.text.length()};
}

// the label a scope can be yielded to by, which is its name if it has one
inline std::optional<std::string_view> Sema::labelOf(const std::optional<Token>& name) {
    if (name) return name->text;
    return std::nullopt;
}

// makes a symbol that lives as long as sema does
inline Symbol* Sema::makeSymbol(std::string_view name, SymbolKind kind, SemaType* type, std::vector<bool> mutability, Span span, bool isOwned) {
    symbols.push_back(Symbol{name, kind, type, std::move(mutability), isOwned, span, owner, {}, nullptr});
    symbols.back().module = currentModule;
    uses.push_back({span, &symbols.back(), true});
    if ((kind == SymbolKind::Binding || kind == SymbolKind::Param) && isOwned) callsWritten(type, false);
    return &symbols.back();
}

// the source text of a span, which a fix quotes or rewrites
inline std::string Sema::textOf(Span span) {
    return std::string(engine.getManager().text().substr(span.start, span.length()));
}

// reports a value of the wrong type
inline void Sema::mismatch(SemaType* expected, SemaType* actual, Span span) {
    engine.printError(codes::typeMismatch, "cherimoya expected a value of type '" + expected->toString() + "', got '" + actual->toString() + "' instead", span);
}

// checks whether a type carries an earlier error or comes from a yield, so nothing built from it reports again
inline bool Sema::isPoisoned(SemaType* type) {
    return type == context.semaError || type == context.semaNever;
}
