#pragma once

#include "core.hpp"

// which variant a sum's value holds, as its tag
inline llvm::Value* Codegen::tagOf(SumSemaType& sum, llvm::Value* value) {
    if (isNullable(sum)) return irbuilder.CreateZExt(irbuilder.CreateIsNotNull(value), tagType(sum));
    if (sum.isEnum()) return value;
    return irbuilder.CreateExtractValue(value, {0});
}

// makes a sum's value holding a variant with its payload's values, where the bytes past a smaller payload are left as they are
inline llvm::Value* Codegen::makeVariant(SumSemaType& sum, size_t variant, const std::vector<llvm::Value*>& elements) {
    if (isNullable(sum)) return variant == SumSemaType::someIndex ? elements[0] : llvm::ConstantPointerNull::get(irbuilder.getPtrTy());
    llvm::Constant* tag = llvm::ConstantInt::get(tagType(sum), variant);
    if (sum.isEnum()) return tag;
    llvm::Type* layout = lower(&sum);
    llvm::AllocaInst* slot = makeAlloca(layout, "variant");
    irbuilder.CreateStore(tag, irbuilder.CreateStructGEP(layout, slot, 0));
    llvm::StructType* payload = payloadType(sum, variant);
    llvm::Value* at = irbuilder.CreateStructGEP(layout, slot, 1);
    for (size_t i = 0; i < elements.size(); i++) storeWhole(elements[i], irbuilder.CreateStructGEP(payload, at, i));
    return irbuilder.CreateLoad(layout, slot);
}

// the address of a variant's payload inside a sum at an address, which a Maybe[ptr[T]]'s pointer is itself
inline llvm::Value* Codegen::payloadAddress(SumSemaType& sum, llvm::Value* address) {
    if (isNullable(sum)) return address;
    return irbuilder.CreateStructGEP(lower(&sum), address, 1);
}

// a variant's payload out of a sum's value, as a struct of its values, which only means anything when the value holds that variant
inline llvm::Value* Codegen::payloadOf(SumSemaType& sum, llvm::Value* value, size_t variant) {
    llvm::StructType* payload = payloadType(sum, variant);
    if (isNullable(sum)) return irbuilder.CreateInsertValue(llvm::PoisonValue::get(payload), value, {0});
    llvm::AllocaInst* slot = makeAlloca(lower(&sum), "payload");
    irbuilder.CreateStore(value, slot);
    return irbuilder.CreateLoad(payload, payloadAddress(sum, slot));
}

// runs code for each variant of a sum's value whose payload owns something, given that payload, which is how a sum is freed or copied
inline void Codegen::forOwningVariants(SumSemaType& sum, llvm::Value* value, const std::function<void(size_t, llvm::Value*)>& each) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "variant.done", f);
    llvm::SwitchInst* which = irbuilder.CreateSwitch(tagOf(sum, value), done, sum.variants.size());
    for (size_t i = 0; i < sum.variants.size(); i++) {
        auto& elements = sum.variants[i].elements;
        if (!std::any_of(elements.begin(), elements.end(), [](SemaType* element) { return owns(element); })) continue;
        llvm::BasicBlock* block = llvm::BasicBlock::Create(context, "variant." + sum.variants[i].name, f, done);
        which->addCase(llvm::ConstantInt::get(tagType(sum), i), block);
        irbuilder.SetInsertPoint(block);
        each(i, payloadOf(sum, value, i));
        irbuilder.CreateBr(done);
    }
    irbuilder.SetInsertPoint(done);
}

// compares two values of a sum: equal when they hold the same variant and its payloads are equal value by value, with the same operator, so = compares them bit for bit and == by value
inline llvm::Value* Codegen::compareSums(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SumSemaType& sum) {
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Value* tag = tagOf(sum, lhs);
    llvm::AllocaInst* result = makeAlloca(irbuilder.getInt1Ty(), "equal");
    irbuilder.CreateStore(irbuilder.CreateICmpEQ(tag, tagOf(sum, rhs)), result);
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* payloads = llvm::BasicBlock::Create(context, "compare.payloads", f);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
    irbuilder.CreateCondBr(irbuilder.CreateLoad(irbuilder.getInt1Ty(), result), payloads, done);
    irbuilder.SetInsertPoint(payloads);
    // the variant both hold decides which payloads there are to compare
    llvm::SwitchInst* which = irbuilder.CreateSwitch(tag, done, sum.variants.size());
    for (size_t i = 0; i < sum.variants.size(); i++) {
        auto& elements = sum.variants[i].elements;
        if (elements.empty()) continue;
        llvm::BasicBlock* block = llvm::BasicBlock::Create(context, "compare." + sum.variants[i].name, f, done);
        which->addCase(llvm::ConstantInt::get(tagType(sum), i), block);
        irbuilder.SetInsertPoint(block);
        llvm::Value* left = payloadOf(sum, lhs, i);
        llvm::Value* right = payloadOf(sum, rhs, i);
        llvm::Value* equal = irbuilder.getTrue();
        for (size_t j = 0; j < elements.size(); j++) {
            unsigned at = static_cast<unsigned>(j);
            equal = irbuilder.CreateAnd(equal, compare(same, irbuilder.CreateExtractValue(left, {at}), irbuilder.CreateExtractValue(right, {at}), elements[j]));
        }
        irbuilder.CreateStore(equal, result);
        irbuilder.CreateBr(done);
    }
    irbuilder.SetInsertPoint(done);
    llvm::Value* equal = irbuilder.CreateLoad(irbuilder.getInt1Ty(), result);
    return isNegated ? irbuilder.CreateNot(equal) : equal;
}
