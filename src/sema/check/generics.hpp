#pragma once

#include "core.hpp"

// whether a function is a generic's definition, which takes type parameters, rather than one of its copies
inline bool Sema::isGeneric(const FnDecl& fn) const {
    return genericParams.count(&fn) > 0 && copyOf.count(&fn) == 0;
}

// declares a generic function's parameters, and the statements it's declared in
inline void Sema::declareGeneric(FnDecl& fn, const void* statements) {
    genericParams[&fn] = declareParams(fn.generics);
    declaredIn[&fn] = statements;
    genericScopes[&fn] = scope;
}

// declares a generic function's or type's parameters, each a type its body knows nothing about or a comptime integer whose value it doesn't know, where what a parameter can't have yet is reported
inline std::vector<Symbol*> Sema::declareParams(const std::vector<GenericParam>& generics) {
    std::vector<Symbol*> params;
    for (auto& param : generics) {
        // [N :: i64u] is a comptime integer, since its one bound names an integer type
        IntSemaType* integer = nullptr;
        if (param.bounds.size() == 1 && param.bounds[0]->kind == TypeKind::Named) {
            auto& named = static_cast<const NamedType&>(*param.bounds[0]);
            if (named.path.size() == 1 && named.args.empty()) {
                integer = context.intType(named.path[0].text);
            }
        }
        // an immutable value of that type, with what stands for its value in a type like arr[N, T]
        if (integer) {
            Symbol* integerSymbol = makeSymbol(param.name.text, SymbolKind::Binding, integer, {false}, tokSpan(param.name));
            sizeParams[integerSymbol] = context.paramType(param.name.text);
            params.push_back(integerSymbol);
            continue;
        }
        // any other bound is a protocol, resolved once the parameters can be named
        params.push_back(makeSymbol(param.name.text, SymbolKind::Type, context.paramType(param.name.text), {false}, tokSpan(param.name)));
    }
    return params;
}

// the type a definition names, which a type parameter isn't, since it could be any type
inline SemaType* Sema::definedType(std::string_view name) {
    SemaType* type = scope->lookupType(name);
    return asNamed(type) ? type : nullptr;
}

// the brackets of a generic's call with its types written, f[i64](x), or null for any other callee
inline IndexExpr* Sema::writtenTypes(Expr& callee) {
    if (callee.kind != ExprKind::Index) return nullptr;
    auto& index = static_cast<IndexExpr&>(callee);
    if (index.object->kind != ExprKind::Identifier) return nullptr;
    Symbol* found = scope->lookup(static_cast<IdentifierExpr&>(*index.object).name);
    return found && found->kind == SymbolKind::Function && found->function ? &index : nullptr;
}

// the type written between a generic's brackets: a built-in type, a defined type or a type parameter by its name, or null where it's anything else, which is reported
inline SemaType* Sema::typeArgument(Expr& arg, std::string_view generic) {
    if (arg.kind == ExprKind::TypeExpr) return resolveType(*static_cast<TypeExprExpr&>(arg).typeExpr);
    if (arg.kind == ExprKind::Identifier) {
        auto& id = static_cast<IdentifierExpr&>(arg);
        if (Symbol* defined = scope->lookupTypeSymbol(id.name)) {
            uses.push_back({id.span, defined, false});
            return defined->type;
        }
    }
    // a generic type given its own, Box[i64], reads as an index where a value could be
    if (arg.kind == ExprKind::Index && static_cast<IndexExpr&>(arg).object->kind == ExprKind::Identifier) {
        auto& index = static_cast<IndexExpr&>(arg);
        auto& id = static_cast<IdentifierExpr&>(*index.object);
        Symbol* defined = scope->lookupTypeSymbol(id.name);
        NamedSemaType* named = defined ? asNamed(defined->type) : nullptr;
        if (named && named->isGeneric() && named->form != NamedForm::Protocol) {
            uses.push_back({id.span, defined, false});
            auto& params = typeParams[named];
            if (index.args.size() > params.size() || index.args.size() < requiredCount(params)) {
                engine.printError(codes::typeArgumentCount, "cherimoya requires '" + named->toString() + "' to be given its parameters, please write them, like '" + named->toString() + "'", arg.span);
                return nullptr;
            }
            std::vector<TypeArg> args;
            for (size_t i = 0; i < params.size(); i++) {
                if (i >= index.args.size()) {
                    Given given = givenFor(named, args);
                    if (!giveDefault(params[i], given)) return nullptr;
                    if (params[i]->kind == SymbolKind::Type) args.push_back({given.types[params[i]->type], 0, nullptr});
                    else args.push_back({nullptr, given.sizes[sizeParams[params[i]]].value, given.sizes[sizeParams[params[i]]].param});
                } else if (params[i]->kind == SymbolKind::Type) {
                    SemaType* type = typeArgument(*index.args[i], id.name);
                    if (type == nullptr || isPoisoned(type)) return nullptr;
                    args.push_back({type, 0, nullptr});
                } else {
                    // a comptime integer of the generic around it is itself, and anything else a value
                    Symbol* size = index.args[i]->kind == ExprKind::Identifier ? scope->lookup(static_cast<IdentifierExpr&>(*index.args[i]).name) : nullptr;
                    if (auto found = sizeParams.find(size); size && found != sizeParams.end() && !copyValues.count(size)) {
                        uses.push_back({index.args[i]->span, size, false});
                        args.push_back({nullptr, 0, found->second});
                        continue;
                    }
                    auto value = comptimeValue(*index.args[i], *params[i], id.name);
                    if (!value) return nullptr;
                    args.push_back({nullptr, *value, nullptr});
                }
            }
            if (!requireTypeBounds(named, args, arg.span)) return nullptr;
            return typeCopy(named, args);
        }
    }
    engine.printError(codes::typeArgument, "cherimoya expected a type between the brackets of '" + std::string(generic) + "[...]', got '" + textOf(arg.span) + "' instead", arg.span);
    return nullptr;
}

