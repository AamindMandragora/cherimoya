#pragma once

#include "core.hpp"

// builds an array literal's value, a constant when every element is one, which a global can start out holding, and otherwise one element at a time
inline llvm::Value* Codegen::emitPack(PackExpr& pack) {
    llvm::Type* type = lower(pack.type);
    std::vector<llvm::Value*> elements;
    bool isConstant = true;
    // a named pack's values run in the order they're written, and go in the fields they name, with defaults in the rest
    const PackLayout* layout = sema.layoutOf(&pack);
    if (layout) elements.resize(layout->positions.size() + layout->defaults.size());
    for (size_t i = 0; i < pack.elems.size(); i++) {
        llvm::Value* element = emitExpr(*pack.elems[i].value);
        if (layout) elements[layout->positions[i]] = element;
        else elements.push_back(element);
        isConstant = isConstant && llvm::isa<llvm::Constant>(element);
    }
    if (layout) {
        for (auto& [at, fallback] : layout->defaults) {
            elements[at] = emitExpr(*fallback);
            isConstant = isConstant && llvm::isa<llvm::Constant>(elements[at]);
        }
    }
    if (isConstant) {
        std::vector<llvm::Constant*> constants;
        for (auto* element : elements) constants.push_back(llvm::cast<llvm::Constant>(element));
        if (auto* tuple = llvm::dyn_cast<llvm::StructType>(type)) return llvm::ConstantStruct::get(tuple, constants);
        return llvm::ConstantArray::get(llvm::cast<llvm::ArrayType>(type), constants);
    }
    llvm::Value* value = llvm::PoisonValue::get(type);
    for (size_t i = 0; i < elements.size(); i++) value = irbuilder.CreateInsertValue(value, elements[i], {static_cast<unsigned>(i)});
    return value;
}

// emits an integer literal as a constant of its type, which sema made sure it fits in, or as a float when it stands for one, which sema made sure it's exact in
inline llvm::Value* Codegen::emitIntLiteral(IntLiteralExpr& literal) {
    auto [radix, digits] = literalDigits(literal.literal);
    // a fool literal is 0 or 1, which are its bytes 0 and 255
    if (isFool(literal.type)) return irbuilder.getInt8(llvm::APInt(128, digits, radix).isZero() ? 0 : 255);
    if (FloatSemaType* floating = asFloat(literal.type)) {
        llvm::APFloat value(semantics(floating->format));
        // the value is exact, so converting it can't round
        (void)value.convertFromAPInt(llvm::APInt(128, digits, radix), false, llvm::APFloat::rmNearestTiesToEven);
        return floatConstant(value, *floating);
    }
    return irbuilder.getInt(llvm::APInt(asInt(literal.type)->bits, digits, radix));
}

// emits a float literal as a constant in its type's encoding, rounding to nearest even, where a hex, octal, or binary literal is first turned into a hex float with an exponent, which APFloat reads exactly: 0o7.4 is 0x3cp-3
inline llvm::Value* Codegen::emitFloatLiteral(FloatLiteralExpr& literal) {
    // nan is a quiet NaN, which is 0x7F in either FP8 encoding
    if (literal.isNan) {
        FloatSemaType& type = *asFloat(literal.type);
        if (isFp8(type)) return irbuilder.getInt8(0x7F);
        return llvm::ConstantFP::getNaN(lower(literal.type));
    }
    auto [radix, digits] = literalDigits(literal.literal);
    std::string text = digits;
    if (radix != 10) {
        // every digit is a whole number of bits, so the digits read as one integer and the point moves to an exponent: each digit after it is worth bitsPerDigit fewer bits
        unsigned bitsPerDigit = radix == 16 ? 4 : radix == 8 ? 3 : 1;
        size_t point = digits.find('.');
        std::string whole = digits.substr(0, point) + digits.substr(point + 1);
        int exponent = -static_cast<int>((digits.size() - point - 1) * bitsPerDigit);
        llvm::APInt mantissa(whole.size() * bitsPerDigit, whole, radix);
        text = "0x" + llvm::toString(mantissa, 16, false) + "p" + std::to_string(exponent);
    }
    // a fool literal is read as a double and rounds to the nearest of its steps, halves going up, the same as converting a float
    if (isFool(literal.type)) {
        llvm::APFloat value(llvm::APFloat::IEEEdouble());
        llvm::Expected<llvm::APFloat::opStatus> status = value.convertFromString(text, llvm::APFloat::rmNearestTiesToEven);
        if (!status) {
            llvm::consumeError(status.takeError());
            llvm_unreachable("sema accepted a float literal APFloat can't read");
        }
        return irbuilder.getInt8(static_cast<uint8_t>(std::lround(value.convertToDouble() * 255.0)));
    }
    FloatSemaType& type = *asFloat(literal.type);
    llvm::APFloat value(semantics(type.format));
    // sema made sure the text is a valid literal in range, so APFloat failing to read it is a codegen bug
    llvm::Expected<llvm::APFloat::opStatus> status = value.convertFromString(text, llvm::APFloat::rmNearestTiesToEven);
    if (!status) {
        llvm::consumeError(status.takeError());
        llvm_unreachable("sema accepted a float literal APFloat can't read");
    }
    return floatConstant(value, type);
}

