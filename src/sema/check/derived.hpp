#pragma once

#include "core.hpp"

// declares what a generic operator, ==, or cmp takes and gives, with its type parameters named and bounded, and gives back its signature, or null after reporting one that's for every type, or one with a parameter that what it takes never decides
inline FunctionSemaType* Sema::genericSignature(FnDecl& fn, const void* statements) {
    declareGeneric(fn, statements);
    auto& params = genericParams[&fn];
    FunctionSemaType* type = nullptr;
    withTypes(fn, [&] {
        resolveDefaults(fn.generics, params);
        resolveBounds(fn.generics, params);
        size_t mark = assumed.size();
        assumeBounds(params);
        type = signatureOf(fn);
        unassume(mark);
    });
    std::string spelled = fn.name.op ? fn.name.op->spelling : std::string(fn.name.text);
    bool isBare = !type->params.empty() && std::all_of(type->params.begin(), type->params.end(), [&](SemaType* param) { return asParam(unview(param)) != nullptr; });
    if (isBare) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of '" + spelled + "' to be for a type of your own, please take one, like 'Box[T]', since a type parameter alone is every type, the built-in ones too", tokSpan(fn.name));
        return nullptr;
    }
    // nothing writes an operator's types, so what it's used on has to say each one, or a bound or a default does
    for (size_t i = 0; i < params.size(); i++) {
        std::unordered_set<const SemaType*> only{params[i]->kind == SymbolKind::Type ? params[i]->type : sizeParams[params[i]]};
        bool isDecided = fn.generics[i].fallback.has_value() || std::any_of(type->params.begin(), type->params.end(), [&](SemaType* param) { return holdsParam(unview(param), &only); });
        for (Symbol* other : params) {
            if (auto bounds = paramBounds.find(other); bounds != paramBounds.end()) {
                for (const Bound& bound : bounds->second) isDecided = isDecided || std::any_of(bound.rest.begin(), bound.rest.end(), [&](SemaType* rest) { return holdsParam(rest, &only); });
            }
        }
        if (isDecided) continue;
        std::string name(params[i]->name);
        engine.printError(codes::typeArgumentKnown, "cherimoya requires what '" + spelled + "' takes to say what '" + name + "' is, please use '" + name + "' in one of its inputs, since using an operator writes no types", params[i]->span);
        return nullptr;
    }
    return type;
}

// the generics that could define an operator for these operands, the ones written for it, or when isDefault, the default bodies the protocols visible here give it
inline std::vector<Symbol*> Sema::genericsFor(const OpInfo& op, size_t count, bool isDefault) {
    std::vector<Symbol*> found;
    if (!isDefault) {
        if (auto written = genericOperators.find(op.spelling); written != genericOperators.end()) found = written->second;
    } else {
        for (auto& [named, protocol] : protocols) {
            if (scope->lookupTypeSymbol(named->name) != named->symbol) continue;
            for (Symbol* member : protocol.members) {
                if (member->function->body && member->function->name.op && member->function->name.op->spelling == op.spelling) found.push_back(member);
            }
        }
        // protocols are found in no order, so they're put in the order they're written
        std::sort(found.begin(), found.end(), [](Symbol* a, Symbol* b) { return a->span.start < b->span.start; });
    }
    found.erase(std::remove_if(found.begin(), found.end(), [&](Symbol* each) { return static_cast<FunctionSemaType*>(each->type)->params.size() != count; }), found.end());
    return found;
}