// what a pack's element is expected to be, its type with what's been learned in place of the parameters, or nothing while it still holds one that hasn't
inline SemaType* Sema::inferredWant(SemaType* type, Inferring* infer) {
    if (infer == nullptr) return type;
    SemaType* known = substitute(type, infer->bound);
    return holdsParam(known, &infer->params) ? nullptr : known;
}

// what stands for each of a generic type's parameters
inline std::unordered_set<const SemaType*> Sema::paramsOf(NamedSemaType* generic) {
    std::unordered_set<const SemaType*> params;
    for (Symbol* param : typeParams[generic]) params.insert(param->kind == SymbolKind::Type ? param->type : sizeParams[param]);
    return params;
}

// the copy of a generic type what's been learned asks for, or the error type where a parameter is still unknown, which is reported with how to say it, where made is the value being made, like 'Nil'
inline SemaType* Sema::copyFrom(NamedSemaType* generic, const Given& learned, const std::string& made, Span span) {
    Given bound = learned;
    std::vector<TypeArg> args;
    std::string example = generic->name + "[";
    auto& params = typeParams[generic];
    for (size_t i = 0; i < params.size(); i++) example += (i ? ", " : "") + std::string(params[i]->kind == SymbolKind::Type ? "i64" : "3");
    example += "]";
    for (Symbol* param : params) {
        bool isKnown = param->kind == SymbolKind::Type ? bound.types.count(param->type) > 0 : bound.sizes.count(sizeParams[param]) > 0;
        if (!isKnown) giveDefault(param, bound);
        if (param->kind == SymbolKind::Type) {
            if (auto found = bound.types.find(param->type); found != bound.types.end()) {
                args.push_back({found->second, 0, nullptr});
                continue;
            }
        } else if (auto found = bound.sizes.find(sizeParams[param]); found != bound.sizes.end()) {
            args.push_back({nullptr, found->second.value, found->second.param});
            continue;
        }
        engine.printError(codes::typeArgumentKnown, "cherimoya requires '" + std::string(param->name) + "' to be known to make '" + made + "', please say which '" + generic->toString() + "' it is, like '(" + (made.find(" <- ") == std::string::npos ? made : "(" + made + ")") + " :: " + example + ")', since nothing it holds or is expected to be says what it is", span);
        return context.semaError;
    }
    if (!requireTypeBounds(generic, args, span)) return context.semaError;
    return typeCopy(generic, args);
}

// a comptime integer as it's written, as its type reads it, so a signed one can be below 0, or the parameter it is
inline std::string Sema::sizeText(const Symbol& param, Size size) {
    if (size.param) return size.param->toString();
    return static_cast<IntSemaType*>(param.type)->isSigned ? std::to_string(static_cast<int64_t>(size.value)) : std::to_string(size.value);
}

// what a copy of a generic type gives each of its parameters
inline Sema::Given Sema::givenFor(NamedSemaType* generic, const std::vector<TypeArg>& args) {
    Given given;
    auto& params = typeParams[generic];
    for (size_t i = 0; i < params.size() && i < args.size(); i++) {
        if (params[i]->kind == SymbolKind::Type) given.types[params[i]->type] = args[i].type;
        else given.sizes[sizeParams[params[i]]] = Size{args[i].value, args[i].size};
    }
    return given;
}

// the copy of a generic type given these arguments, which is the generic itself when they're its own parameters, and is made once, before what it's made of, so a type that holds itself finds its copy already there
inline NamedSemaType* Sema::typeCopy(NamedSemaType* generic, const std::vector<TypeArg>& args) {
    if (args == generic->args) return generic;
    auto key = std::make_pair(generic, args);
    if (auto found = typeCopies.find(key); found != typeCopies.end()) return found->second;
    auto& params = typeParams[generic];
    std::string name = generic->name + "[";
    for (size_t i = 0; i < args.size(); i++) name += (i ? ", " : "") + (args[i].type ? args[i].type->toString() : sizeText(*params[i], Size{args[i].value, args[i].size}));
    NamedSemaType* copy = context.namedType(name + "]", generic->form, generic->decl);
    copy->origin = generic;
    copy->args = args;
    copy->symbol = generic->symbol;
    typeCopies.emplace(key, copy);
    if (askingSpan) typeAskedAt[copy] = *askingSpan;
    if (generic->base) resolveCopy(copy);
    else pendingTypes.push_back(copy);
    return copy;
}

// what a copy of a generic type is made of, its generic's definition with what it was given in place of its parameters, where types that hold each other with ever bigger arguments would never end
inline void Sema::resolveCopy(NamedSemaType* copy) {
    if (copyDepth >= 64) {
        if (!isCopyTooDeep) unsupported(codes::genericTypes, "generic types that hold each other with other arguments", tokSpan(copy->decl->name));
        isCopyTooDeep = true;
        copy->base = context.semaError;
        return;
    }
    copyDepth++;
    copy->base = substitute(copy->origin->base, givenFor(copy->origin, copy->args));
    copyDepth--;
    // a copy with its types known has a predicate and field defaults of its own, checked as those types, and one still over a generic's parameters has the generic's
    const TypeDecl& decl = *copy->origin->decl;
    copy->predicate = copy->origin->predicate;
    const Type* rhs = decl.rhs.get();
    if (rhs == nullptr || holdsParam(copy)) return;
    bool isHeld = rhs->kind == TypeKind::Refined;
    if (isHeld) rhs = static_cast<const RefinedType&>(*rhs).inner.get();
    if (rhs->kind == TypeKind::Record) {
        for (auto& field : static_cast<const RecordType&>(*rhs).fields) isHeld = isHeld || field.fallback != nullptr;
    }
    if (!isHeld) return;
    std::unique_ptr<TypeDecl> tree;
    engine.muted([&] { tree = Parser(*decl.tokens, engine).reparse(decl); });
    tree->named = copy;
    copy->decl = tree.get();
    if (tree->rhs && tree->rhs->kind == TypeKind::Refined) copy->predicate = static_cast<const RefinedType&>(*tree->rhs).predicate.get();
    pendingChecks.push_back(tree.get());
    typeTrees.push_back(std::move(tree));
}

