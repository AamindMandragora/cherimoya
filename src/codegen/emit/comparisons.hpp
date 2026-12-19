#pragma once

#include "core.hpp"

// compares two addresses as unsigned numbers, by address and then length, where == is the same as =
inline llvm::Value* Codegen::compareAddresses(TokenKind op, llvm::Value* lhs, llvm::Value* rhs) {
    if (!lhs->getType()->isStructTy()) return intCompare(op, irbuilder.CreatePtrToInt(lhs, irbuilder.getInt64Ty()), irbuilder.CreatePtrToInt(rhs, irbuilder.getInt64Ty()), addressBits);
    llvm::Value* left = irbuilder.CreatePtrToInt(irbuilder.CreateExtractValue(lhs, {0}), irbuilder.getInt64Ty());
    llvm::Value* right = irbuilder.CreatePtrToInt(irbuilder.CreateExtractValue(rhs, {0}), irbuilder.getInt64Ty());
    // a pair compares the way its two halves would as one number, the address above the length
    llvm::Type* wide = irbuilder.getInt128Ty();
    auto pair = [&](llvm::Value* address, llvm::Value* handle) {
        return irbuilder.CreateOr(irbuilder.CreateShl(irbuilder.CreateZExt(address, wide), 64), irbuilder.CreateZExt(irbuilder.CreateExtractValue(handle, {1}), wide));
    };
    return intCompare(op, pair(left, lhs), pair(right, rhs), addressBits);
}

// compares two arrays on the heap element by element with = or ==, once their lengths agree, stopping at the first pair that differs
inline llvm::Value* Codegen::compareHeapArrays(TokenKind same, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& array) {
    llvm::Type* element = lower(array.element);
    llvm::Value* length = irbuilder.CreateExtractValue(lhs, {1});
    llvm::Value* left = irbuilder.CreateExtractValue(lhs, {0});
    llvm::Value* right = irbuilder.CreateExtractValue(rhs, {0});
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* entry = irbuilder.GetInsertBlock();
    llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "compare.header", f);
    llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "compare.body", f);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
    irbuilder.CreateCondBr(irbuilder.CreateICmpEQ(length, irbuilder.CreateExtractValue(rhs, {1})), header, done);
    irbuilder.SetInsertPoint(header);
    llvm::PHINode* i = irbuilder.CreatePHI(irbuilder.getInt64Ty(), 2, "i");
    i->addIncoming(irbuilder.getInt64(0), entry);
    irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, length), body, done);
    irbuilder.SetInsertPoint(body);
    llvm::Value* a = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, left, i));
    llvm::Value* b = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, right, i));
    llvm::Value* equal = compare(same, a, b, array.element);
    llvm::BasicBlock* decided = irbuilder.GetInsertBlock();
    llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
    irbuilder.CreateCondBr(equal, next, done);
    irbuilder.SetInsertPoint(next);
    i->addIncoming(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), next);
    irbuilder.CreateBr(header);
    irbuilder.SetInsertPoint(done);
    llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), 3, "equal");
    result->addIncoming(irbuilder.getFalse(), entry);
    result->addIncoming(irbuilder.getTrue(), header);
    result->addIncoming(irbuilder.getFalse(), decided);
    return result;
}

// compares two values of the types sema let a comparison have: the same type, chars against bytes, or an array on the heap and a fixed one of the same elements, which compare by length and then each element with the same operator, where the fixed one is looked at in a slot of its own, and two fixed arrays of different lengths, which only a match's string pattern can compare, never match
inline llvm::Value* Codegen::compareAny(TokenKind op, llvm::Value* lhs, SemaType* lhsType, llvm::Value* rhs, SemaType* rhsType) {
    // a refinement compares as its base, which it's laid out as
    lhsType = unrefined(lhsType);
    rhsType = unrefined(rhsType);
    if (lhsType == rhsType) return compare(op, lhs, rhs, lhsType);
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    // chars and bytes are the same bytes, so arrays of the same size compare as one of them, and arrays of different sizes never match
    if (asArray(lhsType) && asArray(rhsType)) {
        if (asArray(lhsType)->size == asArray(rhsType)->size) return compare(op, lhs, rhs, lhsType);
        return irbuilder.getInt1(isNegated);
    }
    // a char and a byte are both a byte
    if (!asHeapArray(lhsType) && !asHeapArray(rhsType)) return compare(op, lhs, rhs, lhsType);
    HandleSemaType* heap = asHeapArray(lhsType) ? asHeapArray(lhsType) : asHeapArray(rhsType);
    bool isLeftHeap = asHeapArray(lhsType) != nullptr;
    llvm::Value* fixed = isLeftHeap ? rhs : lhs;
    auto& array = *asArray(isLeftHeap ? rhsType : lhsType);
    llvm::AllocaInst* slot = makeAlloca(lower(&array), "compared");
    irbuilder.CreateStore(fixed, slot);
    llvm::Value* view = heapArray(lower(heap), slot, irbuilder.getInt64(array.size));
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Value* onHeap = isLeftHeap ? lhs : rhs;
    llvm::Value* result = compareHeapArrays(same, isLeftHeap ? onHeap : view, isLeftHeap ? view : onHeap, *heap);
    return isNegated ? irbuilder.CreateNot(result) : result;
}

