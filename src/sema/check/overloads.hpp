#pragma once

#include "core.hpp"

// declares an operator's definition, which a use of the operator on the types it takes calls: a binary one takes two inputs and a prefix one one, it yields a value, and it's for types the operator doesn't already work on, once for each
inline void Sema::declareOperator(FnDecl& fn, const void* statements) {
    const OpInfo& op = *fn.name.op;
    Span name = tokSpan(fn.name);
    bool isGenericOne = !fn.generics.empty();
    FunctionSemaType* type = isGenericOne ? genericSignature(fn, statements) : signatureOf(fn);
    if (type == nullptr) return;
    bool isBinary = op.level > 0;
    bool isPrefix = op.prefixLevel > 0;
    size_t count = fn.inputs.size();
    if (!((count == 2 && isBinary) || (count == 1 && isPrefix))) {
        std::string takes = isBinary && isPrefix ? "1 or 2 inputs" : isBinary ? "2 inputs" : "1 input";
        std::string since = isBinary && isPrefix ? "it goes before a value or between two" : isBinary ? "it goes between two values" : "it goes before a value";
        engine.printError(codes::operatorArity, "cherimoya requires a definition of '" + op.spelling + "' to take " + takes + ", please change its inputs, since " + since, name);
        return;
    }
    if (unview(type->returns) == context.semaVoid) {
        engine.printError(codes::operatorYields, "cherimoya requires a definition of '" + op.spelling + "' to yield a value, please give it an output, since using it is a value", name);
        return;
    }
    std::vector<SemaType*> params;
    for (SemaType* param : type->params) params.push_back(unview(param));
    if (std::any_of(params.begin(), params.end(), [&](SemaType* param) { return isPoisoned(param); })) return;
    // == is Equatable's, the deep equality of the type it tells apart, which every type has built in and a definition replaces, so it takes two of that type and says whether they're equal
    bool isEquality = op.spelling == "==";
    if (isEquality && (params.size() != 2 || params[0] != params[1] || unview(type->returns) != context.semaBool)) {
        engine.printError(codes::eqShape, "cherimoya requires a definition of '==' to take two values of one type and yield a bool, please write it like 'let (a :: T, b :: T) -> == -> (r :: bool) { ... }'", name);
        return;
    }
    // what's built in can't be redefined, so i64 + i64 always means the same thing, where == is only built in for what the language makes
    if (isEquality && isBuiltinOrdered(params[0])) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of '==' to be for a type of your own, please define it for one, since it's built in for '" + params[0]->toString() + "'", name);
        return;
    }
    if (!isEquality && isBuiltinOperator(op, params)) {
        std::string types;
        for (size_t i = 0; i < params.size(); i++) types += (i ? "' and '" : "'") + params[i]->toString();
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of '" + op.spelling + "' to be for types it doesn't already work on, please define it for a type of your own, since it's built in for " + types + "'", name);
        return;
    }
    for (Symbol* earlier : operators[op.spelling]) {
        auto& taken = static_cast<FunctionSemaType*>(earlier->type)->params;
        bool isSame = taken.size() == params.size() && std::equal(params.begin(), params.end(), taken.begin(), [&](SemaType* a, SemaType* b) { return a == unview(b); });
        if (!isSame) continue;
        engine.printError(codes::operatorTwice, "cherimoya requires '" + op.spelling + "' to be defined once for the same types, please remove this definition or change its inputs", name, {{"'" + op.spelling + "' is defined for them here", earlier->span}});
        return;
    }
    Symbol* symbol = makeSymbol(op.spelling, SymbolKind::Function, type, {false}, name);
    symbol->function = &fn;
    fn.decl = symbol;
    if (isGenericOne) {
        isEquality ? genericEqualities.push_back(symbol) : genericOperators[op.spelling].push_back(symbol);
        return;
    }
    operators[op.spelling].push_back(symbol);
    if (isEquality) equalities[params[0]] = symbol;
}

