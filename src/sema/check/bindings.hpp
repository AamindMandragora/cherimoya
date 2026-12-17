#pragma once

#include "core.hpp"

// the names a pattern binds, in order, where a bare variant binds nothing
inline void Sema::namesOf(const Pattern& pattern, std::vector<Symbol*>& names) {
    switch (pattern.kind) {
        case PatternKind::Binder:
            if (Symbol* symbol = static_cast<const BinderPattern&>(pattern).decl) names.push_back(symbol);
            return;
        case PatternKind::Pack:
            for (auto& elem : static_cast<const PackPattern&>(pattern).elems) namesOf(*elem.pattern, names);
            return;
        case PatternKind::Variant:
            if (auto& payload = static_cast<const VariantPattern&>(pattern).payload) namesOf(*payload, names);
            return;
        case PatternKind::SetBuilder:
            namesOf(*static_cast<const SetBuilderPattern&>(pattern).binder, names);
            return;
        default:
            return;
    }
}

// a let binds one name for now, typed by its annotation, its initializer, or both when they agree
inline void Sema::checkLet(LetStmt& let) {
    TokenKind mode = modeOf(let.type.get());
    modeOwner = "binding";
    habitSpan = let.span;
    SemaType* declared = let.type ? resolveType(*let.type) : nullptr;
    habitSpan.reset();
    modeOwner = "";
    SemaType* type = declared;
    bool isView = mode == TokenKind::KwPeek;
    if (let.init->kind == ExprKind::Wildcard) {
        if (isView) {
            engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.span);
            type = context.semaError;
        } else if (declared == nullptr) {
            engine.printError(codes::uninitializedBindingTyped, "cherimoya requires an uninitialized binding to have a type, please write 'let x :: mut i64 <- _;'", let.span);
            type = context.semaError;
        } else if (owns(declared)) {
            // nothing can prove an uninitialized handle is written before it's freed until contracts arrive
            engine.printError(codes::uninitializedBindingOwns, "cherimoya requires an uninitialized binding to own nothing, please give it a value", let.span);
        } else if (!isPoisoned(declared)) {
            // an array whose elements can be written can start out uninitialized too, since that's how it gets its values
            auto levels = mutabilityOf(let.type.get(), declared);
            bool isWritable = levels[0] || (levels.size() > 1 && levels[1]);
            if (!isWritable) engine.printError(codes::uninitializedBindingMutable, "cherimoya requires an uninitialized binding to be mutable, please write 'let x :: mut i64 <- _;'", let.span);
        }
    } else {
        if (let.pattern->kind == PatternKind::Pack) hintPack(*let.pattern, *let.init);
        auto init = checkExpr(*let.init, declared);
        if (declared == nullptr) {
            type = init;
        } else if (!isCompatible(declared, init, let.init.get())) {
            mismatch(declared, init, let.init->span);
        }
    }
    // a view, like a slice or what a function yields through a view output, can only be held as one, so binding one makes a view whatever its type says
    bool isInferredView = !isView && mode == TokenKind::Error && let.init->kind != ExprKind::Wildcard && !isPoisoned(type) && (isSlice(*let.init) || viewCalls.count(let.init.get()));
    isView = isView || isInferredView;
    if (type == context.semaVoid) {
        engine.printError(codes::bindingVoid, "cherimoya requires a binding to hold a value, please write it as its own statement instead", let.init->span);
        type = context.semaError;
    }
    if (let.pattern->kind == PatternKind::Wildcard) {
        if (holdsError(type)) refuseDiscard(*let.init, type, let.span);
        return;
    }
    if (let.pattern->kind != PatternKind::Binder) {
        destructure(let, type);
        return;
    }
    auto& binder = static_cast<BinderPattern&>(*let.pattern);
    // a view takes the address of the place it's made from and never owns it, so nothing moves, and it can only write what that place lets be written
    std::optional<std::vector<Path>> viewed;
    std::string name(binder.name.text);
    if (isView && let.init->kind != ExprKind::Wildcard && !isPoisoned(type)) {
        viewed = pathsOf(*let.init);
        if (!viewed) engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.init->span);
    }
    // a top-level view or address would outlive what any function can free, so they're only made in functions
    bool holdsAddresses = holdsAddress(type) && !isPoisoned(type);
    if ((viewed || holdsAddresses) && owner == 0) {
        std::string what = viewed ? "a view, please view it" : "an address, please take it";
        engine.printError(codes::topLevelView, "cherimoya requires '" + name + "' to be in a function to be " + what + " where it's used, since a top-level binding lives as long as the program", let.span);
        viewed = std::nullopt;
        holdsAddresses = false;
    }
    // what an address names has to be traced to the places it was taken of
    std::optional<std::vector<Path>> named;
    if (holdsAddresses && let.init->kind != ExprKind::Wildcard) {
        named = addressesOf(*let.init);
        if (!named) engine.printError(codes::addressOfPlace, "cherimoya requires an address to be taken of a place, please take it with 'addr' where it's bound", let.init->span);
    }
    // the binding takes what it's given, where let _ <- value binds nothing, so the value is freed with its statement, like any it discards
    if (!isView && let.init->kind != ExprKind::Wildcard) consume(*let.init);
    auto symbol = makeSymbol(binder.name.text, SymbolKind::Binding, type, mutabilityOf(let.type.get(), type), binder.span, !isView);
    if (named) facts.views[symbol] = *named;
    // an address names one place for as long as it's used, so it's never mut
    if (holdsAddresses && std::find(symbol->mutability.begin(), symbol->mutability.end(), true) != symbol->mutability.end()) {
        engine.printError(codes::addressImmutable, "cherimoya requires '" + name + "' to be immutable, please remove 'mut', since an address names one place for as long as it's used", let.type ? let.type->span : let.span);
    }
    if (viewed) {
        symbol->isView = true;
        facts.views[symbol] = *viewed;
        // one made without peek writes what the place it views lets be written
        if (isInferredView) {
            auto place = placeLevels(*let.init);
            for (size_t i = 0; i < symbol->mutability.size() && i < place.size(); i++) symbol->mutability[i] = place[i];
        }
        // a slice's handle lives in the function that made it, which a view of it can't be yielded past
        bool isOfSlice = isSlice(*let.init) || (let.init->kind == ExprKind::Identifier && sliceViews.count(static_cast<IdentifierExpr&>(*let.init).decl));
        if (isOfSlice) sliceViews.insert(symbol);
        // a view that can replace what it views whole could free what's there, so that can't live on the stack
        if (!symbol->mutability.empty() && symbol->mutability[0] && owns(type)) {
            for (auto& path : *viewed) escaped.insert(path.root);
        }
        auto& levels = symbol->mutability;
        auto place = placeLevels(*let.init);
        for (size_t i = 0; i < levels.size(); i++) {
            if (!levels[i] || (i < place.size() && place[i])) continue;
            engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", let.init->span);
            break;
        }
    }
    // an unscoped binding owns heap memory it has to move before its scope ends, which a top-level one, a global every function can use, never can
    if (mode == TokenKind::KwUnscoped && owns(type)) {
        if (owner == 0) {
            engine.printError(codes::topLevelUnscoped, "cherimoya requires '" + std::string(binder.name.text) + "' to be in a function to be unscoped, please remove 'unscoped', since a top-level binding is freed when the program ends", let.type->span);
        } else {
            facts.mustMove.insert(symbol);
        }
    }
    // a binding left to inference can write what the handle it's made from says it can, so the mut in let b <- arr[n, mut i64](0) means something
    if (!let.type) {
        if (const Type* made = madeAs(*let.init)) {
            auto levels = mutabilityOf(made, type);
            for (size_t i = 1; i < levels.size(); i++) symbol->mutability[i] = levels[i];
        }
    }
    binder.decl = symbol;
    scope->insert(symbol);
    if (owner != 0 && asHandle(type) && !isView && mode != TokenKind::KwUnscoped && let.init->kind != ExprKind::Wildcard) stackCandidates[symbol] = let.init.get();
    if (let.type) checkRefinements(*let.type, symbol);
    if (!symbol->isMutable() && !isView && let.init->kind != ExprKind::Wildcard) {
        if (auto value = fold(*let.init)) constants[symbol] = *value;
        if (isUnstrided(*let.init)) unstridedBindings.insert(symbol);
    }
    if (!let.type && !isPoisoned(type)) inferred.push_back(symbol);
}