// a && b only evaluates b when a doesn't already decide the answer, and neither does a || b, so the right side gets its own block and a phi picks the answer: a bool decides at false for && and true for ||, and a fool or a tool at its lowest for && and its highest for ||, the only values whose minimum or maximum doesn't depend on b, and either way the answer that's decided is a itself, where a is already emitted, so a compound assignment can pass in the place's value
inline llvm::Value* Codegen::shortCircuit(bool isAnd, llvm::Value* lhs, SemaType* type, Expr& rhsExpr) {
    bool isFuzzy = isFool(type) || isTool(type);
    uint8_t top = isTool(type) ? toolTrue : 255;
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* rhsBlock = llvm::BasicBlock::Create(context, isAnd ? "and.rhs" : "or.rhs", f);
    llvm::BasicBlock* end = llvm::BasicBlock::Create(context, isAnd ? "and.end" : "or.end", f);
    // the block the left side finished in, which isn't always where it started
    llvm::BasicBlock* lhsEnd = irbuilder.GetInsertBlock();
    llvm::Value* isDecided = isFuzzy ? irbuilder.CreateICmpEQ(lhs, irbuilder.getInt8(isAnd ? 0 : top)) : isAnd ? irbuilder.CreateNot(lhs) : lhs;
    irbuilder.CreateCondBr(isDecided, end, rhsBlock);
    irbuilder.SetInsertPoint(rhsBlock);
    llvm::Value* rhs = withTemporaries([&] { return emitExpr(rhsExpr); });
    // a fool's and a tool's && is the minimum and || the maximum, and a bool's answer is just b
    if (isFuzzy) rhs = irbuilder.CreateBinaryIntrinsic(isAnd ? llvm::Intrinsic::umin : llvm::Intrinsic::umax, lhs, rhs);
    llvm::BasicBlock* rhsEnd = irbuilder.GetInsertBlock();
    irbuilder.CreateBr(end);
    irbuilder.SetInsertPoint(end);
    llvm::PHINode* phi = irbuilder.CreatePHI(lhs->getType(), 2);
    phi->addIncoming(lhs, lhsEnd);
    phi->addIncoming(rhs, rhsEnd);
    return phi;
}

// emits a conversion, a type called on one value: i8(x), and x |> i8
inline llvm::Value* Codegen::emitConversion(Expr& callee, Expr& arg, Span span) {
    return convert(emitExpr(arg), arg.type, callee.type, span);
}

// checks whether a callee is a method, a member with no object of its own or one called on it, xs.len() or xs |> .len, which sema made sure is one of the built-in protocols' methods
inline bool Codegen::isMethod(const Expr& callee) {
    return callee.kind == ExprKind::Member;
}

// calls a built-in method on its object with the rest of its arguments: len, an array's length, which a fixed array's type knows, where the array is still evaluated for whatever it does, and an array on the heap holds beside its elements' address, or a range's, and a range's has
inline llvm::Value* Codegen::emitMethod(const Expr& callee, Expr& object, const std::vector<Expr*>& args, Span span) {
    std::string_view name = static_cast<const MemberExpr&>(callee).field;
    llvm::Value* value = emitExpr(object);
    if (RangeSemaType* range = asRange(object.type)) {
        if (name == "has") return rangeHas(value, *range, emitExpr(*args[0]));
        return rangeLength(value, *range, span);
    }
    if (asHeapArray(object.type)) return irbuilder.CreateExtractValue(value, {1});
    return irbuilder.getInt64(asArray(object.type)->size);
}