// what's written for a generic's parameter, between its brackets or as its default, where a type parameter takes a type, and a comptime integer a value the program knows when it compiles, or inside another generic, its own comptime integer, or nothing where it's reported
inline std::optional<TypeArg> Sema::resolveTypeArg(const GenericArg& arg, const Symbol& param, const std::string& name) {
    Span span = arg.type ? arg.type->span : arg.value->span;
    if (param.kind == SymbolKind::Type) {
        if (!arg.type) {
            engine.printError(codes::typeArgument, "cherimoya expected a type for '" + std::string(param.name) + "' between the brackets of '" + name + "[...]', got '" + textOf(span) + "' instead", span);
            return std::nullopt;
        }
        SemaType* type = resolveType(*arg.type);
        if (type == nullptr || isPoisoned(type)) return std::nullopt;
        return TypeArg{type, 0, nullptr};
    }
    // a bare name is read as a type, so a comptime integer or a constant written by name is found here
    if (arg.type) {
        const NamedType* bare = arg.type->kind == TypeKind::Named ? &static_cast<const NamedType&>(*arg.type) : nullptr;
        Symbol* symbol = bare && bare->path.size() == 1 && bare->args.empty() ? scope->lookup(bare->path[0].text) : nullptr;
        if (auto found = sizeParams.find(symbol); symbol && found != sizeParams.end()) {
            uses.push_back({span, symbol, false});
            if (symbol->type != param.type) {
                mismatch(param.type, symbol->type, span);
                return std::nullopt;
            }
            return TypeArg{nullptr, 0, found->second};
        }
        // a constant is known before its symbol is, since constants are hoisted for signatures like this one
        if (auto value = bare ? scope->lookupConstant(bare->path[0].text) : std::nullopt) {
            if (symbol) uses.push_back({span, symbol, false});
            return TypeArg{nullptr, *value, nullptr};
        }
        engine.printError(codes::typeArgument, "cherimoya expected a value for '" + std::string(param.name) + "' between the brackets of '" + name + "[...]', got the type '" + textOf(span) + "' instead", span);
        return std::nullopt;
    }
    auto value = comptimeValue(*arg.value, param, name);
    if (!value) return std::nullopt;
    return TypeArg{nullptr, *value, nullptr};
}

// resolves what each of a generic's parameters is when nothing says, [A, B <- A], in a scope that names them, where one can only use the parameters before it
inline void Sema::resolveDefaults(const std::vector<GenericParam>& generics, const std::vector<Symbol*>& params) {
    for (size_t i = 0; i < generics.size() && i < params.size(); i++) {
        if (!generics[i].fallback) continue;
        auto& written = *generics[i].fallback;
        auto fallback = resolveTypeArg(written, *params[i], std::string(params[i]->name) + " <- ");
        if (!fallback) continue;
        // itself and what comes after it aren't known yet when it's used
        std::unordered_set<const SemaType*> later;
        for (size_t k = i; k < params.size(); k++) later.insert(params[k]->kind == SymbolKind::Type ? params[k]->type : sizeParams[params[k]]);
        if ((fallback->type && holdsParam(fallback->type, &later)) || (fallback->size && later.count(fallback->size))) {
            Span span = written.type ? written.type->span : written.value->span;
            engine.printError(codes::typeArgument, "cherimoya expected the default of '" + std::string(params[i]->name) + "' to use only the parameters before it, got '" + textOf(span) + "' instead", span);
            continue;
        }
        paramDefaults[params[i]] = *fallback;
    }
}

// gives a parameter nothing else decided its default, over what the ones before it are, or says it has none
inline bool Sema::giveDefault(Symbol* param, Given& given) {
    auto found = paramDefaults.find(param);
    if (found == paramDefaults.end()) return false;
    const TypeArg& fallback = found->second;
    if (param->kind == SymbolKind::Type) {
        given.types[param->type] = substitute(fallback.type, given);
        return true;
    }
    Size size{fallback.value, fallback.size};
    if (auto known = given.sizes.find(fallback.size); fallback.size && known != given.sizes.end()) size = known->second;
    given.sizes[sizeParams[param]] = size;
    return true;
}

// how many of a generic's parameters have to be written in its brackets, all up to the last with no default
inline size_t Sema::requiredCount(const std::vector<Symbol*>& params) {
    size_t required = params.size();
    while (required > 0 && paramDefaults.count(params[required - 1])) required--;
    return required;
}

