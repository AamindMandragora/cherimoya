#pragma once

#include "core.hpp"

// declares the prelude's lang items, the declarations it has that the compiler knows by name, in lang, the scope around the program's, so a program's own names shadow them: they're parsed from the prelude's source, and their symbols and uses kept apart from the program's
inline void Sema::declareLang(Scope& lang) {
    static const std::unordered_set<std::string_view> items{"Order", "Equatable", "PartiallyOrdered", "Ordered",
        "Addable", "Subtractable", "Multipliable", "Divisible", "Remaindable", "BitAndable", "BitOrable", "BitXorable", "LeftShiftable", "RightShiftable",
        "Negatable", "BitInvertible", "Invertible",
        "Arithmetic", "Numeric", "Bitwise", "Sized", "Default", "Printable", "IntExpressible", "FloatExpressible", "ErrorExpressible", "String", "Scannable",
        "Integer", "Int", "IntU", "IntW", "IntUW", "Float", "FloatN", "Floating", "Char"};
    langEngine.muted([&] {
        langSource.loadString(std::string(preludeSource));
        langTokens = Lexer(langEngine).lex();
        for (auto& stmt : Parser(langTokens, langEngine).parseProgram()) {
            TypeDecl* decl = typeDeclOf(stmt.get());
            if (decl && items.count(decl->name.text)) langProgram.push_back(std::move(stmt));
        }
    });
    std::vector<Use> programUses;
    std::swap(symbols, langStore);
    std::swap(uses, programUses);
    Scope* outer = scope;
    scope = &lang;
    hoistTypes(langProgram);
    scope = outer;
    std::swap(symbols, langStore);
    std::swap(uses, programUses);
    for (Symbol& symbol : langStore) langSymbols.insert(&symbol);
    orderType = asNamed(lang.lookupType("Order"));
    defaultProtocol = asNamed(lang.lookupType("Default"));
    showProtocol = asNamed(lang.lookupType("Printable"));
    for (const char* name : {"Integer", "Int", "IntU", "IntW", "IntUW", "Float", "FloatN", "Floating", "Char"}) {
        NamedSemaType* named = asNamed(lang.lookupType(name));
        numberProtocols[named] = {named, 0};
    }
    intExpressible = asNamed(lang.lookupType("IntExpressible"));
    floatExpressible = asNamed(lang.lookupType("FloatExpressible"));
    integerProtocol = asNamed(lang.lookupType("Integer"));
    floatingProtocol = asNamed(lang.lookupType("Floating"));
    stringProtocol = asNamed(lang.lookupType("String"));
    scanProtocol = asNamed(lang.lookupType("Scannable"));
    lengthProtocol = asNamed(lang.lookupType("IntU"));
    partialOrder = context.maybeType(orderType, context.semaVoid);
}

// declares a cmp a program writes, which orders the type it compares in place of the order derived from what it's made of: it takes two values of one type and yields an Order, for a type whose order isn't built in, once for each, or a partialCmp, which orders it only partly, yielding a Maybe[Order], and gives back the signature of one that doesn't take two values of one type, which is a function like any other
inline FunctionSemaType* Sema::declareCmp(FnDecl& fn, const void* statements) {
    Span name = tokSpan(fn.name);
    std::string spelled(fn.name.text);
    bool isPartial = spelled == "partialCmp";
    bool isGenericOne = !fn.generics.empty();
    FunctionSemaType* type = isGenericOne ? genericSignature(fn, statements) : signatureOf(fn);
    if (type == nullptr) return nullptr;
    std::vector<SemaType*> params;
    for (SemaType* param : type->params) params.push_back(unview(param));
    if (std::any_of(params.begin(), params.end(), [&](SemaType* param) { return isPoisoned(param); }) || isPoisoned(type->returns)) return nullptr;
    if (params.size() != 2 || params[0] != params[1]) return type;
    if (unview(type->returns) != (isPartial ? static_cast<SemaType*>(partialOrderType()) : orderType)) {
        if (isPartial) engine.printError(codes::partialCmpShape, "cherimoya requires a partialCmp to take two values of one type and yield a Maybe[Order], please write it like 'let (a :: T, b :: T) -> partialCmp -> (o :: Maybe[Order]) { ... }'", name);
        else engine.printError(codes::cmpShape, "cherimoya requires a cmp to take two values of one type and yield an Order, please write it like 'let (a :: T, b :: T) -> cmp -> (o :: Order) { ... }'", name);
        return nullptr;
    }
    SemaType* ordered = params[0];
    if (isBuiltinOrdered(ordered) || asFloat(ordered)) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of '" + spelled + "' to be for types it doesn't already work on, please define it for a type of your own, since it's built in for '" + ordered->toString() + "'", name);
        return nullptr;
    }
    auto& table = isPartial ? partialCmps : cmps;
    if (auto found = table.find(ordered); found != table.end()) {
        engine.printError(codes::operatorTwice, "cherimoya requires '" + spelled + "' to be defined once for the same types, please remove this definition or change its inputs", name, {{"'" + spelled + "' is defined for them here", found->second->span}});
        return nullptr;
    }
    Symbol* symbol = makeSymbol(fn.name.text, SymbolKind::Function, type, {false}, name);
    symbol->function = &fn;
    fn.decl = symbol;
    if (isGenericOne) (isPartial ? genericPartialCmps : genericCmps).push_back(symbol);
    else table[ordered] = symbol;
    return nullptr;
}