// the elements an array holds, fixed or on the heap, or null for anything else
inline SemaType* Codegen::arrayElement(SemaType* type) {
    if (ArraySemaType* fixed = asArray(type)) return fixed->element;
    if (HandleSemaType* heap = asHeapArray(type)) return heap->element;
    return nullptr;
}

// converts one kind of string into another on the heap, arr[rune](s), arr[i8u](r), or arr[ascii](s), through the runtime, which traps on bytes that aren't valid UTF-8 or a character past ASCII, where chars become bytes by a copy, since they already are bytes, or returns null when the call isn't a conversion
inline llvm::Value* Codegen::convertString(const std::vector<Expr*>& args, HandleSemaType& handle, Span span) {
    if (args.size() != 1 || handle.handle != HandleKind::Array) return nullptr;
    SemaType* from = arrayElement(args[0]->type);
    auto isText = [&](SemaType* element) { return isCharacter(element) || element == sema.intType("i8u"); };
    if (!from || from == handle.element || !isText(from) || !isText(handle.element)) return nullptr;
    llvm::Value* value = emitExpr(*args[0]);
    llvm::Value* data;
    llvm::Value* length;
    if (ArraySemaType* fixed = asArray(args[0]->type)) {
        llvm::AllocaInst* slot = makeAlloca(lower(fixed), "converted");
        irbuilder.CreateStore(value, slot);
        data = slot;
        length = irbuilder.getInt64(fixed->size);
    } else {
        data = irbuilder.CreateExtractValue(value, {0});
        length = irbuilder.CreateExtractValue(value, {1});
    }
    llvm::Type* i64 = irbuilder.getInt64Ty();
    llvm::Type* ptr = irbuilder.getPtrTy();
    uint64_t line = lineOf(span);
    llvm::Value* full = irbuilder.CreateGlobalString("out of memory making " + quoted(span));
    bool isRunes = from == sema.runeType();
    bool toRunes = handle.element == sema.runeType();
    bool toChars = isCharacter(handle.element) && !toRunes;
    // chars are already bytes, so they're copied as they are
    if (!isRunes && !toRunes && !toChars) {
        llvm::Value* memory = allocate(length, irbuilder.getInt8Ty(), false, span);
        irbuilder.CreateMemCpy(memory, llvm::MaybeAlign(), data, llvm::MaybeAlign(), length);
        return heapArray(lower(&handle), memory, length);
    }
    if (toChars) {
        auto convert = module->getOrInsertFunction("cheri_to_ascii", llvm::FunctionType::get(ptr, {ptr, i64, i64, ptr, ptr, i64}, false));
        llvm::Value* bad = irbuilder.CreateGlobalString(quoted(span) + " isn't ASCII");
        llvm::Value* memory = irbuilder.CreateCall(convert, {data, length, irbuilder.getInt64(isRunes ? 4 : 1), full, bad, irbuilder.getInt64(line)});
        return heapArray(lower(&handle), memory, length);
    }
    llvm::AllocaInst* count = makeAlloca(i64, "count");
    llvm::Value* memory;
    if (toRunes) {
        auto decode = module->getOrInsertFunction("cheri_decode_utf8", llvm::FunctionType::get(ptr, {ptr, i64, ptr, ptr, ptr, i64}, false));
        llvm::Value* bad = irbuilder.CreateGlobalString(quoted(span) + " isn't valid UTF-8");
        memory = irbuilder.CreateCall(decode, {data, length, count, full, bad, irbuilder.getInt64(line)});
    } else {
        auto encode = module->getOrInsertFunction("cheri_encode_utf8", llvm::FunctionType::get(ptr, {ptr, i64, ptr, ptr, i64}, false));
        memory = irbuilder.CreateCall(encode, {data, length, count, full, irbuilder.getInt64(line)});
    }
    return heapArray(lower(&handle), memory, irbuilder.CreateLoad(i64, count));
}

// whether a type's default is all zero bits, which one written for it or given to a field isn't known to be
inline bool Codegen::isZeroDefault(SemaType* type) {
    if (sema.writtenDefaultOf(type)) return false;
    if (type->kind == SemaTypeKind::Named) {
        SemaType* base = static_cast<NamedSemaType*>(type)->base;
        if (base->kind == SemaTypeKind::Tuple) {
            for (size_t i = 0; i < static_cast<TupleSemaType*>(base)->elements.size(); i++) {
                if (sema.fieldDefaultOf(type, i)) return false;
            }
        }
        return isZeroDefault(base);
    }
    if (type->kind == SemaTypeKind::Array) return isZeroDefault(static_cast<ArraySemaType*>(type)->element);
    if (type->kind != SemaTypeKind::Tuple) return true;
    auto& elements = static_cast<TupleSemaType*>(type)->elements;
    return std::all_of(elements.begin(), elements.end(), [&](SemaType* element) { return isZeroDefault(element); });
}