// the copy a generic type's name and brackets ask for, Box[i64], where the parameters left out are their defaults
inline SemaType* Sema::resolveTypeCopy(NamedSemaType* generic, const NamedType& named) {
    auto& params = typeParams[generic];
    std::string name(named.path[0].text);
    // the example gives a type for each type parameter and a number for each comptime integer
    if (named.args.size() > params.size() || named.args.size() < requiredCount(params)) {
        std::string example = name + "[";
        for (size_t i = 0; i < params.size(); i++) example += (i ? ", " : "") + std::string(params[i]->kind == SymbolKind::Type ? "i64" : "3");
        engine.printError(codes::typeArgumentCount, "cherimoya requires '" + generic->toString() + "' to be given its parameters, please write them, like '" + example + "]'", named.span);
        return context.semaError;
    }
    std::vector<TypeArg> args;
    for (size_t i = 0; i < named.args.size(); i++) {
        auto arg = resolveTypeArg(named.args[i], *params[i], name);
        if (!arg) return context.semaError;
        args.push_back(*arg);
    }
    for (size_t i = args.size(); i < params.size(); i++) {
        Given given = givenFor(generic, args);
        if (!giveDefault(params[i], given)) return context.semaError;
        if (params[i]->kind == SymbolKind::Type) args.push_back({given.types[params[i]->type], 0, nullptr});
        else args.push_back({nullptr, given.sizes[sizeParams[params[i]]].value, given.sizes[sizeParams[params[i]]].param});
    }
    // inside its own definition, a generic type only names itself with its own parameters, List[T] in List[T], since List[arr[T]] would make each copy need a bigger one
    if (generic == definingType && args != generic->args) {
        unsupported(codes::genericTypes, "a generic type holding itself with other arguments", named.span);
        return context.semaError;
    }
    // each type given to a bounded parameter follows what it's bounded by
    if (!requireTypeBounds(generic, args, named.span)) return context.semaError;
    askingSpan = named.span;
    SemaType* copy = typeCopy(generic, args);
    askingSpan.reset();
    return copy;
}

// the value written between a generic's brackets for a comptime integer, checked as its parameter's type, so a literal that doesn't fit is reported the way it is anywhere, and folded, where a negative one is kept as its type's bits, the way the copy's constant holds it, or nothing where it's reported
inline std::optional<uint64_t> Sema::comptimeValue(Expr& arg, const Symbol& param, std::string_view generic) {
    std::string name(param.name);
    // a type where a value goes, zeros[i64, i64], is reported as one, rather than as a value it isn't
    bool isType = arg.kind == ExprKind::TypeExpr || (arg.kind == ExprKind::Identifier && scope->lookupTypeSymbol(static_cast<IdentifierExpr&>(arg).name) && !scope->lookup(static_cast<IdentifierExpr&>(arg).name));
    if (isType) {
        engine.printError(codes::typeArgument, "cherimoya expected a value for '" + name + "' between the brackets of '" + std::string(generic) + "[...]', got the type '" + textOf(arg.span) + "' instead", arg.span);
        return std::nullopt;
    }
    SemaType* type = checkExpr(arg, param.type);
    if (isPoisoned(type)) return std::nullopt;
    if (!isCompatible(param.type, type, &arg)) {
        mismatch(param.type, type, arg.span);
        return std::nullopt;
    }
    bool isNegated = arg.kind == ExprKind::Unary && static_cast<UnaryExpr&>(arg).op.kind == TokenKind::Minus;
    auto value = fold(isNegated ? *static_cast<UnaryExpr&>(arg).operand : arg);
    if (!value) {
        engine.printError(codes::comptimeKnown, "cherimoya requires '" + name + "' to be known when the program compiles, please write an integer literal or an immutable binding of one, like '" + std::string(generic) + "[3]'", arg.span);
        return std::nullopt;
    }
    return isNegated ? uint64_t(0) - *value : *value;
}

// a type with the types a generic was given in place of its parameters
inline SemaType* Sema::substitute(SemaType* type, const Given& given) {
    if (type == nullptr || given.empty()) return type;
    switch (type->kind) {
        case SemaTypeKind::Param: {
            auto found = given.types.find(type);
            return found == given.types.end() ? type : found->second;
        }
        // an array sized by a comptime integer takes the size it was given, which is a number, or inside another generic, that generic's own parameter
        case SemaTypeKind::Array: {
            auto& array = static_cast<ArraySemaType&>(*type);
            SemaType* element = substitute(array.element, given);
            if (!array.sizeParam) return context.arrayType(element, array.size);
            auto found = given.sizes.find(array.sizeParam);
            if (found == given.sizes.end()) return context.sizedArrayType(element, array.sizeParam);
            return found->second.param ? context.sizedArrayType(element, found->second.param) : context.arrayType(element, found->second.value);
        }
        case SemaTypeKind::Handle: {
            auto& handle = static_cast<HandleSemaType&>(*type);
            return context.handleType(handle.handle, substitute(handle.element, given));
        }
        case SemaTypeKind::View:
            return context.viewType(substitute(static_cast<ViewSemaType&>(*type).viewed, given));
        case SemaTypeKind::Address:
            return context.addressType(substitute(static_cast<AddressSemaType&>(*type).named, given));
        case SemaTypeKind::Range:
            return context.rangeType(substitute(static_cast<RangeSemaType&>(*type).element, given));
        case SemaTypeKind::Tuple: {
            auto& tuple = static_cast<TupleSemaType&>(*type);
            std::vector<SemaType*> elements;
            for (SemaType* element : tuple.elements) elements.push_back(substitute(element, given));
            return tuple.names.empty() ? context.tupleType(elements) : context.recordType(elements, tuple.names);
        }
        // a generic sum's definition holds its parameters in its variants, and its copies hold what they were given
        case SemaTypeKind::Sum: {
            auto& sum = static_cast<SumSemaType&>(*type);
            if (sum.isMaybe()) return context.maybeType(substitute(sum.some, given), substitute(sum.none, given));
            if (!holdsParam(type)) return type;
            std::vector<SumVariant> variants = sum.variants;
            for (auto& variant : variants) {
                for (SemaType*& element : variant.elements) element = substitute(element, given);
                // a variant given only nothing holds nothing, Full in Box[[]], as Some does in Maybe[[], E]
                bool isNothing = !variant.elements.empty() && std::all_of(variant.elements.begin(), variant.elements.end(), [&](SemaType* element) { return element == context.semaVoid; });
                if (!isNothing) continue;
                variant.elements.clear();
                variant.names.clear();
                variant.isEmptied = true;
            }
            return context.sumType(std::move(variants));
        }
        // a generic type, or a copy of one inside another generic, is the copy given what its arguments become
        case SemaTypeKind::Named: {
            auto& named = static_cast<NamedSemaType&>(*type);
            if (named.form == NamedForm::Some) return context.someType(substitute(named.base, given));
            if (named.args.empty()) return type;
            std::vector<TypeArg> args;
            for (const TypeArg& arg : named.args) {
                auto found = arg.size ? given.sizes.find(arg.size) : given.sizes.end();
                if (arg.type) args.push_back({substitute(arg.type, given), 0, nullptr});
                else if (found != given.sizes.end()) args.push_back({nullptr, found->second.value, found->second.param});
                else args.push_back(arg);
            }
            return typeCopy(named.origin ? named.origin : &named, args);
        }
        case SemaTypeKind::Function: {
            auto& fn = static_cast<FunctionSemaType&>(*type);
            std::vector<SemaType*> signature;
            for (SemaType* param : fn.params) signature.push_back(substitute(param, given));
            signature.push_back(substitute(fn.returns, given));
            return context.functionType(signature);
        }
        default:
            return type;
    }
}

