#pragma once

#include "core.hpp"

// how many bytes a value of a type takes, which is what decides whether a handle fits on the stack, where a bool takes a byte the way it's stored
inline uint64_t Sema::byteSize(SemaType* type) {
    if (IntSemaType* integer = asInt(type)) return integer->bits / 8;
    if (FloatSemaType* floating = asFloat(type)) {
        switch (floating->format) {
            case FloatFormat::E4M3: case FloatFormat::E5M2: return 1;
            case FloatFormat::Half: case FloatFormat::BFloat: return 2;
            case FloatFormat::Single: return 4;
            case FloatFormat::Double: return 8;
            case FloatFormat::Quad: return 16;
        }
    }
    if (ArraySemaType* array = asArray(type)) return array->size * byteSize(array->element);
    if (asHeapArray(type)) return 16;
    if (asPointer(type)) return 8;
    if (type == context.semaRune) return 4;
    return 1;
}

// how many elements a handle made by calling its type holds, when the program knows when it compiles: a pointer's one value, a fixed array's elements, or n for an n that folds, or nothing for any other expression
inline std::optional<uint64_t> Sema::madeCount(const Expr& e) {
    if (!madeAs(e) || !asHandle(e.type)) return std::nullopt;
    auto& handle = *asHandle(e.type);
    const Expr* first = nullptr;
    if (e.kind == ExprKind::Call) {
        auto& call = static_cast<const CallExpr&>(e);
        if (call.args.empty()) return std::nullopt;
        first = call.args[0].value.get();
    } else {
        auto& pipe = static_cast<const PipeExpr&>(e);
        first = pipe.op.kind == TokenKind::PipeFwd ? pipe.lhs.get() : pipe.rhs.get();
    }
    if (handle.handle == HandleKind::Pointer) return 1;
    if (ArraySemaType* fixed = asArray(first->type); fixed && fixed->element == handle.element) return fixed->size;
    return std::nullopt;
}

// checks whether a type is mutable as a whole value: mut i64, mut arr[3, i64], which can be replaced, or mut with the type left to inference
inline bool Sema::isMut(const Type& t) {
    if (t.kind == TypeKind::Refined) return isMut(*static_cast<const RefinedType&>(t).inner);
    if (t.kind != TypeKind::Qualified) return false;
    return static_cast<const QualifiedType&>(t).position != QualPosition::Elements;
}

// what a binding of a type can write, the binding itself first and then each level in, an array's elements or a pointer's value, outermost first, from where mut sits: mut arr[2, arr[3, i64]] replaces the whole, arr[2, mut arr[3, i64]] writes the outer level, ptr[mut i64] writes the value, and a bare mut on a type left to inference writes everything, where an input's unscoped comes before all of it
inline std::vector<bool> Sema::mutabilityOf(const Type* t, SemaType* type) {
    size_t depth = 0;
    for (auto inner = elementOf(type); inner; inner = elementOf(inner)) depth++;
    std::vector<bool> levels(depth + 1, false);
    if (t && t->kind == TypeKind::Mode) t = static_cast<const ModeType&>(*t).inner.get();
    if (t) levels[0] = isMut(*t);
    while (t && t->kind == TypeKind::Refined) t = static_cast<const RefinedType&>(*t).inner.get();
    if (t && t->kind == TypeKind::Qualified) {
        auto& qualified = static_cast<const QualifiedType&>(*t);
        if (!qualified.inner) return std::vector<bool>(depth + 1, true);
        t = qualified.inner.get();
    }
    for (size_t level = 1; level <= depth && t && t->kind == TypeKind::Handle; level++) {
        const Type* inner = static_cast<const HandleType&>(*t).inner.get();
        if (inner && inner->kind == TypeKind::Qualified && static_cast<const QualifiedType&>(*inner).position == QualPosition::Elements) {
            levels[level] = true;
            inner = static_cast<const QualifiedType&>(*inner).inner.get();
        }
        t = inner;
    }
    return levels;
}

