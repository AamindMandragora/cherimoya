#pragma once

#include "core.hpp"

// the built-in types a number protocol takes, Int, IntU, IntW, IntUW, Integer, Float, FloatN, Floating, or Char, narrowest first, where one with a width in its brackets takes only the type of that width
inline std::vector<SemaType*> Sema::numberTypes(NamedSemaType* protocol) {
    auto found = numberProtocols.find(protocol);
    if (found == numberProtocols.end()) return {};
    auto& [family, bits] = found->second;
    std::string_view kind = family->name;
    if (kind == "Char") return {context.semaAscii, context.semaRune};
    std::vector<SemaType*> types;
    if (kind == "Float" || kind == "FloatN" || kind == "Floating") {
        for (std::string end : {"", "n"}) {
            if (kind == (end.empty() ? "FloatN" : "Float")) continue;
            if (bits) {
                types.push_back(context.floatType("f" + std::to_string(bits) + end));
                continue;
            }
            for (const char* name : {"f8e4m3", "f8e5m2", "f16", "f16e8m7", "f32", "f64", "f128"}) types.push_back(context.floatType(name + end));
        }
        return types;
    }
    std::vector<std::string> ends{std::string(kind == "IntU" ? "u" : kind == "IntW" ? "w" : kind == "IntUW" ? "uw" : "")};
    if (kind == "Integer") ends = {"", "u", "w", "uw"};
    for (auto& end : ends) {
        for (unsigned width : {8u, 16u, 32u, 64u, 128u}) {
            if (!bits || bits == width) types.push_back(context.intType("i" + std::to_string(width) + end));
        }
    }
    return types;
}

// every number protocol a protocol is or requires of the type that follows it, so a bundle holding Int counts as one
inline void Sema::collectNumbers(NamedSemaType* protocol, std::vector<NamedSemaType*>& found, std::unordered_set<NamedSemaType*>& seen) {
    if (!seen.insert(protocol).second) return;
    if (numberProtocols.count(protocol)) found.push_back(protocol);
    auto& params = protocols[protocol].params;
    if (params.empty()) return;
    auto bounds = paramBounds.find(params[0]);
    if (bounds == paramBounds.end()) return;
    for (const Bound& bound : bounds->second) collectNumbers(bound.protocol, found, seen);
}

// the built-in types every one of these protocols takes
inline std::vector<SemaType*> Sema::typesOfAll(const std::vector<NamedSemaType*>& numbers) {
    if (numbers.empty()) return {};
    auto types = numberTypes(numbers[0]);
    for (NamedSemaType* protocol : numbers) {
        auto also = numberTypes(protocol);
        types.erase(std::remove_if(types.begin(), types.end(), [&](SemaType* type) { return std::find(also.begin(), also.end(), type) == also.end(); }), types.end());
    }
    return types;
}

// the built-in types a generic's type parameter can be, by the number protocols it's bounded by, or none when nothing says it's a number
inline std::vector<SemaType*> Sema::boundedTypes(Symbol* param) {
    std::vector<NamedSemaType*> found;
    std::unordered_set<NamedSemaType*> seen;
    if (auto bounds = paramBounds.find(param); bounds != paramBounds.end()) {
        for (const Bound& bound : bounds->second) collectNumbers(bound.protocol, found, seen);
    }
    return typesOfAll(found);
}

// the built-in types a type parameter can be inside its generic, by the protocols in force for it, or none when nothing says it's a number
inline std::vector<SemaType*> Sema::assumedTypes(SemaType* type) {
    if (asParam(type) == nullptr) return {};
    // a length can be as wide as each type its range's elements can be
    if (auto length = measured.find(type); length != measured.end()) {
        std::vector<SemaType*> lengths;
        for (SemaType* element : assumedTypes(length->second)) {
            SemaType* each = lengthType(element);
            if (std::find(lengths.begin(), lengths.end(), each) == lengths.end()) lengths.push_back(each);
        }
        return lengths;
    }
    std::vector<NamedSemaType*> found;
    for (auto& assumption : assumed) {
        if (!assumption.types.empty() && assumption.types[0] == type && numberProtocols.count(assumption.protocol)) found.push_back(assumption.protocol);
    }
    return typesOfAll(found);
}

