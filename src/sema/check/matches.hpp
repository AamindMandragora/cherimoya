#pragma once

#include "core.hpp"

// adds an arm for what a match misses, a catch-all unless something more specific is given, before its closing brace: on a line of its own, one level in from the brace, when the brace is alone on its line, and right before it otherwise
inline std::vector<Fix> Sema::missingArm(const MatchExpr& m, const std::string& pattern) {
    std::string_view text = engine.getManager().text();
    size_t brace = m.span.end - 1;
    if (m.span.length() == 0 || text[brace] != '}') return {};
    size_t lineStart = brace;
    while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t')) lineStart--;
    std::string title = "Add a '" + pattern + " -> { }' arm";
    if (lineStart == 0 || text[lineStart - 1] == '\n') {
        std::string indent(text.substr(lineStart, brace - lineStart));
        return {{title, {insertion(lineStart, indent + "    " + pattern + " -> { }\n")}}};
    }
    return {{title, {insertion(brace, pattern + " -> { } ")}}};
}

// the place of a pack pattern's part, one step further in, where an array's elements are a level less writable than the array, and a tuple's parts are as writable as it is
inline Sema::PartPlace Sema::partOf(const PartPlace& at, size_t index, SemaType* whole, SemaType* type) {
    PartPlace part = at;
    if (part.paths) {
        for (auto& path : *part.paths) path.steps.push_back(PathStep{false, index});
    }
    if (asTuple(whole)) {
        part.levels = tuplePart(at.levels, type);
    } else if (!part.levels.empty()) {
        part.levels.erase(part.levels.begin());
    }
    return part;
}