// the value of an integer expression the program knows when it compiles, which is all an array's size or a constant index can be: an integer literal, an immutable binding whose initializer folds, and + - * / % over those, or nothing for anything else, including a result below zero
inline std::optional<uint64_t> Sema::fold(const Expr& e, bool isHoisting) {
    switch (e.kind) {
        case ExprKind::IntLiteral: {
            auto [radix, digits] = literalDigits(static_cast<const IntLiteralExpr&>(e).literal);
            uint64_t value = 0;
            for (char c : digits) {
                if (value > (UINT64_MAX - hexValue(c)) / radix) return std::nullopt;
                value = value * radix + hexValue(c);
            }
            return value;
        }
        // a name is found by its symbol once it's checked, and by name while constants are hoisted, before anything has a symbol
        case ExprKind::Identifier: {
            auto& identifier = static_cast<const IdentifierExpr&>(e);
            if (isHoisting) return scope->lookupConstant(identifier.name);
            auto found = constants.find(identifier.decl);
            if (found == constants.end()) return std::nullopt;
            return found->second;
        }
        case ExprKind::Binary: {
            auto& binary = static_cast<const BinaryExpr&>(e);
            auto lhs = fold(*binary.lhs, isHoisting);
            auto rhs = fold(*binary.rhs, isHoisting);
            if (!lhs || !rhs) return std::nullopt;
            switch (binary.op.kind) {
                case TokenKind::Plus: return *lhs + *rhs >= *lhs ? std::optional<uint64_t>(*lhs + *rhs) : std::nullopt;
                case TokenKind::Minus: return *lhs >= *rhs ? std::optional<uint64_t>(*lhs - *rhs) : std::nullopt;
                case TokenKind::Star: return *rhs == 0 || *lhs <= UINT64_MAX / *rhs ? std::optional<uint64_t>(*lhs * *rhs) : std::nullopt;
                case TokenKind::Slash: return *rhs ? std::optional<uint64_t>(*lhs / *rhs) : std::nullopt;
                case TokenKind::Percent: return *rhs ? std::optional<uint64_t>(*lhs % *rhs) : std::nullopt;
                default: return std::nullopt;
            }
        }
        default:
            return std::nullopt;
    }
}

// whether an expression fold could read uses a generic's comptime integer, in the generic, where it has no value, or in a copy, where it's a constant
inline bool Sema::usesSize(const Expr& e) {
    if (e.kind == ExprKind::Identifier) {
        const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
        return sizeParams.count(symbol) > 0 || copyValues.count(symbol) > 0;
    }
    if (e.kind == ExprKind::Binary) return usesSize(*static_cast<const BinaryExpr&>(e).lhs) || usesSize(*static_cast<const BinaryExpr&>(e).rhs);
    return false;
}

// the N in arr[N, T], which has to be known when the program compiles: an integer literal, or an immutable binding whose initializer folds to one, where a bare name reaches sema as a type, since arr[A, T] could name an allocator
inline std::optional<uint64_t> Sema::arraySize(const GenericArg& arg, Span span) {
    std::optional<uint64_t> size;
    if (arg.value) {
        checkExpr(*arg.value);
        size = fold(*arg.value);
    } else if (arg.type && arg.type->kind == TypeKind::Named) {
        auto& named = static_cast<const NamedType&>(*arg.type);
        if (named.path.size() == 1 && named.args.empty()) {
            if (Symbol* symbol = scope->lookup(named.path[0].text)) uses.push_back({arg.type->span, symbol, false});
            size = scope->lookupConstant(named.path[0].text);
        }
    }
    if (!size) engine.printError(codes::arraySizeKnown, "cherimoya requires an array's size to be known when the program compiles, please use an integer literal or an immutable binding of one", span);
    return size;
}