// whether a type holds a type parameter anywhere in it, so it isn't known until a generic's copy is, or one of only these, when they're given
inline bool Sema::holdsParam(SemaType* type, const std::unordered_set<const SemaType*>* only) {
    if (type == nullptr) return false;
    switch (type->kind) {
        case SemaTypeKind::Param:
            return only == nullptr || only->count(type) > 0;
        case SemaTypeKind::Array:
            return isSizeParam(static_cast<ArraySemaType&>(*type).sizeParam, only) || holdsParam(static_cast<ArraySemaType&>(*type).element, only);
        case SemaTypeKind::Handle:
            return holdsParam(static_cast<HandleSemaType&>(*type).element, only);
        case SemaTypeKind::View:
            return holdsParam(static_cast<ViewSemaType&>(*type).viewed, only);
        case SemaTypeKind::Address:
            return holdsParam(static_cast<AddressSemaType&>(*type).named, only);
        case SemaTypeKind::Range:
            return holdsParam(static_cast<RangeSemaType&>(*type).element, only);
        case SemaTypeKind::Tuple: {
            auto& elements = static_cast<TupleSemaType&>(*type).elements;
            return std::any_of(elements.begin(), elements.end(), [&](SemaType* element) { return holdsParam(element, only); });
        }
        case SemaTypeKind::Sum: {
            auto& sum = static_cast<SumSemaType&>(*type);
            if (sum.isMaybe()) return holdsParam(sum.some, only) || holdsParam(sum.none, only);
            for (auto& variant : sum.variants) {
                if (std::any_of(variant.elements.begin(), variant.elements.end(), [&](SemaType* element) { return holdsParam(element, only); })) return true;
            }
            return false;
        }
        // a generic type holds its own parameters, and a copy holds them where what it was given does
        case SemaTypeKind::Named: {
            auto& named = static_cast<NamedSemaType&>(*type);
            if (named.form == NamedForm::Some) return holdsParam(named.base, only);
            return std::any_of(named.args.begin(), named.args.end(), [&](const TypeArg& arg) { return isSizeParam(arg.size, only) || holdsParam(arg.type, only); });
        }
        case SemaTypeKind::Function: {
            auto& fn = static_cast<FunctionSemaType&>(*type);
            return holdsParam(fn.returns, only) || std::any_of(fn.params.begin(), fn.params.end(), [&](SemaType* param) { return holdsParam(param, only); });
        }
        default:
            return false;
    }
}

// whether what stands for a comptime integer is one of those asked about, or any when nothing is
inline bool Sema::isSizeParam(const ParamSemaType* size, const std::unordered_set<const SemaType*>* only) {
    return size && (only == nullptr || only->count(size) > 0);
}

// whether a type could be an input's type holding parameters, part by part, where a parameter fits anything, so an argument that doesn't fit can't be what decides it
inline bool Sema::fits(SemaType* param, SemaType* actual) {
    param = unview(param);
    actual = unview(actual);
    if (asParam(param) || isPoisoned(actual)) return true;
    if (asMaybe(param) && !asNamed(param)) return true;
    if (ArraySemaType* array = asArray(param)) {
        ArraySemaType* given = asArray(actual);
        return given && (array->sizeParam || given->sizeParam || array->size == given->size) && fits(array->element, given->element);
    }
    if (HandleSemaType* handle = asHandle(param)) {
        if (HandleSemaType* given = asHandle(actual)) return given->handle == handle->handle && fits(handle->element, given->element);
        ArraySemaType* array = asArray(actual);
        return array && handle->handle == HandleKind::Array && fits(handle->element, array->element);
    }
    if (TupleSemaType* tuple = asTuple(param)) {
        TupleSemaType* given = asTuple(actual);
        if (given == nullptr || given->elements.size() != tuple->elements.size()) return asArray(actual) && asArray(actual)->size == tuple->elements.size();
        for (size_t i = 0; i < tuple->elements.size(); i++) {
            if (!fits(tuple->elements[i], given->elements[i])) return false;
        }
        return true;
    }
    if (RangeSemaType* range = asRange(param)) return asRange(actual) && fits(range->element, asRange(actual)->element);
    // a copy of a generic type holding parameters only fits a copy of the same generic, whose arguments fit
    if (NamedSemaType* named = asNamed(param); named && named->form != NamedForm::Some && holdsParam(param)) {
        NamedSemaType* given = asNamed(actual);
        if (given == nullptr || originOf(given) != originOf(named) || given->args.size() != named->args.size()) return false;
        for (size_t i = 0; i < named->args.size(); i++) {
            if (named->args[i].type && !fits(named->args[i].type, given->args[i].type)) return false;
        }
        return true;
    }
    return true;
}

