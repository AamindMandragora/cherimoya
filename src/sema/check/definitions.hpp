#pragma once

#include "core.hpp"

// checks a type definition once the functions around it are declared: a refinement's predicate, or a product's invariant, with its own name for the value, and a product's field defaults against their fields
inline void Sema::checkTypeDecl(TypeDecl& decl) {
    NamedSemaType* named = decl.named;
    if (named == nullptr || isPoisoned(named->base)) return;
    if (!named->isGeneric()) return checkDefinition(decl);
    // a generic type's is checked once over its parameters, which it names and which follow their bounds, and each copy checks its own
    size_t before = engine.errorCount();
    withTypeParams(named, [&] { checkDefinition(decl); });
    if (engine.errorCount() > before) failedTypes.insert(named);
}

// checks the predicates and defaults of every copy of a generic type declared in these statements, with the type parameters naming what the copy was given, which reports nothing, since its generic was checked for every type, but a literal a copy's type doesn't hold, and says whether it checked any
inline bool Sema::checkTypeCopies(const void* statements) {
    bool isAny = false;
    for (size_t i = 0; i < pendingChecks.size();) {
        TypeDecl* decl = pendingChecks[i];
        NamedSemaType* copy = decl->named;
        NamedSemaType* generic = copy->origin;
        if (typeDeclaredIn[generic] != statements) {
            i++;
            continue;
        }
        pendingChecks.erase(pendingChecks.begin() + i);
        i = 0;
        isAny = true;
        if (failedTypes.count(generic) || isPoisoned(copy->base)) continue;
        auto& params = typeParams[generic];
        auto asked = typeAskedAt.find(copy);
        Span at = asked == typeAskedAt.end() ? tokSpan(generic->decl->name) : asked->second;
        bool isHeld = true;
        for (size_t k = 0; k < params.size() && isHeld; k++) {
            if (params[k]->kind != SymbolKind::Type) continue;
            SemaType* type = copy->args[k].type;
            for (auto& need : needsOf(params[k]->type)) {
                if (holdsLiteral(type, need)) continue;
                engine.printError(codes::genericLiteral, "cherimoya requires " + need.text + " to fit in '" + type->toString() + "' to make a '" + copy->toString() + "', please use a wider type, since '" + generic->name + "' uses it", at, {{"this is a '" + std::string(params[k]->name) + "', which is '" + type->toString() + "' here", need.span}});
                isHeld = false;
                break;
            }
        }
        if (!isHeld) continue;
        size_t marks[] = {uses.size(), expectations.size(), calls.size(), bodies.size(), inferred.size(), steps.size(), labels.size(), tests.size()};
        copying++;
        size_t errors = engine.muted([&] {
            inScope(decl->span, [&] {
                for (size_t k = 0; k < params.size(); k++) {
                    bool isType = params[k]->kind == SymbolKind::Type;
                    Symbol* named = makeSymbol(params[k]->name, params[k]->kind, isType ? copy->args[k].type : params[k]->type, {false}, params[k]->span);
                    named->owner = params[k]->owner;
                    if (isType) {
                        scope->insertType(named);
                        continue;
                    }
                    scope->insert(named);
                    scope->insertConstant(named->name, copy->args[k].value);
                    constants[named] = copyValues[named] = copy->args[k].value;
                }
                checkDefinition(*decl);
            });
        });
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
            engine.printError(codes::genericCopy, "cherimoya doesn't support using '" + generic->name + "' this way yet, which its check let through but its copy '" + copy->toString() + "' doesn't", at);
            failedTypes.insert(generic);
        }
    }
    return isAny;
}

// checks a definition's predicate, with its own name for the value, and its field defaults, as they're written in its tree
inline void Sema::checkDefinition(TypeDecl& decl) {
    NamedSemaType* named = decl.named;
    const Type* rhs = decl.rhs.get();
    if (rhs && rhs->kind == TypeKind::Refined) {
        auto& refined = static_cast<const RefinedType&>(*rhs);
        // the predicate runs wherever a value becomes the type, so it's its own function, which can't read the locals around it
        size_t saved = owner;
        owner = ++functions;
        isCheckingDefinition = true;
        inScope(refined.span, [&] {
            if (refined.binder) {
                named->binder = makeSymbol(refined.binder->text, SymbolKind::Binding, named->base, {false}, tokSpan(*refined.binder));
                scope->insert(named->binder);
            }
            expectBool(*refined.predicate, "a refinement");
        });
        isCheckingDefinition = false;
        owner = saved;
        named->predicate = refined.predicate.get();
        rhs = refined.inner.get();
    }
    if (named->form != NamedForm::Product || rhs == nullptr || rhs->kind != TypeKind::Record) return;
    auto& fields = static_cast<const RecordType&>(*rhs).fields;
    TupleSemaType* record = asTuple(named->base);
    size_t saved = owner;
    owner = ++functions;
    isCheckingDefinition = true;
    for (size_t i = 0; i < fields.size(); i++) {
        if (fields[i].fallback) checkDefault(*fields[i].fallback, record->elements[i]);
    }
    isCheckingDefinition = false;
    owner = saved;
}