// checks one arm's pattern against the subject's type, declaring what it binds: a name borrows what it matches, or views it with peek, or copies it with mut, a pack matches a tuple's or an array's elements, a range the values it has, and a set-builder the values its predicates hold for
inline void Sema::checkPattern(Pattern& p, SemaType* subject, const PartPlace& at) {
    // a literal or a range on a Maybe matches the Some of a value, through every Maybe around it
    if (p.kind == PatternKind::Literal || p.kind == PatternKind::Range) {
        size_t layers = 0;
        while (asMaybe(subject) && !asNamed(subject)) {
            subject = asMaybe(subject)->some;
            layers++;
        }
        if (layers) somePatterns[&p] = layers;
    }
    bool isPoisonedSubject = isPoisoned(subject);
    switch (p.kind) {
        case PatternKind::Wildcard:
        case PatternKind::Error:
            return;
        case PatternKind::Binder:
            if (isVariantPattern(static_cast<BinderPattern&>(p), subject)) return;
            bindArm(static_cast<BinderPattern&>(p), subject, at);
            return;
        case PatternKind::Literal: {
            auto type = checkExpr(*static_cast<LiteralPattern&>(p).literal, subject);
            // a string matches an array of bytes of any length, which it does by length and then its bytes, where a fixed subject of another length never does
            if (asArray(type) && asArray(subject) && asArray(type)->element == asArray(subject)->element && type != subject) {
                engine.printWarning(codes::patternNeverMatches, "cherimoya never matches this arm, since the subject holds " + std::to_string(asArray(subject)->size) + " elements and this pattern " + std::to_string(asArray(type)->size), p.span);
                return;
            }
            if (isComparableArrays(subject, type)) return;
            if (!isPoisonedSubject && !isPoisoned(type) && type != subject) {
                engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + type->toString() + "' instead", p.span);
            }
            return;
        }
        case PatternKind::Guard:
            expectBool(*static_cast<GuardPattern&>(p).cond, "a guard");
            return;
        case PatternKind::Variant:
            checkVariantPattern(static_cast<VariantPattern&>(p), subject, at);
            return;
        // a pack matches a tuple's elements or a fixed array's, or an array on the heap with as many as it has
        case PatternKind::Pack: {
            auto& pack = static_cast<PackPattern&>(p);
            TupleSemaType* tuple = asTuple(subject);
            ArraySemaType* array = asArray(subject);
            HandleSemaType* heap = asHeapArray(subject);
            if (isPoisonedSubject) {
                for (auto& elem : pack.elems) checkPattern(*elem.pattern, context.semaError, PartPlace{});
                return;
            }
            // a record pattern matches the fields it names, in any order
            if (isNamedPattern(pack)) {
                std::optional<std::vector<size_t>> parts;
                if (!tuple || !tuple->isRecord()) {
                    engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a record pattern instead", p.span);
                } else {
                    parts = recordParts(pack, tuple, subject);
                }
                for (size_t i = 0; i < pack.elems.size(); i++) {
                    if (!parts) {
                        checkPattern(*pack.elems[i].pattern, context.semaError, PartPlace{});
                        continue;
                    }
                    size_t field = (*parts)[i];
                    checkPattern(*pack.elems[i].pattern, tuple->elements[field], partOf(at, field, subject, tuple->elements[field]));
                }
                return;
            }
            size_t count = tuple ? tuple->elements.size() : array ? array->size : pack.elems.size();
            if ((!tuple && !array && !heap) || pack.elems.size() != count) {
                engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a pack of " + std::to_string(pack.elems.size()) + " instead", p.span);
                for (auto& elem : pack.elems) checkPattern(*elem.pattern, context.semaError, PartPlace{});
                return;
            }
            for (size_t i = 0; i < pack.elems.size(); i++) {
                SemaType* part = tuple ? tuple->elements[i] : array ? array->element : heap->element;
                checkPattern(*pack.elems[i].pattern, part, partOf(at, i, subject, part));
            }
            return;
        }
        // a range matches the values it has, so it's a range of the subject's type
        case PatternKind::Range: {
            auto& range = *static_cast<RangePattern&>(p).range;
            bool isRangeable = !isPoisonedSubject && isRangeElement(subject);
            if (!isRangeable) {
                checkExpr(range, context.semaError);
                if (!isPoisonedSubject) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a range instead", p.span);
                return;
            }
            SemaType* wanted = context.rangeType(subject);
            SemaType* type = checkExpr(range, wanted);
            if (!isPoisoned(type) && type != wanted) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + type->toString() + "' instead", p.span);
            return;
        }
        // a set-builder's name is like any name an arm binds, for its predicates to decide
        case PatternKind::SetBuilder: {
            auto& builder = static_cast<SetBuilderPattern&>(p);
            bindArm(*builder.binder, subject, at);
            for (auto& predicate : builder.predicates) expectBool(*predicate, "a set-builder's predicate");
            return;
        }
    }
}

// the sum a pattern's subject is, a defined sum or a Maybe, or null when it's neither
inline SumSemaType* Sema::subjectSum(SemaType* subject) {
    if (subject == nullptr || isPoisoned(subject)) return nullptr;
    NamedSemaType* named = asNamed(subject);
    if (named && named->form != NamedForm::Sum && named->form != NamedForm::Refinement) return nullptr;
    return asSum(subject);
}

// a variant matched with each value it holds as _, Circle[_] or Rect[_, _]
inline std::string Sema::wildPayload(const std::string& written, const SumVariant& variant) {
    std::string fixed = written + "[_";
    for (size_t i = 1; i < variant.elements.size(); i++) fixed += ", _";
    return fixed + "]";
}