// takes a let's value apart into the names its pattern binds, which own their parts, where the whole is moved into them and a part bound to _ is freed with the statement, unless a name views its part, [xs :: peek, n], which leaves the whole where it is, so the other names copy theirs
inline void Sema::destructure(LetStmt& let, SemaType* type) {
    // each name says its own type, so a type on the whole is reported, and a bare mode or mut on it is then given to each name, so nothing after it cascades
    const Type* shared = nullptr;
    if (let.type) {
        misplacedType(*let.pattern, *let.type);
        bool isBareMode = let.type->kind == TypeKind::Mode && !static_cast<const ModeType&>(*let.type).inner;
        bool isBareMut = let.type->kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(*let.type).inner;
        if (isBareMode || isBareMut) shared = let.type.get();
    }
    if (let.init->kind == ExprKind::Wildcard) {
        engine.printError(codes::bindingPattern, "cherimoya requires a value to take apart, please give the destructuring one", let.init->span);
        return;
    }
    bool isView = hasViews(*let.pattern, shared);
    std::optional<std::vector<Path>> viewed;
    if (isView && !isPoisoned(type)) {
        viewed = pathsOf(*let.init);
        if (!viewed) engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.init->span);
        if (viewed && owner == 0) {
            engine.printError(codes::topLevelView, "cherimoya requires the names in '" + textOf(let.pattern->span) + "' to be in a function to be views, please view them where they're used, since a top-level binding lives as long as the program", let.span);
            viewed = std::nullopt;
        }
    }
    if (!isView) consume(*let.init);
    if (isPoisoned(type)) return;
    bindParts(*let.pattern, type, viewed, isView ? placeLevels(*let.init) : std::vector<bool>{}, false, shared);
}

