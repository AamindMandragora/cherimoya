#pragma once

#include "core.hpp"

// the value a Maybe with no error holds, which is what an input gives, or null for any other type
inline SemaType* Sema::readOf(SemaType* type) {
    SumSemaType* maybe = asMaybe(type);
    return maybe && !asNamed(type) && maybe == context.maybeType(maybe->some, context.semaVoid) ? unnamedSome(maybe->some) : nullptr;
}

// the type a Some holds, or the type itself
inline SemaType* Sema::unnamedSome(SemaType* type) {
    NamedSemaType* some = asNamed(type);
    return some && some->form == NamedForm::Some ? some->base : type;
}

// whether a function has the shape of Scannable's input, let (s :: arr[i8u]) -> input -> (r :: Maybe[T])
inline bool Sema::isInputShaped(const FnDecl& fn, FunctionSemaType* type) {
    if (fn.name.text != "input" || !type || !fn.generics.empty() || type->params.size() != 1) return false;
    return unview(type->params[0]) == textType() && !isTaking(fn.inputs[0]) && !fn.inputs[0].fallback && readOf(type->returns);
}

// records a function a program writes that reads a type from a text, which reading that type then calls
inline void Sema::declareInput(FnDecl& fn, Symbol* symbol) {
    auto* type = static_cast<FunctionSemaType*>(symbol->type);
    if (!isInputShaped(fn, type)) return;
    SemaType* read = readOf(type->returns);
    if (asParam(read)) return;
    if (isBuiltinShown(read)) {
        engine.printError(codes::operatorBuiltin, "cherimoya requires a definition of 'input' to be for types it doesn't already work on, please define it for a type of your own, since it's built in for '" + read->toString() + "'", tokSpan(fn.name));
        return;
    }
    inputs[read] = symbol;
}

// whether a type can be read from a text: one with an input written for it, a number, a character, a bool, a tool, a string, or a type parameter bounded to be
inline bool Sema::isReadable(SemaType* type) {
    if (asParam(type)) return std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& each) { return each.protocol == scanProtocol && !each.types.empty() && each.types[0] == type; });
    return inputs.count(type) || (isBuiltinShown(type) && type != context.semaFool && !asArray(type));
}

// a float's precision, how far below zero its smallest value's last bit is, and the exponent of its largest value's last bit
inline std::tuple<uint64_t, uint64_t, uint64_t> Sema::floatShape(const FloatSemaType& type) {
    // the largest value's exponent comes from the format, since the machine cheri was built for may not hold an f128's
    static const std::unordered_map<FloatFormat, int> exponents{{FloatFormat::E4M3, 8}, {FloatFormat::E5M2, 15}, {FloatFormat::Half, 15}, {FloatFormat::BFloat, 127}, {FloatFormat::Single, 127}, {FloatFormat::Double, 1023}, {FloatFormat::Quad, 16383}};
    int largest = exponents.at(type.format);
    // the smallest normal exponent mirrors the largest, except in an E4M3, which uses the exponent others keep for infinity
    int smallest = type.format == FloatFormat::E4M3 ? -6 : 1 - largest;
    int last = static_cast<int>(type.precision) - 1;
    return {type.precision, static_cast<uint64_t>(last - smallest), static_cast<uint64_t>(std::max(largest - last, 0))};
}

// the function that reads a type: the one written for it, or std.text's for a built-in one, where a number's is a copy made for its width, or null where std.text isn't there, as it isn't in a file checked alone
inline Symbol* Sema::readerOf(SemaType* type, Span span) {
    if (auto found = inputs.find(type); found != inputs.end()) return found->second;
    auto& files = engine.getManager().allFiles();
    Scope* text = nullptr;
    for (size_t i = 0; i < files.size(); i++) {
        if (files[i].module == "std.text" && moduleScopes.count(i)) text = moduleScopes.at(i).get();
    }
    if (!text) return nullptr;
    auto named = [&](std::string_view name) { return text->localFunctions(name).front(); };
    auto copied = [&](std::string_view name, const std::vector<uint64_t>& sizes) {
        std::vector<std::pair<SemaType*, uint64_t>> given{{type, 0}};
        for (uint64_t size : sizes) given.push_back({nullptr, size});
        return instantiate(*named(name), given, span);
    };
    if (IntSemaType* integer = asInt(type)) return copied("readInteger", {integer->bits, integer->isSigned});
    if (FloatSemaType* floating = asFloat(type)) {
        auto [precision, lowest, highest] = floatShape(*floating);
        return copied("readFloat", {precision, lowest, highest, floating->format == FloatFormat::E4M3, !floating->isNanFree});
    }
    SemaType* element = stringElement(type);
    if (element) return named(element == context.semaRune ? "readRunes" : element == context.semaAscii ? "readChars" : "readBytes");
    return named(type == context.semaRune ? "readRune" : type == context.semaAscii ? "readChar" : type == context.semaTool ? "readTool" : "readBool");
}