// turns a parsed type into a sema type, or null when the type is left to inference (let x :: mut <- 5), where refinements resolve to their base type and their predicates are checked once the subject is in scope
inline SemaType* Sema::resolveType(const Type& t) {
    // the outermost type is what a habit's message rewrites, when nothing around it, like a binding, says more
    if (typeDepth == 0 && !habitSpan) outerType = t.span;
    struct Depth { size_t& depth; ~Depth() { depth--; } } depth{++typeDepth};
    // only an input's, a binding's, or an output's own type can have a mode, not anything inside it
    bool isInput = isResolvingInput;
    std::string_view holder = isInput ? "input" : modeOwner;
    isResolvingInput = false;
    modeOwner = "";
    switch (t.kind) {
        case TypeKind::Named: {
            auto& named = static_cast<const NamedType&>(t);
            if (named.path.size() == 1 && named.args.empty()) {
                auto name = named.path[0].text;
                if (IntSemaType* integer = context.intType(name)) return integer;
                if (FloatSemaType* floating = context.floatType(name)) return floating;
                if (name == "bool") return context.semaBool;
                if (name == "fool") return context.semaFool;
                if (name == "tool") return context.semaTool;
                if (name == "ascii") return context.semaAscii;
                if (name == "rune") return context.semaRune;
                if (auto habit = typeHabit(name)) return habitType(name, *habit, t.span);
                // one a program declares by the name is its own type
                Symbol* declared = scope->lookupTypeSymbol(name);
                if (auto takes = protocolTakes(name); takes && (!declared || langSymbols.count(declared))) {
                    engine.printError(codes::protocolType, "cherimoya doesn't support '" + std::string(name) + "' as a type yet, which will take " + takes->first + ", please " + takes->second, t.span);
                    return context.semaError;
                }
            }
            if (named.path.size() == 1 && named.path[0].text == "range") return resolveRange(named);
            // Maybe and Some are the prelude's unless something visible here has the name, which a program's own or one it imports does, but not the prelude's own declaration of Maybe, which is the one built in
            bool isMaybeName = named.path.size() == 1 && (named.path[0].text == "Maybe" || named.path[0].text == "Some");
            if (isMaybeName && (!scope->lookupTypeSymbol(named.path[0].text) || isPrelude)) return resolveMaybe(named);
            if (named.path.size() == 1) {
                if (Symbol* defined = scope->lookupTypeSymbol(named.path[0].text)) {
                    uses.push_back({tokSpan(named.path[0]), defined, false});
                    NamedSemaType* generic = asNamed(defined->type);
                    // a protocol is what a type follows, which a type that holds any of them waits for vtables
                    if (generic && generic->form == NamedForm::Protocol) return unsupported(codes::protocolValues, "a protocol as a type", t.span);
                    if (generic && generic->isGeneric()) return resolveTypeCopy(generic, named);
                    if (!named.args.empty()) {
                        Span brackets{tokSpan(named.path[0]).end, t.span.end};
                        engine.printError(codes::typeArgumentCount, "cherimoya requires '" + std::string(named.path[0].text) + "' to be given no types, please remove '" + textOf(brackets) + "', since it isn't generic", brackets, {}, {{"Remove '" + textOf(brackets) + "'", {{brackets, ""}}}});
                        return context.semaError;
                    }
                    return defined->type;
                }
            }
            // a type from another module waits for modules
            if (named.path.size() > 1) return unsupported(codes::modules, "naming a module where a type is used", t.span);
            std::string name(named.path[0].text);
            // another language's optional or result type is a Maybe, which takes the same types in the same order
            // Rust's Option and Result, Java's Optional, OCaml's option and result, and C#'s Nullable, with or without its types
            bool isResult = name == "Result" || name == "result";
            if (name == "Option" || name == "option" || name == "Optional" || name == "optional" || name == "Nullable" || isResult) {
                std::string what = isResult ? "a value or why there's none" : "a value that may be missing";
                std::string fixed = named.args.empty() ? (isResult ? "Maybe[T, E]" : "Maybe[T]") : "Maybe" + textOf(Span{tokSpan(named.path[0]).end, t.span.end});
                // angle brackets are fixed on their own (P066), so the message shows the brackets they'll be
                for (char& c : fixed) c = c == '<' ? '[' : c == '>' ? ']' : c;
                std::vector<Fix> fixes;
                if (!named.args.empty()) fixes.push_back({"Write 'Maybe'", {{tokSpan(named.path[0]), "Maybe"}}});
                engine.printError(codes::maybeHabit, "cherimoya uses '" + fixed + "' for " + what + " instead of '" + name + "' as follows: " + fixed, tokSpan(named.path[0]), {}, fixes);
                return named.args.empty() ? context.semaError : resolveMaybe(named);
            }
            engine.printError(codes::undefinedType, "cherimoya requires a type to be defined to use it, please define '" + name + "' with 'type " + name + " <- ...;'", tokSpan(named.path[0]));
            return context.semaError;
        }
        // where mut sits decides what a binding can write, which mutabilityOf reads, so the type is the same either way
        case TypeKind::Qualified: {
            auto& qualified = static_cast<const QualifiedType&>(t);
            return qualified.inner ? resolveType(*qualified.inner) : nullptr;
        }
        case TypeKind::Refined:
            return resolveType(*static_cast<const RefinedType&>(t).inner);
        // arr[N, T] is a fixed array, and arr[T] without a size, or ptr[T], is a handle to memory on the heap, where what's in brackets on a handle names an allocator, which come later
        case TypeKind::Handle: {
            auto& handle = static_cast<const HandleType&>(t);
            if (handle.handle.kind == TokenKind::KwAddr) return resolveAddress(handle);
            bool isPointer = handle.handle.kind == TokenKind::KwPtr;
            if (isPointer && handle.arg) return unsupported(codes::allocators, "allocators", t.span);
            std::optional<uint64_t> size;
            // arr[N, T] with a comptime integer parameter N is sized by it, which only an unsigned one can be
            if (handle.arg && handle.arg->type && handle.arg->type->kind == TypeKind::Named) {
                auto& named = static_cast<NamedType&>(*handle.arg->type);
                if (named.args.empty() && named.path.size() == 1) {
                    auto* symbol = scope->lookup(named.path[0].text);
                    auto found = sizeParams.find(symbol);
                    if (found != sizeParams.end()) {
                        uses.push_back({named.span, symbol, false});
                        auto& integerType = static_cast<IntSemaType&>(*symbol->type);
                        if (integerType.isSigned) {
                            engine.printError(codes::sizeUnsigned, "cherimoya requires '" + std::string(named.path[0].text) + "' to be unsigned to size an array, please declare it '[" + std::string(named.path[0].text) + " :: i64u]', since a size below 0 means nothing", named.span);
                            return context.semaError;
                        }
                        SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
                        if (element == nullptr || isPoisoned(element)) return context.semaError;
                        return context.sizedArrayType(element, found->second);
                    }
                }
            }
            if (handle.arg) {
                size = arraySize(*handle.arg, handle.arg->value ? handle.arg->value->span : handle.arg->type->span);
                if (!size) return context.semaError;
            }
            SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
            if (element == nullptr || isPoisoned(element)) return context.semaError;
            if (size) return context.arrayType(element, *size);
            return context.handleType(isPointer ? HandleKind::Pointer : HandleKind::Array, element);
        }
        // an input can be unscoped, which takes over what it's given, and everything else waits for ownership's modes
        // an input, a binding, or an output can be a view, peek, which has the type of what it views, or unscoped, which owns heap memory it has to move on, where wit's verifier-only values wait for contracts
        case TypeKind::Mode: {
            auto& mode = static_cast<const ModeType&>(t);
            if (mode.mode.kind == TokenKind::KwWit) return unsupported(codes::witMode, "'wit'", t.span);
            if (holder.empty()) return unsupported(codes::modePosition, "'" + std::string(mode.mode.text) + "' on anything but an input, a binding, or an output", t.span);
            // a binding is already scoped, and an output is its caller's, so only an input can be scoped
            if (mode.mode.kind == TokenKind::KwScoped && holder != "input") {
                std::string why = holder == "output" ? "an output is its caller's to free" : "a binding is already freed at the end of its scope";
                engine.printError(codes::scopedInput, "cherimoya requires 'scoped' to be on an input, please remove it, since " + why, tokSpan(mode.mode), {}, {{"Remove 'scoped'", {{Span{mode.mode.loc, mode.inner ? mode.inner->span.start : tokSpan(mode.mode).end}, ""}}}});
                return context.semaError;
            }
            SemaType* inner = mode.inner ? resolveType(*mode.inner) : nullptr;
            // a copy's type parameter can be an i64, which its generic was already checked as able to be anything
            bool isTaking = mode.mode.kind == TokenKind::KwUnscoped || mode.mode.kind == TokenKind::KwScoped;
            if (isTaking && copying == 0 && inner && !isPoisoned(inner) && !owns(inner)) {
                std::string word(mode.mode.text);
                engine.printError(codes::unscopedOwns, "cherimoya requires " + std::string(word == "scoped" ? "a scoped " : "an unscoped ") + std::string(holder) + " to hold an array or a pointer, please remove '" + word + "'", tokSpan(mode.mode));
                return context.semaError;
            }
            return inner;
        }
        // [i64, f64] is a tuple, [i64, i64] is arr[2, i64], the same type spelled as a tuple, and [] is ()
        case TypeKind::Tuple: {
            std::vector<SemaType*> elements;
            for (auto& element : static_cast<const TupleType&>(t).elems) {
                SemaType* resolved = resolveType(*element);
                if (!resolved || isPoisoned(resolved)) return context.semaError;
                elements.push_back(resolved);
            }
            // the empty tuple holds nothing, which is what () is
            if (elements.empty()) return context.semaVoid;
            return context.tupleType(elements);
        }
        // [x :: f64, y :: f64] is a record, its fields in the order they're written, where only a type definition's record can give a field a default, since a record written anywhere else is only its shape
        case TypeKind::Record: {
            bool isDefinition = isDefiningProduct;
            isDefiningProduct = false;
            std::vector<SemaType*> elements;
            std::vector<std::string> names;
            bool isWrong = false;
            for (auto& field : static_cast<const RecordType&>(t).fields) {
                std::string name(field.name.text);
                if (std::find(names.begin(), names.end(), name) != names.end()) {
                    engine.printError(codes::fieldsDistinct, "cherimoya requires a record's fields to have distinct names, please rename this '" + name + "'", tokSpan(field.name));
                    isWrong = true;
                }
                if (field.fallback && !isDefinition) {
                    engine.printError(codes::fieldDefault, "cherimoya requires a field's default to be in a type definition, please define the record with 'type Name <- [...];', since a record written anywhere else is only its shape", field.fallback->span);
                    isWrong = true;
                }
                SemaType* type = field.type ? resolveType(*field.type) : nullptr;
                if (type == nullptr || isPoisoned(type)) isWrong = true;
                elements.push_back(type);
                names.push_back(name);
            }
            if (isWrong) return context.semaError;
            return context.recordType(elements, names);
        }
        default:
            return context.semaError;
    }
}

