#pragma once

#include "core.hpp"

// the value of a range's end the program knows when it compiles, a number or character literal, negated or not, or an integer that folds, which is enough to check its stride and its markers, or nothing for anything else
inline std::optional<long double> Sema::constantOf(const Expr& e) {
    if (e.kind == ExprKind::CharLiteral) return (long double)charLiteralValue(static_cast<const CharLiteralExpr&>(e).literal);
    if (const Expr* literal = literalOf(e)) {
        long double value = 0;
        if (literal->kind == ExprKind::FloatLiteral) {
            if (static_cast<const FloatLiteralExpr&>(*literal).isNan) return std::nullopt;
            value = floatLiteralValue(static_cast<const FloatLiteralExpr&>(*literal).literal);
        } else {
            auto whole = intLiteralValue(static_cast<const IntLiteralExpr&>(*literal).literal);
            if (!whole) return std::nullopt;
            value = (long double)*whole;
        }
        return literal == &e ? value : -value;
    }
    if (auto folded = fold(e)) return (long double)*folded;
    // an enum's variant counts as where it is in the enum
    if (auto variant = variantOf(&e); variant && variant->first && variant->first->isEnum()) return (long double)variant->second;
    return std::nullopt;
}

// checks whether a range is one of floats with no stride, written out or bound to an immutable name, which sema can tell can't be counted
inline bool Sema::isUnstrided(const Expr& e) {
    if (e.kind == ExprKind::Ann) return isUnstrided(*static_cast<const AnnExpr&>(e).expr);
    if (e.kind == ExprKind::Identifier) return unstridedBindings.count(static_cast<const IdentifierExpr&>(e).decl) > 0;
    return unstrided.count(&e) > 0;
}

// reports counting, indexing, or looping over a range of floats with no stride, where what says which, like "to count it"
inline void Sema::requireStride(const Expr& range, std::string_view what) {
    engine.printError(codes::floatStride, "cherimoya requires a range of floats to have a stride " + std::string(what) + ", please give it a second element, like '[0.0, 0.5, ..., 2.0]'", range.span);
}

// checks a range, [a, ..., b], whose elements share one type, picked the way a pack's are, where the first two values before the ... give its stride and markers say whether an end is left out, and a range of floats with no stride is an interval, which can only be asked what it holds
inline SemaType* Sema::checkRange(RangeExpr& range, SemaType* expected) {
    // the values in order, and how many come before the ...
    std::vector<Expr*> values;
    size_t before = 0;
    for (auto& elem : range.elems) {
        if (!elem.value) {
            before = values.size();
            continue;
        }
        values.push_back(elem.value.get());
    }
    // a range with no bound is already reported by the parser, and so is a type it was meant to have that's broken, so its values are only checked
    if (values.empty()) return context.semaError;
    if (expected == context.semaError) {
        for (Expr* value : values) checkExpr(*value);
        return context.semaError;
    }
    SemaType* element = asRange(expected) ? asRange(expected)->element : nullptr;
    bool isExpected = element != nullptr;
    // a variant two sums share waits for one that says which, so [N, ..., W] is Dir's when only Dir has W
    for (Expr* value : values) {
        if (element == nullptr && !isLiteral(*value) && !isSharedVariant(*value)) element = checkExpr(*value);
    }
    for (Expr* value : values) {
        if (element == nullptr && isFloatLiteral(*value)) element = checkExpr(*value);
    }
    if (element == nullptr) element = checkExpr(*values[0]);
    Expr* decider = nullptr;
    for (Expr* value : values) {
        if (value->type && !decider) decider = value;
    }
    for (Expr* value : values) {
        // a shared variant is already reported once when nothing chose between its sums
        if (!value->type && isPoisoned(element) && isSharedVariant(*value)) continue;
        auto type = value->type ? value->type : checkExpr(*value, element);
        if (isCompatible(element, type, value) || isPoisoned(element)) continue;
        if (isPoisoned(type)) return context.semaError;
        // a slice's ends are indices, which say how to make a signed one unsigned
        if (isSliceEnds && asInt(type) && asInt(type)->isSigned) {
            engine.printError(codes::indexUnsigned, "cherimoya requires a slice's ends to be unsigned, please convert them, like 'i64u(" + textOf(value->span) + ")'", value->span, {},
                {{"Convert it with 'i64u(...)'", {insertion(value->span.start, "i64u("), insertion(value->span.end, ")")}}});
        } else if (isExpected) {
            mismatch(element, type, value->span);
        } else {
            engine.printError(codes::rangeOneType, "cherimoya requires a range's elements to have one type, please convert one of them", range.span,
                {{"this one is '" + element->toString() + "'", decider ? decider->span : values[0]->span}, {"this one is '" + type->toString() + "'", value->span}});
        }
        return context.semaError;
    }
    if (isPoisoned(element)) return element;
    if (!isRangeElement(element)) {
        engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + element->toString() + "' instead", range.span);
        return context.semaError;
    }
    // the way it counts, when the program knows it when it compiles: by its stride, or else by a marker, where > on its start and < on its end count up
    int direction = 0;
    if (before == 2) {
        auto first = constantOf(*values[0]);
        auto second = constantOf(*values[1]);
        if (first && second && *first == *second) {
            engine.printError(codes::strideZero, "cherimoya requires a range's first two elements to differ, please make the second the next element, like '[0, 2, ..., 10]'", values[1]->span);
            return context.semaError;
        }
        if (first && second) direction = *second > *first ? 1 : -1;
    }
    auto& start = range.elems.front().marker;
    auto& end = range.elems.back().value ? range.elems.back().marker : range.elems.front().marker;
    bool hasEnd = range.elems.back().value != nullptr;
    if (direction == 0 && start) direction = start->kind == TokenKind::Gt ? 1 : -1;
    if (direction == 0 && hasEnd && end) direction = end->kind == TokenKind::Lt ? 1 : -1;
    // a marker that counts the other way contradicts the range, so it's an error, not an empty range
    auto agrees = [&](const std::optional<Token>& marker, bool isEnd) {
        if (!marker || direction == 0) return true;
        bool isUp = direction > 0;
        bool countsUp = isEnd ? marker->kind == TokenKind::Lt : marker->kind == TokenKind::Gt;
        if (countsUp == isUp) return true;
        std::string wanted = isEnd == isUp ? "<" : ">";
        engine.printError(codes::markerDirection, "cherimoya expected '" + wanted + "' to " + (isEnd ? "end" : "start") + " a range that counts " + (isUp ? "up" : "down") + ", got '" + std::string(marker->text) + "' instead", tokSpan(*marker));
        return false;
    };
    if (!agrees(start, false) || (hasEnd && !agrees(end, true))) return context.semaError;
    auto kinds = assumedTypes(element);
    bool isFloat = asFloat(element) || (!kinds.empty() && asFloat(kinds[0]));
    if (isFloat && before < 2) unstrided.insert(&range);
    return context.rangeType(element);
}