// whether a name in a pattern is a variant, which it matches instead of binding: one of the subject's sum, where one that holds something needs its payload matched, Circle[_], or a variant of another sum, which is reported, since it never matches
inline bool Sema::isVariantPattern(BinderPattern& binder, SemaType* subject) {
    std::string name(binder.name.text);
    SumSemaType* sum = subjectSum(subject);
    auto at = sum ? sum->variant(name) : std::nullopt;
    if (at) {
        auto& variant = sum->variants[*at];
        if (variant.symbol) uses.push_back({binder.span, variant.symbol, false});
        patternVariants[&binder] = *at;
        if (!variant.elements.empty()) {
            std::string fixed = wildPayload(name, variant);
            engine.printError(codes::variantPayload, "cherimoya requires '" + name + "' to match what it holds, please write '" + fixed + "'", binder.span, {}, {{"Write '" + fixed + "'", {{binder.span, fixed}}}});
        }
        return true;
    }
    bool isVariant = !scope->lookupVariants(name).empty() || ((name == "Some" || name == "None") && scope->lookup(name) == nullptr);
    if (!isVariant) return false;
    if (!isPoisoned(subject)) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got the variant '" + name + "' instead", binder.span);
    return true;
}

// checks a variant pattern against the subject's sum: Circle[r] takes its payload apart like a pack, by position or by name, Rect[w -> a, ...], and Dir.N says the sum it's of, which has to be the subject's
inline void Sema::checkVariantPattern(VariantPattern& p, SemaType* subject, const PartPlace& at) {
    std::string name(p.name.text);
    auto skip = [&] {
        if (p.payload) checkPattern(*p.payload, context.semaError, PartPlace{});
    };
    if (isPoisoned(subject)) return skip();
    if (p.sum) {
        std::string sumName(p.sum->text);
        SemaType* defined = scope->lookupType(sumName);
        if (defined == nullptr || !asNamed(defined) || asNamed(defined)->form != NamedForm::Sum) {
            engine.printError(codes::undefinedType, "cherimoya requires a sum to be defined to match its variants, please define '" + sumName + "' with 'type " + sumName + " <- ...;'", tokSpan(*p.sum));
            return skip();
        }
        uses.push_back({tokSpan(*p.sum), asNamed(defined)->symbol, false});
        if (unrefined(defined) != unrefined(subject)) {
            engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + sumName + "." + name + "' instead", p.span);
            return skip();
        }
    }
    SumSemaType* sum = subjectSum(subject);
    if (sum == nullptr) {
        engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got the variant '" + name + "' instead", p.span);
        return skip();
    }
    auto index = sum->variant(name);
    if (!index) {
        std::string variants;
        for (size_t i = 0; i < sum->variants.size(); i++) variants += (i ? ", '" : "'") + sum->variants[i].name + "'";
        engine.printError(codes::patternType, "cherimoya expected a variant of '" + subject->toString() + "', which has " + variants + ", got '" + name + "' instead", tokSpan(p.name));
        return skip();
    }
    auto& variant = sum->variants[*index];
    if (variant.symbol) uses.push_back({tokSpan(p.name), variant.symbol, false});
    patternVariants[&p] = *index;
    std::string written = (p.sum ? std::string(p.sum->text) + "." : "") + name;
    if (!p.payload) {
        if (variant.elements.empty()) return;
        std::string fixed = wildPayload(written, variant);
        engine.printError(codes::variantPayload, "cherimoya requires '" + name + "' to match what it holds, please write '" + fixed + "'", p.span, {}, {{"Write '" + fixed + "'", {{p.span, fixed}}}});
        return;
    }
    // a variant that holds nothing because its type parameter was given [] is still fit by what ignores it, Some[_] or Full[_, _], as a generic writes it, and is matched as if alone
    auto& given = *p.payload;
    bool isIgnored = !given.elems.empty() && !given.hasRest && std::all_of(given.elems.begin(), given.elems.end(), [](const PackPatternElem& elem) { return !elem.name && elem.pattern->kind == PatternKind::Wildcard; });
    if (variant.isEmptied && isIgnored) {
        p.payload.reset();
        return;
    }
    if (variant.elements.empty()) {
        engine.printError(codes::variantEmpty, "cherimoya requires a variant that holds nothing to be matched alone, please write '" + written + "'", p.span, {}, {{"Write '" + written + "'", {{p.span, written}}}});
        return skip();
    }
    // the payload is a pack of its values, which a pack pattern takes apart, where a named payload is a record
    SemaType* payload = variant.names.empty() ? context.tupleType(variant.elements) : static_cast<SemaType*>(context.recordType(variant.elements, variant.names));
    payloadTypes[&p] = payload;
    PartPlace part = at;
    if (part.paths) {
        for (auto& path : *part.paths) path.steps.push_back(PathStep{false, *index});
    }
    part.levels = tuplePart(at.levels, payload);
    checkPattern(*p.payload, payload, part);
}

