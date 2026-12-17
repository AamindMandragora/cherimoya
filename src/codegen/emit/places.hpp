#pragma once

#include "core.hpp"

// where a place's value lives: a binding's slot or global, or an element inside one, where a value that isn't a place, like a call's result, is put in a slot of its own first, so it can be indexed too
inline llvm::Value* Codegen::placeAddress(Expr& e) {
    llvm::Value* address = findPlace(e);
    // an object a write or a view is inside of keeps its address, so its predicate can be checked again
    if (auto watched = objectAddresses.find(&e); watched != objectAddresses.end()) watched->second = address;
    return address;
}

// works out a place's address, which placeAddress then keeps track of
inline llvm::Value* Codegen::findPlace(Expr& e) {
    // a variant named alone isn't a place, and a value wrapped in a Some is a new one, so either is put in a slot like a call's result
    bool isMade = sema.variantOf(&e) || sema.wrapsOf(&e) || sema.widenedTo(&e);
    if (e.kind == ExprKind::Ann && !isMade) return placeAddress(*static_cast<AnnExpr&>(e).expr);
    if (e.kind == ExprKind::Identifier && !isMade) return addressOf(static_cast<IdentifierExpr&>(e).decl);
    if (e.kind == ExprKind::Index && !isSlice(e) && !isMade) return elementAddress(static_cast<IndexExpr&>(e));
    // a call that yields a view yields the address of what it views, which is the place
    if (Symbol* function = viewCallee(e)) return emitView(e, function);
    llvm::Value* value = emitExpr(e);
    // a value wrapped in a Some is the Maybe, so the slot is as big as what was made, not the type written
    llvm::AllocaInst* slot = makeAlloca(value->getType(), "temporary");
    irbuilder.CreateStore(value, slot);
    return slot;
}

// an expression without the annotations around it
inline const Expr* Codegen::stripped(const Expr* e) {
    while (e->kind == ExprKind::Ann) e = static_cast<const AnnExpr*>(e)->expr.get();
    return e;
}

// the address of an element, xs[i], which traps when the index is past the end, saying the index, the array, and how many it holds: index 7 is past the end of 'xs', which holds 5, where a fixed array's elements are inside it and an array on the heap's are where its handle points, and the address of a pointer's value, p[], which is the pointer itself
inline llvm::Value* Codegen::elementAddress(IndexExpr& index) {
    SemaType* objectType = index.object->type;
    llvm::Value* base = placeAddress(*index.object);
    if (index.field) return partAt(objectType, base, sema.tupleIndex(&index));
    if (index.args.empty()) return irbuilder.CreateLoad(irbuilder.getPtrTy(), base);
    // a tuple's index is known when the program compiles, so it never traps
    if (asTuple(objectType)) return partAt(objectType, base, sema.tupleIndex(&index));
    HandleSemaType* heap = asHeapArray(objectType);
    llvm::Value* handle = heap ? irbuilder.CreateLoad(lower(objectType), base) : nullptr;
    llvm::Value* position = irbuilder.CreateZExt(emitExpr(*index.args[0]), irbuilder.getInt64Ty());
    llvm::Value* length = heap ? irbuilder.CreateExtractValue(handle, {1}) : irbuilder.getInt64(asArray(objectType)->size);
    uint64_t line = manager.getLineCol(index.span.start).line;
    trapIf(irbuilder.CreateICmpUGE(position, length), [&] {
        irbuilder.CreateCall(indexTrap(), {position, length, irbuilder.CreateGlobalString(sourceText(index.object->span)), irbuilder.getInt64(line)});
    });
    if (heap) return irbuilder.CreateGEP(lower(heap->element), irbuilder.CreateExtractValue(handle, {0}), position);
    return irbuilder.CreateGEP(lower(objectType), base, {irbuilder.getInt64(0), position});
}

