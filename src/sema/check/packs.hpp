#pragma once

#include "core.hpp"

// checks a pack, [1, 2, 3], whose type is the one expected where it goes, an array or a tuple, which says each element's type, and otherwise each element's own, so [1, 2.5] is [i64, f64] and [1, 2] is arr[2, i64], with nothing converted, where an empty one needs its type from where it goes
inline SemaType* Sema::checkPack(PackExpr& pack, SemaType* expected) {
    if (pack.hasRest) {
        for (auto& e : pack.elems) checkExpr(*e.value);
        engine.printError(codes::restOutsidePattern, "cherimoya requires a pack's '...' to be in a record pattern, please give every field a value, since a value can't leave its fields out", pack.span);
        return context.semaError;
    }
    // a field's value flows into it, so it's given with <-, where -> is how a record pattern says what a field matches
    for (auto& e : pack.elems) {
        if (!e.name || !e.isMatched) continue;
        std::string_view text = engine.getManager().text();
        SourceLoc at = e.name->loc + e.name->text.size();
        while (at < text.size() && text[at] == ' ') at++;
        Span arrow{at, at + 2};
        engine.printError(codes::valueFieldArrow, "cherimoya uses '<-' for a field's value instead of '->' as follows: [" + std::string(e.name->text) + " <- " + textOf(e.value->span) + "]", arrow, {}, {{"Use '<-'", {{arrow, "<-"}}}});
    }
    size_t named = std::count_if(pack.elems.begin(), pack.elems.end(), [](const Elem& e) { return e.name.has_value(); });
    // an empty pack where a record goes names none of its fields, so each takes its default
    bool isAllDefaults = pack.elems.empty() && asTuple(expected) && asTuple(expected)->isRecord();
    if (isAllDefaults || (named == pack.elems.size() && named > 0)) return checkNamedPack(pack, expected, inferring);
    if (named > 0) {
        for (auto& e : pack.elems) {
            if (e.name) continue;
            engine.printError(codes::packNamesMixed, "cherimoya requires a pack's values to be all named or all unnamed, please name this one, like 'name <- " + textOf(e.value->span) + "'", e.value->span);
            break;
        }
        for (auto& e : pack.elems) checkExpr(*e.value);
        return context.semaError;
    }
    // a tuple expected where the pack goes says each element's type, where what a generic's parameters are is learned from the elements that hold them
    Inferring* infer = inferring;
    inferring = nullptr;
    if (TupleSemaType* tuple = asTuple(expected)) {
        for (auto& field : tuple->names) {
            if (!refuseHidden(expected, field, pack.span)) continue;
            for (auto& e : pack.elems) checkExpr(*e.value);
            return context.semaError;
        }
        if (pack.elems.size() != tuple->elements.size()) {
            engine.printError(codes::typeMismatch, "cherimoya expected " + std::to_string(tuple->elements.size()) + " values for '" + tuple->toString() + "', got " + std::to_string(pack.elems.size()) + " instead", pack.span);
            return context.semaError;
        }
        bool isPoisonedPack = false;
        for (size_t i = 0; i < pack.elems.size(); i++) {
            SemaType* wanted = inferredWant(tuple->elements[i], infer);
            SemaType* type = checkExpr(*pack.elems[i].value, wanted);
            if (isPoisoned(type)) { isPoisonedPack = true; continue; }
            if (wanted == nullptr) {
                unify(tuple->elements[i], type, infer->bound);
                wanted = inferredWant(tuple->elements[i], infer);
                if (wanted == nullptr) continue;
            }
            if (!isCompatible(wanted, type, pack.elems[i].value.get())) {
                mismatch(wanted, type, pack.elems[i].value->span);
                isPoisonedPack = true;
            }
        }
        if (isPoisonedPack) return context.semaError;
        for (auto& e : pack.elems) consume(*e.value);
        return infer ? substitute(tuple, infer->bound) : tuple;
    }
    // an array expected where the pack goes, fixed or on the heap, like a borrowed input it's lent to, gives every element its type
    SemaType* element = asArray(expected) ? asArray(expected)->element : asHeapArray(expected) ? asHeapArray(expected)->element : nullptr;
    if (pack.elems.empty()) {
        if (element) return context.arrayType(element, 0);
        engine.printError(codes::packEmptyType, "cherimoya requires an empty array's type to be known, please annotate it, like '([] :: arr[0, i64])'", pack.span);
        return context.semaError;
    }
    // a pack bound where it's destructured has each element of the type its name says
    auto hinted = packHints.find(&pack);
    // characters written together are one string, so one past ASCII makes them all runes
    auto isWide = [](const Elem& e) { return e.value->kind == ExprKind::CharLiteral && charLiteralValue(static_cast<CharLiteralExpr&>(*e.value).literal) > 0x7F; };
    bool isString = std::all_of(pack.elems.begin(), pack.elems.end(), [](const Elem& e) { return e.value->kind == ExprKind::CharLiteral; });
    if (!element && hinted == packHints.end() && isString && std::any_of(pack.elems.begin(), pack.elems.end(), isWide)) element = context.semaRune;
    std::vector<SemaType*> elements;
    bool isNever = false;
    // an array whose element holds a generic's parameters, as [T, T] is, learns them from its first element
    SemaType* generic = infer ? element : nullptr;
    if (generic) element = inferredWant(generic, infer);
    for (size_t i = 0; i < pack.elems.size(); i++) {
        auto& value = *pack.elems[i].value;
        SemaType* wanted = element ? element : hinted != packHints.end() ? hinted->second[i] : nullptr;
        SemaType* type = checkExpr(value, wanted);
        if (isPoisoned(type)) return context.semaError;
        if (generic && element == nullptr) {
            unify(generic, type, infer->bound);
            element = inferredWant(generic, infer);
            if (element == nullptr) {
                mismatch(generic, type, value.span);
                return context.semaError;
            }
        }
        if (type == context.semaVoid) {
            engine.printError(codes::bindingVoid, "cherimoya requires a pack's element to be a value, please write it as its own statement instead", value.span);
            return context.semaError;
        }
        if (element && !isCompatible(element, type, &value)) {
            mismatch(element, type, value.span);
            return context.semaError;
        }
        isNever = isNever || type == context.semaNever;
        elements.push_back(element ? element : type);
    }
    // a pack of handles holds them, so each one moves into it
    for (auto& e : pack.elems) consume(*e.value);
    if (isNever) return context.semaNever;
    return element ? context.arrayType(element, pack.elems.size()) : context.tupleType(elements);
}

