#pragma once

#include "core.hpp"

// a call's arguments, as sema checks them
inline std::vector<Sema::Argument> Sema::argumentsOf(std::vector<Elem>& elems) {
    std::vector<Argument> args;
    for (auto& e : elems) args.push_back({e.name, e.value.get(), Span{e.name ? e.name->loc : e.value->span.start, e.value->span.end}});
    return args;
}

// checks a defined type called on a value, NodeId(3), which makes one from a value of what it's made of, where a refinement checks the value holds its predicate
inline SemaType* Sema::checkNamedConversion(Expr& call, Expr& callee, SemaType* defined, const std::vector<Argument>& args, Span span) {
    NamedSemaType* named = asNamed(defined);
    callee.type = defined;
    uses.push_back({callee.span, named->symbol, false});
    for (auto& arg : args) {
        if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
    }
    if (args.size() != 1) {
        for (auto& arg : args) checkExpr(*arg.value);
        engine.printError(codes::conversionCount, "cherimoya expected 1 value to convert in the call to '" + defined->toString() + "', got " + std::to_string(args.size()) + " instead", span);
        return context.semaError;
    }
    Expr& value = *args[0].value;
    SemaType* source = checkExpr(value, named->base);
    if (isPoisoned(source) || isPoisoned(named->base)) return context.semaError;
    if (!isCompatible(named->base, source, &value)) {
        mismatch(named->base, source, value.span);
        return context.semaError;
    }
    // what's converted is what the new value holds, so it moves into it
    consume(value);
    namedConversions.insert(&call);
    if (named->predicate) checkInvariant(call, named);
    return defined;
}

// checks a conversion, a type called on one value: i32(x) converts any number or character to i32, f32(x) any number or fool to f32, rune(x) any integer or character to rune, and fool(x) a float, a byte, or a bool to fool, where codegen checks the ones that can lose the value
inline SemaType* Sema::checkConversion(TypeExprExpr& callee, const std::vector<Argument>& args, Span span) {
    if (callee.typeExpr->kind == TypeKind::Handle) {
        auto& handle = static_cast<const HandleType&>(*callee.typeExpr);
        if (handle.handle.kind == TokenKind::KwArr && handle.arg) return checkSizedMake(callee, handle, args, span);
    }
    auto target = resolveType(*callee.typeExpr);
    callee.type = target;
    if (asHandle(target)) return checkMake(callee, *asHandle(target), args, span);
    return convertTo(callee, args, span);
}

// checks converting one value to the type a call's callee names, which a type parameter bounded by a number protocol converts as one of the types it can be
inline SemaType* Sema::convertTo(Expr& callee, const std::vector<Argument>& args, Span span) {
    SemaType* target = callee.type;
    for (auto& arg : args) {
        checkExpr(*arg.value);
        if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
    }
    if (target == nullptr || isPoisoned(target)) return context.semaError;
    if (args.size() != 1) {
        engine.printError(codes::conversionCount, "cherimoya expected 1 value to convert in the call to '" + target->toString() + "', got " + std::to_string(args.size()) + " instead", span);
        return context.semaError;
    }
    auto source = args[0].value->type;
    if (isPoisoned(source)) return context.semaError;
    target = numberKind(target);
    source = numberKind(source);
    // numbers convert to each other, and characters convert to each other and to and from integers, but never to or from floats
    bool isValid = (isNumeric(target) && isNumeric(source)) || (isCharacter(target) && (isCharacter(source) || asInt(source))) || (asInt(target) && isCharacter(source));
    // a fool converts to and from floats and its raw byte, and a bool becomes one, but a fool only becomes a bool by a cutoff
    if (target == context.semaFool) isValid = asFloat(source) || isByte(source) || source == context.semaBool || source == context.semaFool;
    if (source == context.semaFool && target != context.semaFool) isValid = asFloat(target) || isByte(target) || target == context.semaTool;
    // a tool comes from a bool, a fool, or a tool, and becomes a bool, which traps on indet, or a fool
    if (target == context.semaTool) isValid = source == context.semaBool || source == context.semaFool || source == context.semaTool;
    if (source == context.semaTool && target != context.semaTool) isValid = target == context.semaBool || target == context.semaFool;
    if (source == context.semaFool && target == context.semaBool) {
        engine.printError(codes::foolCutoff, "cherimoya requires a fool to become a bool by a cutoff, please compare it, like 'x > 0.5'", span, {}, {cutoff(*args[0].value, span)});
        return context.semaError;
    }
    if (!isValid) {
        engine.printError(codes::conversionKinds, "cherimoya requires a conversion to be between numbers, between characters and integers, or between a fool and a float or a byte, or a tool and a bool or a fool, please convert '" + source->toString() + "' to '" + target->toString() + "' some other way", span);
        return context.semaError;
    }
    return callee.type;
}

// the type a handle is made as, when an expression makes one by calling its type, arr[mut i64](n) or n |> arr[mut i64], or null for anything else
inline const Type* Sema::madeAs(const Expr& e) {
    const Expr* callee = nullptr;
    if (e.kind == ExprKind::Call) callee = static_cast<const CallExpr&>(e).callee.get();
    if (e.kind == ExprKind::Pipe) {
        auto& pipe = static_cast<const PipeExpr&>(e);
        callee = pipe.op.kind == TokenKind::PipeFwd ? pipe.rhs.get() : pipe.lhs.get();
        if (callee->kind == ExprKind::Call) callee = static_cast<const CallExpr&>(*callee).callee.get();
    }
    if (callee == nullptr || callee->kind != ExprKind::TypeExpr) return nullptr;
    const Type* type = static_cast<const TypeExprExpr&>(*callee).typeExpr.get();
    return type->kind == TypeKind::Handle ? type : nullptr;
}