// declares a name an arm binds: it borrows what it matches, or views it with peek, which writes through with peek mut when the subject's place is mutable, or is a mutable copy with mut, which can only copy what owns nothing
inline void Sema::bindArm(BinderPattern& binder, SemaType* subject, const PartPlace& at) {
    std::string name(binder.name.text);
    const Type* written = binder.type.get();
    SemaType* declared = binderType(binder);
    if (declared && !isPoisoned(declared) && !isPoisoned(subject) && !isCompatible(declared, subject)) mismatch(declared, subject, binder.type->span);
    auto levels = mutabilityOf(written, subject);
    bool isView = modeOf(written) == TokenKind::KwPeek;
    if (isView && !at.paths) {
        if (!isPoisoned(subject)) engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", binder.span);
        isView = false;
    }
    if (!isView && !levels.empty() && levels[0] && owns(subject) && !isPoisoned(subject)) {
        engine.printError(codes::matchCopyOwns, "cherimoya requires '" + name + "' to view what it matches to be mutable, please declare it as '" + name + " :: peek mut', since it holds memory the subject owns", binder.span);
    }
    Symbol* symbol = makeSymbol(binder.name.text, SymbolKind::Binding, subject, levels, binder.span, false);
    // a name that borrows memory the subject owns points into it as much as a view does, so the subject can't be replaced or moved while the name is used
    if (!isView && at.paths && owns(subject) && !isPoisoned(subject)) facts.views[symbol] = *at.paths;
    if (isView) {
        symbol->isView = true;
        facts.views[symbol] = *at.paths;
        for (size_t i = 0; i < levels.size(); i++) {
            if (!levels[i] || (i < at.levels.size() && at.levels[i])) continue;
            engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", binder.span);
            break;
        }
        if (levels[0] && owns(subject)) {
            for (auto& path : *at.paths) escaped.insert(path.root);
        }
    }
    binder.decl = symbol;
    scope->insert(symbol);
    destructured.insert(symbol);
    if (written) patternTypes[symbol] = written;
    if (!written && !isPoisoned(subject)) inferred.push_back(symbol);
}

