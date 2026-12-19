#pragma once

#include "core.hpp"

// declares a protocol, the signatures that every type following it has a function for, over its type parameters, the first of which is the type that follows it, where the signatures wait until the types around it are declared
inline void Sema::declareProtocol(TypeDecl& decl, const void* statements) {
    std::string name(decl.name.text);
    if (decl.generics.empty()) {
        engine.printError(codes::protocolImplementer, "cherimoya requires a protocol to take the type that follows it as its first type parameter, please write 'type " + name + "[T] <- [...];'", tokSpan(decl.name));
        return;
    }
    NamedSemaType* named = context.namedType(name, NamedForm::Protocol, &decl);
    named->symbol = makeSymbol(decl.name.text, SymbolKind::Type, named, {false}, tokSpan(decl.name));
    scope->insertType(named->symbol);
    decl.named = named;
    typeParams[named] = declareParams(decl.generics);
    protocols[named] = {&decl, statements, typeParams[named], {}, {}};
    pendingProtocols.push_back(named);
}

// resolves the signatures of the protocols waiting for the types around them, each over the protocol's own type parameters
inline void Sema::resolveProtocols() {
    auto waiting = std::move(pendingProtocols);
    pendingProtocols.clear();
    // what a protocol requires of its type parameters, Ordered[T :: Equatable & PartiallyOrdered], is resolved before any signature, which can use it
    for (NamedSemaType* named : waiting) {
        withTypeParams(named, [&] {
            Protocol& protocol = protocols[named];
            resolveBounds(protocol.decl->generics, protocol.params);
            // what it bundles is required of the type that follows it
            for (auto& bundled : protocol.decl->bundled) resolveBound(*bundled, protocol.params[0]);
        });
    }
    for (NamedSemaType* named : waiting) {
        Protocol& protocol = protocols[named];
        withTypeParams(named, [&] {
            for (auto& member : protocol.decl->members) {
                if (!member->generics.empty()) unsupported(codes::genericTypes, "a protocol's generic members", tokSpan(member->name));
                protocol.signatures.push_back(signatureOf(*member));
            }
        });
        // each member is a function over the protocol's type parameters, which a default is a generic over
        for (size_t i = 0; i < protocol.decl->members.size(); i++) {
            FnDecl& member = *protocol.decl->members[i];
            Symbol* symbol = makeSymbol(member.name.text, SymbolKind::Function, protocol.signatures[i], {false}, tokSpan(member.name));
            symbol->function = &member;
            member.decl = symbol;
            protocol.members.push_back(symbol);
            if (!member.body) continue;
            genericParams[&member] = protocol.params;
            declaredIn[&member] = protocol.statements;
            defaultOf[&member] = named;
        }
    }
}

// the protocol a bound names, Shape in wit {Circle :: Shape} or [T :: Shape], or null after reporting that it names something else, where form is how the bound is written
inline NamedSemaType* Sema::protocolOf(const Type& bound, const std::string& form) {
    const NamedType* named = bound.kind == TypeKind::Named ? &static_cast<const NamedType&>(bound) : nullptr;
    Symbol* defined = named && named->path.size() == 1 ? scope->lookupTypeSymbol(named->path[0].text) : nullptr;
    NamedSemaType* protocol = defined ? asNamed(defined->type) : nullptr;
    if (protocol && protocol->form == NamedForm::Protocol) {
        uses.push_back({tokSpan(named->path[0]), defined, false});
        // Int[32] is a protocol of its own, which only an i32 follows
        if (numberProtocols.count(protocol) && !named->args.empty()) return widthProtocol(protocol, *named);
        return protocol;
    }
    engine.printError(codes::notProtocol, "cherimoya expected a protocol after '::' in '" + form + "', got '" + textOf(bound.span) + "' instead", bound.span);
    return nullptr;
}

// the protocol's other type parameters, which a bound on type gives in its brackets, wit {arr[i64] :: Holds[i64]}, where the ones left out are their defaults, or false after reporting that it gives the wrong number or something that isn't a type
inline bool Sema::protocolArgs(NamedSemaType* protocol, SemaType* type, const Type& bound, std::vector<SemaType*>& rest) {
    Protocol& info = protocols[protocol];
    // a width in a number protocol's brackets is already part of it
    if (numberProtocols.count(protocol)) return true;
    auto& args = static_cast<const NamedType&>(bound).args;
    size_t required = std::max<size_t>(requiredCount(info.params), 1) - 1;
    if (args.size() + 1 > info.params.size() || args.size() < required) {
        std::string count = std::to_string(info.params.size() - 1);
        if (required + 1 < info.params.size()) count = std::to_string(required) + " to " + count;
        engine.printError(codes::typeArgumentCount, "cherimoya requires '" + std::string(protocol->name) + "' to be given " + count + " type" + (count == "1" ? "" : "s") + " after the one that follows it, got " + std::to_string(args.size()) + " instead", bound.span);
        return false;
    }
    for (auto& arg : args) {
        if (!arg.type) {
            engine.printError(codes::typeArgument, "cherimoya expected a type between the brackets of '" + std::string(protocol->name) + "[...]', got '" + textOf(arg.value->span) + "' instead", arg.value->span);
            return false;
        }
        SemaType* type = resolveType(*arg.type);
        if (type == nullptr || isPoisoned(type)) return false;
        rest.push_back(type);
    }
    Given given;
    given.types[info.params[0]->type] = type;
    for (size_t i = 0; i < rest.size(); i++) given.types[info.params[i + 1]->type] = rest[i];
    while (rest.size() + 1 < info.params.size()) {
        Symbol* param = info.params[rest.size() + 1];
        if (!giveDefault(param, given)) return false;
        rest.push_back(given.types[param->type]);
    }
    return true;
}