// resolves the built-in sum, Maybe[T] or Maybe[T, E], where Maybe[T] is Maybe[T, void], or Some[T], a T known to be there
inline SemaType* Sema::resolveMaybe(const NamedType& named) {
    bool isSome = named.path[0].text == "Some";
    std::string shape = isSome ? "'Some[T]'" : "'Maybe', 'Maybe[T]', or 'Maybe[T, E]'";
    if ((isSome && named.args.empty()) || named.args.size() > (isSome ? 1u : 2u)) {
        engine.printError(codes::maybeTypeArgs, "cherimoya expected " + std::string(isSome ? "1 type" : "at most 2 types") + " in " + shape + ", got " + std::to_string(named.args.size()) + " instead", named.span);
        return context.semaError;
    }
    std::vector<SemaType*> types;
    for (auto& arg : named.args) {
        if (!arg.type) {
            engine.printError(codes::maybeTypeArgs, "cherimoya expected a type in " + shape + ", got '" + textOf(arg.value->span) + "' instead", arg.value->span);
            return context.semaError;
        }
        SemaType* type = resolveType(*arg.type);
        if (type == nullptr || isPoisoned(type)) return context.semaError;
        types.push_back(type);
    }
    if (isSome) return context.someType(types[0]);
    // what isn't said holds nothing, so Maybe alone is Some | None
    return context.maybeType(types.empty() ? context.semaVoid : types[0], types.size() > 1 ? types[1] : context.semaVoid);
}