// checks whether a type has a default, the value default() and arr[n, T]() make: the one written for it, or 0, false, '\0', None, and no elements, or what a record, a tuple, or a fixed array makes of its parts' defaults, where no one variant of a sum, value of a refinement, or memory for a pointer can be picked for a program
inline bool Sema::hasDefault(SemaType* type) {
    if (writtenDefaults.count(type)) return true;
    // a type parameter has one by its bounds
    if (type->kind == SemaTypeKind::Param) {
        return std::any_of(assumed.begin(), assumed.end(), [&](const Assumption& assumption) {
            return std::any_of(assumption.members.begin(), assumption.members.end(), [&](Symbol* member) {
                return member->name == "default" && member->function->inputs.empty() && unview(static_cast<FunctionSemaType*>(member->type)->returns) == type;
            });
        });
    }
    if (NamedSemaType* named = asNamed(type)) {
        bool isHeld = named->decl && named->decl->rhs && named->decl->rhs->kind == TypeKind::Refined;
        if (isHeld || named->base == nullptr || (named->form != NamedForm::Newtype && named->form != NamedForm::Product)) return false;
        TupleSemaType* record = asTuple(named->base);
        if (named->form == NamedForm::Newtype || record == nullptr) return hasDefault(named->base);
        for (size_t i = 0; i < record->elements.size(); i++) {
            if (!fieldDefault(type, i) && !hasDefault(record->elements[i])) return false;
        }
        return true;
    }
    if (SumSemaType* sum = asSum(type)) return sum == context.maybeType(sum->variants[SumSemaType::someIndex].elements.empty() ? nullptr : sum->variants[SumSemaType::someIndex].elements[0], context.semaVoid);
    if (TupleSemaType* tuple = asTuple(type)) return std::all_of(tuple->elements.begin(), tuple->elements.end(), [&](SemaType* element) { return hasDefault(element); });
    if (ArraySemaType* array = asArray(type)) return hasDefault(array->element);
    return asHeapArray(type) || asInt(type) || asFloat(type) || isCharacter(type) || type == context.semaBool || type == context.semaFool || type == context.semaTool;
}

// checks default(), which makes the default of the type expected of it, by the one written for it or the one it's given
inline SemaType* Sema::checkDefaultCall(Expr& call, Expr& callee, SemaType* expected, Span span) {
    if (expected == nullptr) {
        engine.printError(codes::typeArgumentKnown, "cherimoya requires the type 'default()' makes to be known, please say it, like '(default() :: i64)', since nothing it's given to says what it is", span);
        return context.semaError;
    }
    SemaType* type = unview(expected);
    if (isPoisoned(type)) return context.semaError;
    if (!hasDefault(type)) {
        Given given;
        NamedSemaType* protocol = defaultProtocol;
        given.types[protocols[protocol].params[0]->type] = type;
        requireFollows(type, protocol, given, span);
        return context.semaError;
    }
    if (auto written = writtenDefaults.find(type); written != writtenDefaults.end()) uses.push_back({callee.span, written->second, false});
    defaultCalls[&call] = type;
    return type;
}