// a protocol as a bound on a type names it, Holds[i64], leaving out what its defaults say
inline std::string Sema::boundText(NamedSemaType* protocol, const Given& given) {
    auto& params = protocols[protocol].params;
    size_t count = params.size();
    for (; count > 1; count--) {
        Given before;
        for (size_t i = 0; i + 1 < count; i++) before.types[params[i]->type] = given.types.at(params[i]->type);
        if (!giveDefault(params[count - 1], before) || before.types[params[count - 1]->type] != given.types.at(params[count - 1]->type)) break;
    }
    std::string text(protocol->name);
    for (size_t i = 1; i < count; i++) text += (i == 1 ? "[" : ", ") + given.types.at(params[i]->type)->toString();
    return count > 1 ? text + "]" : text;
}

// resolves one protocol a type parameter is bounded by, and adds it to what it's bounded by
inline void Sema::resolveBound(const Type& written, Symbol* param) {
    NamedSemaType* protocol = protocolOf(written, "[" + std::string(param->name) + " :: Protocol]");
    std::vector<SemaType*> rest;
    if (protocol && protocolArgs(protocol, param->type, written, rest)) paramBounds[param].push_back({protocol, rest, written.span});
}

// resolves what each of a generic's type parameters is bounded by, [T :: Ordered & Equatable], in a scope that names them, where a comptime integer's bound is its type
inline void Sema::resolveBounds(const std::vector<GenericParam>& generics, const std::vector<Symbol*>& params) {
    for (size_t i = 0; i < generics.size() && i < params.size(); i++) {
        if (params[i]->kind != SymbolKind::Type) continue;
        auto& bounds = paramBounds[params[i]];
        bounds.clear();
        for (auto& written : generics[i].bounds) resolveBound(*written, params[i]);
        // what's known to be a number copies, like one, and so does one whose number protocol was given a width that isn't one, which is already reported
        bool isWritten = std::any_of(generics[i].bounds.begin(), generics[i].bounds.end(), [&](auto& written) {
            const NamedType* named = written->kind == TypeKind::Named ? &static_cast<const NamedType&>(*written) : nullptr;
            Symbol* defined = named && named->path.size() == 1 ? scope->lookupTypeSymbol(named->path[0].text) : nullptr;
            return defined && numberProtocols.count(asNamed(defined->type)) > 0;
        });
        if (ParamSemaType* param = asParam(params[i]->type)) param->isNumber = isWritten || !boundedTypes(params[i]).empty();
    }
}

// puts a protocol in force for the types its parameters stand for, the one that follows it first, with what it requires of them in force too, where one already in force for them isn't put again, and a default is called as its protocol's own, a generic over its parameters
inline void Sema::assume(NamedSemaType* named, const std::vector<SemaType*>& types) {
    for (auto& earlier : assumed) {
        if (earlier.protocol == named && earlier.types == types) return;
    }
    Protocol& protocol = protocols[named];
    Given given;
    for (size_t i = 0; i < protocol.params.size() && i < types.size(); i++) {
        if (types[i] != protocol.params[i]->type) given.types[protocol.params[i]->type] = types[i];
    }
    Assumption assumption{named, types, {}, {}, {}};
    for (Symbol* member : protocol.members) {
        if (given.empty()) {
            assumption.members.push_back(member);
            continue;
        }
        if (member->function->body) continue;
        Symbol* copy = makeSymbol(member->name, SymbolKind::Function, substitute(member->type, given), {false}, member->span);
        // it's never written, so it's no use, and it's the prelude's when its member is
        uses.pop_back();
        copy->function = member->function;
        if (langSymbols.count(member)) langSymbols.insert(copy);
        assumption.members.push_back(copy);
    }
    // an operator or an ordering is one the type has, unless it already has one
    for (Symbol* member : assumption.members) {
        const FnDecl& fn = *member->function;
        auto& signature = static_cast<FunctionSemaType&>(*member->type);
        if (fn.name.op) {
            operators[fn.name.op->spelling].push_back(member);
            assumption.added.push_back({fn.name.op->spelling, operators[fn.name.op->spelling].size()});
        } else if ((fn.name.text == "cmp" || fn.name.text == "partialCmp") && !signature.params.empty()) {
            bool isPartial = fn.name.text == "partialCmp";
            auto& table = isPartial ? partialCmps : cmps;
            const SemaType* ordered = unview(signature.params[0]);
            if (table.count(ordered)) continue;
            table[ordered] = member;
            assumption.ordered.push_back({ordered, isPartial});
        }
    }
    assumed.push_back(std::move(assumption));
    for (auto& [required, requiredGiven] : requiredOf(named, given)) {
        std::vector<SemaType*> requiredTypes;
        for (Symbol* param : protocols[required].params) requiredTypes.push_back(requiredGiven.types[param->type]);
        assume(required, requiredTypes);
    }
}