// the generic type a copy comes from, or the type itself when it isn't a copy
inline NamedSemaType* Sema::originOf(NamedSemaType* named) {
    return named->origin ? named->origin : named;
}

// works out the type parameters an input's type holds from the type of what it's given, matching them part by part, where the first type a parameter meets is its, and what doesn't fit is reported once the call is checked against them
inline void Sema::unify(SemaType* param, SemaType* actual, Given& bound) {
    if (param == nullptr || actual == nullptr || isPoisoned(actual) || actual == context.semaNever) return;
    param = unview(param);
    actual = unview(actual);
    if (asParam(param)) {
        bound.types.emplace(param, actual);
        return;
    }
    // a value flows into a Maybe of it, and a Some is the value it holds
    if (SumSemaType* maybe = asMaybe(param); maybe && !asNamed(param)) {
        if (SumSemaType* given = asMaybe(actual); given && !asNamed(actual)) {
            unify(maybe->some, given->some, bound);
            unify(maybe->none, given->none, bound);
            return;
        }
        NamedSemaType* some = asNamed(actual);
        return unify(maybe->some, some && some->form == NamedForm::Some ? some->base : actual, bound);
    }
    if (asNamed(param) || asNamed(actual)) {
        NamedSemaType* p = asNamed(param);
        NamedSemaType* a = asNamed(actual);
        // a value flows into a refinement of what it is
        if (p && p->form == NamedForm::Refinement && p->base && (a == nullptr || originOf(a) != originOf(p))) return unify(p->base, actual, bound);
        // and a refinement into its base
        if (p == nullptr && a->form == NamedForm::Refinement && a->base) return unify(param, a->base, bound);
        if (p && a && p->form == NamedForm::Some && a->form == NamedForm::Some) unify(p->base, a->base, bound);
        // two copies of one generic type match argument by argument, Box[T] against Box[i64]
        if (p && a && !p->args.empty() && originOf(p) == originOf(a) && p->args.size() == a->args.size()) {
            for (size_t i = 0; i < p->args.size(); i++) {
                if (p->args[i].type) unify(p->args[i].type, a->args[i].type, bound);
                else if (p->args[i].size) bound.sizes.emplace(p->args[i].size, Size{a->args[i].value, a->args[i].size});
            }
        }
        return;
    }
    switch (param->kind) {
        case SemaTypeKind::Array: {
            auto* paramArray = asArray(param);
            auto* actualArray = asArray(actual);
            if (actualArray) {
                if (paramArray->sizeParam) {
                    Size size = actualArray->sizeParam ? Size{0, actualArray->sizeParam} : Size{actualArray->size, nullptr};
                    bound.sizes.emplace(paramArray->sizeParam, size);
                }
                unify(paramArray->element, actualArray->element, bound);
            }
            break;
        }
        case SemaTypeKind::Handle: {
            auto& handle = static_cast<HandleSemaType&>(*param);
            // a fixed array is lent to an input that borrows an arr[T]
            if (HandleSemaType* given = asHandle(actual); given && given->handle == handle.handle) unify(handle.element, given->element, bound);
            else if (ArraySemaType* array = asArray(actual); array && handle.handle == HandleKind::Array) unify(handle.element, array->element, bound);
            break;
        }
        case SemaTypeKind::Address:
            if (actual->kind == SemaTypeKind::Address) unify(static_cast<AddressSemaType&>(*param).named, static_cast<AddressSemaType&>(*actual).named, bound);
            break;
        case SemaTypeKind::Range:
            if (RangeSemaType* given = asRange(actual)) unify(static_cast<RangeSemaType&>(*param).element, given->element, bound);
            break;
        case SemaTypeKind::Tuple: {
            auto& elements = static_cast<TupleSemaType&>(*param).elements;
            if (TupleSemaType* given = asTuple(actual); given && given->elements.size() == elements.size()) {
                for (size_t i = 0; i < elements.size(); i++) unify(elements[i], given->elements[i], bound);
            } else if (ArraySemaType* array = asArray(actual); array && array->size == elements.size()) {
                for (SemaType* element : elements) unify(element, array->element, bound);
            }
            break;
        }
        case SemaTypeKind::Function:
            if (actual->kind == SemaTypeKind::Function) {
                auto& fn = static_cast<FunctionSemaType&>(*param);
                auto& given = static_cast<FunctionSemaType&>(*actual);
                if (given.params.size() != fn.params.size()) break;
                for (size_t i = 0; i < fn.params.size(); i++) unify(fn.params[i], given.params[i], bound);
                unify(fn.returns, given.returns, bound);
            }
            break;
        default:
            break;
    }
}