// resolves a range type, range[T], whose elements are integers, characters, floats, or fools
inline SemaType* Sema::resolveRange(const NamedType& named) {
    if (named.args.size() != 1) {
        engine.printError(codes::rangeTypeArgs, "cherimoya expected 1 type in 'range[T]', got " + std::to_string(named.args.size()) + " instead", named.span);
        return context.semaError;
    }
    auto& arg = named.args[0];
    if (!arg.type) {
        engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + textOf(arg.value->span) + "' instead", arg.value->span);
        return context.semaError;
    }
    SemaType* element = resolveType(*arg.type);
    if (element == nullptr || isPoisoned(element)) return context.semaError;
    if (!isRangeElement(element)) {
        engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + element->toString() + "' instead", arg.type->span);
        return context.semaError;
    }
    return context.rangeType(element);
}

// checks whether a type can be a range's elements: an integer, a character, a float, or a fool
inline bool Sema::isRangeElement(SemaType* type) {
    // a type parameter counts when everything it can be does, so one bounded by a number protocol
    if (!assumedTypes(type).empty()) return true;
    return asInt(type) || isCharacter(type) || asFloat(type) || isFool(type) || isEnumType(type);
}

// whether a type is a Maybe whose None holds an error, Maybe[T, E], which can't be discarded
inline bool Sema::holdsError(SemaType* type) {
    SumSemaType* maybe = asMaybe(type);
    return maybe && !asNamed(type) && !maybe->variants[SumSemaType::noneIndex].elements.empty();
}