// whether a type's order is built in: an integer, a float, a character, a fool, a tool, a bool, or an address
inline bool Sema::isBuiltinOrdered(SemaType* type) {
    return asNamed(type) == nullptr && (isNumeric(type) || isCharacter(type) || type == context.semaFool || type == context.semaTool || type == context.semaBool || asAddress(type));
}

// what in a type has no order, or null when it's ordered: the cmp written for it, or the order of what it's made of, where every number has one, a float that can be NaN by the total order that puts NaN first, and what holds an address or a function has none, and what has only a partialCmp is ordered only partly, which is enough when isPartial
inline SemaType* Sema::unorderedPart(SemaType* type, bool isPartial) {
    findComparisons(type);
    SemaType* found = nullptr;
    std::unordered_set<SemaType*> seen;
    std::function<void(SemaType*)> visit = [&](SemaType* at) {
        if (found || !seen.insert(at).second || cmpOf(at)) return;
        // a range is ordered only partly, by whether one's elements all come before the other's
        if (partialCmpOf(at) || asRange(at)) {
            if (!isPartial) found = at;
            return;
        }
        if (asFloat(at) || isBuiltinOrdered(at)) return;
        if (NamedSemaType* named = asNamed(at)) {
            if (named->base) visit(named->base);
            else found = at;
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
        if (HandleSemaType* heap = asHeapArray(at)) return visit(heap->element);
        found = at;
    };
    visit(type);
    return found;
}

// reports a type compared by, '<', 'partialCmp', or 'cmp', that has no order, where a type ordered only partly, by a partialCmp, is enough for all but cmp
inline bool Sema::requireOrdered(SemaType* type, const std::string& by, Span span, bool isPartial) {
    if (isPoisoned(type)) return false;
    SemaType* unordered = unorderedPart(type, isPartial);
    if (!unordered) return true;
    std::string name = type->toString();
    // a type parameter is ordered by a bound, which says it is
    if (structural(unordered)->kind == SemaTypeKind::Param) {
        std::string param = unordered->toString();
        std::string held = unordered == type ? "" : ", since it holds a '" + param + "'";
        std::string partly = isPartial ? ", or '[" + param + " :: PartiallyOrdered]' if only some of its values compare" : "";
        engine.printError(codes::unordered, "cherimoya requires '" + name + "' to be ordered to compare it with " + by + ", please bound '" + param + "', like '[" + param + " :: Ordered]'" + partly + held, span);
        return false;
    }
    std::string cmp = "let (a :: " + name + ", b :: " + name + ") -> cmp -> (o :: Order) { ... }";
    bool isRange = asRange(unordered) != nullptr;
    bool isPartly = isRange || partialCmpOf(unordered) != nullptr;
    std::string partly = isRange ? "a range is ordered only partly, by whether one's elements all come before the other's, so two of them may not compare" : "its partialCmp orders it only partly, so two of them may not compare";
    std::string why = isRange ? "which is ordered only partly, by whether one's elements all come before the other's" : isPartly ? "whose partialCmp orders it only partly, so two of them may not compare" : "which has no order";
    std::string held = unordered == type ? (isPartly ? partly : "a '" + name + "' has no order") : "it holds a '" + unordered->toString() + "', " + why;
    engine.printError(codes::unordered, "cherimoya requires '" + name + "' to be ordered to compare it with " + by + ", please write a cmp for it" + (isPartial ? ", or a partialCmp if only some of its values compare" : "") + ", like '" + cmp + "', since " + held, span);
    return false;
}

// checks a call of Ordered's cmp, cmp(a, b), on two values of one ordered type, which calls the cmp written for it, or the one built in or derived from what it's made of, and gives an Order, or of PartiallyOrdered's partialCmp, which gives a Maybe[Order], None for two values that don't compare
inline SemaType* Sema::checkCmp(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span, bool isPartial) {
    std::string name = isPartial ? "partialCmp" : "cmp";
    bool isNamed = std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); });
    if (args.size() != 2 || isNamed) {
        for (auto& arg : args) checkExpr(*arg.value);
        if (isNamed) engine.printError(codes::argumentCount, "cherimoya requires " + name + "'s values to be unnamed, please write '" + name + "(a, b)'", span);
        else countMismatch(name, 2, "", args.size(), span, {});
        return context.semaError;
    }
    Expr& lhs = *args[0].value;
    Expr& rhs = *args[1].value;
    // values already checked, deciding whether a call was this one, aren't checked again
    auto [left, right] = lhs.type && rhs.type ? std::make_pair(lhs.type, rhs.type) : checkOperands(lhs, rhs, nullptr);
    if (isPoisoned(left) || isPoisoned(right)) return context.semaError;
    if (left != right) {
        engine.printError(codes::operandsSameType, "cherimoya requires both values " + name + " compares to have the same type, please convert one of them", span, {{"this one is '" + left->toString() + "'", lhs.span}, {"this one is '" + right->toString() + "'", rhs.span}});
        return context.semaError;
    }
    findComparisons(left);
    orderCalls[&call] = {left, {&lhs, &rhs}, isPartial};
    // a partialCmp of a type with a cmp but none written for it is Some of its cmp, which codegen asks
    if (Symbol* written = isPartial ? partialCmpOf(left) : cmpOf(left)) return callOperator(&call, call, callee.span, *written, {&lhs, &rhs});
    if (!requireOrdered(left, name, span, isPartial)) return context.semaError;
    return isPartial ? static_cast<SemaType*>(partialOrderType()) : orderType;
}