// a type that stands for a number's when checking what it converts to and from: the type itself, or for a bounded type parameter, one it can be
inline SemaType* Sema::numberKind(SemaType* type) {
    auto types = assumedTypes(structural(type));
    return types.empty() ? type : types.back();
}

// reports a literal used with a type parameter that nothing says is a number, with the protocol to bound it by, or says it isn't one
inline bool Sema::requireNumber(const Expr& left, SemaType* lhs, const Expr& right, SemaType* rhs) {
    SemaType* param = asParam(unrefined(lhs)) ? unrefined(lhs) : asParam(unrefined(rhs)) ? unrefined(rhs) : nullptr;
    const Expr* literal = isLiteral(left) ? &left : isLiteral(right) ? &right : nullptr;
    if (!param || !literal || lhs == rhs || isPoisoned(lhs) || isPoisoned(rhs) || !assumedTypes(param).empty()) return false;
    std::string name = param->toString();
    std::string protocol = isFloatLiteral(*literal) ? "FloatExpressible" : "IntExpressible";
    engine.printError(codes::notFollowing, "cherimoya requires '" + name + "' to follow '" + protocol + "' to use " + textOf(literal->span) + " as one, please bound it, like '[" + name + " :: " + protocol + "]'", literal->span);
    return true;
}

// whether a type follows a number protocol, which only a built-in type or a type parameter bounded by it does, whatever functions another has
inline bool Sema::followsNumber(NamedSemaType* protocol, SemaType* type) {
    if (asParam(type) == nullptr) {
        auto types = numberTypes(protocol);
        return std::find(types.begin(), types.end(), type) != types.end();
    }
    // Int[32] is an Int, and an Int is an Integer, so a parameter follows a protocol when everything it can be does
    auto held = assumedTypes(type);
    auto types = numberTypes(protocol);
    return !held.empty() && std::all_of(held.begin(), held.end(), [&](SemaType* each) { return std::find(types.begin(), types.end(), each) != types.end(); });
}

// the protocol a number protocol with a width in its brackets is, Int[32], which takes one type and requires what Int does, or null after reporting a width no type has
inline NamedSemaType* Sema::widthProtocol(NamedSemaType* family, const NamedType& bound) {
    std::string name = family->name;
    auto& arg = bound.args[0];
    std::optional<uint64_t> bits = arg.value ? fold(*arg.value) : std::nullopt;
    bool isWidth = bits && (*bits == 8 || *bits == 16 || *bits == 32 || *bits == 64 || *bits == 128);
    if (bound.args.size() != 1 || name == "Char" || !isWidth) {
        std::string fix = name == "Char" ? "please remove its brackets, since it has no widths" : "please write one, like '" + name + "[32]'";
        std::string wants = name == "Char" ? "to be written alone" : "to be given a width of 8, 16, 32, 64, or 128";
        engine.printError(codes::numberWidth, "cherimoya requires '" + name + "' " + wants + ", " + fix, bound.span);
        return nullptr;
    }
    auto key = std::make_pair(family, (unsigned)*bits);
    if (auto found = widthProtocols.find(key); found != widthProtocols.end()) return found->second;
    Protocol info = protocols[family];
    NamedSemaType* made = context.namedType(name + "[" + std::to_string(*bits) + "]", NamedForm::Protocol, info.decl);
    made->symbol = family->symbol;
    protocols[made] = info;
    numberProtocols[made] = {family, (unsigned)*bits};
    widthProtocols[key] = made;
    return made;
}