// puts what each of a generic's type parameters is bounded by in force for it
inline void Sema::assumeBounds(const std::vector<Symbol*>& params) {
    for (Symbol* param : params) {
        auto found = paramBounds.find(param);
        if (found == paramBounds.end()) continue;
        for (const Bound& bound : found->second) {
            std::vector<SemaType*> types{param->type};
            types.insert(types.end(), bound.rest.begin(), bound.rest.end());
            assume(bound.protocol, types);
        }
    }
}

// takes the protocols put in force since there were this many out of force, last first, with what they added
inline void Sema::unassume(size_t to) {
    while (assumed.size() > to) {
        auto& last = assumed.back();
        for (auto it = last.added.rbegin(); it != last.added.rend(); ++it) {
            auto& list = operators[it->first];
            list.erase(list.begin() + it->second - 1);
        }
        for (auto& [type, isPartial] : last.ordered) (isPartial ? partialCmps : cmps).erase(type);
        assumed.pop_back();
    }
}

// the protocols a protocol requires of its type parameters, Equatable and PartiallyOrdered for Ordered[T :: Equatable & PartiallyOrdered], each with what its own parameters stand for, given what the protocol's do
inline std::vector<std::pair<NamedSemaType*, Sema::Given>> Sema::requiredOf(NamedSemaType* named, const Given& given) {
    std::vector<std::pair<NamedSemaType*, Given>> required;
    Protocol& protocol = protocols[named];
    for (Symbol* param : protocol.params) {
        auto found = paramBounds.find(param);
        if (found == paramBounds.end()) continue;
        for (const Bound& bound : found->second) {
            Protocol& info = protocols[bound.protocol];
            Given requiredGiven;
            requiredGiven.types[info.params[0]->type] = substitute(param->type, given);
            for (size_t i = 0; i < bound.rest.size() && i + 1 < info.params.size(); i++) requiredGiven.types[info.params[i + 1]->type] = substitute(bound.rest[i], given);
            required.push_back({bound.protocol, requiredGiven});
        }
    }
    return required;
}

// whether a type follows a protocol, with a function for each of its members, and following what the protocol requires of it
inline bool Sema::follows(NamedSemaType* named, const Given& given) {
    if (numberProtocols.count(named)) return followsNumber(named, given.types.at(protocols[named].params[0]->type));
    if (named == stringProtocol && !followsString(given.types.at(protocols[named].params[0]->type))) return false;
    if (!missingMembers(named, given).empty()) return false;
    for (auto& [required, requiredGiven] : requiredOf(named, given)) {
        if (!follows(required, requiredGiven)) return false;
    }
    return true;
}

// checks what a generic type's brackets give its bounded parameters, now, or once everything around it is declared
inline bool Sema::requireTypeBounds(NamedSemaType* generic, const std::vector<TypeArg>& args, Span span) {
    if (!isHoisting) return requireBounds(typeParams[generic], givenFor(generic, args), generic->name, span);
    WaitingBound waiting{generic, args, span, {}};
    for (auto& assumption : assumed) waiting.assumed.push_back({assumption.protocol, assumption.types});
    waitingBounds.push_back(std::move(waiting));
    return true;
}

// checks the bounds that waited for the declarations around them, each with the protocols in force where it was written
inline void Sema::checkWaitingBounds() {
    auto waiting = std::move(waitingBounds);
    waitingBounds.clear();
    for (auto& each : waiting) {
        size_t mark = assumed.size();
        for (auto& [protocol, types] : each.assumed) assume(protocol, types);
        requireTypeBounds(each.generic, each.args, each.span);
        unassume(mark);
    }
}

// reports a type given to a bounded type parameter, by a call of a generic or a generic type's brackets, that doesn't follow what the parameter is bounded by, with where the bound is written
inline bool Sema::requireBounds(const std::vector<Symbol*>& params, const Given& given, const std::string& of, Span span) {
    bool isFine = true;
    for (Symbol* param : params) {
        auto bounds = paramBounds.find(param);
        auto type = given.types.find(param->type);
        if (bounds == paramBounds.end() || type == given.types.end()) continue;
        for (const Bound& bound : bounds->second) {
            Protocol& info = protocols[bound.protocol];
            Given following;
            following.types[info.params[0]->type] = type->second;
            for (size_t i = 0; i < bound.rest.size() && i + 1 < info.params.size(); i++) following.types[info.params[i + 1]->type] = substitute(bound.rest[i], given);
            std::vector<Note> also{{"'" + of + "' requires '" + std::string(param->name) + "' to follow '" + bound.protocol->name + "' here", bound.span}};
            isFine = requireFollows(type->second, bound.protocol, following, span, also) && isFine;
        }
    }
    return isFine;
}

