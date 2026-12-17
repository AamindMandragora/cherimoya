#pragma once

#include "core.hpp"

// emits a loop as a header that decides whether to run the body again, where a while loop's header tests its condition, a for-each's counts through its source's elements, and an infinite loop's header is its body
inline llvm::Value* Codegen::emitRepeat(RepeatExpr& repeat) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "repeat.body", f);
    llvm::BasicBlock* end = llvm::BasicBlock::Create(context, "repeat.end", f);
    llvm::BasicBlock* header = repeat.cond ? llvm::BasicBlock::Create(context, "repeat.header", f) : body;
    bool hasHeader = repeat.cond || repeat.binder;
    llvm::BasicBlock* leave = hasHeader ? llvm::BasicBlock::Create(context, "repeat.leave", f) : nullptr;
    // a for-each's next pass starts by counting on, and every other loop's at its header
    llvm::BasicBlock* next = repeat.binder ? llvm::BasicBlock::Create(context, "repeat.next", f) : header;
    std::function<void()> bind;
    if (repeat.binder) {
        bind = beginForEach(repeat, body, leave, next);
    } else {
        irbuilder.CreateBr(header);
    }
    // a failed condition leaves the loop, and the condition's temporaries are freed before it decides
    if (repeat.cond) {
        irbuilder.SetInsertPoint(header);
        irbuilder.CreateCondBr(withTemporaries([&] { return emitExpr(*repeat.cond); }), body, leave);
    }
    // where a value the loop yields goes, which a loop with a header gives as a Some, and None when its header ends it
    llvm::AllocaInst* result = carriesValue(repeat.type) ? makeAlloca(lower(repeat.type), "result") : nullptr;
    // leaving when the header says to frees what sema found has to be freed there
    if (leave) {
        irbuilder.SetInsertPoint(leave);
        dropAll(sema.dropsAt(&repeat));
        if (result) irbuilder.CreateStore(makeVariant(*asSum(repeat.type), SumSemaType::noneIndex, {}), result);
        irbuilder.CreateBr(end);
    }
    exits.push_back(Exit{TargetKind::Loop, labelOf(repeat.name), end, result, temporaries.size(), &repeat, next});
    irbuilder.SetInsertPoint(body);
    if (debug) debug->enterScope(repeat.body->span);
    if (bind) bind();
    emitStmts(repeat.body->stmts);
    if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&repeat.body->stmts));
    if (debug) debug->leaveScope();
    exits.pop_back();
    if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(next);
    irbuilder.SetInsertPoint(end);
    return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
}

// finds a for-each's source once and starts counting through it: an empty one leaves at once, next counts on until the last index, and what it returns binds the element the pass is on at the top of the body, a range's as a value and an array's as its address
inline std::function<void()> Codegen::beginForEach(RepeatExpr& repeat, llvm::BasicBlock* body, llvm::BasicBlock* leave, llvm::BasicBlock* next) {
    SemaType* type = repeat.source->type;
    Span span = repeat.source->span;
    // an array's elements are views, which writing through can break what the array is inside of
    llvm::Value* guards = noGuard();
    llvm::Value* last = nullptr;
    llvm::Value* isEmpty = nullptr;
    std::function<llvm::Value*(llvm::Value*)> element;
    if (RangeSemaType* range = asRange(type)) {
        llvm::Value* value = emitExpr(*repeat.source);
        trapIfUnstrided(value, *range, span);
        std::tie(last, isEmpty) = rangeLast(value, *range);
        // a range of floats that saturated has more elements than its index can count, but every other range, even one of every value of its type, has a last index
        if (asFloat(range->element)) trapIf(rangeFlag(value, IsSaturated), uncountable(last), span);
        element = [this, value, range, span](llvm::Value* i) { return rangeElement(value, *range, i, span); };
    } else {
        // an array on the heap's elements are where its handle points, and a fixed array's are inside it
        HandleSemaType* heap = asHeapArray(type);
        llvm::Value* length;
        llvm::Value* data;
        auto [address, found] = guardedPlace(*repeat.source, true);
        guards = found;
        if (heap) {
            llvm::Value* handle = irbuilder.CreateLoad(lower(type), address);
            data = irbuilder.CreateExtractValue(handle, {0});
            length = irbuilder.CreateExtractValue(handle, {1});
        } else {
            data = address;
            length = irbuilder.getInt64(asArray(type)->size);
        }
        isEmpty = irbuilder.CreateICmpEQ(length, irbuilder.getInt64(0));
        last = irbuilder.CreateSub(length, irbuilder.getInt64(1));
        llvm::Type* stored = heap ? lower(heap->element) : lower(type);
        element = [this, data, stored, heap](llvm::Value* i) {
            if (heap) return irbuilder.CreateGEP(stored, data, i);
            return irbuilder.CreateGEP(stored, data, {irbuilder.getInt64(0), i});
        };
    }
    llvm::Type* counter = last->getType();
    llvm::AllocaInst* index = makeAlloca(counter, "index");
    irbuilder.CreateStore(llvm::ConstantInt::get(counter, 0), index);
    irbuilder.CreateCondBr(isEmpty, leave, body);
    // the next pass is the one after this index, unless this one was the last
    llvm::BasicBlock* onward = llvm::BasicBlock::Create(context, "repeat.onward", body->getParent());
    irbuilder.SetInsertPoint(next);
    llvm::Value* at = irbuilder.CreateLoad(counter, index);
    irbuilder.CreateCondBr(irbuilder.CreateICmpEQ(at, last), leave, onward);
    irbuilder.SetInsertPoint(onward);
    irbuilder.CreateStore(irbuilder.CreateAdd(at, llvm::ConstantInt::get(counter, 1)), index);
    irbuilder.CreateBr(body);
    // a pack takes each element apart, a range's as a value and an array's as the addresses of its parts
    if (repeat.binder->kind == PatternKind::Pack) {
        SemaType* each = asRange(type) ? asRange(type)->element : elementOf(type);
        bool isAddress = !asRange(type);
        std::string what = "an element of " + quoted(repeat.source->span);
        return [this, &repeat, index, counter, element, each, isAddress, guards, what] { bindParts(*repeat.binder, element(irbuilder.CreateLoad(counter, index)), each, isAddress, guards, what); };
    }
    Symbol* symbol = repeat.binder->kind == PatternKind::Binder ? static_cast<BinderPattern&>(*repeat.binder).decl : nullptr;
    if (symbol == nullptr) return nullptr;
    return [this, symbol, index, counter, element, guards] {
        irbuilder.CreateStore(element(irbuilder.CreateLoad(counter, index)), makeSlot(symbol));
        if (symbol->isView) setGuards(symbol, guards);
    };
}