// whether a built-in type holds a literal's value
inline bool Sema::holdsLiteral(SemaType* type, const LiteralNeed& need) {
    IntSemaType* integer = asInt(type);
    FloatSemaType* floating = asFloat(type);
    switch (need.kind) {
        case LiteralNeed::Integer:
            return integer ? isInRange(need.value, need.isNegated, *integer) : floating && isExactIn(need.value, *floating);
        case LiteralNeed::Float:
            return floating && need.real <= floating->max;
        case LiteralNeed::Nan:
            return floating && !floating->isNanFree;
        case LiteralNeed::Character:
            return type == context.semaRune || (type == context.semaAscii && need.value <= 0x7F);
    }
    return false;
}

// types a literal as the type parameter it goes to, when a number protocol bounds it, and notes that whatever the parameter stands for has to hold it, where one that nothing it can be holds is reported, or gives null when the parameter isn't a number
inline SemaType* Sema::paramLiteral(LiteralNeed need, SemaType* expected) {
    // a refinement of a parameter is checked once the literal is one
    expected = unrefined(expected);
    auto types = assumedTypes(expected);
    if (types.empty()) {
        // one that's only said to be what a literal can make takes any its function is given, and the type each call picks has to hold it
        bool isFloat = need.kind == LiteralNeed::Float;
        if ((!isFloat && need.kind != LiteralNeed::Integer) || !isExpressible(expected, isFloat)) return nullptr;
        if (!holdsLiteral(literalInput(isFloat), need)) {
            engine.printError(codes::intLiteralRange, "cherimoya requires " + need.text + " to fit in '" + literalInput(isFloat)->toString() + "' to make a '" + expected->toString() + "' from it, please use a smaller one", need.span);
            return context.semaError;
        }
        literalNeeds[expected].push_back(need);
        return expected;
    }
    // a literal of another kind, like 1.5 for an Int or a character for a Float, keeps its own type, which doesn't match
    bool isNumber = asInt(types[0]) || asFloat(types[0]);
    if ((need.kind == LiteralNeed::Character) == isNumber) return nullptr;
    if (need.kind == LiteralNeed::Float && !asFloat(types[0])) return nullptr;
    if (std::none_of(types.begin(), types.end(), [&](SemaType* type) { return holdsLiteral(type, need); })) {
        std::string name = expected->toString();
        std::string widest = types.back()->toString();
        if (need.kind == LiteralNeed::Nan) {
            engine.printError(codes::nanFree, "cherimoya requires 'nan' to be a NaN-carrying float, please bound '" + name + "' by 'FloatN', since '" + widest + "' never holds NaN", need.span);
            return context.semaError;
        }
        if (measured.count(expected)) {
            engine.printError(codes::intLiteralRange, "cherimoya requires " + need.text + " to fit in a range's length, please convert the length, like 'i64(xs.len())', since even '" + widest + "' doesn't hold it", need.span);
            return context.semaError;
        }
        engine.printError(codes::intLiteralRange, "cherimoya requires " + need.text + " to fit in '" + name + "', please bound '" + name + "' by a protocol with a type that holds it, since even '" + widest + "' doesn't", need.span);
        return context.semaError;
    }
    literalNeeds[expected].push_back(need);
    return expected;
}

// the type of the length of a range of a type parameter, which is as wide as the parameter's own, so it's a parameter of its own that follows IntU, and each copy has the real one
inline SemaType* Sema::lengthParam(SemaType* element) {
    SemaType*& made = lengthParams[element];
    if (made == nullptr) {
        copyNames.push_back("range[" + element->toString() + "].len()");
        ParamSemaType* param = context.paramType(copyNames.back());
        param->isNumber = true;
        made = param;
        measured[param] = element;
    }
    SemaType* length = made;
    assume(lengthProtocol, {length});
    return length;
}