// the functions that could be a type's own for a protocol's member, where first is what the member takes first: the operator's definitions, the cmp written for the type, or the functions by the name, with what the protocols in force give
inline std::vector<Symbol*> Sema::memberCandidates(const FnDecl& member, SemaType* first) {
    if (member.name.op) return operators[member.name.op->spelling];
    std::vector<Symbol*> candidates;
    if (member.name.text == "cmp" || member.name.text == "partialCmp") {
        findComparisons(first);
        auto& table = member.name.text == "cmp" ? cmps : partialCmps;
        if (auto found = table.find(first); found != table.end()) candidates.push_back(found->second);
        return candidates;
    }
    candidates = scope->lookupFunctions(member.name.text);
    for (Symbol* own : witnessed(member.name.text)) candidates.push_back(own);
    for (auto& assumption : assumed) {
        for (Symbol* has : assumption.members) {
            if (!has->function->name.op && has->name == member.name.text) candidates.push_back(has);
        }
    }
    return candidates;
}

// works out the types a generic's bounds decide once the type they're on is known, the R of [A :: Addable[B, R]] from the one function that adds a B to an A, or from what's built in, until nothing more is
inline void Sema::solveBounds(const std::vector<Symbol*>& params, Given& bound) {
    bool isChanged = true;
    while (isChanged) {
        isChanged = false;
        std::unordered_set<const SemaType*> unknown;
        for (Symbol* param : params) {
            if (param->kind == SymbolKind::Type && !bound.types.count(param->type)) unknown.insert(param->type);
        }
        if (unknown.empty()) return;
        for (Symbol* param : params) {
            auto bounds = paramBounds.find(param);
            if (bounds == paramBounds.end() || unknown.count(param->type)) continue;
            for (const Bound& each : bounds->second) {
                Protocol& info = protocols[each.protocol];
                Given given;
                given.types[info.params[0]->type] = bound.types[param->type];
                for (size_t i = 0; i < each.rest.size(); i++) given.types[info.params[i + 1]->type] = substitute(each.rest[i], bound);
                for (size_t m = 0; m < info.signatures.size(); m++) {
                    auto& wanted = static_cast<FunctionSemaType&>(*substitute(info.signatures[m], given));
                    if (!holdsParam(&wanted, &unknown)) continue;
                    const FnDecl& member = *info.decl->members[m];
                    std::vector<Given> found;
                    for (Symbol* candidate : memberCandidates(member, wanted.params.empty() ? nullptr : unview(wanted.params[0]))) {
                        auto& has = static_cast<FunctionSemaType&>(*candidate->type);
                        if (has.params.size() != wanted.params.size() || isGeneric(*candidate->function)) continue;
                        Given tried = bound;
                        bool isSame = true;
                        for (size_t i = 0; i < has.params.size(); i++) {
                            unify(unview(wanted.params[i]), unview(has.params[i]), tried);
                            isSame = isSame && substitute(unview(wanted.params[i]), tried) == unview(has.params[i]);
                        }
                        if (!isSame) continue;
                        unify(unview(wanted.returns), unview(has.returns), tried);
                        found.push_back(tried);
                    }
                    // an operator built in for the types says what it gives
                    bool isOperandsKnown = std::none_of(wanted.params.begin(), wanted.params.end(), [&](SemaType* type) { return holdsParam(type, &unknown); });
                    if (found.empty() && member.name.op && isOperandsKnown) {
                        SemaType* gives = builtinGives(*member.name.op, wanted.params);
                        if (!gives) gives = derivedGives(*member.name.op, wanted.params);
                        if (gives) {
                            found.push_back(bound);
                            unify(unview(wanted.returns), gives, found.back());
                        }
                    }
                    if (found.size() != 1) continue;
                    bound = found[0];
                    isChanged = std::any_of(unknown.begin(), unknown.end(), [&](const SemaType* type) { return bound.types.count(type) > 0; });
                    if (isChanged) break;
                }
                if (isChanged) break;
            }
            if (isChanged) break;
        }
    }
}

// reports an operator used on a type parameter that nothing it's bounded by gives it, with the prelude's protocol for the operator as the bound to write, or says it isn't one
inline bool Sema::requireOperatorBound(const OpInfo& op, const std::vector<SemaType*>& operands, Span span) {
    SemaType* type = operands[0];
    if (structural(type)->kind != SemaTypeKind::Param) return false;
    // a range's length is a type of its own, which nothing can bound, so it's converted to mix with another
    bool isLength = std::any_of(operands.begin(), operands.end(), [&](SemaType* operand) { return measured.count(operand) > 0; });
    if (isLength && operands.size() == 1 && op.spelling == "-") {
        engine.printError(codes::negateUnsigned, "cherimoya requires negation to be on a signed or wrapping integer, please convert the length, like 'i64(" + textOf(span) + ")', since a length is unsigned", span);
        return true;
    }
    if (isLength && operands.size() == 2 && operands[0] != operands[1]) {
        engine.printError(codes::operandsSameType, "cherimoya requires both sides of '" + op.spelling + "' to have the same type, please convert one of them, since one is '" + operands[0]->toString() + "' and the other is '" + operands[1]->toString() + "'", span);
        return true;
    }
    if (isLength) return false;
    for (auto& [named, protocol] : protocols) {
        if (!langSymbols.count(named->symbol) || protocol.members.size() != 1) continue;
        const FnDecl& member = *protocol.members[0]->function;
        if (!member.name.op || member.name.op->spelling != op.spelling || member.inputs.size() != operands.size()) continue;
        Given given;
        for (size_t i = 0; i < operands.size(); i++) given.types[protocol.params[i]->type] = operands[i];
        while (given.types.size() < protocol.params.size()) given.types[protocol.params[given.types.size()]->type] = type;
        std::string bound = boundText(const_cast<NamedSemaType*>(named), given);
        engine.printError(codes::notFollowing, "cherimoya requires '" + type->toString() + "' to follow '" + bound + "' to use '" + op.spelling + "' on it, please bound it, like '[" + type->toString() + " :: " + bound + "]'", span);
        return true;
    }
    return false;
}