// whether a type is an enum, a sum whose variants hold nothing, which counts and ranges by its variants' order
inline bool Sema::isEnumType(SemaType* type) {
    SumSemaType* sum = asSum(type);
    return sum && sum->isEnum() && asNamed(type) && asNamed(type)->form == NamedForm::Sum;
}

// the type a range's length is, the unsigned integer as wide as its elements, so a range of i8 is counted by an i8u, where a char and a fool take a byte, a rune 32 bits, and a float its encoding's width
inline IntSemaType* Sema::lengthType(SemaType* element) {
    unsigned bits = 8;
    if (IntSemaType* integer = asInt(element)) bits = integer->bits;
    if (element == context.semaRune) bits = 32;
    if (FloatSemaType* floating = asFloat(element)) bits = byteSize(floating) * 8;
    if (isEnumType(element)) bits = asSum(element)->variants.size() <= 256 ? 8 : asSum(element)->variants.size() <= 65536 ? 16 : 32;
    return context.intType("i" + std::to_string(bits) + "u");
}

// resolves an address type, addr[T], which names a place of T
inline SemaType* Sema::resolveAddress(const HandleType& handle) {
    SemaType* named = handle.inner ? resolveType(*handle.inner) : nullptr;
    if (named == nullptr || isPoisoned(named)) return context.semaError;
    // a pointer's address is what it points at, so an address never names a pointer
    if (HandleSemaType* pointer = asPointer(named)) {
        engine.printError(codes::addressOfPointer, "cherimoya requires an address to name what a pointer points at, please write 'addr[" + pointer->element->toString() + "]'", handle.span);
        return context.semaError;
    }
    return context.addressType(named);
}

// checks every refinement predicate in a type against its subject: the subject's own name on parameters, or the binder
inline void Sema::checkRefinements(const Type& t, Symbol* subject) {
    if (t.kind == TypeKind::Qualified) {
        auto& qualified = static_cast<const QualifiedType&>(t);
        if (qualified.inner) checkRefinements(*qualified.inner, subject);
        return;
    }
    if (t.kind != TypeKind::Refined) return;
    auto& refined = static_cast<const RefinedType&>(t);
    checkRefinements(*refined.inner, subject);
    inScope(refined.span, [&] {
        if (refined.binder) scope->insert(makeSymbol(refined.binder->text, SymbolKind::Binding, subject->type, {false}, tokSpan(*refined.binder)));
        expectBool(*refined.predicate, "a refinement");
    });
}