// whether a name in a pattern views its part, x :: peek, or every name does, when peek was written on the whole
inline bool Sema::hasViews(const Pattern& pattern, const Type* shared) {
    if (pattern.kind == PatternKind::Pack) {
        auto& elems = static_cast<const PackPattern&>(pattern).elems;
        return std::any_of(elems.begin(), elems.end(), [&](const PackPatternElem& elem) { return hasViews(*elem.pattern, shared); });
    }
    if (pattern.kind != PatternKind::Binder) return false;
    auto& binder = static_cast<const BinderPattern&>(pattern);
    return modeOf(binder.type.get()) == TokenKind::KwPeek || modeOf(shared) == TokenKind::KwPeek;
}

// the type a destructured name says it has, resolved the first time it's asked for, or null when it says none, like a bare mut
inline SemaType* Sema::binderType(const BinderPattern& binder) {
    if (!binder.type) return nullptr;
    auto found = binderTypes.find(binder.type.get());
    if (found != binderTypes.end()) return found->second;
    // a name's type is a binding's, so it can say peek
    modeOwner = "binding";
    SemaType* resolved = resolveType(*binder.type);
    modeOwner = "";
    return binderTypes[binder.type.get()] = resolved;
}

// gives a pack bound right where it's destructured the types its names say, so in let [r :: i8, b] <- [1, true], the 1 is an i8, where nested packs get their own
inline void Sema::hintPack(Pattern& pattern, Expr& init) {
    if (pattern.kind != PatternKind::Pack || init.kind != ExprKind::Pack) return;
    auto& elems = static_cast<PackPattern&>(pattern).elems;
    auto& values = static_cast<PackExpr&>(init).elems;
    if (elems.size() != values.size()) return;
    // a record's fields are matched by name, so only packs in order hint by position
    bool isNamed = std::any_of(elems.begin(), elems.end(), [](const PackPatternElem& e) { return e.name.has_value(); }) || std::any_of(values.begin(), values.end(), [](const Elem& e) { return e.name.has_value(); });
    if (isNamed) return;
    std::vector<SemaType*> hints;
    bool isHinted = false;
    for (size_t i = 0; i < elems.size(); i++) {
        Pattern& part = *elems[i].pattern;
        SemaType* hint = part.kind == PatternKind::Binder ? binderType(static_cast<BinderPattern&>(part)) : nullptr;
        if (hint && isPoisoned(hint)) hint = nullptr;
        hintPack(part, *values[i].value);
        isHinted = isHinted || hint;
        hints.push_back(hint);
    }
    if (isHinted) packHints[&init] = hints;
}