// makes a type's default: what the one written for it yields, or zero bits, or each part's, where a field's own default comes first, and at is what asks for it
inline llvm::Value* Codegen::emitDefault(SemaType* type, Expr& at) {
    if (Symbol* written = sema.writtenDefaultOf(type)) return callOperator(at, written, {});
    llvm::Type* lowered = lower(type);
    if (isZeroDefault(type)) return llvm::Constant::getNullValue(lowered);
    SemaType* held = type;
    if (type->kind == SemaTypeKind::Named) held = static_cast<NamedSemaType*>(type)->base;
    if (held->kind == SemaTypeKind::Tuple) {
        auto& elements = static_cast<TupleSemaType*>(held)->elements;
        llvm::Value* made = llvm::PoisonValue::get(lowered);
        for (size_t i = 0; i < elements.size(); i++) {
            Expr* own = sema.fieldDefaultOf(type, i);
            made = irbuilder.CreateInsertValue(made, own ? emitExpr(*own) : emitDefault(elements[i], at), static_cast<unsigned>(i));
        }
        return made;
    }
    if (held->kind == SemaTypeKind::Array) {
        auto& array = static_cast<ArraySemaType&>(*held);
        llvm::AllocaInst* slot = makeAlloca(lowered, "defaults");
        forEach(irbuilder.getInt64(array.size), [&](llvm::Value* i) {
            irbuilder.CreateStore(withTemporaries([&] { return emitDefault(array.element, at); }), irbuilder.CreateGEP(lowered, slot, {irbuilder.getInt64(0), i}));
        });
        return irbuilder.CreateLoad(lowered, slot);
    }
    return emitDefault(held, at);
}

// makes an array or a pointer by calling its type: ptr[T](v) puts v in memory of its own, arr[T](xs) puts a fixed array's elements there, and arr[n, T](...) makes n of its elements' default, n uninitialized ones, or n deep copies of a fill, as a fixed array when sema folded n, and on the heap otherwise, where a handle sema found never outlives its function goes in the function's frame instead, as many elements as sema folded
inline llvm::Value* Codegen::emitMake(Expr& made, Expr& callee, const std::vector<Expr*>& args, Span span) {
    bool isOnStack = sema.isOnStack(&made);
    auto memoryFor = [&](llvm::Type* element, llvm::Value* count, bool isZeroed) -> llvm::Value* {
        if (!isOnStack) return allocate(count, element, isZeroed, span);
        llvm::AllocaInst* slot = makeAlloca(llvm::ArrayType::get(element, sema.stackCount(&made)), "stacked");
        if (isZeroed) irbuilder.CreateStore(llvm::Constant::getNullValue(slot->getAllocatedType()), slot);
        return slot;
    };
    // the length of an arr[n, T](...) on the heap, then its fill, in the order they're written, both before the memory they go in, the way a call's arguments are, where a fill that's a constant of all zero bits, like 0, 0.0, or false, is the same as the default, so the memory starts out zeroed and nothing has to fill it, and _ leaves it as it is
    llvm::Value* fill = nullptr;
    SemaType* defaulted = !args.empty() ? nullptr : asArray(callee.type) ? asArray(callee.type)->element : asHandle(callee.type)->element;
    bool isZeroed = defaulted && isZeroDefault(defaulted);
    auto& written = *static_cast<TypeExprExpr&>(callee).typeExpr;
    bool isSized = written.kind == TypeKind::Handle && static_cast<const HandleType&>(written).arg.has_value();
    llvm::Value* length = isSized && !asArray(callee.type) ? irbuilder.CreateZExt(emitExpr(*sema.lengthOf(&callee)), irbuilder.getInt64Ty()) : nullptr;
    if (isSized && !args.empty() && args[0]->kind != ExprKind::Wildcard) {
        fill = emitExpr(*args[0]);
        auto* constant = llvm::dyn_cast<llvm::Constant>(fill);
        isZeroed = constant && constant->isNullValue();
    }
    // a deep copy of the fill in each of count elements from the address memory on, unless the memory started out zeroed or there's no fill
    auto fillIn = [&](llvm::Value* memory, llvm::Value* count, SemaType* element) {
        if (isZeroed) return;
        llvm::Type* type = lower(element);
        if (defaulted) {
            forEach(count, [&](llvm::Value* i) { irbuilder.CreateStore(withTemporaries([&] { return emitDefault(element, made); }), irbuilder.CreateGEP(type, memory, i)); });
            return;
        }
        if (!fill) return;
        forEach(count, [&](llvm::Value* i) { irbuilder.CreateStore(copy(fill, element, span), irbuilder.CreateGEP(type, memory, i)); });
    };
    if (ArraySemaType* fixed = asArray(callee.type)) {
        llvm::AllocaInst* slot = makeAlloca(lower(fixed), "made");
        if (isZeroed) irbuilder.CreateStore(llvm::Constant::getNullValue(lower(fixed)), slot);
        fillIn(irbuilder.CreateGEP(lower(fixed), slot, {irbuilder.getInt64(0), irbuilder.getInt64(0)}), irbuilder.getInt64(fixed->size), fixed->element);
        return irbuilder.CreateLoad(lower(fixed), slot);
    }
    auto& handle = *asHandle(callee.type);
    llvm::Type* element = lower(handle.element);
    if (llvm::Value* converted = isSized ? nullptr : convertString(args, handle, span)) return converted;
    if (handle.handle == HandleKind::Pointer) {
        llvm::Value* value = emitExpr(*args[0]);
        llvm::Value* memory = memoryFor(element, irbuilder.getInt64(1), false);
        irbuilder.CreateStore(value, memory);
        return memory;
    }
    if (!args.empty() && asArray(args[0]->type)) {
        llvm::Value* value = emitExpr(*args[0]);
        llvm::Value* size = irbuilder.getInt64(asArray(args[0]->type)->size);
        llvm::Value* memory = memoryFor(element, size, false);
        irbuilder.CreateStore(value, memory);
        return heapArray(lower(&handle), memory, size);
    }
    llvm::Value* memory = memoryFor(element, length, isZeroed);
    fillIn(memory, length, handle.element);
    return heapArray(lower(&handle), memory, length);
}