// reports the bound that left a type unknown, since the type it's on doesn't follow it whatever the unknown one is, or says none did
inline bool Sema::requireUndecided(const std::vector<Symbol*>& params, Symbol* unknown, const Given& bound, Span span) {
    std::unordered_set<const SemaType*> only{unknown->type};
    for (Symbol* param : params) {
        auto bounds = paramBounds.find(param);
        auto type = bound.types.find(param->type);
        if (bounds == paramBounds.end() || type == bound.types.end()) continue;
        for (const Bound& each : bounds->second) {
            if (std::none_of(each.rest.begin(), each.rest.end(), [&](SemaType* rest) { return holdsParam(rest, &only); })) continue;
            Protocol& info = protocols[each.protocol];
            Given following;
            following.types[info.params[0]->type] = type->second;
            for (size_t i = 0; i < each.rest.size(); i++) following.types[info.params[i + 1]->type] = substitute(each.rest[i], bound);
            if (!requireFollows(type->second, each.protocol, following, span)) return true;
        }
    }
    return false;
}

// what an operator built in for these operand types gives, or null where it isn't, which it never is for a type parameter
inline SemaType* Sema::builtinGives(const OpInfo& op, const std::vector<SemaType*>& params) {
    if (op.category == OpCategory::Extra || params.empty() || params.size() > 2) return nullptr;
    if (std::any_of(params.begin(), params.end(), [&](SemaType* param) { return holdsParam(unview(param)); })) return nullptr;
    SemaType* gives = nullptr;
    size_t errors = engine.muted([&] {
        gives = params.size() == 1 ? unaryType(op, unview(params[0]), Span{0, 0}) : binaryType(op, unview(params[0]), Span{0, 0}, unview(params[1]), Span{0, 0});
    });
    return errors == 0 && gives && !isPoisoned(gives) ? gives : nullptr;
}