// a slice, xs[a, ..., <b], as an array handle pointing at its first element and holding how many it has, which traps once, when it's made, if it runs past the end of its array or its ends count down, where the ends are worked out wide enough that a marker's step past one never wraps
inline llvm::Value* Codegen::emitSlice(IndexExpr& index) {
    SemaType* objectType = index.object->type;
    HandleSemaType* heap = asHeapArray(objectType);
    llvm::Value* base = placeAddress(*index.object);
    llvm::Value* data;
    llvm::Value* length;
    llvm::Type* element;
    if (heap) {
        llvm::Value* handle = irbuilder.CreateLoad(lower(objectType), base);
        data = irbuilder.CreateExtractValue(handle, {0});
        length = irbuilder.CreateExtractValue(handle, {1});
        element = lower(heap->element);
    } else {
        data = base;
        length = irbuilder.getInt64(asArray(objectType)->size);
        element = lower(asArray(objectType)->element);
    }
    // the ends as they're written, the one before the ... and the one after it, either of which can be left open
    auto& range = static_cast<RangeExpr&>(*index.args[0]);
    const RangeElem* first = nullptr;
    const RangeElem* last = nullptr;
    bool isAfter = false;
    for (auto& elem : range.elems) {
        if (!elem.value) {
            isAfter = true;
        } else if (isAfter) {
            last = &elem;
        } else if (!first) {
            first = &elem;
        }
    }
    llvm::Type* wide = irbuilder.getInt128Ty();
    auto end = [&](const RangeElem& elem) { return irbuilder.CreateZExt(emitExpr(*elem.value), wide); };
    llvm::Value* one = llvm::ConstantInt::get(wide, 1);
    llvm::Value* a = first ? end(*first) : llvm::ConstantInt::get(wide, 0);
    llvm::Value* b = last ? end(*last) : nullptr;
    uint64_t line = manager.getLineCol(index.span.start).line;
    auto narrow = [&](llvm::Value* v) { return irbuilder.CreateTrunc(v, irbuilder.getInt64Ty()); };
    // two ends with no marker count whichever way they're apart, so ones that count down only show when it runs
    if (first && last && !first->marker && !last->marker) {
        trapIf(irbuilder.CreateICmpUGT(a, b), [&] { irbuilder.CreateCall(sliceTrap(true), {narrow(a), narrow(b), irbuilder.getInt64(line)}); });
    }
    llvm::Value* start = first && first->marker ? irbuilder.CreateAdd(a, one) : a;
    llvm::Value* stop = !last ? irbuilder.CreateZExt(length, wide) : last->marker ? b : irbuilder.CreateAdd(b, one);
    // an empty slice is one that stops where it starts, and any other has to fit inside its array
    llvm::Value* isEmpty = irbuilder.CreateICmpUGE(start, stop);
    stop = irbuilder.CreateSelect(isEmpty, start, stop);
    llvm::Value* size = irbuilder.CreateZExt(length, wide);
    llvm::Value* isPast = irbuilder.CreateOr(irbuilder.CreateICmpUGT(start, size), irbuilder.CreateICmpUGT(stop, size));
    trapIf(isPast, [&] {
        llvm::Value* shownLast = irbuilder.CreateSelect(isEmpty, start, irbuilder.CreateSub(stop, one));
        irbuilder.CreateCall(sliceTrap(false), {narrow(start), narrow(shownLast), length, irbuilder.CreateGlobalString(sourceText(index.object->span)), irbuilder.getInt64(line)});
    });
    llvm::Value* at = narrow(start);
    llvm::Value* pointer = heap ? irbuilder.CreateGEP(element, data, at) : irbuilder.CreateGEP(lower(objectType), data, {irbuilder.getInt64(0), at});
    llvm::Value* handle = llvm::UndefValue::get(lower(index.type));
    handle = irbuilder.CreateInsertValue(handle, pointer, {0});
    return irbuilder.CreateInsertValue(handle, narrow(irbuilder.CreateSub(stop, start)), {1});
}

// the address of a place, the way addr takes it
inline llvm::Value* Codegen::emitAddress(Expr& place) {
    llvm::Value* address = placeAddress(place);
    SemaType* type = place.type;
    // a pointer's address is what it points at, through every pointer to a pointer
    for (HandleSemaType* pointer = asPointer(type); pointer; pointer = asPointer(type)) {
        address = irbuilder.CreateLoad(irbuilder.getPtrTy(), address);
        type = pointer->element;
    }
    // an array on the heap's address is its elements' and how many there are, which its handle already is
    if (asHeapArray(type)) return irbuilder.CreateLoad(lower(type), address);
    return address;
}

// lends a fixed array to an input that borrows an arr[T], as an array on the heap's handle to where its elements already are, a binding's or an element's, or a slot of their own for a value that isn't a place, where an input that can write the elements gets a copy unless the binding's elements can be written, so it never writes one that can't, like a string in read-only data
inline llvm::Value* Codegen::lend(Expr& e, bool isWritten) {
    auto& array = *asArray(e.type);
    bool isPlace = e.kind == ExprKind::Identifier || e.kind == ExprKind::Index;
    bool isWritable = e.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(e).decl->mutability.size() > 1 && static_cast<IdentifierExpr&>(e).decl->mutability[1];
    llvm::Value* address;
    if (isPlace && (!isWritten || isWritable)) {
        address = placeAddress(e);
    } else {
        llvm::Value* value = emitExpr(e);
        llvm::AllocaInst* slot = makeAlloca(lower(&array), "lent");
        irbuilder.CreateStore(value, slot);
        address = slot;
    }
    llvm::Type* handle = llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()});
    return heapArray(handle, address, irbuilder.getInt64(array.size));
}

// the address of a tuple's, a record's, or a fixed array's part at a position known when the program compiles, which is a field of a struct or an element of an array, by how the type is laid out
inline llvm::Value* Codegen::partAt(SemaType* type, llvm::Value* address, size_t index) {
    llvm::Type* layout = lower(type);
    if (layout->isStructTy()) return irbuilder.CreateStructGEP(layout, address, static_cast<unsigned>(index));
    return irbuilder.CreateGEP(layout, address, {irbuilder.getInt64(0), irbuilder.getInt64(index)});
}