// a value made from a literal, or by a call of fromInt or fromFloat, by the function written for its type
inline llvm::Value* Codegen::emitMade(Expr& e, Symbol* maker) {
    if (e.kind == ExprKind::Call) return callOperator(e, maker, {static_cast<CallExpr&>(e).args[0].value.get()});
    if (e.kind == ExprKind::Pipe) {
        auto& pipe = static_cast<PipeExpr&>(e);
        return callOperator(e, maker, {pipe.op.kind == TokenKind::PipeFwd ? pipe.lhs.get() : pipe.rhs.get()});
    }
    // the literal is what the function takes, and its own type is what the function makes
    bool isNegated = e.kind == ExprKind::Unary;
    Expr& literal = isNegated ? *static_cast<UnaryExpr&>(e).operand : e;
    SemaType* made = std::exchange(literal.type, unview(static_cast<FunctionSemaType*>(maker->type)->params[0]));
    llvm::Value* given = emitValue(literal);
    literal.type = made;
    // negated as what the function takes, since a whole number given to a fromFloat is a float
    if (isNegated) given = given->getType()->isFloatingPointTy() ? irbuilder.CreateFNeg(given) : irbuilder.CreateNeg(given);
    return callDefinition(maker, {given});
}

// emits an expression into the current block and returns its value, or null for void and never, which have none, where an owning value nothing moves is its statement's to free
inline llvm::Value* Codegen::emitExpr(Expr& e) {
    Symbol* maker = sema.makerFor(&e);
    llvm::Value* value = maker ? emitMade(e, maker) : emitValue(e);
    if (auto checks = sema.refinementsOf(&e); checks && value) {
        for (NamedSemaType* refinement : *checks) checkRefinement(value, *refinement, e.span);
    }
    if (value && sema.isTemporary(&e) && !temporaries.empty()) temporaries.back().push_back({value, e.type, sema.isOnStack(&e)});
    // an argument its generic's call picked a wider type for converts to it
    if (SemaType* wide = sema.widenedTo(&e); wide && value) value = convert(value, e.type, wide, e.span);
    // a value flowing into a Maybe of what it is is its Some, once it's checked
    if (auto wraps = sema.wrapsOf(&e); wraps && value) {
        for (SumSemaType* maybe : *wraps) value = makeVariant(*maybe, SumSemaType::someIndex, {value});
    }
    return value;
}