// checks a match: each arm is a target of its own whose value goes to the match, and the arms have to cover every value when a missing one would matter, which coverage works out arm by arm, warning about an arm no value reaches
inline SemaType* Sema::checkMatch(MatchExpr& m, SemaType* expected) {
    auto subject = m.subject ? checkExpr(*m.subject) : nullptr;
    // a <-| gets its arms once its Maybe's type is known, and is poisoned where they can't be made
    if (m.isPassing && m.arms.empty() && !makePassingArms(m, subject)) return context.semaError;
    targets.push_back(Target{TargetKind::Match, labelOf(m.name), expected, nullptr, {}, false, m.span, {}, nullptr});
    if (m.name) labels.push_back({m.span, m.name->text});
    bool isPoisonedSubject = subject && isPoisoned(subject);
    // where the subject is, when it's a place, which an arm's view views
    PartPlace at;
    if (m.subject && !isPoisonedSubject) {
        at.paths = pathsOf(*m.subject);
        if (at.paths) at.levels = placeLevels(*m.subject);
    }
    // an arm whose pattern has an error matches nothing coverage can tell, so what the match misses is only reported once they're right
    bool isAnyArmWrong = false;
    Coverage coverage({context.semaBool, context.semaTool, context.semaAscii, context.semaRune, context.semaFool}, [this](const Expr& e) { return constantOf(e); }, [this](const PackPattern& pack) { return partsOf(&pack); },
        [this](const Pattern& pattern) { return patternVariant(&pattern); }, isPoisonedSubject ? nullptr : subject);
    const Pattern* completedBy = nullptr;
    bool isWarnedAll = false;
    for (size_t i = 0; i < m.arms.size(); i++) {
        auto& arm = m.arms[i];
        SemaType* type = nullptr;
        inScope(arm.span, [&] {
            size_t errors = engine.errorCount();
            checkPattern(*arm.pattern, subject ? subject : context.semaError, at);
            // the names it bound, which moving one out of makes the arm take the subject
            if (m.subject) {
                std::vector<Symbol*> names;
                namesOf(*arm.pattern, names);
                for (Symbol* named : names) armBinders[named] = {&m, &arm};
                armNames[&arm] = std::move(names);
            }
            // a pattern with an error already has its own message, which is all it needs
            bool isWrong = engine.errorCount() > errors;
            isAnyArmWrong = isAnyArmWrong || isWrong;
            // a wrong pattern, like a variant of another sum, covers nothing, so it doesn't make later arms look unreachable
            bool isUseful = isWrong || coverage.add(*arm.pattern);
            if (!isUseful && !isPoisonedSubject && !isWrong && !isWarnedAll) {
                if (completedBy) {
                    // every arm from here on is just as unreachable, so the fix removes them all
                    std::vector<Note> notes;
                    bool isCatchAll = completedBy->kind == PatternKind::Wildcard || (completedBy->kind == PatternKind::Binder && !patternVariants.count(completedBy));
                    if (isCatchAll) notes.push_back({"this arm matches every value", completedBy->span});
                    Fix fix{"Remove the arms that never run", {}};
                    for (size_t j = i; j < m.arms.size(); j++) fix.edits.push_back(removal(engine.getManager().text(), m.arms[j].span));
                    engine.printWarning(codes::unreachableArm, "cherimoya never reaches this arm, since the arms before it match every value", arm.pattern->span, notes, {fix});
                    isWarnedAll = true;
                } else {
                    engine.printWarning(codes::unreachableArm, "cherimoya never reaches this arm, since the arms before it match every value it does", arm.pattern->span, {},
                        {{"Remove the arm", {removal(engine.getManager().text(), arm.span)}}});
                }
            }
            if (!completedBy && coverage.isComplete()) completedBy = arm.pattern.get();
            type = checkBlock(*arm.body, TargetKind::Arm, expected);
        });
        contribute(targets.back(), type, arm.body->span);
    }
    bool isCovered = completedBy != nullptr;
    // a match that covers every value has no way past its arms, which the control-flow graph needs to know
    if (isCovered) facts.covered.insert(&m);
    auto target = targets.back();
    targets.pop_back();
    if (isCovered || isPoisonedSubject) return finish(target, false, "this match");
    if (isAnyArmWrong) return context.semaError;
    bool yieldsValue = target.yielded != nullptr && target.yielded != context.semaVoid && !isPoisoned(target.yielded);
    if (isNumeric(subject) || isCharacter(subject) || subject == context.semaFool || asArray(subject) || asHeapArray(subject) || asTuple(subject) || subjectSum(subject) || yieldsValue) {
        std::string what = subject ? "a match on '" + subject->toString() + "'" : "a match that yields a value";
        // the value it misses, when that's more than a catch-all, is the arm it asks for
        std::string missed = coverage.missing().value_or("_");
        std::string ask = missed == "_" ? "please add a '_ -> { ... }' arm" : "please add an arm for '" + missed + "'";
        engine.printError(codes::matchCovers, "cherimoya requires " + what + " to cover every value, " + ask, Span{m.span.start, m.span.start + 5}, {}, missingArm(m, missed));
        return context.semaError;
    }
    return finish(target, true, "this match");
}