// compares two handles by what they hold, element by element or value against value, with = or == on each, the way the whole comparison asks
inline llvm::Value* Codegen::compareHandles(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& handle) {
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Value* result;
    if (handle.handle == HandleKind::Array) {
        result = compareHeapArrays(same, lhs, rhs, handle);
    } else {
        llvm::Type* element = lower(handle.element);
        result = compare(same, irbuilder.CreateLoad(element, lhs), irbuilder.CreateLoad(element, rhs), handle.element);
    }
    return isNegated ? irbuilder.CreateNot(result) : result;
}

// compares two tuples element by element, with = or == on each, the way the whole comparison asks, stopping at the first pair that differs, where != and !== are the opposite of = and ==
inline llvm::Value* Codegen::compareTuples(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, TupleSemaType& tuple) {
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
    std::vector<std::pair<llvm::BasicBlock*, llvm::Value*>> decided;
    for (size_t i = 0; i < tuple.elements.size(); i++) {
        unsigned at = static_cast<unsigned>(i);
        llvm::Value* equal = compare(same, irbuilder.CreateExtractValue(lhs, {at}), irbuilder.CreateExtractValue(rhs, {at}), tuple.elements[i]);
        // comparing an element can take blocks of its own, so the pair is decided wherever that left off
        decided.push_back({irbuilder.GetInsertBlock(), equal});
        if (i + 1 == tuple.elements.size()) {
            irbuilder.CreateBr(done);
            break;
        }
        llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
        irbuilder.CreateCondBr(equal, next, done);
        irbuilder.SetInsertPoint(next);
    }
    irbuilder.SetInsertPoint(done);
    llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), decided.size(), "same");
    for (auto& [block, equal] : decided) result->addIncoming(equal, block);
    return isNegated ? irbuilder.CreateNot(result) : result;
}

// compares two arrays element by element, with = or == on each, the way the whole comparison asks, stopping at the first pair that differs, where != and !== are the opposite of = and ==
inline llvm::Value* Codegen::compareArrays(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, ArraySemaType& array) {
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Type* type = lower(&array);
    llvm::Type* elementType = lower(array.element);
    llvm::AllocaInst* left = makeAlloca(type, "left");
    llvm::AllocaInst* right = makeAlloca(type, "right");
    irbuilder.CreateStore(lhs, left);
    irbuilder.CreateStore(rhs, right);
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* entry = irbuilder.GetInsertBlock();
    llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "compare.header", f);
    llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "compare.body", f);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
    irbuilder.CreateBr(header);
    irbuilder.SetInsertPoint(header);
    llvm::PHINode* i = irbuilder.CreatePHI(irbuilder.getInt64Ty(), 2, "i");
    i->addIncoming(irbuilder.getInt64(0), entry);
    irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, irbuilder.getInt64(array.size)), body, done);
    irbuilder.SetInsertPoint(body);
    llvm::Value* a = irbuilder.CreateLoad(elementType, irbuilder.CreateGEP(type, left, {irbuilder.getInt64(0), i}));
    llvm::Value* b = irbuilder.CreateLoad(elementType, irbuilder.CreateGEP(type, right, {irbuilder.getInt64(0), i}));
    llvm::Value* equal = compare(same, a, b, array.element);
    // comparing the elements can take blocks of its own, like a nested array's loop, so the pair is decided wherever that left off
    llvm::BasicBlock* decided = irbuilder.GetInsertBlock();
    llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
    irbuilder.CreateCondBr(equal, next, done);
    irbuilder.SetInsertPoint(next);
    i->addIncoming(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), next);
    irbuilder.CreateBr(header);
    irbuilder.SetInsertPoint(done);
    llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), 2, "equal");
    result->addIncoming(irbuilder.getTrue(), header);
    result->addIncoming(irbuilder.getFalse(), decided);
    return isNegated ? irbuilder.CreateNot(result) : result;
}