// checks input(s), which reads the type expected of it from a whole text, or gives null where it's a function like any other
inline SemaType* Sema::checkInput(Expr& call, Expr& callee, const std::vector<Argument>& args, SemaType* expected, Span span) {
    if (callee.kind != ExprKind::Identifier || args.size() != 1 || args[0].name || static_cast<IdentifierExpr&>(callee).name != "input") return nullptr;
    auto own = scope->lookupFunctions("input");
    if ((own.empty() && scope->lookup("input")) || std::any_of(own.begin(), own.end(), [&](Symbol* each) { return !each->function || !isInputShaped(*each->function, static_cast<FunctionSemaType*>(each->type)); })) return nullptr;
    SemaType* read = expected ? readOf(unview(expected)) : own.size() == 1 ? readOf(static_cast<FunctionSemaType*>(own[0]->type)->returns) : nullptr;
    SemaType* given = checkExpr(*args[0].value, textType());
    if (isPoisoned(given) || (expected && isPoisoned(expected))) return context.semaError;
    if (!read) {
        engine.printError(codes::typeArgumentKnown, "cherimoya requires the type 'input' reads to be known, please say it, like '(" + textOf(span) + " :: Maybe[i64])', since nothing it's given to says what it is", span);
        return context.semaError;
    }
    // bytes on the heap or a fixed array of them, which ASCII characters are too
    SemaType* element = stringElement(given);
    if (!element || element == context.semaRune) {
        mismatch(textType(), given, args[0].value->span);
        return context.semaError;
    }
    // a fixed array is lent, like one given to any input that borrows an array
    if (asArray(given)) lent.insert(args[0].value);
    if (!isReadable(read)) {
        Given following;
        following.types[protocols[scanProtocol].params[0]->type] = read;
        requireFollows(read, scanProtocol, following, span);
        return context.semaError;
    }
    if (!asParam(read) && scanning == 0) {
        if (Symbol* reader = readerOf(read, span)) {
            madeBy[&call] = reader;
            callsFunction(reader);
        }
    }
    return context.maybeType(read, context.semaVoid);
}

// records a type's drop, let (f :: File) -> drop -> (), which runs where one of its values is freed, before what it holds is, and which a type can have one of, in the module it's defined in
inline void Sema::declareDrop(FnDecl& fn, Symbol* symbol) {
    auto* type = static_cast<FunctionSemaType*>(symbol->type);
    if (type->params.size() != 1 || !fn.generics.empty()) return;
    NamedSemaType* named = asNamed(unview(type->params[0]));
    if (!named || named->form == NamedForm::Protocol) return;
    if (!named->hasDrop || moduleOf(named) != currentModule) {
        engine.printError(codes::dropShape, "cherimoya requires a drop to be in the module that defines '" + named->toString() + "', written 'let (x :: " + named->toString() + ") -> drop -> ()', please move it there", tokSpan(fn.name));
        return;
    }
    if (type->returns != context.semaVoid || isTaking(fn.inputs[0]) || modeOf(fn.inputs[0].type.get()) == TokenKind::KwPeek) {
        engine.printError(codes::dropShape, "cherimoya requires a drop to borrow its value and yield nothing, please write 'let (x :: " + named->toString() + ") -> drop -> ()', since what it holds is freed after it", tokSpan(fn.name));
        return;
    }
    named->dropper = symbol;
}

// whether a type has a drop, or holds something that does, which is never copied, since its drop would run for each copy
inline bool Sema::dropsItself(SemaType* type) {
    for (NamedSemaType* named = asNamed(type); named; named = asNamed(named->base)) {
        if (named->hasDrop) return true;
        type = named->base;
    }
    type = structural(type);
    if (HandleSemaType* handle = asHandle(type)) return dropsItself(handle->element);
    if (ArraySemaType* array = asArray(type)) return dropsItself(array->element);
    if (TupleSemaType* tuple = asTuple(type)) return std::any_of(tuple->elements.begin(), tuple->elements.end(), [&](SemaType* each) { return dropsItself(each); });
    if (SumSemaType* sum = asSum(type)) {
        for (auto& v : sum->variants) if (std::any_of(v.elements.begin(), v.elements.end(), [&](SemaType* each) { return dropsItself(each); })) return true;
    }
    return false;
}
