#pragma once

#include "core.hpp"

// the type a string with values in it makes, and an output yields: UTF-8 bytes on the heap
inline SemaType* Sema::textType() {
    return context.handleType(HandleKind::Array, context.intType("i8u"));
}

// whether a type's show is built in, whatever a program writes: a number, a character, a bool, a fool, a tool, or a string
inline bool Sema::isBuiltinShown(SemaType* type) {
    if (asNamed(type)) return false;
    return isNumeric(type) || isCharacter(type) || type == context.semaFool || type == context.semaTool || type == context.semaBool || stringElement(type);
}

// records a function a program writes that shows a type, let (x :: T) -> output -> (s :: arr[i8u]), which a string and everything holding a T then use in place of the one made from its parts, where a show of any other shape is a function like any other
inline void Sema::declareShow(FnDecl& fn, Symbol* symbol) {
    auto& type = static_cast<FunctionSemaType&>(*symbol->type);
    bool isShaped = type.params.size() == 1 && type.returns == textType() && !isTaking(fn.inputs[0]) && !fn.inputs[0].fallback;
    if (!isShaped || isPoisoned(type.params[0])) return;
    SemaType* shown = unview(type.params[0]);
    // one for every type there is belongs to whoever calls it by name
    if (asParam(shown)) return;
    Span name = tokSpan(fn.name);
    if (isBuiltinShown(shown)) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of 'output' to be for types it doesn't already work on, please define it for a type of your own, since it's built in for '" + shown->toString() + "'", name);
        return;
    }
    showing.insert(symbol);
    if (!fn.generics.empty()) {
        genericShows.push_back(symbol);
        return;
    }
    auto [found, isNew] = shows.insert({shown, symbol});
    if (!isNew) engine.printError(codes::operatorTwice, "cherimoya requires 'output' to be defined once for the same types, please remove this definition or change its inputs", name, {{"'output' is defined for them here", found->second->span}});
}

// finds the generic show written for a type and for everything it's made of, and puts its copy with the ones written for a type alone, since codegen asks for each part's
inline void Sema::findShows(SemaType* type) {
    if (genericShows.empty()) return;
    std::unordered_set<SemaType*> seen;
    std::function<void(SemaType*)> visit = [&](SemaType* at) {
        if (at == nullptr || isPoisoned(at) || !seen.insert(at).second) return;
        for (Symbol* generic : genericShows) {
            if (shows.count(at)) break;
            auto given = deriveGiven(generic, {at});
            if (!given) continue;
            Symbol* symbol = derivedSymbol({generic, *given}, generic->span);
            // a scan's is only for the scan
            if (scanning == 0) shows[at] = symbol;
            break;
        }
        if (NamedSemaType* named = asNamed(at); named && named->base) visit(named->base);
        if (SumSemaType* sum = asSum(at)) {
            for (auto& variant : sum->variants) {
                for (SemaType* element : variant.elements) visit(element);
            }
        }
        if (TupleSemaType* tuple = asTuple(at)) {
            for (SemaType* element : tuple->elements) visit(element);
        }
        visit(elementOf(at));
    };
    visit(type);
}

// what in a type can't be shown, or null when all of it can: the show written for it, the one built in, or the shows of what it's made of, where a type parameter needs a bound that says it can, and a function has none, since it isn't a value yet
inline SemaType* Sema::unshownPart(SemaType* type) {
    findShows(type);
    SemaType* found = nullptr;
    std::unordered_set<SemaType*> seen;
    std::function<void(SemaType*)> visit = [&](SemaType* at) {
        if (found || isPoisoned(at) || !seen.insert(at).second || showOf(at) || isBuiltinShown(at)) return;
        if (NamedSemaType* named = asNamed(at)) {
            if (named->base) visit(named->base);
            else found = at;
            return;
        }
        if (ParamSemaType* param = asParam(at)) {
            bool isBounded = std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& each) { return each.protocol == showProtocol && each.types[0] == at; });
            if (!isBounded && !param->isNumber) found = at;
            return;
        }
        if (SumSemaType* sum = asSum(at)) {
            for (auto& variant : sum->variants) {
                for (SemaType* element : variant.elements) visit(element);
            }
            return;
        }
        if (TupleSemaType* tuple = asTuple(at)) {
            for (SemaType* element : tuple->elements) visit(element);
            return;
        }
        if (ArraySemaType* array = asArray(at)) return visit(array->element);
        if (HandleSemaType* handle = asHandle(at)) return visit(handle->element);
        if (RangeSemaType* range = asRange(at)) return visit(range->element);
        // an address is a number, whatever it names
        if (!asAddress(at)) found = at;
    };
    visit(type);
    return found;
}