// every literal that whatever a type parameter stands for has to hold: those its generic's body writes, and those of each generic the body gives it to, or when isLength, every literal the length of a range of it has to
inline std::vector<Sema::LiteralNeed> Sema::needsOf(const SemaType* param, bool isLength) {
    std::unordered_set<const SemaType*> seen;
    // what a parameter is given to, and when following lengths, the length of a range of each, since a length's own length is as wide as it is
    std::function<void(const SemaType*, bool)> visit = [&](const SemaType* at, bool followsLengths) {
        if (!seen.insert(at).second) return;
        if (auto given = needsFrom.find(at); given != needsFrom.end()) {
            for (const SemaType* from : given->second) visit(from, followsLengths);
        }
        auto length = lengthParams.find(at);
        if (followsLengths && length != lengthParams.end()) visit(length->second, true);
    };
    visit(param, false);
    if (isLength) {
        auto same = std::move(seen);
        seen.clear();
        for (const SemaType* at : same) {
            if (auto length = lengthParams.find(at); length != lengthParams.end()) visit(length->second, true);
        }
    }
    std::vector<LiteralNeed> needs;
    for (const SemaType* at : seen) {
        if (auto found = literalNeeds.find(at); found != literalNeeds.end()) needs.insert(needs.end(), found->second.begin(), found->second.end());
    }
    // in the order they're written, so the first one is reported
    std::stable_sort(needs.begin(), needs.end(), [](const LiteralNeed& a, const LiteralNeed& b) { return a.span.start < b.span.start; });
    return needs;
}

// finds the literals a generic's body needs its type parameters to hold, before any call of it picks a type, by checking a copy of it that reports nothing and isn't kept in the program, since a call can come before the body is checked
inline void Sema::scanLiterals(const FnDecl& fn) {
    auto& params = genericParams[&fn];
    bool hasNumber = std::any_of(params.begin(), params.end(), [&](Symbol* param) { return param->kind == SymbolKind::Type && !literalTypes(param).empty(); });
    if (!hasNumber || fn.decl == nullptr || !fn.body || !scanned.insert(&fn).second) return;
    std::unique_ptr<FnDecl> copy;
    engine.muted([&] { copy = Parser(*fn.tokens, engine).reparse(fn); });
    copy->decl = fn.decl;
    genericParams[copy.get()] = params;
    // it's checked where it's declared, whichever scope the call is in, and leaves nothing behind for the editor or the caller
    Scope* savedScope = scope;
    if (auto declared = genericScopes.find(&fn); declared != genericScopes.end()) scope = declared->second;
    size_t savedModule = std::exchange(currentModule, fn.decl->module);
    Inferring* savedInferring = inferring;
    inferring = nullptr;
    bool savedHoisting = isHoisting;
    isHoisting = false;
    size_t marks[] = {uses.size(), expectations.size(), calls.size(), bodies.size(), inferred.size(), steps.size(), labels.size(), tests.size()};
    scanning++;
    engine.muted([&] { checkFn(*copy); });
    scanning--;
    uses.resize(marks[0]);
    expectations.resize(marks[1]);
    calls.resize(marks[2]);
    bodies.resize(marks[3]);
    inferred.resize(marks[4]);
    steps.resize(marks[5]);
    labels.resize(marks[6]);
    tests.resize(marks[7]);
    isHoisting = savedHoisting;
    inferring = savedInferring;
    scope = savedScope;
    currentModule = savedModule;
    copyTrees.push_back(std::move(copy));
}

// whether every value of one built-in number or character type is one of another's, so it converts without losing anything, which a wrapping integer never does, since that would change what overflow does
inline bool Sema::holdsEvery(SemaType* to, SemaType* from) {
    if (to == from) return true;
    if (IntSemaType *wide = asInt(to), *narrow = asInt(from); wide && narrow) {
        if (wide->isWrapping || narrow->isWrapping) return false;
        if (wide->isSigned == narrow->isSigned) return wide->bits >= narrow->bits;
        return wide->isSigned && wide->bits > narrow->bits;
    }
    if (FloatSemaType *wide = asFloat(to), *narrow = asFloat(from); wide && narrow) {
        return (narrow->isNanFree || !wide->isNanFree) && wide->precision >= narrow->precision && wide->max >= narrow->max;
    }
    return to == context.semaRune && from == context.semaAscii;
}