// works out what a generic's type parameters are from exactly the types of what it's used on, where a literal among the operands is whatever number the rest says, or nothing when they don't fit it, or don't follow its bounds, which unfollowed then says
inline std::optional<Sema::Given> Sema::deriveGiven(Symbol* generic, const std::vector<SemaType*>& types, const std::vector<Expr*>* operands, std::optional<Derived>* unfollowed) {
    auto& signature = static_cast<FunctionSemaType&>(*generic->type);
    auto& params = genericParams[generic->function];
    Given given;
    std::vector<std::optional<LiteralNeed>> literals(types.size());
    for (size_t i = 0; i < types.size(); i++) {
        if (operands) literals[i] = needOf(*(*operands)[i]);
        if (!literals[i]) unify(unview(signature.params[i]), types[i], given);
    }
    for (size_t i = 0; i < types.size(); i++) {
        if (literals[i] && holdsParam(substitute(unview(signature.params[i]), given))) unify(unview(signature.params[i]), types[i], given);
    }
    auto isKnown = [&](Symbol* param) { return param->kind == SymbolKind::Type ? given.types.count(param->type) > 0 : given.sizes.count(sizeParams[param]) > 0; };
    solveBounds(params, given);
    for (Symbol* param : params) {
        if (!isKnown(param) && giveDefault(param, given)) solveBounds(params, given);
        if (!isKnown(param)) return std::nullopt;
    }
    for (size_t i = 0; i < types.size(); i++) {
        SemaType* param = substitute(unview(signature.params[i]), given);
        if (param == types[i]) continue;
        auto held = assumedTypes(param);
        if (held.empty()) held = {param};
        if (!literals[i] || std::none_of(held.begin(), held.end(), [&](SemaType* type) { return holdsLiteral(type, *literals[i]); })) return std::nullopt;
    }
    if (auto protocol = defaultOf.find(generic->function); protocol != defaultOf.end()) {
        if (!follows(protocol->second, given)) return std::nullopt;
        return given;
    }
    if (engine.muted([&] { requireBounds(params, given, std::string(generic->name), generic->span); }) > 0) {
        if (unfollowed && !*unfollowed) *unfollowed = Derived{generic, given};
        return std::nullopt;
    }
    return given;
}

// the generic that defines an operator for these types, one written for it first, then a protocol's default, with what its type parameters are, or nothing, where one being worked out already isn't asked again, since two protocols' defaults can need each other's operators
inline std::vector<Sema::Derived> Sema::derivedFor(const OpInfo& op, const std::vector<SemaType*>& types, const std::vector<Expr*>* operands, std::optional<Derived>* unfollowed) {
    std::vector<Derived> found;
    auto key = std::make_pair(op.spelling, types);
    if (!deriving.insert(key).second) return found;
    for (bool isDefault : {false, true}) {
        if (!found.empty()) break;
        // what's built in is never a default's
        if (isDefault && isBuiltinOperator(op, types)) break;
        for (Symbol* generic : genericsFor(op, types.size(), isDefault)) {
            if (auto given = deriveGiven(generic, types, operands, isDefault ? nullptr : unfollowed)) found.push_back({generic, *given});
        }
    }
    deriving.erase(key);
    return found;
}

// what a generic operator or a protocol's default gives for these types, or null where none is for them
inline SemaType* Sema::derivedGives(const OpInfo& op, const std::vector<SemaType*>& params) {
    std::vector<SemaType*> types;
    for (SemaType* param : params) types.push_back(unview(param));
    auto found = derivedFor(op, types);
    if (found.size() != 1) return nullptr;
    return unview(substitute(static_cast<FunctionSemaType*>(found[0].generic->type)->returns, found[0].given));
}

// the function a generic is for what its type parameters are, its copy for them, or inside another generic, its signature for them, which each copy calls a copy for
inline Symbol* Sema::derivedSymbol(const Derived& derived, Span span) {
    const FnDecl& fn = *derived.generic->function;
    std::vector<std::pair<SemaType*, uint64_t>> given;
    bool isInGeneric = scanning > 0;
    for (Symbol* param : genericParams[&fn]) {
        if (param->kind == SymbolKind::Type) {
            given.push_back({derived.given.types.at(param->type), 0});
            isInGeneric = isInGeneric || holdsParam(given.back().first);
        } else {
            Size size = derived.given.sizes.at(sizeParams[param]);
            given.push_back({nullptr, size.value});
            isInGeneric = isInGeneric || size.param != nullptr;
        }
    }
    if (!isInGeneric) return instantiate(*derived.generic, given, span);
    Symbol* symbol = makeSymbol(derived.generic->name, SymbolKind::Function, substitute(derived.generic->type, derived.given), {false}, derived.generic->span);
    uses.pop_back();
    symbol->function = derived.generic->function;
    return symbol;
}