// reports a value in a string, or one show is called on, whose type can't be shown
inline bool Sema::requireShown(SemaType* type, Span span) {
    if (isPoisoned(type)) return false;
    SemaType* unshown = unshownPart(type);
    if (!unshown) return true;
    std::string name = type->toString();
    if (unshown == context.semaVoid || unshown->kind == SemaTypeKind::Primitive) {
        engine.printError(codes::notShown, "cherimoya requires a value to show, please call this on its own, since it gives none", span);
        return false;
    }
    std::string part = unshown->toString();
    std::string held = unshown == type ? "" : ", since it holds a '" + part + "'";
    if (asParam(unshown)) {
        engine.printError(codes::notShown, "cherimoya requires '" + name + "' to be Printable to show it, please bound '" + part + "', like '[" + part + " :: Printable]'" + held, span);
        return false;
    }
    std::string why = unshown == type ? ", since a '" + name + "' has none of its own" : held + ", which has no output";
    engine.printError(codes::notShown, "cherimoya requires '" + name + "' to be Printable to show it, please write an output for it, like 'let (x :: " + name + ") -> output -> (s :: arr[i8u]) { ... }'" + why, span);
    return false;
}

// whether a type follows String, which only a string of one of the three kinds does, or a type parameter bounded by it
inline bool Sema::followsString(SemaType* type) {
    if (!asParam(type)) return stringElement(type) != nullptr;
    return std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& each) { return each.protocol == stringProtocol && !each.types.empty() && each.types[0] == type; });
}

// checks a string with values in it, which is made when it runs, so each value has to be one that can be shown
inline SemaType* Sema::checkText(TextExpr& text) {
    useEffect(effectAlloc);
    for (auto& value : text.values) {
        SemaType* type = unview(checkExpr(*value));
        requireShown(type, value->span);
        callsWritten(type, true);
    }
    return textType();
}

// whether a call by the name output, with one value, is Printable's, which it is unless a function by that name that shows no type of its own could be what's meant
inline bool Sema::isShowCall(std::string_view name, const std::vector<Argument>& args, size_t count) {
    if (name != "output" || args.size() != count || std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); })) return false;
    auto candidates = scope->lookupFunctions(name);
    for (Symbol* member : protocolFunctions("output")) candidates.push_back(member);
    for (Symbol* own : witnessed("output")) candidates.push_back(own);
    return std::none_of(candidates.begin(), candidates.end(), [&](Symbol* each) {
        bool isPrelude = each->function && protocols[showProtocol].decl->members[0].get() == each->function;
        return static_cast<FunctionSemaType*>(each->type)->params.size() == 1 && !showing.count(each) && !isPrelude;
    });
}

// checks xs.outputArr(), the text of an array's elements one by one, ['a', 'b'] for a string, or gives null for anything else, or where a program has a function by the name
inline SemaType* Sema::checkShowArr(const Expr& call, Expr& value, std::string_view name) {
    if (name != "outputArr" || !scope->lookupFunctions(name).empty()) return nullptr;
    SemaType* type = unview(value.type ? value.type : checkExpr(value));
    if (!asArray(type) && !asHeapArray(type)) return nullptr;
    showCalls[&call] = &value;
    elementCalls.insert(&call);
    requireShown(type, value.span);
    return textType();
}

// checks output(x), x.output(), or x |> .output, which gives the text a string holding x would have for it
inline SemaType* Sema::checkShow(const Expr& call, Expr& value) {
    SemaType* type = value.type ? value.type : checkExpr(value);
    showCalls[&call] = &value;
    useEffect(effectAlloc);
    callsWritten(unview(type), true);
    requireShown(unview(type), value.span);
    return textType();
}