// finds the type definition a statement is, or null if it isn't one
inline TypeDecl* Sema::typeDeclOf(Stmt* stmt) {
    if (stmt == nullptr || stmt->kind != StmtKind::Decl) return nullptr;
    auto& decl = *static_cast<DeclStmt&>(*stmt).decl;
    return decl.kind == DeclKind::Type ? &static_cast<TypeDecl&>(decl) : nullptr;
}

// defines the types a list of statements defines: every name first, so definitions can name each other in any order, then what each is made of, where a type that holds itself other than through a handle would be infinitely large, which a cycle of newtypes is too
inline void Sema::hoistTypes(std::vector<std::unique_ptr<Stmt>>& stmts) {
    std::vector<NamedSemaType*> defined;
    for (auto& s : stmts) {
        TypeDecl* decl = typeDeclOf(s.get());
        if (decl == nullptr) continue;
        // a program's own Maybe or Some is the one it means, which hides the prelude's, where the prelude's own declaration is the one built in
        bool isMaybeName = decl->name.text == "Maybe" || decl->name.text == "Some";
        if (isMaybeName && &stmts != &langProgram && !isPrelude) {
            std::string name(decl->name.text);
            engine.printWarning(codes::preludeHidden, "cherimoya never uses the prelude's '" + name + "' where this one is visible, since a name declared here hides it, please rename it if you mean both", tokSpan(decl->name));
        }
        // a protocol's defaults are generics, whose copies are checked at the end of these statements
        if (decl->form == TypeForm::Protocol) {
            declareProtocol(*decl, &stmts);
            continue;
        }
        bool isSum = decl->form == TypeForm::Sum || decl->form == TypeForm::Enum;
        NamedForm form = isSum ? NamedForm::Sum : decl->form == TypeForm::Refinement ? NamedForm::Refinement : decl->form == TypeForm::Product ? NamedForm::Product : NamedForm::Newtype;
        NamedSemaType* named = context.namedType(std::string(decl->name.text), form, decl);
        named->symbol = makeSymbol(decl->name.text, SymbolKind::Type, named, {false}, tokSpan(decl->name));
        scope->insertType(named->symbol);
        decl->named = named;
        defined.push_back(named);
        typeDeclaredIn[named] = &stmts;
        // a value can become one before the definition's own statement, which has to hold the predicate too
        if (decl->rhs && decl->rhs->kind == TypeKind::Refined) named->predicate = static_cast<const RefinedType&>(*decl->rhs).predicate.get();
        // a generic type's arguments are its own parameters, a type for each type parameter and what stands for each comptime integer
        if (!decl->generics.empty()) {
            typeParams[named] = declareParams(decl->generics);
            for (Symbol* param : typeParams[named]) {
                named->args.push_back(param->kind == SymbolKind::Type ? TypeArg{param->type, 0, nullptr} : TypeArg{nullptr, 0, sizeParams[param]});
            }
        }
        if (isSum) declareVariants(*decl, named);
    }
    // what a protocol's or a generic type's parameters are when nothing says, which a bound can leave out
    for (NamedSemaType* named : pendingProtocols) withTypeParams(named, [&] { resolveDefaults(named->decl->generics, typeParams[named]); });
    for (NamedSemaType* named : defined) {
        if (named->isGeneric()) withTypeParams(named, [&] { resolveDefaults(named->decl->generics, typeParams[named]); });
    }
    // what a generic type's parameters are bounded by, before what any of them is made of, which can use it
    for (NamedSemaType* named : defined) {
        if (named->isGeneric()) withTypeParams(named, [&] { resolveBounds(named->decl->generics, typeParams[named]); });
    }
    // what each is made of, where a refinement's predicate, or a product's invariant, is checked with the definition's statement, once the functions it can call are declared
    std::unordered_map<NamedSemaType*, SemaType*> bases;
    for (NamedSemaType* named : defined) {
        auto resolve = [&] {
            if (named->form == NamedForm::Sum) {
                bases[named] = resolveSum(*named->decl, named);
                return;
            }
            const Type* rhs = named->decl->rhs.get();
            if (rhs && rhs->kind == TypeKind::Refined) rhs = static_cast<const RefinedType&>(*rhs).inner.get();
            isDefiningProduct = named->form == NamedForm::Product;
            SemaType* base = rhs ? resolveType(*rhs) : nullptr;
            isDefiningProduct = false;
            bases[named] = base ? base : context.semaError;
        };
        // a generic type's definition names its parameters
        if (!named->isGeneric()) {
            resolve();
            continue;
        }
        definingType = named;
        withTypeParams(named, resolve);
        definingType = nullptr;
    }
    for (NamedSemaType* named : defined) {
        std::unordered_set<SemaType*> seen;
        if (holdsItself(bases[named], named, bases, seen)) {
            std::string name = named->toString();
            engine.printError(codes::typeHoldsItself, "cherimoya requires a type to hold itself only through a handle, please hold it as 'ptr[" + name + "]' or 'arr[" + name + "]', since '" + name + "' would never end", tokSpan(named->decl->name));
            bases[named] = context.semaError;
        }
    }
    for (NamedSemaType* named : defined) named->base = bases[named];
    // copies asked for before their generic's definition was resolved are made of it now, which can ask for more, whose generics are resolved
    while (!pendingTypes.empty()) {
        NamedSemaType* copy = pendingTypes.back();
        pendingTypes.pop_back();
        if (copy->origin->base) resolveCopy(copy);
        else copy->base = context.semaError;
    }
    // a protocol's signatures name the types around it, so they're resolved once those are
    resolveProtocols();
}