// reports a type written on a whole destructuring, [g, h] :: mut, with the pattern rewritten so each name says it, [g :: mut, h :: mut], where a tuple's types go to its names in order
inline void Sema::misplacedType(const Pattern& pattern, const Type& type) {
    std::optional<std::string> rewritten;
    if (pattern.kind == PatternKind::Pack) {
        auto& elems = static_cast<const PackPattern&>(pattern).elems;
        const TupleType* tuple = type.kind == TypeKind::Tuple ? &static_cast<const TupleType&>(type) : nullptr;
        bool isBareMode = (type.kind == TypeKind::Mode && !static_cast<const ModeType&>(type).inner) || (type.kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(type).inner);
        if ((isBareMode || (tuple && tuple->elems.size() == elems.size())) && !elems.empty()) {
            std::string text = "[";
            for (size_t i = 0; i < elems.size(); i++) {
                auto& part = *elems[i].pattern;
                auto* binder = part.kind == PatternKind::Binder ? &static_cast<const BinderPattern&>(part) : nullptr;
                // a name that already says mut or its type keeps it, behind a peek written on the whole: [a :: mut, b] :: peek is [a :: peek mut, b :: peek]
                bool isPeekOver = binder && binder->type && type.kind == TypeKind::Mode && modeOf(binder->type.get()) == TokenKind::Error;
                if (isPeekOver) {
                    text += (i ? ", " : "") + std::string(binder->name.text) + " :: " + textOf(type.span) + " " + textOf(binder->type->span);
                    continue;
                }
                text += (i ? ", " : "") + textOf(part.span);
                if (binder && !binder->type) text += " :: " + textOf(tuple ? tuple->elems[i]->span : type.span);
            }
            rewritten = text + "]";
        }
    }
    std::string fixed = rewritten ? *rewritten : "[q :: mut, r]";
    std::string message = "cherimoya requires each destructured name to say its own type, please write it in the pattern, like '" + fixed + "'";
    if (!rewritten) {
        engine.printError(codes::destructureType, message, type.span);
        return;
    }
    engine.printError(codes::destructureType, message, type.span, {}, {{"Write the type in the pattern", {{Span{pattern.span.start, type.span.end}, fixed}}}});
}

// declares the names a pattern binds in a value of a type: a name takes the whole, _ nothing, and a pack takes apart a tuple or a fixed array of as many values, where a view's names view their parts, which go on from what the whole views, and are only as writable as what they view
inline void Sema::bindParts(Pattern& pattern, SemaType* type, const std::optional<std::vector<Path>>& viewed, const std::vector<bool>& place, bool isElement, const Type* shared) {
    bool isView = viewed.has_value();
    switch (pattern.kind) {
        case PatternKind::Wildcard:
        case PatternKind::Error:
            return;
        case PatternKind::Binder: {
            auto& binder = static_cast<BinderPattern&>(pattern);
            std::string name(binder.name.text);
            const Type* written = binder.type ? binder.type.get() : shared;
            SemaType* declared = binderType(binder);
            if (declared && !isPoisoned(declared) && !isCompatible(declared, type)) mismatch(declared, type, binder.type->span);
            auto levels = mutabilityOf(written, type);
            // beside names that view their parts, the whole stays where it is, so a name that doesn't view copies its part, which it can only do when the part owns nothing
            bool isPartView = isView && (isElement || modeOf(written) == TokenKind::KwPeek || modeOf(shared) == TokenKind::KwPeek);
            if (isView && !isPartView && owns(type)) {
                unsupported(codes::moveOutOfElement, "moving a part out of what other names view", binder.span);
            }
            isView = isPartView;
            Symbol* symbol = makeSymbol(binder.name.text, SymbolKind::Binding, type, levels, binder.span, !isView);
            destructured.insert(symbol);
            if (binder.type) patternTypes[symbol] = binder.type.get();
            if (isView) {
                symbol->isView = true;
                facts.views[symbol] = *viewed;
                if (isElement) elementBinders.insert(symbol);
                for (size_t i = 0; i < levels.size(); i++) {
                    if (!levels[i] || (i < place.size() && place[i])) continue;
                    engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", binder.span);
                    break;
                }
                // a view that can replace an owning part could free what's there, so that can't live on the stack
                if (levels[0] && owns(type)) {
                    for (auto& path : *viewed) escaped.insert(path.root);
                }
            }
            binder.decl = symbol;
            scope->insert(symbol);
            if (!binder.type && !isPoisoned(type)) inferred.push_back(symbol);
            return;
        }
        case PatternKind::Pack: {
            auto& pack = static_cast<PackPattern&>(pattern);
            TupleSemaType* tuple = asTuple(type);
            ArraySemaType* array = asArray(type);
            // a record is taken apart by its fields' names, in any order
            if (isNamedPattern(pack)) {
                if (!tuple || !tuple->isRecord()) {
                    engine.printError(codes::destructureShape, "cherimoya expected a record to take apart by its fields, got '" + type->toString() + "' instead", pattern.span);
                    return;
                }
                auto parts = recordParts(pack, tuple, type);
                if (!parts) return;
                for (size_t i = 0; i < pack.elems.size(); i++) {
                    size_t at = (*parts)[i];
                    std::optional<std::vector<Path>> paths = viewed;
                    if (paths) {
                        for (auto& path : *paths) path.steps.push_back(PathStep{false, at});
                    }
                    bindParts(*pack.elems[i].pattern, tuple->elements[at], paths, tuplePart(place, tuple->elements[at]), isElement, shared);
                }
                return;
            }
            uint64_t count = tuple ? tuple->elements.size() : array ? array->size : 0;
            if ((!tuple && !array) || pack.elems.size() != count) {
                std::string what = tuple || array ? std::to_string(count) + " names to take apart '" + type->toString() + "'" : "a tuple or a fixed array to take apart";
                engine.printError(codes::destructureShape, "cherimoya expected " + what + ", got " + (tuple || array ? std::to_string(pack.elems.size()) : "'" + type->toString() + "'") + " instead", pattern.span);
                return;
            }
            for (size_t i = 0; i < pack.elems.size(); i++) {
                // a tuple's parts are as writable as it is, and an array's as its elements
                std::vector<bool> part = tuple ? tuplePart(place, tuple->elements[i]) : place;
                if (array && !part.empty()) part.erase(part.begin());
                std::optional<std::vector<Path>> paths = viewed;
                if (paths) {
                    for (auto& path : *paths) path.steps.push_back(PathStep{false, i});
                }
                bindParts(*pack.elems[i].pattern, tuple ? tuple->elements[i] : array->element, paths, part, isElement, shared);
            }
            return;
        }
        default:
            // a let takes a value apart where it can fail with a match it binds the parts from, which yields them, or leaves
            if (!isElement) {
                engine.printError(codes::bindingPattern, "cherimoya requires a binding's pattern to match every value, please match the value instead, like 'let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| f } };', since a binding's pattern is names, '_', and packs of them", pattern.span);
                return;
            }
            engine.printError(codes::bindingPattern, "cherimoya requires a binding's pattern to match every value, please match it with 'match' instead, since a binding's pattern is names, '_', and packs of them", pattern.span);
            return;
    }
}