// works out an expression's value, which emitExpr then keeps track of
inline llvm::Value* Codegen::emitValue(Expr& e) {
    Located located(irbuilder, debug.get(), e.span);
    switch (e.kind) {
        case ExprKind::IntLiteral:
            return emitIntLiteral(static_cast<IntLiteralExpr&>(e));
        case ExprKind::FloatLiteral:
            return emitFloatLiteral(static_cast<FloatLiteralExpr&>(e));
        // true and false are a bool's 1 and 0, or a fool's 255 and 0
        case ExprKind::BoolLiteral:
            if (isFool(e.type)) return irbuilder.getInt8(static_cast<BoolLiteralExpr&>(e).literal ? 255 : 0);
            if (isTool(e.type)) return irbuilder.getInt8(static_cast<BoolLiteralExpr&>(e).isIndet ? toolIndet : static_cast<BoolLiteralExpr&>(e).literal ? toolTrue : 0);
            return irbuilder.getInt1(static_cast<BoolLiteralExpr&>(e).literal);
        case ExprKind::CharLiteral:
            return llvm::ConstantInt::get(lower(e.type), charLiteralValue(static_cast<CharLiteralExpr&>(e).literal));
        // a string is a constant array of its runes, when that's what sema made it, and otherwise of its UTF-8 bytes, which for an ASCII string of chars are its chars
        case ExprKind::StringLiteral: {
            auto& literal = static_cast<StringLiteralExpr&>(e);
            if (asArray(e.type)->element == sema.runeType()) {
                std::vector<uint32_t> runes;
                std::string_view contents = literal.literal.substr(1, literal.literal.size() - 2);
                while (!contents.empty()) {
                    Decoded character = decodeCharacter(contents);
                    runes.push_back(character.value);
                    contents.remove_prefix(character.length);
                }
                return llvm::ConstantDataArray::get(context, runes);
            }
            std::string bytes = stringLiteralValue(literal.literal);
            return llvm::ConstantDataArray::get(context, llvm::ArrayRef<uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
        }
        case ExprKind::Text:
            return emitText(static_cast<TextExpr&>(e));
        // an annotation only told sema the value's type, so it's the value itself
        case ExprKind::Ann:
            return emitExpr(*static_cast<AnnExpr&>(e).expr);
        case ExprKind::Addr:
            return emitAddress(*static_cast<AddrExpr&>(e).operand);
        // prefix operators, where ! and ~ are both a bitwise not, which on an i1 is logical not, and on a fool's byte is 255 - x
        case ExprKind::Unary: {
            auto& unary = static_cast<UnaryExpr&>(e);
            if (Symbol* definition = sema.operatorOf(&e)) return callOperator(e, definition, {unary.operand.get()});
            llvm::Value* operand = emitExpr(*unary.operand);
            switch (unary.op.kind) {
                case TokenKind::Minus:
                    // a negated integer literal is a constant sema already checked, like -128 as an i8, whose 128 would overflow if it were negated at run time, unless it stands for a float, which negates like any float
                    if (unary.operand->kind == ExprKind::IntLiteral && asInt(unary.operand->type)) return irbuilder.CreateNeg(operand);
                    return negate(operand, unary.operand->type, e.span);
                case TokenKind::Tilde:
                case TokenKind::Bang:
                    return isTool(unary.operand->type) ? irbuilder.CreateSub(irbuilder.getInt8(toolTrue), operand) : irbuilder.CreateNot(operand);
                default:
                    llvm_unreachable("sema rejected every other unary operator");
            }
        }
        // binary operators, where both sides have the same type, so the left one decides which instructions to use
        case ExprKind::Binary: {
            auto& binary = static_cast<BinaryExpr&>(e);
            if (binary.op.kind == TokenKind::AmpAmp || binary.op.kind == TokenKind::BarBar) {
                return shortCircuit(binary.op.kind == TokenKind::AmpAmp, emitExpr(*binary.lhs), binary.lhs->type, *binary.rhs);
            }
            if (Symbol* definition = sema.operatorOf(&e)) return callOperator(e, definition, {binary.lhs.get(), binary.rhs.get()});
            llvm::Value* lhs = emitExpr(*binary.lhs);
            llvm::Value* rhs = emitExpr(*binary.rhs);
            switch (binary.op.kind) {
                case TokenKind::Plus:
                case TokenKind::Minus:
                case TokenKind::Star:
                case TokenKind::Slash:
                case TokenKind::Percent:
                case TokenKind::Amp:
                case TokenKind::Bar:
                case TokenKind::Caret:
                case TokenKind::Shl:
                case TokenKind::Shr:
                    return arithmetic(binary.op.kind, lhs, rhs, binary.lhs->type, e.span);
                case TokenKind::CaretCaret:
                    return exclusiveOr(lhs, rhs, binary.lhs->type);
                case TokenKind::Lt:
                case TokenKind::Le:
                case TokenKind::Gt:
                case TokenKind::Ge:
                case TokenKind::Eq:
                case TokenKind::EqEq:
                case TokenKind::Ne:
                case TokenKind::NeEq:
                    return compareAny(binary.op.kind, lhs, flowedType(*binary.lhs), rhs, flowedType(*binary.rhs));
                default:
                    llvm_unreachable("sema rejected every other binary operator");
            }
        }
        // an extra operator is always a call of its definition
        case ExprKind::ExtraBinary: {
            auto& extra = static_cast<ExtraBinaryExpr&>(e);
            return callOperator(e, sema.operatorOf(&e), {extra.lhs.get(), extra.rhs.get()});
        }
        // a < b <= c is a < b and b <= c, where every operand is emitted once, so unlike &&, nothing is skipped
        case ExprKind::Chain: {
            auto& chain = static_cast<ChainExpr&>(e);
            std::vector<llvm::Value*> operands;
            for (auto& operand : chain.operands) operands.push_back(emitExpr(*operand));
            llvm::Value* result = nullptr;
            for (size_t i = 0; i < chain.ops.size(); i++) {
                llvm::Value* pair = compare(chain.ops[i].kind, operands[i], operands[i + 1], chain.operands[0]->type);
                result = result ? irbuilder.CreateAnd(result, pair) : pair;
            }
            return result;
        }
        // a name reads its stack slot or its global, where a variant's name is that variant
        case ExprKind::Identifier: {
            if (auto variant = sema.variantOf(&e)) return makeVariant(*variant->first, variant->second, {});
            Symbol* symbol = static_cast<IdentifierExpr&>(e).decl;
            // a copy's comptime integer is the constant it was given
            if (auto value = sema.copyValueOf(symbol)) return llvm::ConstantInt::get(lower(symbol->type), *value);
            return irbuilder.CreateLoad(lower(symbol->type), addressOf(symbol));
        }
        // a call's callee is always a function's name, so it's looked up instead of emitted, and a type called on a value converts it
        case ExprKind::Pack:
            return emitPack(static_cast<PackExpr&>(e));
        case ExprKind::Range:
            return emitRange(static_cast<RangeExpr&>(e));
        // a construction is its pack, laid out as the type it makes, where a variant holds the pack's values as its payload, and a Some is the value it holds
        case ExprKind::Construct: {
            auto& pack = *static_cast<ConstructExpr&>(e).pack;
            auto variant = sema.variantOf(&e);
            if (!variant) return emitExpr(pack);
            if (variant->first == nullptr) return emitExpr(*static_cast<PackExpr&>(pack).elems[0].value);
            llvm::Value* held = emitExpr(pack);
            std::vector<llvm::Value*> elements;
            for (size_t i = 0; i < variant->first->variants[variant->second].elements.size(); i++) elements.push_back(irbuilder.CreateExtractValue(held, {static_cast<unsigned>(i)}));
            return makeVariant(*variant->first, variant->second, elements);
        }
        case ExprKind::Index: {
            if (auto variant = sema.variantOf(&e)) return makeVariant(*variant->first, variant->second, {});
            if (isSlice(e)) return emitSlice(static_cast<IndexExpr&>(e));
            // a range's elements aren't in memory, so one is worked out instead of loaded
            if (asRange(static_cast<IndexExpr&>(e).object->type)) return emitRangeIndex(static_cast<IndexExpr&>(e));
            llvm::Value* address = elementAddress(static_cast<IndexExpr&>(e));
            return irbuilder.CreateLoad(lower(e.type), address);
        }
        case ExprKind::Call: {
            auto& call = static_cast<CallExpr&>(e);
            if (SemaType* type = sema.defaultCallOf(&e)) return emitDefault(type, e);
            if (const Sema::SystemCall* asked = sema.systemCallOf(&e)) return emitSyscall(*asked, call);
            if (const Sema::ScanCall* scan = sema.scanCallOf(&e)) return emitScan(*scan, e);
            if (Expr* shown = sema.shownBy(&e)) return emitShow(*shown, sema.isShowingElements(&e), e.span);
            // cmp(a, b) is the cmp written for the type, or its order as an Order
            if (const Sema::OrderCall* order = sema.orderCallOf(&e)) {
                if (Symbol* definition = sema.operatorOf(&e)) return callOperator(e, definition, order->operands);
                return emitOrderCall(*order);
            }
            if (call.callee->kind == ExprKind::TypeExpr && static_cast<TypeExprExpr&>(*call.callee).typeExpr->kind == TypeKind::Handle) {
                std::vector<Expr*> args;
                for (auto& arg : call.args) args.push_back(arg.value.get());
                return emitMake(e, *call.callee, args, e.span);
            }
            if (call.callee->kind == ExprKind::TypeExpr) return emitConversion(*call.callee, *call.args[0].value, e.span);
            // a defined type called on a value is that value, laid out the same way
            if (sema.isNamedConversion(&e)) return emitExpr(*call.args[0].value);
            if (sema.isTypeConversion(&e)) return emitConversion(*call.callee, *call.args[0].value, e.span);
            std::vector<Expr*> written;
            for (auto& arg : call.args) written.push_back(arg.value.get());
            // a protocol's method is a call with its object first
            if (IdentifierExpr* name = sema.methodOf(&e)) {
                written.insert(written.begin(), static_cast<MemberExpr&>(*call.callee).object.get());
                return readView(e, emitArguments(name->decl, written, call.inputs, e));
            }
            if (isMethod(*call.callee)) return emitMethod(*call.callee, *static_cast<MemberExpr&>(*call.callee).object, written, e.span);
            return readView(e, emitArguments(calledName(*call.callee).decl, written, call.inputs, e));
        }
        // x |> f and f <| x are both f(x), and x |> f(b <- 2) is f(x, b <- 2)
        case ExprKind::Pipe: {
            auto& pipe = static_cast<PipeExpr&>(e);
            if (Expr* shown = sema.shownBy(&e)) return emitShow(*shown, sema.isShowingElements(&e), e.span);
            if (const Sema::OrderCall* order = sema.orderCallOf(&e)) {
                if (Symbol* definition = sema.operatorOf(&e)) return callOperator(e, definition, order->operands);
                return emitOrderCall(*order);
            }
            bool isForward = pipe.op.kind == TokenKind::PipeFwd;
            Expr* callee = isForward ? pipe.rhs.get() : pipe.lhs.get();
            Expr& arg = isForward ? *pipe.lhs : *pipe.rhs;
            std::vector<Expr*> written{&arg};
            if (callee->kind == ExprKind::Call) {
                auto& call = static_cast<CallExpr&>(*callee);
                for (auto& a : call.args) written.push_back(a.value.get());
                callee = call.callee.get();
            }
            if (callee->kind == ExprKind::TypeExpr && static_cast<TypeExprExpr&>(*callee).typeExpr->kind == TypeKind::Handle) return emitMake(e, *callee, written, e.span);
            if (callee->kind == ExprKind::TypeExpr || sema.isTypeConversion(&e)) return emitConversion(*callee, arg, e.span);
            if (IdentifierExpr* name = sema.methodOf(&e)) return readView(e, emitArguments(name->decl, written, pipe.inputs, e));
            if (isMethod(*callee)) return emitMethod(*callee, arg, {written.begin() + 1, written.end()}, e.span);
            return readView(e, emitArguments(calledName(*callee).decl, written, pipe.inputs, e));
        }
        case ExprKind::Block: {
            auto& block = static_cast<BlockExpr&>(e);
            return emitScope(block.stmts, TargetKind::Block, block.name, block.type, block.span);
        }
        // a chunk runs as a block, since it only differs once it has an allocator
        case ExprKind::Chunk: {
            auto& chunk = static_cast<ChunkExpr&>(e);
            return emitScope(chunk.body->stmts, TargetKind::Chunk, chunk.name, chunk.type, chunk.body->span);
        }
        case ExprKind::Match:
            return emitMatch(static_cast<MatchExpr&>(e));
        case ExprKind::Repeat:
            return emitRepeat(static_cast<RepeatExpr&>(e));
        default:
            llvm_unreachable("sema rejected every other expression");
    }
}