// emits one built-in comparison on two values of the same type, where FP8's = and != compare its bytes and everything else compares in f32, a character compares as its code point, a fool as its byte, and a bool, the one other type that's compared, only has equality, and its bits are its value
inline llvm::Value* Codegen::compare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type) {
    // == and !== on a type with an == written for it ask that, wherever the type is, in a record or an array too
    if (op == TokenKind::EqEq || op == TokenKind::NeEq) {
        if (Symbol* written = sema.equalityOf(type)) {
            llvm::Value* equal = callDefinition(written, {lhs, rhs});
            return op == TokenKind::EqEq ? equal : irbuilder.CreateNot(equal);
        }
    }
    // < <= > and >= on a type with a cmp, or on anything that isn't a number, a character, a fool, a tool, or an address, ask its order
    SemaType* shape = structural(type);
    bool isScalar = asInt(shape) || asFloat(shape) || isCharacter(shape) || isFool(shape) || isTool(shape) || asAddress(shape);
    bool isRelational = op == TokenKind::Lt || op == TokenKind::Le || op == TokenKind::Gt || op == TokenKind::Ge;
    if (isRelational && (sema.cmpOf(type) || sema.partialCmpOf(type) || !isScalar)) {
        // two values that don't compare, the fourth tag, are neither less, the same, nor more
        llvm::Value* order = orderOf(type, lhs, rhs);
        if (op == TokenKind::Lt) return irbuilder.CreateICmpEQ(order, irbuilder.getInt8(0));
        if (op == TokenKind::Le) return irbuilder.CreateICmpULE(order, irbuilder.getInt8(1));
        if (op == TokenKind::Gt) return irbuilder.CreateICmpEQ(order, irbuilder.getInt8(2));
        return irbuilder.CreateICmpULE(irbuilder.CreateSub(order, irbuilder.getInt8(1)), irbuilder.getInt8(1));
    }
    if (SumSemaType* sum = asSum(type); sum && !sum->isEnum()) return compareSums(op, lhs, rhs, *sum);
    if (ArraySemaType* array = asArray(type)) return compareArrays(op, lhs, rhs, *array);
    if (TupleSemaType* tuple = asTuple(type)) return compareTuples(op, lhs, rhs, *tuple);
    if (HandleSemaType* handle = asHandle(type)) return compareHandles(op, lhs, rhs, *handle);
    if (asAddress(type)) return compareAddresses(op, lhs, rhs);
    if (RangeSemaType* range = asRange(type)) return compareRanges(op, lhs, rhs, *range);
    if (FloatSemaType* floating = asFloat(type)) {
        if (!isFp8(*floating)) return floatCompare(op, lhs, rhs, *floating);
        if (op == TokenKind::Eq) return irbuilder.CreateICmpEQ(lhs, rhs);
        if (op == TokenKind::Ne) return irbuilder.CreateICmpNE(lhs, rhs);
        return floatCompare(op, widen(lhs, *floating), widen(rhs, *floating), *floating);
    }
    if (asInt(type) || isCharacter(type)) return intCompare(op, lhs, rhs, codePointOf(type));
    if (isFool(type)) return intCompare(op, lhs, rhs, foolBits);
    if (isTool(type)) return intCompare(op, lhs, rhs, toolBits);
    return op == TokenKind::Eq || op == TokenKind::EqEq ? irbuilder.CreateICmpEQ(lhs, rhs) : irbuilder.CreateICmpNE(lhs, rhs);
}