// checks a loop: a for-each binds each element of an array or a range in turn, and one with a condition goes on while it holds, where either gives a Maybe of what it yields, None when its header ends it, or nothing when it yields no value, and one without a header only ends by a yield, so it takes that yield's type
inline SemaType* Sema::checkRepeat(RepeatExpr& r, SemaType* expected) {
    SemaType* element = r.binder ? checkLoopSource(r) : nullptr;
    if (r.cond) expectBool(*r.cond, "a loop's condition");
    std::string_view binder = r.binder && r.binder->kind == PatternKind::Binder ? static_cast<BinderPattern&>(*r.binder).name.text : std::string_view{};
    bool hasHeader = r.cond || r.binder;
    // a loop with a header wanted as a Maybe[T] wants T from its yields, which it wraps itself
    SemaType* wanted = expected;
    if (hasHeader) wanted = asMaybe(expected) && !asNamed(expected) ? asMaybe(expected)->some : nullptr;
    targets.push_back(Target{TargetKind::Loop, labelOf(r.name), wanted, nullptr, {}, !hasHeader, r.span, binder, &r});
    if (r.name) labels.push_back({r.span, r.name->text});
    // an array a for-each views the elements of stays the same array until the loop ends
    auto viewed = r.binder && !asRange(r.source->type) ? pathsOf(*r.source) : std::nullopt;
    looped.push_back(viewed ? *viewed : std::vector<Path>{});
    inScope(r.span, [&] {
        if (r.binder) bindElement(r, element);
        if (r.invariant) expectBool(*r.invariant, "a loop's invariant");
        checkStmts(r.body->stmts);
    });
    looped.pop_back();
    auto target = targets.back();
    targets.pop_back();
    r.body->type = context.semaVoid;
    if (!hasHeader) return target.yielded ? target.yielded : context.semaNever;
    SemaType* yielded = target.yielded;
    if (yielded == nullptr || yielded == context.semaVoid) return context.semaVoid;
    if (isPoisoned(yielded)) return context.semaError;
    SumSemaType* maybe = context.maybeType(yielded, context.semaVoid);
    for (const Expr* value : target.values) maybeWraps[value].push_back(maybe);
    return maybe;
}

// checks what a for-each goes over, an array or a range, and gives the type of its elements, or the error type
inline SemaType* Sema::checkLoopSource(RepeatExpr& r) {
    auto type = checkExpr(*r.source);
    if (isPoisoned(type)) return context.semaError;
    if (RangeSemaType* range = asRange(type)) {
        if (isUnstrided(*r.source)) requireStride(*r.source, "to loop over it");
        return range->element;
    }
    if (asArray(type) || asHeapArray(type)) return elementOf(type);
    engine.printError(codes::loopSource, "cherimoya expected an array or a range to loop over, got '" + type->toString() + "' instead", r.source->span);
    return context.semaError;
}