// the signature a generic's call has once its types are worked out: those written between its brackets, then those its arguments give, checked in order so one whose input is already known is checked against it, where what's written right there goes after the type the value is expected to be, a type nothing decides is reported, and a call with every type known calls the generic's copy for them
inline FunctionSemaType* Sema::specialize(IdentifierExpr& name, IndexExpr* written, Symbol& generic, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots, SemaType* expected, Span span, size_t errorsBefore) {
    const FnDecl& fn = *generic.function;
    auto& params = genericParams[&fn];
    Given bound;
    if (written) {
        auto& given = written->args;
        if (given.size() > params.size()) {
            std::string many = params.size() == 1 ? "1 type" : std::to_string(params.size()) + " types";
            Span extra{given[params.size() - 1]->span.end, given.back()->span.end};
            if (params.empty()) extra = written->args.front()->span;
            engine.printError(codes::typeArgumentCount, "cherimoya requires '" + std::string(name.name) + "' to be given at most " + many + ", please remove '" + textOf(Span{given[params.size()]->span.start, given.back()->span.end}) + "'", Span{given[params.size()]->span.start, given.back()->span.end}, {}, {{"Remove the extra types", {{extra, ""}}}});
            return nullptr;
        }
        for (size_t i = 0; i < given.size(); i++) {
            // a comptime integer takes a value, and a type parameter a type
            if (params[i]->kind != SymbolKind::Type) {
                auto value = comptimeValue(*given[i], *params[i], name.name);
                if (!value) return nullptr;
                bound.sizes[sizeParams[params[i]]] = Size{*value, nullptr};
                continue;
            }
            SemaType* type = typeArgument(*given[i], name.name);
            if (type == nullptr) return nullptr;
            given[i]->type = type;
            bound.types[params[i]->type] = type;
        }
    }
    // a type that's written is never changed
    std::unordered_set<const SemaType*> fixed;
    for (auto& [param, type] : bound.types) fixed.insert(param);
    // a value written right there takes its type from where it goes, so the other arguments decide first, then the type the call's value is expected to be, then literals and packs, which have a type of their own when nothing decides, and last variants, which don't, and an argument that's already wrong decides nothing, so a type it leaves unknown isn't reported again
    bool isPoisonedArg = false;
    auto tier = [&](const Expr& e) {
        if (isVariantName(e)) return 2;
        return isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::Range || e.kind == ExprKind::StringLiteral ? 1 : 0;
    };
    for (int each : {0, 1, 2}) {
        if (each == 1 && expected && !isPoisoned(expected)) {
            auto before = bound.types;
            unify(substitute(unview(signature.returns), bound), expected, bound);
            for (auto& [param, type] : bound.types) {
                if (!before.count(param)) fixed.insert(param);
            }
        }
        for (size_t i = 0; i < args.size(); i++) {
            // an argument already checked, which choosing between overloads does, decides first like any other
            bool isChecked = args[i].value->type != nullptr;
            if (!slots[i] || (isChecked && each != 0) || (!isChecked && tier(*args[i].value) != each)) continue;
            SemaType* input = substitute(unview(signature.params[*slots[i]]), bound);
            if (!holdsParam(input)) continue;
            SemaType* actual = isChecked ? args[i].value->type : checkExpr(*args[i].value);
            isPoisonedArg = isPoisonedArg || isPoisoned(actual);
            unify(input, actual, bound);
        }
    }
    // each parameter's type or value, where one nothing decides is reported with an example that writes them all
    auto isKnown = [&](Symbol* param) { return param->kind == SymbolKind::Type ? bound.types.count(param->type) > 0 : bound.sizes.count(sizeParams[param]) > 0; };
    std::vector<std::pair<SemaType*, uint64_t>> given;
    bool isInGeneric = false;
    // what the bounds say comes next, the R of [A :: Addable[B, R]] being what adding a B to an A gives, and then the defaults
    if (!chooseNumbers(fn, params, signature, args, slots, fixed, bound, span)) return nullptr;
    solveBounds(params, bound);
    for (Symbol* param : params) {
        if (!isKnown(param) && giveDefault(param, bound)) solveBounds(params, bound);
        if (!isKnown(param)) {
            if (isPoisonedArg || engine.errorCount() > errorsBefore) return nullptr;
            // an argument that couldn't say what it is, since it doesn't fit its input at all, like a bool given to an arr[N, T], is the mistake
            for (size_t i = 0; i < args.size(); i++) {
                if (!slots[i] || !args[i].value->type) continue;
                SemaType* input = substitute(unview(signature.params[*slots[i]]), bound);
                if (!holdsParam(input) || fits(input, args[i].value->type)) continue;
                mismatch(input, args[i].value->type, args[i].value->span);
                return nullptr;
            }
            if (param->kind == SymbolKind::Type && requireUndecided(params, param, bound, span)) return nullptr;
            std::string example = std::string(name.name) + "[";
            for (size_t i = 0; i < params.size(); i++) {
                std::string shown = params[i]->kind == SymbolKind::Type ? "i64" : "1";
                if (isKnown(params[i])) shown = params[i]->kind == SymbolKind::Type ? bound.types[params[i]->type]->toString() : sizeText(*params[i], bound.sizes[sizeParams[params[i]]]);
                example += (i ? ", " : "") + shown;
            }
            example += "](" + std::string(args.empty() ? "" : "...") + ")";
            engine.printError(codes::typeArgumentKnown, "cherimoya requires '" + std::string(param->name) + "' to be known to call '" + std::string(name.name) + "', please write it, like '" + example + "', since nothing given to it or expected of it says what it is", name.span);
            return nullptr;
        }
        if (param->kind != SymbolKind::Type) {
            Size size = bound.sizes[sizeParams[param]];
            isInGeneric = isInGeneric || size.param != nullptr;
            given.push_back({nullptr, size.value});
            continue;
        }
        SemaType* type = bound.types[param->type];
        if (isPoisoned(type)) return nullptr;
        isInGeneric = isInGeneric || holdsParam(type);
        given.push_back({type, 0});
    }
    // each type given to a bounded parameter follows what it's bounded by, which a parameter of the generic calling it does by its own bounds
    if (!requireBounds(params, bound, std::string(name.name), span)) return nullptr;
    // inside a generic, a call given one of its parameters is checked against them, and each of its copies calls a copy, and a scan for literals makes none
    if (isInGeneric || scanning > 0) return static_cast<FunctionSemaType*>(substitute(&signature, bound));
    Symbol* copy = instantiate(generic, given, span);
    name.decl = copy;
    return static_cast<FunctionSemaType*>(copy->type);
}