// what stands for a definition whose use is already reported, which a call of gives nothing more to report
inline Symbol* Sema::brokenOperator() {
    if (broken == nullptr) {
        broken = makeSymbol("", SymbolKind::Function, context.semaError, {false}, Span{0, 0});
        uses.pop_back();
    }
    return broken;
}

// the definition an operator used on these operands gets from a generic, or null where none is for them, where one whose bounds they don't follow, or two that both fit, is reported
inline Symbol* Sema::findDerived(const OpInfo& op, const std::vector<Expr*>& operands) {
    std::vector<SemaType*> types;
    for (Expr* operand : operands) types.push_back(operand->type);
    Span span{operands.front()->span.start, operands.back()->span.end};
    std::optional<Derived> unfollowed;
    auto found = derivedFor(op, types, &operands, &unfollowed);
    if (found.empty() && unfollowed && !isBuiltinOperator(op, types)) {
        requireBounds(genericParams[unfollowed->generic->function], unfollowed->given, op.spelling, span);
        return brokenOperator();
    }
    if (found.empty()) return nullptr;
    if (found.size() > 1) {
        std::vector<Note> notes;
        for (auto& each : found) notes.push_back({"'" + op.spelling + "' is defined for them here", each.generic->span});
        std::string on = "'" + types[0]->toString() + "'" + (types.size() > 1 ? " and '" + types[1]->toString() + "'" : "");
        engine.printError(codes::overloadAmbiguous, "cherimoya requires one definition of '" + op.spelling + "' to be for " + on + ", please define it for them without type parameters, since more than one generic one fits", span, notes);
        return brokenOperator();
    }
    auto& signature = static_cast<FunctionSemaType&>(*found[0].generic->type);
    auto& params = genericParams[found[0].generic->function];
    // its types are the operands', so a literal its body writes has to fit them
    std::unordered_set<const SemaType*> fixed;
    for (Symbol* param : params) fixed.insert(param->type);
    if (!chooseNumbers(*found[0].generic->function, params, signature, {}, {}, fixed, found[0].given, span)) return brokenOperator();
    for (size_t i = 0; i < operands.size(); i++) {
        SemaType* param = substitute(unview(signature.params[i]), found[0].given);
        if (param == types[i]) continue;
        // a literal takes the type the rest decided
        operands[i]->type = nullptr;
        checkExpr(*operands[i], param);
    }
    return derivedSymbol(found[0], span);
}

// finds the generic ==, cmp, or partialCmp written for a type and for everything it's made of, and puts its copy with the ones written for a type alone, since codegen asks for each part's
inline void Sema::findComparisons(SemaType* type) {
    if (genericEqualities.empty() && genericCmps.empty() && genericPartialCmps.empty()) return;
    std::unordered_set<SemaType*> seen;
    std::function<void(SemaType*)> visit = [&](SemaType* at) {
        if (at == nullptr || isPoisoned(at) || !seen.insert(at).second) return;
        auto find = [&](std::vector<Symbol*>& generics, std::unordered_map<const SemaType*, Symbol*>& table) {
            if (generics.empty() || table.count(at)) return;
            for (Symbol* generic : generics) {
                auto given = deriveGiven(generic, {at, at});
                if (!given) continue;
                Symbol* symbol = derivedSymbol({generic, *given}, generic->span);
                // a scan's is only for the scan
                if (scanning == 0) table[at] = symbol;
                return;
            }
        };
        find(genericEqualities, equalities);
        find(genericCmps, cmps);
        find(genericPartialCmps, partialCmps);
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