// the literal an expression is, with what it needs of a type, or nothing for anything else
inline std::optional<Sema::LiteralNeed> Sema::needOf(const Expr& e) {
    if (e.kind == ExprKind::CharLiteral) return LiteralNeed{LiteralNeed::Character, charLiteralValue(static_cast<const CharLiteralExpr&>(e).literal), 0, false, textOf(e.span), e.span};
    const Expr* literal = literalOf(e);
    bool isNegated = literal != nullptr && e.kind == ExprKind::Unary;
    if (!literal && (e.kind == ExprKind::IntLiteral || e.kind == ExprKind::FloatLiteral)) literal = &e;
    if (!literal) return std::nullopt;
    if (literal->kind == ExprKind::IntLiteral) {
        auto value = intLiteralValue(static_cast<const IntLiteralExpr&>(*literal).literal);
        if (!value) return std::nullopt;
        return LiteralNeed{LiteralNeed::Integer, *value, 0, isNegated, textOf(e.span), e.span};
    }
    auto& floating = static_cast<const FloatLiteralExpr&>(*literal);
    if (floating.isNan) return LiteralNeed{LiteralNeed::Nan, 0, 0, isNegated, textOf(e.span), e.span};
    return LiteralNeed{LiteralNeed::Float, 0, floatLiteralValue(floating.literal), isNegated, textOf(e.span), e.span};
}