// how two values of a type ordered even partly compare, as Order's tag, 0 when a comes first, 1 when they're the same, and 2 when b does, or 3 when they don't compare: through the cmp written for the type, or the partialCmp, built in for a scalar, a bool, and an enum, whose variants come in the order they're written, or through the function derived from what it's made of, where a part that doesn't compare decides like any other that isn't the same
inline llvm::Value* Codegen::orderOf(SemaType* type, llvm::Value* a, llvm::Value* b) {
    SumSemaType& order = *asSum(sema.orderOfType());
    if (Symbol* written = sema.cmpOf(type)) {
        return irbuilder.CreateZExtOrTrunc(tagOf(order, callDefinition(written, {a, b})), irbuilder.getInt8Ty());
    }
    // a partialCmp's None is the fourth tag, and its Some the Order it holds
    if (Symbol* written = sema.partialCmpOf(type)) {
        SumSemaType& maybe = *sema.partialOrderType();
        llvm::Value* given = callDefinition(written, {a, b});
        llvm::Value* held = irbuilder.CreateZExtOrTrunc(irbuilder.CreateExtractValue(payloadOf(maybe, given, SumSemaType::someIndex), {0}), irbuilder.getInt8Ty());
        llvm::Value* isSome = irbuilder.CreateICmpEQ(tagOf(maybe, given), llvm::ConstantInt::get(tagType(maybe), SumSemaType::someIndex));
        return irbuilder.CreateSelect(isSome, held, irbuilder.getInt8(3));
    }
    SemaType* shape = structural(type);
    llvm::Value* less = nullptr;
    llvm::Value* more = nullptr;
    SumSemaType* sum = asSum(shape);
    if (shape->kind == SemaTypeKind::Primitive && static_cast<PrimitiveSemaType*>(shape)->primitive == PrimitiveKind::Bool) {
        less = irbuilder.CreateAnd(irbuilder.CreateNot(a), b);
        more = irbuilder.CreateAnd(a, irbuilder.CreateNot(b));
    } else if (sum && sum->isEnum()) {
        less = irbuilder.CreateICmpULT(a, b);
        more = irbuilder.CreateICmpUGT(a, b);
    } else if (asInt(shape) || asFloat(shape) || isCharacter(shape) || isFool(shape) || isTool(shape) || asAddress(shape)) {
        less = compare(TokenKind::Lt, a, b, shape);
        more = compare(TokenKind::Gt, a, b, shape);
    }
    if (less) return irbuilder.CreateSelect(less, irbuilder.getInt8(0), irbuilder.CreateSelect(more, irbuilder.getInt8(2), irbuilder.getInt8(1)));
    if (RangeSemaType* range = asRange(shape)) return orderRanges(a, b, *range);
    return irbuilder.CreateCall(orderFunction(type), {a, b});
}