// checks a named pack, [x <- 1.0, y <- 2.0], which is a record: the one expected where it goes, whose fields it names in any order, with a defined product's defaults for the ones it leaves out, or otherwise its own, in the order it's written
inline SemaType* Sema::checkNamedPack(PackExpr& pack, SemaType* expected, Inferring* infer) {
    TupleSemaType* record = asTuple(expected);
    if (record && !record->isRecord()) record = nullptr;
    std::vector<std::string> names;
    bool isWrong = false;
    for (auto& e : pack.elems) {
        std::string name(e.name->text);
        if (std::find(names.begin(), names.end(), name) != names.end()) {
            engine.printError(codes::fieldsDistinct, "cherimoya requires a record's fields to have distinct names, please rename this '" + name + "'", tokSpan(*e.name));
            isWrong = true;
        }
        names.push_back(name);
    }
    if (record == nullptr) {
        std::vector<SemaType*> elements;
        for (auto& e : pack.elems) {
            SemaType* type = checkExpr(*e.value);
            isWrong = isWrong || isPoisoned(type) || type == context.semaVoid;
            elements.push_back(type);
        }
        if (isWrong) return context.semaError;
        for (auto& e : pack.elems) consume(*e.value);
        return context.recordType(elements, names);
    }
    // each value goes in its field, and a field nothing names takes its default
    PackLayout layout;
    std::vector<bool> isGiven(record->elements.size(), false);
    for (size_t i = 0; i < pack.elems.size(); i++) {
        auto& e = pack.elems[i];
        auto at = record->field(e.name->text);
        if (!at) {
            checkExpr(*e.value);
            std::string fields;
            for (size_t j = 0; j < record->names.size(); j++) fields += (j ? ", '" : "'") + record->names[j] + "'";
            engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + expected->toString() + "', which has " + fields + ", got '" + std::string(e.name->text) + "' instead", tokSpan(*e.name));
            isWrong = true;
            continue;
        }
        if (refuseHidden(expected, std::string(e.name->text), tokSpan(*e.name))) isWrong = true;
        isGiven[*at] = true;
        layout.positions.push_back(*at);
        SemaType* wanted = inferredWant(record->elements[*at], infer);
        SemaType* type = checkExpr(*e.value, wanted);
        if (isPoisoned(type)) { isWrong = true; continue; }
        if (wanted == nullptr) {
            unify(record->elements[*at], type, infer->bound);
            wanted = inferredWant(record->elements[*at], infer);
            if (wanted == nullptr) continue;
        }
        if (!isCompatible(wanted, type, e.value.get())) {
            mismatch(wanted, type, e.value->span);
            isWrong = true;
        }
    }
    // a field it misnamed is likely one it's missing, so only a pack that names real ones is told what it left out
    for (size_t i = 0; i < isGiven.size() && !isWrong; i++) {
        if (isGiven[i]) continue;
        if (Expr* fallback = fieldDefault(expected, i)) {
            layout.defaults.push_back({i, fallback});
            continue;
        }
        // only its own module can make one whose fields it doesn't export
        if (refuseHidden(expected, record->names[i], pack.span)) {
            isWrong = true;
            break;
        }
        engine.printError(codes::fieldMissing, "cherimoya requires every field of '" + expected->toString() + "' to have a value, please give '" + record->names[i] + "' one, like '" + record->names[i] + " <- ...'", pack.span);
        isWrong = true;
    }
    if (isWrong) return context.semaError;
    for (auto& e : pack.elems) consume(*e.value);
    packLayouts[&pack] = layout;
    return infer ? substitute(record, infer->bound) : record;
}