// whether a pack pattern takes a record apart by its fields' names, [x -> 0, ...], where one that names some elements and not others is reported, and taken as named
inline bool Sema::isNamedPattern(PackPattern& pack) {
    size_t named = std::count_if(pack.elems.begin(), pack.elems.end(), [](const PackPatternElem& e) { return e.name.has_value(); });
    if (named == 0) return pack.hasRest;
    if (named < pack.elems.size()) {
        for (auto& e : pack.elems) {
            if (e.name) continue;
            engine.printError(codes::packNamesMixed, "cherimoya requires a pack's values to be all named or all unnamed, please name this one, like 'name -> " + textOf(e.pattern->span) + "'", e.pattern->span);
            break;
        }
    }
    return true;
}

// the field each element of a record pattern takes apart, which every field has to be named in unless it ends with ..., or nothing once one is reported
inline std::optional<std::vector<size_t>> Sema::recordParts(PackPattern& pack, TupleSemaType* record, SemaType* subject) {
    std::vector<size_t> parts;
    std::vector<bool> isNamed(record->elements.size(), false);
    bool isWrong = false;
    for (auto& e : pack.elems) {
        if (!e.name) { isWrong = true; continue; }
        std::string name(e.name->text);
        auto at = record->field(name);
        if (!at) {
            std::string fields;
            for (size_t j = 0; j < record->names.size(); j++) fields += (j ? ", '" : "'") + record->names[j] + "'";
            engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + subject->toString() + "', which has " + fields + ", got '" + name + "' instead", tokSpan(*e.name));
            isWrong = true;
            continue;
        }
        if (isNamed[*at]) {
            engine.printError(codes::fieldsDistinct, "cherimoya requires a record pattern to name each field once, please remove this '" + name + "'", tokSpan(*e.name));
            isWrong = true;
            continue;
        }
        if (refuseHidden(subject, name, tokSpan(*e.name))) isWrong = true;
        isNamed[*at] = true;
        parts.push_back(*at);
    }
    if (isWrong) return std::nullopt;
    if (!pack.hasRest) {
        std::vector<std::string> missing;
        for (size_t i = 0; i < isNamed.size(); i++) if (!isNamed[i]) missing.push_back(record->names[i]);
        if (!missing.empty()) {
            std::string listed, written;
            for (size_t i = 0; i < missing.size(); i++) {
                listed += (i ? ", '" : "'") + missing[i] + "'";
                written += ", " + missing[i] + " -> _";
            }
            SourceLoc close = pack.span.end - 1;
            engine.printError(codes::fieldsUnmatched, "cherimoya requires a record pattern to name every field of '" + subject->toString() + "', please name " + listed + " or end it with '...'", pack.span, {},
                {{"Name " + listed, {insertion(close, written)}}, {"End it with '...'", {insertion(close, ", ...")}}});
            return std::nullopt;
        }
    }
    recordPatterns[&pack] = parts;
    return parts;
}