// checks making an array of a length in brackets, arr[n, T](...): n of T's default, n deep copies of a fill, or n uninitialized elements, where n is any unsigned integer, which makes a fixed array when the program knows it when it compiles, and one on the heap when it doesn't, and the fill is borrowed
inline SemaType* Sema::checkSizedMake(TypeExprExpr& callee, const HandleType& handle, const std::vector<Argument>& args, Span span) {
    useEffect(effectAlloc);
    for (auto& arg : args) {
        if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
    }
    SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
    // a lone name in the brackets is a name like any other, so sema reads it as one
    Expr* length = handle.arg->value.get();
    if (!length && handle.arg->type && handle.arg->type->kind == TypeKind::Named && static_cast<const NamedType&>(*handle.arg->type).path.size() == 1) {
        auto& name = static_cast<const NamedType&>(*handle.arg->type).path[0];
        madeNames.push_back(std::make_unique<IdentifierExpr>(name.text, tokSpan(name)));
        length = madeNames.back().get();
    }
    if (!length) {
        for (auto& arg : args) checkExpr(*arg.value);
        return unsupported(codes::allocators, "allocators", handle.arg->type->span);
    }
    auto count = checkExpr(*length, context.intType("i64u"));
    for (auto& arg : args) {
        if (arg.value->kind != ExprKind::Wildcard) checkExpr(*arg.value, element);
    }
    if (element == nullptr || isPoisoned(element) || isPoisoned(count)) return context.semaError;
    std::string made = "arr[" + textOf(length->span) + ", " + element->toString() + "]";
    // a length the program knows when it compiles is a size, which any integer that folds can be, like a fixed array's, and a run-time one has to be unsigned, like an index
    auto size = fold(*length);
    auto integer = asInt(count);
    if (!integer) {
        engine.printError(codes::lengthInteger, "cherimoya expected an unsigned integer as an array's length, got '" + count->toString() + "' instead", length->span);
        return context.semaError;
    }
    if (integer->isSigned && !size) {
        engine.printError(codes::lengthUnsigned, "cherimoya requires an array's length to be unsigned, please convert it, like 'i64u(" + textOf(length->span) + ")'", length->span, {},
            {{"Convert it with 'i64u(...)'", {insertion(length->span.start, "i64u("), insertion(length->span.end, ")")}}});
        return context.semaError;
    }
    if (args.size() > 1) {
        engine.printError(codes::makeCount, "cherimoya expected 0 or 1 values in the call to '" + made + "', got " + std::to_string(args.size()) + " instead", span);
        return context.semaError;
    }
    lengths[&callee] = length;
    SemaType* result = size ? static_cast<SemaType*>(context.arrayType(element, *size)) : context.handleType(HandleKind::Array, element);
    // a length that's exactly a comptime integer makes an arr[N, T], which a copy has already folded, and any other length using one, like N + 1, makes an arr[T] in the generic and its copies alike, since the generic couldn't know its size
    if (length->kind == ExprKind::Identifier && sizeParams.count(static_cast<IdentifierExpr&>(*length).decl)) {
        result = context.sizedArrayType(element, sizeParams[static_cast<IdentifierExpr&>(*length).decl]);
    } else if (length->kind != ExprKind::Identifier && usesSize(*length)) {
        result = context.handleType(HandleKind::Array, element);
    }
    callee.type = result;
    if (args.empty()) {
        if (!hasDefault(element)) {
            engine.printError(codes::elementsDefault, "cherimoya requires the elements of '" + textOf(span) + "' to have a default, please give it a fill, like '" + textOf(callee.span) + "(fill)'" + (structural(element)->kind == SemaTypeKind::Param ? ", or bound it, like '[" + element->toString() + " :: Default]'" : asNamed(element) ? ", or write one, like 'let () -> default -> (r :: " + element->toString() + ") { ... }'" : ""), span);
            return context.semaError;
        }
        return result;
    }
    Expr& fill = *args[0].value;
    // _ leaves the elements uninitialized, which only works when they own nothing and can be written, since that's how they get their values
    if (fill.kind == ExprKind::Wildcard) {
        fill.type = element;
        bool isWritable = handle.inner && handle.inner->kind == TypeKind::Qualified && static_cast<const QualifiedType&>(*handle.inner).position == QualPosition::Elements;
        if (owns(element)) {
            engine.printError(codes::uninitializedOwns, "cherimoya requires an uninitialized array's elements to own nothing, please give it a fill", fill.span);
        } else if (!isWritable) {
            engine.printError(codes::uninitializedMutable, "cherimoya requires an uninitialized array's elements to be mutable, please write 'arr[" + textOf(length->span) + ", mut " + element->toString() + "](_)'", span);
        }
        return result;
    }
    if (!isCompatible(element, fill.type, &fill)) mismatch(element, fill.type, fill.span);
    // a fill is copied into each element, which a value with a drop never is
    else if (dropsItself(element)) engine.printError(codes::dropCopied, "cherimoya requires a value with a drop to have one owner, please make each element on its own, since '" + textOf(fill.span) + "' would be copied into every one and dropped for each", fill.span);
    return result;
}

// checks making a handle by calling its type: ptr[T](v) puts v on the heap, and arr[T](xs) puts a fixed array's elements there, where what either is made from moves into it, and a length goes in brackets, arr[n, T](fill)
inline SemaType* Sema::checkMake(TypeExprExpr& callee, HandleSemaType& handle, const std::vector<Argument>& args, Span span) {
    useEffect(effectAlloc);
    for (auto& arg : args) {
        if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
    }
    std::string made = handle.toString();
    bool isPointer = handle.handle == HandleKind::Pointer;
    size_t most = isPointer ? 1 : 2;
    if (args.empty() || args.size() > most) {
        for (auto& arg : args) checkExpr(*arg.value);
        engine.printError(codes::makeCount, "cherimoya expected " + std::string(isPointer ? "1 value" : "1 or 2 values") + " in the call to '" + made + "', got " + std::to_string(args.size()) + " instead", span);
        return context.semaError;
    }
    Expr& first = *args[0].value;
    if (isPointer) {
        auto value = checkExpr(first, handle.element);
        if (!isCompatible(handle.element, value, &first)) mismatch(handle.element, value, first.span);
        consume(first);
        return &handle;
    }
    // a pack takes the elements' type, and anything else is checked for what it is, where a literal that's a length, which goes in brackets, is an i64u so the fix reads right
    auto expected = first.kind == ExprKind::Pack ? static_cast<SemaType*>(context.arrayType(handle.element, static_cast<PackExpr&>(first).elems.size()))
        : first.kind == ExprKind::StringLiteral ? static_cast<SemaType*>(&handle) : context.intType("i64u");
    auto source = checkExpr(first, expected);
    if (isPoisoned(source)) return context.semaError;
    // one kind of string becomes another by a conversion into a new array: bytes or chars decode into runes, runes encode into bytes, and bytes or runes become chars when they're ASCII
    SemaType* from = stringElement(source);
    if (from && stringElement(&handle) && from != handle.element && (asArray(source) || asHeapArray(source))) {
        if (args.size() == 2) {
            checkExpr(*args[1].value);
            engine.printError(codes::makeCount, "cherimoya expected 1 value in the call to '" + made + "', got 2 instead", span);
            return context.semaError;
        }
        return &handle;
    }
    if (asArray(source)) {
        if (args.size() == 2) checkExpr(*args[1].value);
        if (asArray(source)->element != handle.element) {
            mismatch(context.arrayType(handle.element, asArray(source)->size), source, first.span);
            return context.semaError;
        }
        if (args.size() == 2) {
            engine.printError(codes::makeCount, "cherimoya expected 1 value in the call to '" + made + "' from a fixed array, got 2 instead", span);
            return context.semaError;
        }
        consume(first);
        return &handle;
    }
    // a length goes in brackets, so the fix moves it there, along with what's after it
    if (asInt(source)) {
        auto& type = static_cast<const HandleType&>(*callee.typeExpr);
        size_t after = type.handle.loc + type.handle.text.size() + 1;
        size_t end = args.size() == 2 ? args[1].value->span.start : first.span.end;
        engine.printError(codes::lengthInBrackets, "cherimoya uses brackets for an array's length instead of an argument as follows: 'arr[" + textOf(first.span) + ", " + handle.element->toString() + "](fill)'", first.span, {},
            {{"Move the length into brackets", {insertion(after, textOf(first.span) + ", "), {{first.span.start, end}, ""}}}});
        return context.semaError;
    }
    if (args.size() == 2) checkExpr(*args[1].value);
    engine.printError(codes::makeSource, "cherimoya expected a fixed array or another kind of string in the call to '" + made + "', got '" + source->toString() + "' instead", first.span);
    return context.semaError;
}