// the default a defined product gives its field, or null when it has none
inline Expr* Sema::fieldDefault(SemaType* type, size_t field) {
    NamedSemaType* named = asNamed(type);
    if (named == nullptr || named->form != NamedForm::Product || named->decl->rhs == nullptr) return nullptr;
    const Type* rhs = named->decl->rhs.get();
    if (rhs->kind == TypeKind::Refined) rhs = static_cast<const RefinedType&>(*rhs).inner.get();
    if (rhs->kind != TypeKind::Record) return nullptr;
    auto& fields = static_cast<const RecordType&>(*rhs).fields;
    return field < fields.size() ? fields[field].fallback.get() : nullptr;
}

// checks a construction, Point <- [x <- 1.0, y <- 2.0], which makes a defined type from a pack of what it's made of, and gives that type
inline SemaType* Sema::checkConstruct(ConstructExpr& construct, SemaType* expected) {
    Expr& target = *construct.target;
    // a variant, by its name or qualified by its sum's, Shape.Circle
    if (auto qualified = qualifiedVariant(target)) return constructVariant(construct, *qualified);
    if (target.kind != ExprKind::Identifier) {
        checkExpr(*construct.pack);
        return unsupported(codes::construction, "constructing anything but a defined type's name or a variant", target.span);
    }
    std::string name(static_cast<IdentifierExpr&>(target).name);
    // a type parameter could be any type, so nothing knows how to make one
    if (asParam(scope->lookupType(name))) {
        checkExpr(*construct.pack);
        engine.printError(codes::undefinedType, "cherimoya requires a construction's type to be defined, please construct a defined type, since '" + name + "' could be any type", target.span);
        return context.semaError;
    }
    SemaType* defined = definedType(name);
    // a name that's a variant of the sum expected is that variant, even when a type has the name too, like a product a variant holds
    bool isVariant = !scope->lookupVariants(name).empty() || name == "Some" || name == "None" || (defined == nullptr && isVariantOf(name, expected));
    if (isVariant && (defined == nullptr || isVariantOf(name, expected))) {
        auto choice = chooseVariant(name, expected, target.span);
        if (!choice) {
            checkExpr(*construct.pack);
            return context.semaError;
        }
        return constructVariant(construct, *choice);
    }
    if (defined == nullptr) {
        checkExpr(*construct.pack);
        if (scope->lookup(name)) {
            engine.printError(codes::constructValue, "cherimoya expected a type before '<-' in a construction, got the value '" + name + "' instead", target.span);
        } else {
            engine.printError(codes::undefinedType, "cherimoya requires a type to be defined to use it, please define '" + name + "' with 'type " + name + " <- ...;'", target.span);
        }
        return context.semaError;
    }
    NamedSemaType* named = asNamed(defined);
    uses.push_back({target.span, named->symbol, false});
    Expr& pack = *construct.pack;
    // a generic product is the copy expected, or the one what it's made of says
    if (named->isGeneric()) {
        if (NamedSemaType* wanted = asNamed(expected); wanted && wanted->origin == named) {
            defined = wanted;
            named = wanted;
        } else if (pack.kind == ExprKind::Pack) {
            Inferring infer{{}, paramsOf(named)};
            inferring = &infer;
            SemaType* made = checkExpr(pack, defined);
            inferring = nullptr;
            if (isPoisoned(made) || isPoisoned(named->base)) return context.semaError;
            SemaType* copy = copyFrom(named, infer.bound, name + " <- " + textOf(pack.span), construct.span);
            if (isPoisoned(copy)) return copy;
            target.type = copy;
            // the pack takes on the copy, as it would have the type had it been expected
            made = pack.type = adopted(pack, made, copy);
            // and the copy's own defaults, which are its types
            if (auto layout = packLayouts.find(&static_cast<PackExpr&>(pack)); layout != packLayouts.end()) {
                for (auto& [field, fallback] : layout->second.defaults) fallback = fieldDefault(copy, field);
            }
            if (!isCompatible(copy, made, &pack)) {
                mismatch(copy, made, pack.span);
                return context.semaError;
            }
            consume(pack);
            return copy;
        }
    }
    target.type = defined;
    // a type that isn't made of parts is made from one value by calling it
    SemaType* shape = structural(defined);
    if (!isPoisoned(shape) && pack.kind == ExprKind::Pack && !asTuple(shape) && !asArray(shape) && !asHeapArray(shape)) {
        checkExpr(pack);
        auto& elems = static_cast<PackExpr&>(pack).elems;
        std::string value = elems.size() == 1 && !elems[0].name ? textOf(elems[0].value->span) : "x";
        std::string call = name + "(" + value + ")";
        std::vector<Fix> fixes;
        if (elems.size() == 1 && !elems[0].name) fixes.push_back({"Call '" + name + "'", {{construct.span, call}}});
        engine.printError(codes::constructScalar, "cherimoya uses a call for making a '" + name + "' from one value instead of construction as follows: " + call, construct.span, {}, fixes);
        return context.semaError;
    }
    SemaType* made = checkExpr(pack, defined);
    if (isPoisoned(made) || isPoisoned(named->base)) return context.semaError;
    if (!isCompatible(defined, made, &pack)) {
        mismatch(defined, made, pack.span);
        return context.semaError;
    }
    // what the pack holds is the construction's now
    consume(pack);
    return defined;
}