// the members of a protocol a type has no function for, given what stands for each of its type parameters, where a function follows a member by having its name and exactly its signature, each input taken the same way
inline std::vector<size_t> Sema::missingMembers(NamedSemaType* named, const Given& given) {
    Protocol& protocol = protocols[named];
    std::vector<size_t> missing;
    for (size_t i = 0; i < protocol.signatures.size(); i++) {
        FnDecl& member = *protocol.decl->members[i];
        auto* wanted = static_cast<FunctionSemaType*>(substitute(protocol.signatures[i], given));
        // a written == or cmp was checked for its shape when it was declared, so it follows a member of that shape however it takes its values
        bool isPartial = member.name.text == "partialCmp";
        bool isShaped = (member.name.op && member.name.op->spelling == "==") || member.name.text == "cmp" || isPartial;
        std::vector<Symbol*> candidates = memberCandidates(member, wanted->params.empty() ? nullptr : unview(wanted->params[0]));
        // a default is followed by every type that follows the rest
        bool isFollowed = member.body != nullptr;
        for (Symbol* candidate : candidates) {
            auto* has = static_cast<FunctionSemaType*>(candidate->type);
            if (!candidate->function || has->params.size() != wanted->params.size() || unview(has->returns) != unview(wanted->returns)) continue;
            // what each input is, what of it can be written, and how it's taken, peek, unscoped, scoped, or borrowed, since how a value is passed depends on whether its type is known to own anything
            auto& inputs = candidate->function->inputs;
            bool isSame = true;
            for (size_t k = 0; k < inputs.size(); k++) {
                isSame = isSame && unview(has->params[k]) == unview(wanted->params[k]) && modeOf(inputs[k].type.get()) == modeOf(member.inputs[k].type.get()) && isTaking(inputs[k]) == isTaking(member.inputs[k])
                    && mutabilityOf(inputs[k].type.get(), unview(has->params[k])) == mutabilityOf(member.inputs[k].type.get(), unview(wanted->params[k]));
            }
            isFollowed = isFollowed || isSame || (isShaped && unview(has->params[0]) == unview(wanted->params[0]));
        }
        // an operator built in for the types, i64 + i64, follows a member that gives what it does
        if (!isFollowed && member.name.op && member.name.op->spelling != "==") {
            SemaType* gives = builtinGives(*member.name.op, wanted->params);
            if (!gives) gives = derivedGives(*member.name.op, wanted->params);
            isFollowed = gives && gives == unview(wanted->returns);
        }
        // every array has Sized's len, and so does a range whose length is an i64u
        if (!isFollowed && member.name.text == "len" && wanted->params.size() == 1 && unview(wanted->returns) == context.intType("i64u")) {
            SemaType* sized = unview(wanted->params[0]);
            RangeSemaType* range = asRange(sized);
            isFollowed = range ? asInt(range->element) && lengthType(range->element) == context.intType("i64u") : hasMethod(sized, "len");
        }
        // a default is built in or derived for every type that has one
        if (!isFollowed && member.name.text == "default" && wanted->params.empty()) isFollowed = hasDefault(wanted->returns);
        // == is built in or derived for every value, a type parameter's whatever it stands for, and a function's by its code and what it captures
        if (!isFollowed && member.name.op && member.name.op->spelling == "==" && wanted->params.size() == 2 && unview(wanted->returns) == context.semaBool && unview(wanted->params[0]) == unview(wanted->params[1])) {
            isFollowed = structural(unview(wanted->params[0])) != context.semaVoid;
        }
        // cmp is built in or derived for every ordered type, and partialCmp for every type ordered even partly
        bool isOrdering = member.name.text == "cmp" || isPartial;
        if (!isFollowed && isOrdering && wanted->params.size() == 2 && unview(wanted->returns) == (isPartial ? static_cast<SemaType*>(partialOrderType()) : orderType) && unview(wanted->params[0]) == unview(wanted->params[1])) {
            isFollowed = unorderedPart(unview(wanted->params[0]), isPartial) == nullptr;
        }
        // every number is made from a literal, a float from either kind, and any other type by the function written for it
        bool isFloatMaker = member.name.text == "fromFloat";
        if (!isFollowed && (isFloatMaker || member.name.text == "fromInt") && wanted->params.size() == 1 && unview(wanted->params[0]) == literalInput(isFloatMaker)) {
            SemaType* made = wanted->returns;
            isFollowed = makerOf(made, isFloatMaker) || asFloat(made) || (!isFloatMaker && asInt(made));
        }
        // input is built in for numbers, characters, and strings
        if (!isFollowed && member.name.text == "input" && wanted->params.size() == 1 && unview(wanted->params[0]) == textType() && readOf(wanted->returns)) isFollowed = isReadable(readOf(wanted->returns));
        // show is built in or derived for every type whose parts can be shown, where the protocol asks for the text it makes
        if (!isFollowed && member.name.text == "output" && wanted->params.size() == 1 && unview(wanted->returns) == textType()) isFollowed = unshownPart(unview(wanted->params[0])) == nullptr;
        if (!isFollowed) missing.push_back(i);
    }
    return missing;
}