// makes a binding or parameter mutable where it's declared: mut goes in front of its type, or :: mut after its name when it has none, where making its elements writable only has a fix when it has no type, since a bare mut writes every level
inline std::vector<Fix> Sema::mutability(const Symbol& symbol, bool isElements) {
    std::string_view text = engine.getManager().text();
    size_t at = symbol.span.end;
    while (at < text.size() && text[at] == ' ') at++;
    std::string title = "Make '" + std::string(symbol.name) + "' mutable";
    if (text.compare(at, 2, "::") == 0) {
        at += 2;
        while (at < text.size() && text[at] == ' ') at++;
        if (isElements) return {};
        return {{title, {insertion(at, "mut ")}}};
    }
    if (text.compare(at, 2, "<-") == 0) return {{title, {insertion(symbol.span.end, " :: mut")}}};
    return {};
}

// turns a function's outputs into the type it yields: () is void, never is never, and one output is that output's type
inline SemaType* Sema::outputType(const FnDecl& fn) {
    if (fn.isNever) return context.semaNever;
    if (fn.outputs.empty()) return context.semaVoid;
    // several outputs are yielded as a pack, [q, r] -|, so the function yields a tuple of their types
    if (fn.outputs.size() > 1) {
        std::vector<SemaType*> elements;
        for (auto& output : fn.outputs) {
            if (!output.type) {
                engine.printError(codes::signatureTyped, "cherimoya requires every output to have a type, please write '" + std::string(output.name.text) + " :: i64'", tokSpan(output.name));
                return context.semaError;
            }
            modeOwner = "output";
            habitSpan = Span{output.name.loc, output.type->span.end};
            SemaType* type = resolveType(*output.type);
            habitSpan.reset();
            if (!type || isPoisoned(type)) return context.semaError;
            if (modeOf(output.type.get()) == TokenKind::KwPeek) return unsupported(codes::multipleOutputs, "a view among several outputs", output.type->span);
            elements.push_back(type);
        }
        return context.tupleType(elements);
    }
    auto& output = fn.outputs[0];
    if (!output.type) {
        engine.printError(codes::signatureTyped, "cherimoya requires every output to have a type, please write '" + std::string(output.name.text) + " :: i64'", tokSpan(output.name));
        return context.semaError;
    }
    modeOwner = "output";
    habitSpan = Span{output.name.loc, output.type->span.end};
    auto type = resolveType(*output.type);
    habitSpan.reset();
    if (!type) return context.semaError;
    // a view is yielded as the address of what it views
    if (!isPoisoned(type) && modeOf(output.type.get()) == TokenKind::KwPeek) return context.viewType(type);
    return type;
}

// the mode a written type starts with, peek or unscoped, or nothing for any other type
inline TokenKind Sema::modeOf(const Type* t) {
    return t && t->kind == TypeKind::Mode ? static_cast<const ModeType&>(*t).mode.kind : TokenKind::Error;
}

// checks whether a value of type actual is a fixed array of the elements an array on the heap holds, which is lent as one
inline bool Sema::isLendable(SemaType* heap, SemaType* actual) {
    return asHeapArray(heap) && asArray(actual) && isWidening(asHeapArray(heap)->element, asArray(actual)->element);
}

// checks whether two arrays compare across their lengths or their kinds of string: one on the heap and one fixed, of the same elements, or chars against bytes, which are the same bytes
inline bool Sema::isComparableArrays(SemaType* lhs, SemaType* rhs) {
    return isLendable(lhs, rhs) || isLendable(rhs, lhs) || isWidening(lhs, rhs) || isWidening(rhs, lhs);
}