// reports a call with the wrong number of arguments, where bound is "at least " or "at most " when the function's defaults leave a range
inline void Sema::countMismatch(const std::string& name, size_t expected, const std::string& bound, size_t got, Span span, const std::vector<Note>& notes) {
    engine.printError(codes::argumentCount, "cherimoya expected " + bound + std::to_string(expected) + " argument" + (expected == 1 ? "" : "s") + " in the call to '" + name + "', got " + std::to_string(got) + " instead", span, notes);
}

// works out which input of a function each argument goes to, unnamed ones in order and then named ones by name, reporting an argument that goes nowhere and every input without a default that gets nothing, where inputs gets the value each input takes, null where it takes its default, and the result is each argument's input, if it has one
inline std::vector<std::optional<size_t>> Sema::matchArguments(const Symbol& function, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs) {
    auto& params = function.function->inputs;
    std::string name(function.name);
    std::vector<Note> declared{{"'" + name + "' is declared here", function.span}};
    inputs.assign(params.size(), nullptr);
    std::vector<std::optional<size_t>> slots(args.size());
    // the first input that no argument has gone to yet, which the next unnamed argument goes to
    auto nextFree = [&]() -> std::optional<size_t> {
        for (size_t i = 0; i < params.size(); i++) {
            if (inputs[i] == nullptr) return i;
        }
        return std::nullopt;
    };
    bool hasDefaults = std::any_of(params.begin(), params.end(), [](const Param& p) { return p.fallback != nullptr; });
    size_t required = std::count_if(params.begin(), params.end(), [](const Param& p) { return p.fallback == nullptr; });
    bool isNamed = false;
    size_t position = 0;
    for (size_t i = 0; i < args.size(); i++) {
        auto& arg = args[i];
        std::optional<size_t> slot;
        if (arg.name) {
            auto found = std::find_if(params.begin(), params.end(), [&](const Param& p) { return p.name.text == arg.name->text; });
            // a type's or a variant's name and a pack after it were meant as a construction, which goes on as the argument it was meant to be
            std::string_view called = arg.name->text;
            bool isMade = scope->lookupType(called) || !scope->lookupVariants(called).empty() || called == "Some" || called == "None";
            bool isConstruction = found == params.end() && arg.value->kind == ExprKind::Pack && isMade;
            isNamed = isNamed || !isConstruction;
            if (isConstruction) {
                std::string written = textOf(Span{arg.name->loc, arg.value->span.end});
                engine.printError(codes::constructArgument, "cherimoya requires a construction in an argument to be in parentheses, please write '(" + written + ")', since a name and '<-' in front of an argument name it", Span{arg.name->loc, arg.value->span.end}, {},
                    {{"Wrap it in parentheses", {insertion(arg.name->loc, "("), insertion(arg.value->span.end, ")")}}});
            }
            // a variant's pack isn't the variant, so its input is taken without checking the pack against it
            if (isConstruction && position < params.size() && !scope->lookupType(called)) {
                inputs[position++] = arg.value;
                continue;
            } else if (isConstruction && position < params.size()) {
                slot = position++;
            } else if (isConstruction) {
                continue;
            } else if (found == params.end()) {
                std::string names;
                for (size_t j = 0; j < params.size(); j++) names += (j ? ", '" : "'") + std::string(params[j].name.text) + "'";
                std::string fix = params.empty() ? "please remove it, since it has none" : "please use one of its inputs: " + names;
                engine.printError(codes::argumentName, "cherimoya requires a named argument to name an input of '" + name + "', " + fix, tokSpan(*arg.name), declared);
                continue;
            } else {
                slot = found - params.begin();
            }
        } else if (isNamed) {
            // it still goes to the first input nothing has gone to, so the inputs after it aren't reported as missing too
            engine.printError(codes::argumentOrder, "cherimoya requires unnamed arguments to come before named ones, please name this one too", arg.span);
            slot = nextFree();
        } else if (position < params.size()) {
            slot = position++;
        } else {
            // only the first argument past the end is reported, since the rest are past it too
            if (position++ == params.size()) countMismatch(name, params.size(), hasDefaults ? "at most " : "", args.size(), arg.span, declared);
            continue;
        }
        if (!slot) continue;
        if (inputs[*slot] != nullptr) {
            engine.printError(codes::argumentTwice, "cherimoya requires each input to get one argument, please remove one of the arguments for '" + std::string(params[*slot].name.text) + "'", arg.span, {{"'" + std::string(params[*slot].name.text) + "' already gets this argument", inputs[*slot]->span}});
            continue;
        }
        inputs[*slot] = arg.value;
        slots[i] = slot;
    }
    std::vector<std::string> missing;
    for (size_t i = 0; i < params.size(); i++) {
        if (inputs[i] == nullptr && params[i].fallback == nullptr) missing.push_back("'" + std::string(params[i].name.text) + "'");
    }
    // a call with fewer arguments than the inputs that need one says how many, and one that has enough but leaves a needed input out, which only naming can do, says which
    if (args.size() < required) {
        countMismatch(name, required, hasDefaults ? "at least " : "", args.size(), span, declared);
    } else if (!missing.empty()) {
        std::string list = missing[0];
        for (size_t i = 1; i < missing.size(); i++) list += (i + 1 == missing.size() ? " and " : ", ") + missing[i];
        engine.printError(codes::argumentMissing, "cherimoya requires the call to '" + name + "' to pass " + list + ", please add an argument for " + (missing.size() == 1 ? "it" : "each"), span, declared);
    }
    return slots;
}