// picks the type a call gives each number parameter nothing fixed: the narrowest its protocol takes that holds every argument given to it, every literal argument, and every literal the generic's body writes, where literals alone are an i64 or an f64 if that's enough, and a type that's written, expected, or part of another, like the i8 of an arr[i8], is never changed, so a literal it doesn't hold is reported
inline bool Sema::chooseNumbers(const FnDecl& fn, const std::vector<Symbol*>& params, const FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots, const std::unordered_set<const SemaType*>& fixed, Given& bound, Span span) {
    std::vector<std::pair<Symbol*, std::vector<SemaType*>>> numbers;
    for (Symbol* param : params) {
        if (param->kind != SymbolKind::Type || !bound.types.count(param->type)) continue;
        if (auto types = literalTypes(param); !types.empty()) numbers.push_back({param, types});
    }
    if (numbers.empty()) return true;
    scanLiterals(fn);
    for (auto& [param, types] : numbers) {
        SemaType*& chosen = bound.types[param->type];
        if (isPoisoned(chosen)) continue;
        // a refinement is its base to a number, since it flows into it
        if (!fixed.count(param->type)) chosen = unrefined(chosen);
        // given another generic's parameter, what this one needs that one needs too
        if (asParam(chosen)) {
            needsFrom[chosen].push_back(param->type);
            continue;
        }
        auto needs = needsOf(param->type);
        auto lengthNeeds = needsOf(param->type, true);
        auto holdsLengths = [&](SemaType* type) {
            return std::all_of(lengthNeeds.begin(), lengthNeeds.end(), [&](const LiteralNeed& need) { return holdsLiteral(lengthType(type), need); });
        };
        size_t written = needs.size();
        std::vector<SemaType*> given;
        bool isFixed = fixed.count(param->type) > 0;
        std::vector<size_t> alone;
        for (size_t i = 0; i < args.size(); i++) {
            if (!slots[i]) continue;
            SemaType* input = unview(signature.params[*slots[i]]);
            if (!holdsParam(input)) continue;
            auto& taken = fn.inputs[*slots[i]];
            // only an input that's the parameter itself, taken as it is, can be given a wider value than it was
            bool isAlone = input == param->type && taken.type && taken.type->kind == TypeKind::Named;
            if (!isAlone) {
                std::unordered_set<const SemaType*> only{param->type};
                isFixed = isFixed || holdsParam(input, &only);
                continue;
            }
            alone.push_back(i);
            // an argument after the one that decided is checked on its own, so the type picked can hold both
            if (!args[i].value->type && !isFixed && !needOf(*args[i].value)) checkExpr(*args[i].value);
            if (!args[i].value->type && isFixed) continue;
            if (auto need = needOf(*args[i].value)) needs.push_back(*need);
            else if (!isPoisoned(args[i].value->type) && args[i].value->type != context.semaNever) given.push_back(unrefined(args[i].value->type));
        }
        auto isFitting = [&](SemaType* type) {
            return std::all_of(needs.begin(), needs.end(), [&](const LiteralNeed& need) { return holdsLiteral(type, need); }) && std::all_of(given.begin(), given.end(), [&](SemaType* each) { return holdsEvery(type, each); }) && holdsLengths(type);
        };
        bool isFamily = std::find(types.begin(), types.end(), chosen) != types.end();
        if (!isFixed) {
            SemaType* picked = nullptr;
            if (given.empty()) {
                // literals alone are the type a literal usually is, then the first wider one that holds them
                for (SemaType* type : types) {
                    IntSemaType* integer = asInt(type);
                    FloatSemaType* floating = asFloat(type);
                    bool isUsual = integer ? integer->bits >= 64 : floating ? floating->precision >= context.semaF64->precision : true;
                    if (!picked && (isUsual || types.size() == 1) && isFitting(type)) picked = type;
                }
            } else if (std::all_of(given.begin(), given.end(), [&](SemaType* each) { return std::find(types.begin(), types.end(), each) != types.end(); })) {
                if (isFitting(given[0])) picked = given[0];
                for (SemaType* type : types) {
                    if (!picked && isFitting(type)) picked = type;
                }
            }
            if (picked) {
                chosen = picked;
                isFamily = true;
                for (size_t i : alone) {
                    Expr& value = *args[i].value;
                    if (needOf(value)) {
                        // a literal takes the type picked, which holds it
                        size_t expectationsBefore = expectations.size();
                        value.type = nullptr;
                        checkExpr(value, picked);
                        expectations.resize(expectationsBefore);
                    } else if (unrefined(value.type) != picked && value.type != context.semaNever) {
                        widened[&value] = picked;
                    }
                }
                continue;
            }
        }
        // a type outside the protocol is reported by its bound, and two arguments nothing holds as a mismatch
        if (!isFamily) continue;
        needs.resize(written);
        needs.insert(needs.end(), lengthNeeds.begin(), lengthNeeds.end());
        for (size_t i = 0; i < needs.size(); i++) {
            bool isLength = i >= written;
            SemaType* holder = isLength ? lengthType(chosen) : chosen;
            if (holdsLiteral(holder, needs[i])) continue;
            std::string name(fn.name.text);
            IntSemaType* integer = asInt(chosen);
            bool isWrapping = !given.empty() && !isFixed && integer && integer->isWrapping;
            std::string why = isWrapping ? "since '" + name + "' uses it and a wrapping integer never widens on its own" : "since '" + name + "' uses it";
            engine.printError(codes::genericLiteral, "cherimoya requires " + needs[i].text + " to fit in '" + holder->toString() + "' to call '" + name + "' with it, please use a wider type, " + why, span, {{(isLength ? "this is the length of a range of '" : "this is a '") + std::string(param->name) + "', which is '" + holder->toString() + "' here", needs[i].span}});
            return false;
        }
    }
    return true;
}

// checks a type parameter called on one value, T(x), which converts it the way calling the type it stands for does, or gives null when it names anything else
inline SemaType* Sema::checkParamConversion(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span) {
    Symbol* defined = scope->lookupTypeSymbol(static_cast<IdentifierExpr&>(callee).name);
    if (defined == nullptr || defined->type == nullptr || asNamed(defined->type)) return nullptr;
    // in a copy it's the built-in type it was given
    bool isNumber = !assumedTypes(defined->type).empty() || isNumeric(defined->type) || isCharacter(defined->type);
    if (!isNumber) return nullptr;
    uses.push_back({callee.span, defined, false});
    callee.type = defined->type;
    typeConversions.insert(&call);
    return convertTo(callee, args, span);
}