// checks whether a value of type actual can go where expected is wanted, where errors and never fit anywhere
inline bool Sema::isCompatible(SemaType* expected, SemaType* actual, const Expr* flowing) {
    if (expected == actual || expected == context.semaError || actual == context.semaError || actual == context.semaNever || isWidening(expected, actual)) return true;
    // a value flows into a Maybe of what it is as a Some, which only a value can, not a part of a pattern
    if (SumSemaType* maybe = asMaybe(expected); maybe && flowing && !asNamed(expected) && isCompatible(maybe->some, actual, flowing)) {
        maybeWraps[flowing].push_back(maybe);
        return true;
    }
    // a value flows into a refinement of its type when it holds the predicate, which is checked where it flows, so only a value can, not a part of a pattern
    NamedSemaType* refinement = asNamed(expected);
    if (flowing == nullptr || refinement == nullptr || refinement->form != NamedForm::Refinement || !isCompatible(refinement->base, actual, flowing)) return false;
    auto& checks = refinementChecks[flowing];
    if (std::find(checks.begin(), checks.end(), refinement) == checks.end()) checks.push_back(refinement);
    return true;
}

// checks whether a value of type actual already is one of type expected, bit for bit, which a string of chars is of a string of bytes, since ASCII is valid UTF-8, all the way through arrays and pointers of them, so nothing has to convert it
inline bool Sema::isWidening(SemaType* expected, SemaType* actual) {
    if (expected == actual) return true;
    // a refinement flows into its base freely, since it's a subtype, while a newtype or a product is only ever itself
    NamedSemaType* given = asNamed(actual);
    if (given && given->form == NamedForm::Refinement && given->base && isWidening(expected, given->base)) return true;
    // Some[T] is a T known to be there, laid out as the T, so it flows both ways with T
    if (given && given->form == NamedForm::Some && isWidening(expected, given->base)) return true;
    if (NamedSemaType* some = asNamed(expected); some && some->form == NamedForm::Some && isWidening(some->base, actual)) return true;
    if (asNamed(expected) || given) return false;
    // a Maybe of what a Maybe holds is one only when what each holds is, bit for bit
    if (asMaybe(expected) && asMaybe(actual)) return asMaybe(expected)->none == asMaybe(actual)->none && isWidening(asMaybe(expected)->some, asMaybe(actual)->some) && isWidening(asMaybe(actual)->some, asMaybe(expected)->some);
    if (expected == context.intType("i8u") && actual == context.semaAscii) return true;
    if (asArray(expected) && asArray(actual)) return asArray(expected)->size == asArray(actual)->size && isWidening(asArray(expected)->element, asArray(actual)->element);
    if (asHandle(expected) && asHandle(actual)) return asHandle(expected)->handle == asHandle(actual)->handle && isWidening(asHandle(expected)->element, asHandle(actual)->element);
    // a record and a tuple of the same types convert both ways, laid out the same, but two records only when their names agree
    TupleSemaType* wanted = asTuple(expected);
    TupleSemaType* tuple = asTuple(actual);
    std::vector<SemaType*> wantedElements = wanted ? wanted->elements : asArray(expected) ? std::vector<SemaType*>(asArray(expected)->size, asArray(expected)->element) : std::vector<SemaType*>{};
    std::vector<SemaType*> givenElements = tuple ? tuple->elements : asArray(actual) ? std::vector<SemaType*>(asArray(actual)->size, asArray(actual)->element) : std::vector<SemaType*>{};
    bool isRecords = wanted && tuple && wanted->isRecord() && tuple->isRecord();
    if ((wanted || tuple) && !wantedElements.empty() && wantedElements.size() == givenElements.size() && (!isRecords || wanted->names == tuple->names)) {
        for (size_t i = 0; i < wantedElements.size(); i++) {
            if (!isWidening(wantedElements[i], givenElements[i])) return false;
        }
        return true;
    }
    return false;
}

// checks whether a type is one of the numeric types
inline bool Sema::isNumeric(SemaType* type) {
    return asInt(type) || asFloat(type);
}

// checks whether a type is an unsigned byte, i8u or i8uw, which holds a fool's raw bits
inline bool Sema::isByte(SemaType* type) {
    IntSemaType* integer = asInt(type);
    return integer && integer->bits == 8 && !integer->isSigned;
}