// checks a call: the callee has to be a function's name, and each argument has to match the input it goes to, where close is where the call's ) is, if it has one, and inputs gets the value each input takes
inline SemaType* Sema::checkCall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, std::optional<size_t> close, bool isPipe, SemaType* expected) {
    // object.name(args) calls a method, and a call by a method's name calls a function by that name, if there is one
    if (callee.kind == ExprKind::Member) {
        auto& member = static_cast<MemberExpr&>(callee);
        if (!member.object) return unpipedMethod(member);
        // a.cmp(b) is cmp(a, b), since cmp is Ordered's method, and a.partialCmp(b) is PartiallyOrdered's
        if (member.field == "cmp" || member.field == "partialCmp") {
            std::vector<Argument> all{{std::nullopt, member.object.get(), member.object->span}};
            all.insert(all.end(), args.begin(), args.end());
            return checkCmp(call, callee, all, span, member.field == "partialCmp");
        }
        if (isShowCall(member.field, args, 0)) return checkShow(call, *member.object);
        if (SemaType* shown = args.empty() ? checkShowArr(call, *member.object, member.field) : nullptr) return shown;
        if (SemaType* type = checkProtocolMethod(call, *member.object, member, args, span, inputs, expected)) return type;
        return checkMethod(*member.object, member, args, span);
    }
    if (SemaType* made = checkMaker(call, callee, args, expected, span)) return made;
    if (SemaType* read = checkInput(call, callee, args, expected, span)) return read;
    if (SemaType* answer = checkSyscall(call, callee, args, span)) return answer;
    if (SemaType* read = checkScan(call, callee, args, span)) return read;
    // a binding by the name is what's called, and isn't a function
    Symbol* bound = callee.kind == ExprKind::Identifier ? scope->lookup(static_cast<IdentifierExpr&>(callee).name) : nullptr;
    bool isBound = bound && bound->kind != SymbolKind::Function;
    if (callee.kind == ExprKind::Identifier && !isBound && isShowCall(static_cast<IdentifierExpr&>(callee).name, args, 1)) return checkShow(call, *args[0].value);
    // default() is whichever type's default is expected, unless a function by the name says otherwise
    if (callee.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(callee).name == "default" && args.empty() && !isPipe) {
        Symbol* own = scope->lookup("default");
        bool isMade = expected && own && own->kind == SymbolKind::Function && !isPoisoned(expected) && hasDefault(unview(expected));
        if (own == nullptr || isMade) return checkDefaultCall(call, callee, expected, span);
    }
    if (callee.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(callee).name == "len" && !args.empty() && scope->lookup("len") == nullptr && !methodCalls.count(&call)) return lenFunction(callee, args, span, isPipe);
    bool isNamed = std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); });
    if (callee.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(callee).name == "range" && !isPipe && !isNamed && !args.empty() && args.size() <= 3 && scope->lookup("range") == nullptr) return rangeFunction(args, span);
    // cmp(a, b) is Ordered's, and partialCmp(a, b) PartiallyOrdered's, for whichever type the two values are
    if (callee.kind == ExprKind::Identifier) {
        std::string_view called = static_cast<IdentifierExpr&>(callee).name;
        // a function by the name, which a program or a module can have, never takes two values of one type, since that's an ordering, so a call with two of one type is Ordered's cmp, and any other call is the function's
        bool isOrderingName = called == "cmp" || called == "partialCmp";
        auto own = isOrderingName ? scope->lookupFunctions(called) : std::vector<Symbol*>{};
        bool isOwnPair = std::any_of(own.begin(), own.end(), [](Symbol* f) { return static_cast<FunctionSemaType*>(f->type)->params.size() == 2; });
        bool isNamedArgs = std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); });
        bool isOrdering = scope->lookup(called) == nullptr || (!own.empty() && args.size() == 2 && !isOwnPair);
        if (isOrderingName && !isOrdering && isOwnPair && args.size() == 2 && !isNamedArgs) {
            size_t expectationsBefore = expectations.size();
            size_t freshBefore = fresh.size();
            auto [left, right] = checkOperands(*args[0].value, *args[1].value, nullptr);
            isOrdering = left == right && !isPoisoned(left);
            // what's written right there takes its type from the input it goes to, so the function's call checks it again
            if (!isOrdering) {
                for (auto& arg : args) {
                    Expr& e = *arg.value;
                    if (isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::StringLiteral || e.kind == ExprKind::Range || isVariantName(e)) e.type = nullptr;
                }
                expectations.resize(expectationsBefore);
                fresh.resize(freshBefore);
            }
        }
        if (isOrderingName && isOrdering) return checkCmp(call, callee, args, span, called == "partialCmp");
    }
    // i64(x) and u8(x) are conversions written the way another language writes them, and a defined type called on a value converts it
    if (callee.kind == ExprKind::Identifier && scope->lookup(static_cast<IdentifierExpr&>(callee).name) == nullptr) {
        std::string_view name = static_cast<IdentifierExpr&>(callee).name;
        if (SemaType* defined = definedType(name)) return checkNamedConversion(call, callee, defined, args, span);
        if (SemaType* converted = checkParamConversion(call, callee, args, span)) return converted;
        // a variant called like a function, Some(x), or another language's Ok(x) and Err(e), is a construction, where Ok is a Some and Err a None
        bool isVariantCall = !scope->lookupVariants(name).empty() || name == "Some" || name == "None" || name == "Ok" || name == "Err";
        if (isVariantCall && !isPipe) {
            std::string variant = name == "Ok" ? "Some" : name == "Err" ? "None" : std::string(name);
            std::string values;
            for (size_t i = 0; i < args.size(); i++) values += (i ? ", " : "") + textOf(args[i].value->span);
            std::string fixed = variant + " <- [" + values + "]";
            engine.printError(codes::maybeHabit, "cherimoya uses '" + fixed + "' for making a variant instead of '" + textOf(span) + "' as follows: " + fixed, span, {}, {{"Write '" + fixed + "'", {{span, fixed}}}});
            for (auto& arg : args) checkExpr(*arg.value);
            return context.semaError;
        }
        if (auto habit = typeHabit(name)) {
            for (auto& arg : args) checkExpr(*arg.value);
            habitSpan = span;
            SemaType* type = habitType(name, *habit, callee.span);
            habitSpan.reset();
            return asHandle(type) ? context.semaError : type;
        }
    }
    // a generic called with its types written, f[i64](x), is called by its name, and an argument already reported leaves its types unreported
    size_t errorsBefore = engine.errorCount();
    IndexExpr* written = writtenTypes(callee);
    Expr& named = written ? *written->object : callee;
    SemaType* type;
    if (named.kind == ExprKind::Identifier) {
        auto& id = static_cast<IdentifierExpr&>(named);
        auto candidates = scope->lookupFunctions(id.name);
        // a protocol's members and defaults are called like functions declared here, which they're never hidden by, since a type that defines one gets its own instead
        auto given = protocolFunctions(id.name);
        for (Symbol* own : witnessed(id.name)) given.push_back(own);
        bool isGiven = !given.empty() && (!candidates.empty() || scope->lookup(id.name) == nullptr);
        if (isGiven && candidates.empty()) {
            id.decl = given[0];
            uses.push_back({id.span, given[0], false});
            type = given[0]->type;
        } else {
            type = checkIdentifier(id, true);
        }
        if (isGiven) candidates.insert(candidates.end(), given.begin(), given.end());
        // an overloaded name calls the one of its functions the arguments pick
        if ((candidates.size() > 1 || isGiven) && id.decl) {
            Symbol* chosen = chooseOverload(id, candidates, args, span, inputs, expected);
            if (chosen == nullptr) {
                for (auto& arg : args) {
                    if (!arg.value->type) checkExpr(*arg.value);
                }
                callee.type = named.type = context.semaError;
                return context.semaError;
            }
            for (auto use = uses.rbegin(); use != uses.rend(); use++) {
                if (use->span.start == id.span.start && use->symbol == id.decl) {
                    use->symbol = chosen;
                    break;
                }
            }
            id.decl = chosen;
            type = chosen->type;
        }
    } else if (named.kind == ExprKind::TypeExpr) {
        return checkConversion(static_cast<TypeExprExpr&>(named), args, span);
    } else {
        type = unsupported(codes::calleeName, "calling anything but a function's name", named.span);
    }
    Symbol* function = named.kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(named).decl : nullptr;
    bool isFunction = function && function->kind == SymbolKind::Function && type->kind == SemaTypeKind::Function;
    std::vector<std::optional<size_t>> slots(args.size());
    if (isFunction) {
        slots = matchArguments(*function, args, span, inputs);
        std::vector<CallArg> recorded;
        for (size_t i = 0; i < args.size(); i++) recorded.push_back({args[i].span, args[i].name.has_value(), slots[i]});
        calls.push_back({span, function, recorded, close, isPipe});
    }
    // a function that isn't generic takes no types, so it's called without them
    if (written && !(isFunction && isGeneric(*function->function))) {
        Span brackets{written->object->span.end, written->span.end};
        engine.printError(codes::typeArgumentCount, "cherimoya requires '" + textOf(named.span) + "' to be given no types, please remove '" + textOf(brackets) + "', since it isn't generic", brackets, {}, {{"Remove '" + textOf(brackets) + "'", {{brackets, ""}}}});
        written = nullptr;
    }
    // a generic's call works out its types, and calls its copy for them once they're all known
    if (isFunction && isGeneric(*function->function)) {
        type = specialize(static_cast<IdentifierExpr&>(named), written, *function, *static_cast<FunctionSemaType*>(type), args, slots, expected, span, errorsBefore);
        if (type == nullptr) {
            for (auto& arg : args) {
                if (!arg.value->type) checkExpr(*arg.value);
            }
            callee.type = named.type = context.semaError;
            return context.semaError;
        }
        function = static_cast<IdentifierExpr&>(named).decl;
    }
    callee.type = named.type = type;
    // each argument takes the type of the input it goes to, when it goes to one
    auto fnType = isFunction ? static_cast<FunctionSemaType*>(type) : nullptr;
    std::vector<SemaType*> actual;
    for (size_t i = 0; i < args.size(); i++) {
        SemaType* parameter = slots[i] ? unview(fnType->params[*slots[i]]) : nullptr;
        // the first argument is already checked when the call was looked at as a method's first
        actual.push_back(args[i].value->type ? args[i].value->type : checkExpr(*args[i].value, parameter));
        // chars only go where bytes are wanted when nothing can write them there, since bytes that aren't ASCII would break the chars, whether they're passed as they are or lent
        if (parameter && parameter != actual.back()) {
            bool isLentAcross = isLendable(parameter, actual.back()) && asArray(actual.back())->element != asHeapArray(parameter)->element;
            auto& input = function->function->inputs[*slots[i]];
            auto levels = mutabilityOf(input.type.get(), parameter);
            bool writes = !isTaking(input) && std::find(levels.begin() + 1, levels.end(), true) != levels.end();
            if (writes && (isWidening(parameter, actual.back()) || isLentAcross)) {
                mismatch(parameter, actual.back(), args[i].value->span);
                continue;
            }
        }
        // a fixed array goes to an input that borrows an arr[T] of its elements by lending it, where it already is
        if (parameter && isLendable(parameter, actual.back()) && !isTaking(function->function->inputs[*slots[i]])) {
            lent.insert(args[i].value);
            continue;
        }
        // an argument its call picked a wider type for converts to it
        if (auto wide = widened.find(args[i].value); wide != widened.end() && wide->second == parameter) continue;
        if (parameter && !isCompatible(parameter, actual.back(), args[i].value)) mismatch(parameter, actual.back(), args[i].value->span);
    }
    if (isFunction) passArguments(call, *function, *fnType, args, slots);
    if (type == context.semaError) return context.semaError;
    if (type->kind != SemaTypeKind::Function) {
        engine.printError(codes::calleeFunction, "cherimoya requires a call's callee to be a function, please call a function by name", callee.span);
        return context.semaError;
    }
    bool neverReturns = std::find(actual.begin(), actual.end(), context.semaNever) != actual.end();
    return neverReturns ? context.semaNever : unview(static_cast<FunctionSemaType*>(type)->returns);
}