// reports a type that doesn't follow a protocol, naming the first member it has no function for, written for it, and every other one, or what the protocol requires of it that it doesn't follow, where a type parameter is told to be bounded
inline bool Sema::requireFollows(SemaType* type, NamedSemaType* named, const Given& given, Span span, std::vector<Note> also) {
    Protocol& protocol = protocols[named];
    std::string name(named->name);
    bool isParam = structural(type)->kind == SemaTypeKind::Param;
    // a number protocol is followed by the built-in types it names, whatever functions another type has
    if (numberProtocols.count(named)) {
        if (followsNumber(named, type)) return true;
        std::string param = type->toString();
        std::string types;
        auto takes = numberTypes(named);
        for (size_t i = 0; i < takes.size(); i++) types += (i == 0 ? "'" : i + 1 == takes.size() ? (takes.size() == 2 ? " and '" : ", and '") : ", '") + takes[i]->toString() + "'";
        std::string fix = isParam ? "please bound it, like '[" + param + " :: " + name + "]'" : "please use one of its types, since only " + types + " follow it";
        if (!isParam && takes.size() == 1) fix = "please use " + types + ", since only it follows it";
        if (!isParam && name == "Floating") fix = "please use a float, since only the built-in ones follow it";
        if (!isParam && name == "Integer") fix = "please use an integer, since only the built-in ones follow it";
        engine.printError(codes::notFollowing, "cherimoya requires '" + param + "' to follow '" + name + "', " + fix, span, also);
        return false;
    }
    // String is followed by the three kinds of string, whatever functions another type has
    if (named == stringProtocol) {
        if (followsString(type)) return true;
        std::string fix = isParam ? "please bound it, like '[" + type->toString() + " :: String]'" : "please use a string, since only 'arr[ascii]', 'arr[i8u]', and 'arr[rune]' follow it, of any length";
        engine.printError(codes::notFollowing, "cherimoya requires '" + type->toString() + "' to follow 'String', " + fix, span, also);
        return false;
    }
    auto missing = missingMembers(named, given);
    if (!missing.empty() && isParam) {
        std::string param = type->toString();
        engine.printError(codes::notFollowing, "cherimoya requires '" + param + "' to follow '" + boundText(named, given) + "', please bound it, like '[" + param + " :: " + boundText(named, given) + "]'", span, also);
        return false;
    }
    if (missing.empty()) {
        // what the protocol requires of its type parameters, followed first
        for (auto& [required, requiredGiven] : requiredOf(named, given)) {
            SemaType* requiredType = requiredGiven.types[protocols[required].params[0]->type];
            std::vector<Note> notes = also;
            notes.push_back({"'" + name + "' requires '" + requiredType->toString() + "' to follow '" + required->name + "'", span});
            if (!requireFollows(requiredType, required, requiredGiven, span, notes)) return false;
        }
        return true;
    }
    // what a literal makes of a built-in type is the compiler's to say, so it can't be given a function for it
    if ((named == intExpressible || named == floatExpressible) && !asNamed(type)) {
        std::string fix = named == floatExpressible ? "a float or a type of your own with a 'fromFloat'" : "a number or a type of your own with a 'fromInt'";
        engine.printError(codes::notFollowing, "cherimoya requires '" + type->toString() + "' to follow '" + name + "', please use " + fix, span, also);
        return false;
    }
    // a member as the type would write it, its type parameters' names replaced by what they stand for
    // the prelude's protocols are written in its source, which a note can't point into, so they point at what was asserted
    bool isLang = protocol.decl->members.empty() || protocol.decl->members[0]->tokens == &langTokens;
    auto writtenFor = [&](size_t i) {
        FnDecl& member = *protocol.decl->members[i];
        Span signature{member.span.start, member.body ? member.body->span.start : member.span.end};
        std::string text = isLang ? std::string(langSource.text().substr(signature.start, signature.length())) : textOf(signature);
        while (!text.empty() && text.back() == ' ') text.pop_back();
        // every name at once, since what one stands for can be another's name
        std::regex word("\\b[A-Za-z_]\\w*\\b");
        std::string written;
        size_t from = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), word), end; it != end; ++it) {
            SemaType* stands = nullptr;
            for (Symbol* param : protocol.params) {
                if (auto found = given.types.find(param->type); param->name == it->str() && found != given.types.end()) stands = found->second;
            }
            written += text.substr(from, it->position() - from) + (stands ? stands->toString() : it->str());
            from = it->position() + it->length();
        }
        text = written + text.substr(from);
        return text + " { ... }";
    };
    auto nameOf = [&](size_t i) {
        FnDecl& member = *protocol.decl->members[i];
        return member.name.op ? member.name.op->spelling : std::string(member.name.text);
    };
    std::vector<Note> notes = also;
    for (size_t k = 1; k < missing.size(); k++) notes.push_back({"'" + name + "' also has '" + nameOf(missing[k]) + "', which it needs too: '" + writtenFor(missing[k]) + "'", isLang ? span : tokSpan(protocol.decl->members[missing[k]]->name)});
    engine.printError(codes::notFollowing, "cherimoya requires '" + type->toString() + "' to follow '" + boundText(named, given) + "', please define '" + nameOf(missing[0]) + "' for it, like '" + writtenFor(missing[0]) + "'", span, notes);
    return false;
}

// checks wit {T :: P};, that a type follows a protocol here, given the protocol's other type parameters in its brackets
inline void Sema::checkWitness(WitStmt& wit) {
    NamedSemaType* protocol = protocolOf(*wit.bound, "wit {T :: Protocol};");
    // the type is written where a value would be, as a name or a type
    SemaType* type = nullptr;
    if (wit.predicate->kind == ExprKind::Identifier) {
        auto& id = static_cast<IdentifierExpr&>(*wit.predicate);
        if (Symbol* defined = scope->lookupTypeSymbol(id.name)) {
            uses.push_back({id.span, defined, false});
            type = defined->type;
        } else {
            type = definedType(id.name);
        }
        if (type == nullptr) {
            engine.printError(codes::notProtocol, "cherimoya expected a type before '::' in 'wit {T :: Protocol};', got '" + std::string(id.name) + "' instead", id.span);
            return;
        }
    } else if (wit.predicate->kind == ExprKind::TypeExpr) {
        type = resolveType(*static_cast<TypeExprExpr&>(*wit.predicate).typeExpr);
    } else if (wit.predicate->kind == ExprKind::Index) {
        type = typeArgument(*wit.predicate, "wit");
    } else {
        engine.printError(codes::notProtocol, "cherimoya expected a type before '::' in 'wit {T :: Protocol};', got '" + textOf(wit.predicate->span) + "' instead", wit.predicate->span);
        return;
    }
    if (protocol == nullptr || type == nullptr || isPoisoned(type)) return;
    // the protocol's first type parameter is the type, and the rest are in its brackets, where a type parameter follows what it's bounded by
    Protocol& info = protocols[protocol];
    std::vector<SemaType*> rest;
    if (!protocolArgs(protocol, type, *wit.bound, rest)) return;
    Given given;
    given.types[info.params[0]->type] = type;
    for (size_t i = 0; i < rest.size(); i++) given.types[info.params[i + 1]->type] = rest[i];
    requireFollows(type, protocol, given, wit.span);
}

// runs body with a protocol's members in force for its own type parameters, so a default can call them on its type, where an operator or a cmp is one the type has
template <typename F>
void Sema::assuming(NamedSemaType* named, F body) {
    size_t mark = assumed.size();
    std::vector<SemaType*> own;
    for (Symbol* param : protocols[named].params) own.push_back(param->type);
    assume(named, own);
    body();
    unassume(mark);
}