// whether an operator is built in for these operand types, which its built-in check takes without reporting anything
inline bool Sema::isBuiltinOperator(const OpInfo& op, const std::vector<SemaType*>& params) {
    if (op.category == OpCategory::Extra) return false;
    size_t errors = engine.muted([&] {
        if (params.size() == 1) unaryType(op, params[0], Span{0, 0});
        else binaryType(op, params[0], Span{0, 0}, params[1], Span{0, 0});
    });
    return errors == 0;
}

// the definition of an operator that takes these operand types, exactly or as they flow into its inputs, or null where none does
inline Symbol* Sema::findOperator(const OpInfo& op, const std::vector<Expr*>& operands) {
    auto found = operators.find(op.spelling);
    Symbol* flowing = nullptr;
    Symbol* hidden = nullptr;
    for (Expr* operand : operands) {
        if (operand->type == nullptr || isPoisoned(operand->type)) return nullptr;
    }
    for (Symbol* candidate : found == operators.end() ? std::vector<Symbol*>{} : found->second) {
        auto& params = static_cast<FunctionSemaType*>(candidate->type)->params;
        if (params.size() != operands.size()) continue;
        bool isExact = true;
        bool isFlowing = true;
        for (size_t i = 0; i < params.size(); i++) {
            SemaType* type = operands[i]->type;
            isExact = isExact && unview(params[i]) == type;
            isFlowing = isFlowing && isCompatible(unview(params[i]), type);
        }
        // one another module defines comes with its types when that module exports it, and == always does, since it's what those types' equality is
        if ((isExact || isFlowing) && op.spelling != "==" && !isExported(candidate)) {
            hidden = candidate;
            continue;
        }
        if (isExact) return candidate;
        if (isFlowing && flowing == nullptr) flowing = candidate;
    }
    if (hidden && flowing == nullptr) {
        engine.printError(codes::notExported, "cherimoya requires '" + op.spelling + "' to be exported by '" + moduleName(hidden->module) + "' to use it on '" + operands[0]->type->toString() + "' here, please add it to that module's 'export'", Span{operands.front()->span.start, operands.back()->span.end});
        return brokenOperator();
    }
    // == is each type's own, which what it's made of asks for too
    if (flowing || op.spelling == "==") return flowing;
    return findDerived(op, operands);
}

// checks a use of an operator's definition as a call of it, made by call and recorded for at, the expression or the compound assignment, with its operands as its arguments, which it borrows or takes over the way any call does, and gives what it yields
inline SemaType* Sema::callOperator(const void* at, Expr& call, Span spelled, Symbol& definition, const std::vector<Expr*>& operands) {
    if (&definition == broken) return context.semaError;
    uses.push_back({spelled, &definition, false});
    operatorCalls[at] = &definition;
    callsFunction(&definition);
    auto& signature = static_cast<FunctionSemaType&>(*definition.type);
    std::vector<Argument> args;
    std::vector<std::optional<size_t>> slots;
    for (size_t i = 0; i < operands.size(); i++) {
        args.push_back({std::nullopt, operands[i], operands[i]->span});
        slots.push_back(i);
        SemaType* param = unview(signature.params[i]);
        if (!isCompatible(param, operands[i]->type, operands[i])) mismatch(param, operands[i]->type, operands[i]->span);
    }
    passArguments(call, definition, signature, args, slots);
    return unview(signature.returns);
}

// reports an extra operator used on types nothing defines it for, with the definition it needs
inline SemaType* Sema::undefinedOperator(const OpInfo& op, SemaType* lhs, SemaType* rhs, Span span) {
    std::string definition = "let (a :: " + lhs->toString() + ", b :: " + rhs->toString() + ") -> " + op.spelling + " -> (r :: " + lhs->toString() + ") { ... }";
    engine.printError(codes::operatorUndefined, "cherimoya requires '" + op.spelling + "' to be defined for '" + lhs->toString() + "' and '" + rhs->toString() + "' to use it, please define it, like '" + definition + "'", span);
    return context.semaError;
}
