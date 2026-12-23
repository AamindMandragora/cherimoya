#pragma once

#include "core.hpp"

// what a literal of a kind is given to a type as, an i128 for a whole number and an f128 for a float
inline SemaType* Sema::literalInput(bool isFloat) {
    return isFloat ? static_cast<SemaType*>(context.floatType("f128")) : context.intType("i128");
}

// whether a function has the shape of a protocol's fromInt or fromFloat, let (n :: i128) -> fromInt -> (r :: T), which makes a T from a literal
inline bool Sema::isMakerShaped(const FnDecl& fn, FunctionSemaType* type) {
    bool isFloat = fn.name.text == "fromFloat";
    if ((!isFloat && fn.name.text != "fromInt") || !type || !fn.generics.empty() || type->params.size() != 1) return false;
    return unview(type->params[0]) == literalInput(isFloat) && !isTaking(fn.inputs[0]) && !fn.inputs[0].fallback && !asView(type->returns) && !isPoisoned(type->returns);
}

// records a function a program writes that makes a type from a literal, which a literal of that kind is then given to wherever that type is expected
inline void Sema::declareMaker(FnDecl& fn, Symbol* symbol) {
    auto* type = static_cast<FunctionSemaType*>(symbol->type);
    if (!isMakerShaped(fn, type) || asParam(type->returns)) return;
    if (!asNamed(type->returns)) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of '" + std::string(fn.name.text) + "' to be for types it doesn't already work on, please define it for a type of your own, not '" + type->returns->toString() + "'", tokSpan(fn.name));
        return;
    }
    makers[{type->returns, fn.name.text == "fromFloat"}] = symbol;
}

// the function that makes a type from a literal of a kind, or null where nothing written does, where a whole number is made by fromFloat when there's no fromInt, the same as a built-in float
inline Symbol* Sema::makerOf(SemaType* type, bool isFloat) {
    auto found = makers.find({type, isFloat});
    if (found == makers.end() && !isFloat) return makerOf(type, true);
    return found == makers.end() ? nullptr : found->second;
}

// the type a function that makes a type from a literal takes, an i128 or an f128
inline SemaType* Sema::makerInput(Symbol* maker) {
    return unview(static_cast<FunctionSemaType*>(maker->type)->params[0]);
}

// whether a type parameter is bounded by the protocol that lets it be a literal of a kind, itself or through a bundle
inline bool Sema::isExpressible(SemaType* type, bool isFloat) {
    NamedSemaType* protocol = isFloat ? floatExpressible : intExpressible;
    return asParam(type) && std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& each) { return each.protocol == protocol && !each.types.empty() && each.types[0] == type; });
}

// the built-in types a literal can make of a generic's type parameter: the ones its number protocols take, or any number when all it's bounded by is that it can be a literal
inline std::vector<SemaType*> Sema::literalTypes(Symbol* param) {
    auto types = boundedTypes(param);
    if (!types.empty()) return types;
    std::unordered_set<NamedSemaType*> seen;
    std::function<void(Symbol*)> visit = [&](Symbol* at) {
        auto bounds = paramBounds.find(at);
        if (bounds == paramBounds.end()) return;
        for (const Bound& bound : bounds->second) {
            if (seen.insert(bound.protocol).second && !protocols[bound.protocol].params.empty()) visit(protocols[bound.protocol].params[0]);
        }
    };
    visit(param);
    if (seen.count(intExpressible) && !seen.count(floatExpressible)) types = numberTypes(integerProtocol);
    if (!seen.count(intExpressible) && !seen.count(floatExpressible)) return types;
    auto floats = numberTypes(floatingProtocol);
    types.insert(types.end(), floats.begin(), floats.end());
    return types;
}

// reports a type that can't be made from a literal of a kind, since nothing written makes it
inline void Sema::requireMaker(SemaType* type, bool isFloat, Span span) {
    Given following;
    NamedSemaType* protocol = isFloat ? floatExpressible : intExpressible;
    following.types[protocols[protocol].params[0]->type] = type;
    requireFollows(type, protocol, following, span);
}

// checks a literal where a type with a fromInt or a fromFloat is expected, which makes one from it, or gives null for any other
inline SemaType* Sema::checkMadeLiteral(Expr& e, SemaType* expected) {
    const Expr* literal = literalOf(e);
    if (!literal || !asNamed(expected)) return nullptr;
    bool isFloat = literal->kind == ExprKind::FloatLiteral;
    if (isFloat && static_cast<const FloatLiteralExpr&>(*literal).isNan) return nullptr;
    Symbol* maker = makerOf(expected, isFloat);
    // a type made from whole numbers only is missing a fromFloat, not given the wrong type
    if (!maker && isFloat && makerOf(expected, false)) {
        requireMaker(expected, isFloat, e.span);
        return context.semaError;
    }
    if (!maker) return nullptr;
    if (isPoisoned(typeOf(e, makerInput(maker)))) return context.semaError;
    madeBy[&e] = maker;
    callsFunction(maker);
    return expected;
}

// checks fromInt(x) or fromFloat(x), which makes the type expected of it, or gives null where it's a function like any other
inline SemaType* Sema::checkMaker(Expr& call, Expr& callee, const std::vector<Argument>& args, SemaType* expected, Span span) {
    if (callee.kind != ExprKind::Identifier || args.size() != 1 || args[0].name) return nullptr;
    std::string_view name = static_cast<IdentifierExpr&>(callee).name;
    if (name != "fromInt" && name != "fromFloat") return nullptr;
    bool isFloat = name == "fromFloat";
    auto own = scope->lookupFunctions(name);
    if ((own.empty() && scope->lookup(name)) || std::any_of(own.begin(), own.end(), [&](Symbol* each) { return !each->function || !isMakerShaped(*each->function, static_cast<FunctionSemaType*>(each->type)); })) return nullptr;
    SemaType* wanted = literalInput(isFloat);
    // one function by the name makes its own type, whatever's expected
    SemaType* type = expected ? unview(expected) : own.size() == 1 ? static_cast<FunctionSemaType*>(own[0]->type)->returns : nullptr;
    SemaType* given = checkExpr(*args[0].value, wanted);
    if (isPoisoned(given) || (type && isPoisoned(type))) return context.semaError;
    if (!type) {
        engine.printError(codes::typeArgumentKnown, "cherimoya requires the type '" + std::string(name) + "' makes to be known, please say it, like '(" + textOf(span) + " :: i64)', since nothing it's given to says what it is", span);
        return context.semaError;
    }
    if (!isCompatible(wanted, given, args[0].value)) {
        mismatch(wanted, given, args[0].value->span);
        return context.semaError;
    }
    if (Symbol* maker = makerOf(type, isFloat)) {
        // a whole number given to a fromFloat is converted to what it takes
        if (makerInput(maker) != wanted) widened[args[0].value] = makerInput(maker);
        uses.push_back({callee.span, maker, false});
        madeBy[&call] = maker;
        callsFunction(maker);
        return type;
    }
    if (isExpressible(type, isFloat)) return type;
    // a number's is the conversion to it
    if (asFloat(type) || (!isFloat && asInt(type))) {
        callee.type = type;
        typeConversions.insert(&call);
        return convertTo(callee, args, span);
    }
    requireMaker(type, isFloat, span);
    return context.semaError;
}