// picks which of an overloaded name's functions a call calls: the ones its arguments fit by how many there are and what they're named, then by what they are, first input first, where one taking each argument as it is beats one it flows into, and a function that isn't generic one that is, and a call with no arguments picks by the type expected
inline Symbol* Sema::chooseOverload(IdentifierExpr& name, const std::vector<Symbol*>& candidates, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, SemaType* expected) {
    std::string spelled(name.name);
    auto takes = [&](Symbol* candidate) {
        std::string shown;
        auto& signature = static_cast<FunctionSemaType&>(*candidate->type);
        if (signature.params.empty()) return Note{"'" + spelled + "' yields '" + unview(signature.returns)->toString() + "' here", candidate->span};
        for (SemaType* param : signature.params) shown += (shown.empty() ? "" : ", ") + unview(param)->toString();
        return Note{"'" + spelled + "' takes [" + shown + "] here", candidate->span};
    };
    // a construction written as an argument without its parentheses reads as a named one, which is reported the same whichever function it's for
    for (auto& arg : args) {
        if (arg.name && definedType(arg.name->text)) {
            matchArguments(*candidates[0], args, span, inputs);
            return nullptr;
        }
    }
    std::vector<Symbol*> shaped;
    for (Symbol* candidate : candidates) {
        if (engine.muted([&] { matchArguments(*candidate, args, span, inputs); }) == 0) shaped.push_back(candidate);
    }
    // a bare variant whose sum isn't in scope is one of the sums the candidates take, which only being tried against each says
    auto isTheirVariant = [&](Expr& e) {
        const Expr* named = e.kind == ExprKind::Construct ? static_cast<const ConstructExpr&>(e).target.get() : &e;
        if (named->kind != ExprKind::Identifier) return false;
        std::string_view variant = static_cast<const IdentifierExpr&>(*named).name;
        if (scope->lookup(variant)) return false;
        return std::any_of(candidates.begin(), candidates.end(), [&](Symbol* candidate) {
            auto& params = static_cast<FunctionSemaType&>(*candidate->type).params;
            return std::any_of(params.begin(), params.end(), [&](SemaType* param) { SumSemaType* sum = asSum(unview(param)); return sum && sum->variant(variant); });
        });
    };
    // what's written right there takes its type from where it goes, so it's only tried against each one
    auto isWritten = [&](Expr& e) { return isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::StringLiteral || e.kind == ExprKind::Range || isVariantName(e) || isTheirVariant(e); };
    for (auto& arg : args) {
        if (!arg.value->type && !isWritten(*arg.value)) checkExpr(*arg.value);
    }
    std::vector<Symbol*> fitting;
    std::vector<Symbol*> exact;
    std::optional<std::pair<Symbol*, Given>> unfollowed;
    // an input takes a value that flows into it, or a fixed array that's lent to an input borrowing an arr[T] of its elements
    auto accepts = [&](const Symbol& candidate, size_t slot, SemaType* param, SemaType* actual, Expr& value) {
        return isCompatible(param, actual, &value) || (isLendable(param, actual) && !isTaking(candidate.function->inputs[slot]));
    };
    for (Symbol* candidate : shaped) {
        auto slots = matchArguments(*candidate, args, span, inputs);
        auto& signature = static_cast<FunctionSemaType&>(*candidate->type);
        bool isGenericOne = isGeneric(*candidate->function);
        bool fits = true;
        bool isExact = !isGenericOne;
        for (size_t i = 0; i < args.size() && fits; i++) {
            if (!slots[i]) continue;
            SemaType* param = unview(signature.params[*slots[i]]);
            Expr& value = *args[i].value;
            if (!value.type) {
                // tried against this input, then left for the call to check against the one chosen
                size_t expectationsBefore = expectations.size();
                size_t freshBefore = fresh.size();
                SemaType* natural = nullptr;
                engine.muted([&] { natural = checkExpr(value); });
                value.type = nullptr;
                size_t errors = engine.muted([&] {
                    SemaType* tried = checkExpr(value, isGenericOne ? nullptr : param);
                    if (!isGenericOne && !accepts(*candidate, *slots[i], param, tried, value)) mismatch(param, tried, value.span);
                });
                value.type = nullptr;
                // a literal is exactly what it is with nothing expected, 3 an i64 and 1.5 an f64
                isExact = isExact && natural == param;
                expectations.resize(expectationsBefore);
                fresh.resize(freshBefore);
                fits = errors == 0;
                continue;
            }
            if (isPoisoned(value.type)) return nullptr;
            if (isGenericOne) {
                fits = this->fits(param, value.type);
            } else {
                fits = accepts(*candidate, *slots[i], param, value.type, value);
                isExact = isExact && param == value.type;
            }
        }
        // a default fits only a type that follows its protocol, which one in force for it does
        if (fits && defaultOf.count(candidate->function)) {
            auto given = followingGiven(candidate, args, slots);
            if (given && !follows(defaultOf[candidate->function], *given)) {
                if (!unfollowed) unfollowed = {candidate, *given};
                fits = false;
            }
        }
        if (!fits) continue;
        fitting.push_back(candidate);
        if (isExact) exact.push_back(candidate);
    }
    // nothing to pick by, so what's expected picks
    if (args.empty() && fitting.size() > 1 && expected) {
        std::vector<Symbol*> yielding;
        for (Symbol* candidate : fitting) {
            if (isCompatible(expected, unview(static_cast<FunctionSemaType*>(candidate->type)->returns))) yielding.push_back(candidate);
        }
        fitting = yielding;
        exact.clear();
    }
    if (exact.size() == 1) return exact[0];
    std::vector<Symbol*> plain;
    for (Symbol* candidate : fitting) {
        if (!isGeneric(*candidate->function)) plain.push_back(candidate);
    }
    if (exact.empty() && plain.size() == 1) return plain[0];
    if (fitting.size() == 1) return fitting[0];
    std::vector<Note> notes;
    // what a default was called on that doesn't follow its protocol is told what it's missing
    if (fitting.empty() && unfollowed) {
        NamedSemaType* protocol = defaultOf[unfollowed->first->function];
        requireFollows(unfollowed->second.types[protocols[protocol].params[0]->type], protocol, unfollowed->second, span);
        return nullptr;
    }
    if (fitting.empty()) {
        for (Symbol* candidate : candidates) notes.push_back(takes(candidate));
        std::string given;
        for (auto& arg : args) given += (given.empty() ? "" : ", ") + (arg.value->type ? arg.value->type->toString() : textOf(arg.value->span));
        engine.printError(codes::overloadNone, "cherimoya expected arguments one of the functions named '" + spelled + "' takes, got [" + given + "] instead", span, notes);
        return nullptr;
    }
    for (Symbol* candidate : exact.size() > 1 ? exact : fitting) notes.push_back(takes(candidate));
    std::string fix = args.empty() ? "please write the type it should yield where it goes, since it takes nothing to pick by" : "please convert an argument so only one takes it, since more than one does";
    engine.printError(codes::overloadAmbiguous, "cherimoya requires a call to '" + spelled + "' to pick one of the functions by that name, " + fix, span, notes);
    return nullptr;
}