// checks a protocol's defaults once, over its type parameters, with its type following it
inline void Sema::checkDefaults(TypeDecl& decl) {
    if (decl.form != TypeForm::Protocol || decl.named == nullptr || !protocols.count(decl.named)) return;
    NamedSemaType* named = decl.named;
    withTypeParams(named, [&] {
        assuming(named, [&] {
            for (auto& member : decl.members) {
                if (member->body) checkFn(*member);
            }
        });
    });
}

// the functions a name calls that protocols give it: the members of the protocols in force, and the defaults of every protocol visible here
inline std::vector<Symbol*> Sema::protocolFunctions(std::string_view name) {
    std::vector<Symbol*> found;
    for (auto& assumption : assumed) {
        for (Symbol* member : assumption.members) {
            bool isFound = std::find(found.begin(), found.end(), member) != found.end();
            if (!member->function->name.op && member->name == name && !isFound) found.push_back(member);
        }
    }
    for (auto& [named, protocol] : protocols) {
        if (scope->lookupTypeSymbol(named->name) != named->symbol) continue;
        for (Symbol* member : protocol.members) {
            bool isFound = std::find(found.begin(), found.end(), member) != found.end();
            if (member->function->body && member->name == name && !isFound) found.push_back(member);
        }
    }
    return found;
}

// what a default's protocol's type parameters stand for in a call of it, by what its arguments are, or nothing when one isn't known
inline std::optional<Sema::Given> Sema::followingGiven(Symbol* candidate, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots) {
    auto& signature = static_cast<FunctionSemaType&>(*candidate->type);
    Given given;
    for (size_t i = 0; i < args.size(); i++) {
        if (!slots[i] || !args[i].value->type || isPoisoned(args[i].value->type)) continue;
        unify(unview(signature.params[*slots[i]]), args[i].value->type, given);
    }
    for (Symbol* param : protocols[defaultOf[candidate->function]].params) {
        if (!given.types.count(param->type)) return std::nullopt;
    }
    return given;
}

// whether a type has a method by a protocol it follows, or by one in force for it, inside a default
inline bool Sema::hasProtocolMethod(SemaType* type, std::string_view name) {
    for (auto& [named, protocol] : protocols) {
        bool isMember = std::any_of(protocol.members.begin(), protocol.members.end(), [&](Symbol* member) { return !member->function->name.op && member->name == name; });
        if (!isMember) continue;
        // one in force for the type gives it its methods, whatever its other type parameters are, and otherwise a protocol with only the one does
        bool isAssumed = std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& a) { return a.protocol == named && !a.types.empty() && a.types[0] == type; });
        if (isAssumed) return true;
        if (scope->lookupTypeSymbol(named->name) != named->symbol || structural(type)->kind == SemaTypeKind::Param) continue;
        Given given;
        given.types[protocol.params[0]->type] = type;
        if (protocol.params.size() == 1) {
            if (follows(const_cast<NamedSemaType*>(named), given)) return true;
            continue;
        }
        // a protocol with other type parameters, Holds[C, E], is followed for what a function by the name taking the type first says they are
        size_t index = 0;
        while (protocol.members[index]->name != name || protocol.members[index]->function->name.op) index++;
        auto& wanted = static_cast<FunctionSemaType&>(*protocol.members[index]->type);
        auto candidates = scope->lookupFunctions(name);
        for (Symbol* own : witnessed(name)) candidates.push_back(own);
        for (Symbol* candidate : candidates) {
            auto& has = static_cast<FunctionSemaType&>(*candidate->type);
            if (has.params.empty() || has.params.size() != wanted.params.size() || unview(has.params[0]) != type) continue;
            Given found = given;
            for (size_t i = 0; i < has.params.size(); i++) unify(unview(wanted.params[i]), unview(has.params[i]), found);
            bool isKnown = std::all_of(protocol.params.begin(), protocol.params.end(), [&](Symbol* param) { return found.types.count(param->type) > 0; });
            if (isKnown && follows(const_cast<NamedSemaType*>(named), found)) return true;
        }
    }
    return false;
}

// checks x.m(y), a method of a protocol x's type follows, as the call m(x, y), or gives null when no protocol gives the type one by that name
inline SemaType* Sema::checkProtocolMethod(Expr& call, Expr& object, const MemberExpr& method, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, SemaType* expected) {
    SemaType* type = object.type ? object.type : checkExpr(object);
    // what's built in, like an array's len, isn't a function's
    if (isPoisoned(type) || hasMethod(unview(type), method.field) || !hasProtocolMethod(unview(type), method.field)) return nullptr;
    madeNames.push_back(std::make_unique<IdentifierExpr>(method.field, memberName(method)));
    auto* name = static_cast<IdentifierExpr*>(madeNames.back().get());
    std::vector<Argument> all{{std::nullopt, &object, object.span}};
    all.insert(all.end(), args.begin(), args.end());
    methodCalls[&call] = name;
    return checkCall(call, *name, all, span, inputs, std::nullopt, false, expected);
}