// binds a for-each's binder to each element in turn: a range's is a value, and an array's is a view of the element, which (x :: mut) writes through
inline void Sema::bindElement(RepeatExpr& r, SemaType* element) {
    if (r.binder->kind == PatternKind::Wildcard) return;
    // a pack takes each element apart, which over an array views the element's parts
    if (r.binder->kind != PatternKind::Binder) {
        if (r.binderType) misplacedType(*r.binder, *r.binderType);
        if (isPoisoned(element)) return;
        if (asRange(r.source->type)) {
            bindParts(*r.binder, element, std::nullopt, {});
            return;
        }
        auto viewed = pathsOf(*r.source);
        std::vector<Path> paths = viewed ? *viewed : std::vector<Path>{};
        for (auto& path : paths) path.steps.push_back(PathStep{false, std::nullopt});
        auto place = placeLevels(*r.source);
        if (!place.empty()) place.erase(place.begin());
        bindParts(*r.binder, element, paths, place, true);
        return;
    }
    auto& binder = static_cast<BinderPattern&>(*r.binder);
    std::string name(binder.name.text);
    SemaType* declared = r.binderType ? resolveType(*r.binderType) : nullptr;
    if (declared && !isPoisoned(element) && !isCompatible(declared, element)) mismatch(declared, element, r.binderType->span);
    auto levels = mutabilityOf(r.binderType.get(), element);
    bool isView = !isPoisoned(element) && !asRange(r.source->type);
    if (!isView) {
        if (levels[0] && asRange(r.source->type)) {
            // the fix drops ' :: mut' when that's all the annotation says, and 'mut ' from in front of a type otherwise
            auto& written = *r.binderType;
            bool isBare = written.kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(written).inner;
            Span dropped = isBare ? Span{binder.span.end, written.span.end} : Span{written.span.start, static_cast<const QualifiedType&>(written).inner->span.start};
            engine.printError(codes::rangeBinderMut, "cherimoya requires '" + name + "' to be a view of an array's element to be 'mut', please remove 'mut', since a range's elements are values",
                written.span, {}, {{"Remove 'mut'", {{dropped, ""}}}});
        }
        binder.decl = makeSymbol(binder.name.text, SymbolKind::Binding, element, levels, binder.span);
        rangeBinders.insert(binder.decl);
        scope->insert(binder.decl);
        return;
    }
    auto symbol = makeSymbol(binder.name.text, SymbolKind::Binding, element, levels, binder.span, false);
    symbol->isView = true;
    binder.decl = symbol;
    elementBinders.insert(symbol);
    scope->insert(symbol);
    // it views whichever element the pass is on, which might be any of them
    auto viewed = pathsOf(*r.source);
    std::vector<Path> paths = viewed ? *viewed : std::vector<Path>{};
    for (auto& path : paths) path.steps.push_back(PathStep{false, std::nullopt});
    facts.views[symbol] = paths;
    // replacing an element that owns something frees what was there, so the array can't live on the stack
    if (levels[0] && owns(element)) {
        for (auto& path : paths) escaped.insert(path.root);
    }
    // it can only write what the array lets be written
    auto place = placeLevels(*r.source);
    Expr* root = r.source.get();
    size_t depth = 0;
    while (root->kind == ExprKind::Index) {
        root = static_cast<IndexExpr&>(*root).object.get();
        depth++;
    }
    auto array = root->kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(*root).decl : nullptr;
    for (size_t i = 0; i < levels.size(); i++) {
        if (!levels[i] || (i + 1 < place.size() && place[i + 1]) || array == nullptr) continue;
        std::string source(engine.getManager().text().substr(r.source->span.start, r.source->span.length()));
        engine.printError(codes::elementsImmutable, "cherimoya requires the elements of '" + source + "' to be mutable to write them through '" + name + "', please declare it as '" + writableAt(array->type, depth + i) + "'",
            binder.span, {{"'" + std::string(array->name) + "' is declared here", array->span}}, mutability(*array, true));
        break;
    }
}

// reports replacing an array a for-each around it is going over, which its binder views the elements of, where writing one of those elements is fine
inline void Sema::checkLooped(const Expr& place) {
    auto paths = pathsOf(place);
    if (!paths) return;
    for (auto& viewed : looped) {
        for (auto& loopPath : viewed) {
            for (auto& path : *paths) {
                if (!reaches(loopPath, path, true)) continue;
                std::string name(engine.getManager().text().substr(place.span.start, place.span.length()));
                engine.printError(codes::loopedReplaced, "cherimoya requires '" + name + "' to stay the same array while looping over it, please assign it after the loop", place.span);
                return;
            }
        }
    }
}