// the copy of a generic for some types, made the first time it's asked for, which is the generic parsed again from its tokens and checked at the end of the statements the generic is declared in, with its type parameters naming the types, and named for them, like 'first[i64]'
inline Symbol* Sema::instantiate(Symbol& generic, const std::vector<std::pair<SemaType*, uint64_t>>& given, Span at) {
    const FnDecl& fn = *generic.function;
    auto& params = genericParams[&fn];
    auto key = std::make_pair(&fn, given);
    if (auto found = instances.find(key); found != instances.end()) {
        callsFunction(found->second);
        return found->second;
    }
    std::unique_ptr<FnDecl> copy;
    engine.muted([&] { copy = Parser(*fn.tokens, engine).reparse(fn); });
    std::string name = std::string(fn.name.text) + "[";
    Given bound;
    for (size_t i = 0; i < params.size(); i++) {
        bool isType = params[i]->kind == SymbolKind::Type;
        if (isType) bound.types[params[i]->type] = given[i].first;
        else bound.sizes[sizeParams[params[i]]] = Size{given[i].second, nullptr};
        name += (i ? ", " : "") + (isType ? given[i].first->toString() : sizeText(*params[i], Size{given[i].second, nullptr}));
    }
    copyNames.push_back(name + "]");
    // the copy's inputs are passed as their types are, so a T that's an i64 is passed as one, rather than lent the way an owning T is
    auto& signature = static_cast<FunctionSemaType&>(*generic.type);
    std::vector<SemaType*> passed;
    for (size_t i = 0; i < signature.params.size(); i++) passed.push_back(passedAs(fn.inputs[i], substitute(unview(signature.params[i]), bound)));
    passed.push_back(substitute(signature.returns, bound));
    Symbol* symbol = makeSymbol(copyNames.back(), SymbolKind::Function, context.functionType(passed), {false}, generic.span);
    // a copy is never named in the source, so only its generic is a use
    uses.pop_back();
    symbol->function = copy.get();
    copy->decl = symbol;
    auto& named = genericParams[copy.get()];
    // a type parameter names the type it was given, and a comptime integer is an immutable value of its type that's a constant
    for (size_t i = 0; i < params.size(); i++) {
        bool isType = params[i]->kind == SymbolKind::Type;
        named.push_back(makeSymbol(params[i]->name, params[i]->kind, isType ? given[i].first : params[i]->type, {false}, params[i]->span));
        uses.pop_back();
        // it belongs where the generic's own parameter does, not to whichever function asked for the copy
        named.back()->owner = params[i]->owner;
        if (!isType) copyValues[named.back()] = given[i].second;
    }
    copyOf[copy.get()] = &fn;
    copies[&fn].push_back(copy.get());
    askedAt[copy.get()] = at;
    // what its types have is found where it's asked for, and where a copy asking for it was
    auto& from = askedFrom[copy.get()] = witnesses;
    if (std::find(from.begin(), from.end(), currentModule) == from.end()) from.push_back(currentModule);
    pending.push_back(copy.get());
    instances.emplace(key, symbol);
    callsFunction(symbol);
    copyTrees.push_back(std::move(copy));
    return symbol;
}

// checks every copy asked for of a generic declared in these statements, which can ask for more, where a copy reports nothing, since its generic was checked for every type, and what the editor learns from it is dropped, since it has the generic's spans, but a copy its check rejects is reported where it was first asked for
inline bool Sema::checkCopies(const void* statements) {
    // a type's copy can ask for a function's, and a function's for a type's
    if (checkTypeCopies(statements)) {
        checkCopies(statements);
        return true;
    }
    bool isAny = false;
    for (size_t i = 0; i < pending.size();) {
        FnDecl* copy = pending[i];
        const FnDecl* generic = copyOf[copy];
        if (declaredIn[generic] != statements) {
            i++;
            continue;
        }
        pending.erase(pending.begin() + i);
        i = 0;
        isAny = true;
        if (failed.count(generic)) continue;
        size_t marks[] = {uses.size(), expectations.size(), calls.size(), bodies.size(), inferred.size(), steps.size(), labels.size(), tests.size()};
        copying++;
        auto outside = std::exchange(witnesses, askedFrom[copy]);
        size_t errors = engine.muted([&] { checkFn(*copy); });
        witnesses = std::move(outside);
        copying--;
        uses.resize(marks[0]);
        expectations.resize(marks[1]);
        calls.resize(marks[2]);
        bodies.resize(marks[3]);
        inferred.resize(marks[4]);
        steps.resize(marks[5]);
        labels.resize(marks[6]);
        tests.resize(marks[7]);
        if (errors > 0) {
            std::string name(copy->decl->name);
            engine.printError(codes::genericCopy, "cherimoya doesn't support calling '" + std::string(generic->name.text) + "' this way yet, which its check let through but its copy '" + name + "' doesn't", askedAt[copy]);
            failed.insert(generic);
        }
    }
    if (isAny) checkCopies(statements);
    return isAny;
}