// checks whether a type holds a named type in itself, directly or through other definitions in the same list, but not through a handle, whose memory is somewhere else
inline bool Sema::holdsItself(SemaType* type, NamedSemaType* target, std::unordered_map<NamedSemaType*, SemaType*>& bases, std::unordered_set<SemaType*>& seen) {
    if (type == nullptr || !seen.insert(type).second) return type == target;
    if (type == target) return true;
    switch (type->kind) {
        // a copy of a generic type holds what its generic does
        case SemaTypeKind::Named: {
            NamedSemaType* named = static_cast<NamedSemaType*>(type);
            if (named->origin) named = named->origin;
            if (named == target) return true;
            auto found = bases.find(named);
            SemaType* base = found != bases.end() ? found->second : named->base;
            return holdsItself(base, target, bases, seen);
        }
        case SemaTypeKind::Array:
            return holdsItself(static_cast<ArraySemaType*>(type)->element, target, bases, seen);
        case SemaTypeKind::Tuple:
            for (SemaType* element : static_cast<TupleSemaType*>(type)->elements) {
                if (holdsItself(element, target, bases, seen)) return true;
            }
            return false;
        case SemaTypeKind::Sum:
            for (auto& variant : static_cast<SumSemaType*>(type)->variants) {
                for (SemaType* element : variant.elements) {
                    if (holdsItself(element, target, bases, seen)) return true;
                }
            }
            return false;
        default:
            return false;
    }
}

// declares a sum's variants as names in the scope it's defined in, each a value of the sum, where one sum can't name two variants the same, though two sums can share one
inline void Sema::declareVariants(TypeDecl& decl, NamedSemaType* named) {
    std::unordered_set<std::string_view> seen;
    for (auto& variant : decl.variants) {
        if (variant.name.kind == TokenKind::Error) continue;
        if (!seen.insert(variant.name.text).second) {
            std::string name(variant.name.text);
            engine.printError(codes::namesDistinct, "cherimoya requires a sum's variants to have distinct names, please rename this '" + name + "'", tokSpan(variant.name));
            continue;
        }
        Symbol* symbol = makeSymbol(variant.name.text, SymbolKind::Variant, named, {false}, tokSpan(variant.name));
        scope->insertVariant(symbol);
    }
}

// what a sum is made of: each variant's payload, positional, Circle[f64], or named, Rect[w :: f64, h :: f64], which is all one or the other
inline SemaType* Sema::resolveSum(const TypeDecl& decl, NamedSemaType* named) {
    std::vector<SumVariant> variants;
    std::unordered_set<std::string_view> seen;
    bool isWrong = false;
    for (auto& variant : decl.variants) {
        if (variant.name.kind == TokenKind::Error || !seen.insert(variant.name.text).second) {
            isWrong = true;
            continue;
        }
        SumVariant made{std::string(variant.name.text), {}, {}};
        size_t namedCount = std::count_if(variant.names.begin(), variant.names.end(), [](const std::optional<Token>& n) { return n.has_value(); });
        if (namedCount > 0 && namedCount < variant.names.size()) {
            for (size_t i = 0; i < variant.names.size(); i++) {
                if (variant.names[i]) continue;
                engine.printError(codes::packNamesMixed, "cherimoya requires a payload's values to be all named or all unnamed, please name this one, like 'name :: " + textOf(variant.payload[i]->span) + "'", variant.payload[i]->span);
                break;
            }
            isWrong = true;
        }
        std::unordered_set<std::string_view> fields;
        for (size_t i = 0; i < variant.payload.size(); i++) {
            SemaType* element = resolveType(*variant.payload[i]);
            made.elements.push_back(element ? element : context.semaError);
            if (namedCount != variant.names.size() || !variant.names[i]) continue;
            if (!fields.insert(variant.names[i]->text).second) {
                engine.printError(codes::fieldsDistinct, "cherimoya requires a payload's values to have distinct names, please rename this '" + std::string(variant.names[i]->text) + "'", tokSpan(*variant.names[i]));
                isWrong = true;
            }
            made.names.push_back(std::string(variant.names[i]->text));
        }
        if (namedCount != variant.names.size()) made.names.clear();
        variants.push_back(std::move(made));
    }
    if (isWrong) return context.semaError;
    SumSemaType* sum = context.sumType(std::move(variants));
    // each variant's symbol, which its name is declared as in this scope
    for (auto& variant : sum->variants) {
        for (Symbol* symbol : scope->lookupVariants(variant.name)) {
            if (symbol->type == named) variant.symbol = symbol;
        }
    }
    return sum;
}