// the function ordering a type by what it's made of, whose parts compare in order until one isn't the same, which decides: a sum's variant, then what it holds, a tuple's or a record's elements, and an array's elements, then its length, so a prefix comes first
inline llvm::Function* Codegen::orderFunction(SemaType* type) {
    auto found = orderFunctions.find(type);
    if (found != orderFunctions.end()) return found->second;
    llvm::Type* lowered = lower(type);
    llvm::Type* tag = irbuilder.getInt8Ty();
    auto* signature = llvm::FunctionType::get(tag, {lowered, lowered}, false);
    llvm::Function* f = llvm::Function::Create(signature, llvm::Function::InternalLinkage, symbolPrefix + "." + type->toString() + ".cmp", *module);
    orderFunctions[type] = f;
    // its body is made right away, away from wherever it was first needed, with no lines of its own
    llvm::IRBuilderBase::InsertPointGuard guard(irbuilder);
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    llvm::Value* a = f->getArg(0);
    llvm::Value* b = f->getArg(1);
    llvm::BasicBlock* decided = llvm::BasicBlock::Create(context, "decided", f);
    std::vector<std::pair<llvm::Value*, llvm::BasicBlock*>> orders;
    // a part's order decides unless it's the same, when the next part is compared
    auto part = [&](llvm::Value* order) {
        llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "next", f);
        orders.push_back({order, irbuilder.GetInsertBlock()});
        irbuilder.CreateCondBr(irbuilder.CreateICmpEQ(order, irbuilder.getInt8(1)), next, decided);
        irbuilder.SetInsertPoint(next);
    };
    auto same = [&] {
        orders.push_back({irbuilder.getInt8(1), irbuilder.GetInsertBlock()});
        irbuilder.CreateBr(decided);
    };
    // each element of a run of them, from 0 to below count, at an index of both
    auto elements = [&](SemaType* element, llvm::Value* left, llvm::Value* right, llvm::Value* count) {
        llvm::Type* stored = lower(element);
        llvm::AllocaInst* at = makeAlloca(irbuilder.getInt64Ty(), "i");
        irbuilder.CreateStore(irbuilder.getInt64(0), at);
        llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "header", f);
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "body", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", f);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(header);
        llvm::Value* i = irbuilder.CreateLoad(irbuilder.getInt64Ty(), at);
        irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, count), body, done);
        irbuilder.SetInsertPoint(body);
        llvm::Value* x = irbuilder.CreateLoad(stored, irbuilder.CreateGEP(stored, left, i));
        llvm::Value* y = irbuilder.CreateLoad(stored, irbuilder.CreateGEP(stored, right, i));
        part(orderOf(element, x, y));
        irbuilder.CreateStore(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), at);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(done);
    };
    SemaType* shape = structural(type);
    if (TupleSemaType* tuple = asTuple(shape)) {
        for (unsigned i = 0; i < tuple->elements.size(); i++) part(orderOf(tuple->elements[i], irbuilder.CreateExtractValue(a, {i}), irbuilder.CreateExtractValue(b, {i})));
        same();
    } else if (SumSemaType* sum = asSum(shape)) {
        llvm::Value* left = tagOf(*sum, a);
        llvm::Value* right = tagOf(*sum, b);
        llvm::BasicBlock* tags = llvm::BasicBlock::Create(context, "tags", f);
        llvm::BasicBlock* payloads = llvm::BasicBlock::Create(context, "payloads", f);
        irbuilder.CreateCondBr(irbuilder.CreateICmpNE(left, right), tags, payloads);
        irbuilder.SetInsertPoint(tags);
        orders.push_back({irbuilder.CreateSelect(irbuilder.CreateICmpULT(left, right), irbuilder.getInt8(0), irbuilder.getInt8(2)), tags});
        irbuilder.CreateBr(decided);
        irbuilder.SetInsertPoint(payloads);
        llvm::BasicBlock* empty = llvm::BasicBlock::Create(context, "empty", f);
        llvm::SwitchInst* which = irbuilder.CreateSwitch(left, empty);
        for (size_t v = 0; v < sum->variants.size(); v++) {
            auto& held = sum->variants[v].elements;
            if (held.empty()) continue;
            llvm::BasicBlock* variant = llvm::BasicBlock::Create(context, sum->variants[v].name, f);
            which->addCase(llvm::cast<llvm::ConstantInt>(llvm::ConstantInt::get(left->getType(), v)), variant);
            irbuilder.SetInsertPoint(variant);
            llvm::Value* x = payloadOf(*sum, a, v);
            llvm::Value* y = payloadOf(*sum, b, v);
            for (unsigned i = 0; i < held.size(); i++) part(orderOf(held[i], irbuilder.CreateExtractValue(x, {i}), irbuilder.CreateExtractValue(y, {i})));
            same();
        }
        irbuilder.SetInsertPoint(empty);
        same();
    } else if (ArraySemaType* array = asArray(shape)) {
        llvm::AllocaInst* left = makeAlloca(lowered, "left");
        llvm::AllocaInst* right = makeAlloca(lowered, "right");
        irbuilder.CreateStore(a, left);
        irbuilder.CreateStore(b, right);
        elements(array->element, left, right, irbuilder.getInt64(array->size));
        same();
    } else if (HandleSemaType* heap = asHeapArray(shape)) {
        llvm::Value* leftLength = irbuilder.CreateExtractValue(a, {1});
        llvm::Value* rightLength = irbuilder.CreateExtractValue(b, {1});
        llvm::Value* shorter = irbuilder.CreateSelect(irbuilder.CreateICmpULT(leftLength, rightLength), leftLength, rightLength);
        elements(heap->element, irbuilder.CreateExtractValue(a, {0}), irbuilder.CreateExtractValue(b, {0}), shorter);
        // every element they share is the same, so the shorter comes first
        llvm::Value* lengths = irbuilder.CreateSelect(irbuilder.CreateICmpULT(leftLength, rightLength), irbuilder.getInt8(0), irbuilder.CreateSelect(irbuilder.CreateICmpUGT(leftLength, rightLength), irbuilder.getInt8(2), irbuilder.getInt8(1)));
        orders.push_back({lengths, irbuilder.GetInsertBlock()});
        irbuilder.CreateBr(decided);
    } else {
        same();
    }
    irbuilder.SetInsertPoint(decided);
    llvm::PHINode* order = irbuilder.CreatePHI(tag, orders.size());
    for (auto& [value, from] : orders) order->addIncoming(value, from);
    irbuilder.CreateRet(order);
    return f;
}

// a call of cmp or partialCmp with no definition written for it to call: the Order its tag is, or for partialCmp, Some of it, or None when the two don't compare
inline llvm::Value* Codegen::emitOrderCall(const Sema::OrderCall& call) {
    llvm::Value* tag = orderOf(call.type, emitExpr(*call.operands[0]), emitExpr(*call.operands[1]));
    llvm::Type* orderTag = tagType(*asSum(sema.orderOfType()));
    if (!call.isPartial) return irbuilder.CreateZExtOrTrunc(tag, orderTag);
    SumSemaType& maybe = *sema.partialOrderType();
    llvm::Value* some = makeVariant(maybe, SumSemaType::someIndex, {irbuilder.CreateZExtOrTrunc(tag, orderTag)});
    llvm::Value* none = makeVariant(maybe, SumSemaType::noneIndex, {});
    return irbuilder.CreateSelect(irbuilder.CreateICmpEQ(tag, irbuilder.getInt8(3)), none, some);
}
