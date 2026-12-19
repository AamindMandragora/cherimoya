#pragma once

#include "core.hpp"

// calls one of std.io's functions with what it's given, where an input that's a view gets the address it's given, and no guards
inline llvm::Value* Codegen::callPart(Symbol* function, std::vector<llvm::Value*> args) {
    auto& signature = static_cast<FunctionSemaType&>(*function->type);
    for (SemaType* param : signature.params) {
        if (asView(param)) args.push_back(noGuard());
    }
    return emitCall(functionOf(function), args);
}

// a scan: each piece of its format is matched in turn, and each value's word is read by its type's input, giving Some of the record they fill, None[Unmatched] where one doesn't match, which frees what was read before it, or None[Ended] when there was nothing left to read
inline llvm::Value* Codegen::emitScan(const Sema::ScanCall& scan, Expr& e) {
    SumSemaType& result = *asSum(e.type);
    auto& record = *asTuple(result.some);
    SumSemaType& why = *asSum(result.none);
    llvm::Value* file = scan.file ? placeAddress(*scan.file) : addressOf(scan.input);
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* ended = llvm::BasicBlock::Create(context, "scan.ended", f);
    llvm::BasicBlock* unmatched = llvm::BasicBlock::Create(context, "scan.unmatched", f);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "scan.done", f);
    auto next = [&](llvm::Value* isMatched, size_t read, const std::vector<llvm::Value*>& values) {
        llvm::BasicBlock* on = llvm::BasicBlock::Create(context, "scan.on", f);
        llvm::BasicBlock* free = llvm::BasicBlock::Create(context, "scan.free", f);
        irbuilder.CreateCondBr(isMatched, on, free);
        irbuilder.SetInsertPoint(free);
        for (size_t k = 0; k < read; k++) drop(values[k], record.elements[k]);
        irbuilder.CreateBr(unmatched);
        irbuilder.SetInsertPoint(on);
    };
    llvm::Type* handle = llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()});
    auto lent = [&](const std::string& bytes) {
        llvm::AllocaInst* slot = makeAlloca(handle, "piece");
        irbuilder.CreateStore(heapArray(handle, irbuilder.CreateGlobalString(bytes, "piece"), irbuilder.getInt64(bytes.size())), slot);
        return slot;
    };
    llvm::BasicBlock* started = llvm::BasicBlock::Create(context, "scan.started", f);
    irbuilder.CreateCondBr(callPart(scan.parts[0], {file}), ended, started);
    irbuilder.SetInsertPoint(started);
    std::vector<llvm::Value*> values;
    for (size_t i = 0; i < scan.pieces.size(); i++) {
        if (!scan.pieces[i].empty()) next(callPart(scan.parts[1], {file, lent(scan.pieces[i])}), values.size(), values);
        if (i == scan.readers.size()) break;
        // a value stops where the piece after it starts, at whitespace, or for a string last in a line, at the line's end
        const std::string& after = scan.pieces[i + 1];
        bool isLast = i + 1 == scan.readers.size();
        int64_t stop = !after.empty() && after[0] != ' ' ? static_cast<unsigned char>(after[0]) : after.empty() && isLast && scan.isLine && scan.isWords[i] ? -2 : -1;
        llvm::Value* word = callPart(scan.parts[2], {file, irbuilder.getInt64(stop), irbuilder.getInt1(!scan.isWords[i])});
        Symbol* reader = scan.readers[i];
        llvm::Value* read = callDefinition(reader, {word});
        drop(word, unview(static_cast<FunctionSemaType*>(reader->type)->params[0]));
        SumSemaType& maybe = *asSum(static_cast<FunctionSemaType*>(reader->type)->returns);
        next(irbuilder.CreateICmpEQ(tagOf(maybe, read), llvm::ConstantInt::get(tagType(maybe), SumSemaType::someIndex)), values.size(), values);
        values.push_back(irbuilder.CreateExtractValue(payloadOf(maybe, read, SumSemaType::someIndex), {0}));
    }
    if (scan.isLine) next(callPart(scan.parts[3], {file}), values.size(), values);
    llvm::Value* filled = llvm::PoisonValue::get(lower(&record));
    for (size_t k = 0; k < values.size(); k++) filled = irbuilder.CreateInsertValue(filled, values[k], {static_cast<unsigned>(k)});
    llvm::Value* some = makeVariant(result, SumSemaType::someIndex, {filled});
    llvm::BasicBlock* read = irbuilder.GetInsertBlock();
    irbuilder.CreateBr(done);
    auto reason = [&](llvm::BasicBlock* block, std::string_view name) {
        irbuilder.SetInsertPoint(block);
        if (scan.isLine && name == "Unmatched") callPart(scan.parts[4], {file});
        llvm::Value* value = makeVariant(result, SumSemaType::noneIndex, {makeVariant(why, *why.variant(name), {})});
        irbuilder.CreateBr(done);
        return std::make_pair(value, irbuilder.GetInsertBlock());
    };
    auto [endedValue, endedBlock] = reason(ended, "Ended");
    auto [unmatchedValue, unmatchedBlock] = reason(unmatched, "Unmatched");
    irbuilder.SetInsertPoint(done);
    llvm::PHINode* joined = irbuilder.CreatePHI(lower(&result), 3, "scanned");
    joined->addIncoming(some, read);
    joined->addIncoming(endedValue, endedBlock);
    joined->addIncoming(unmatchedValue, unmatchedBlock);
    return joined;
}
