#pragma once

#include "core.hpp"
#include "type.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/InlineAsm.h>

// whether cheri knows how to ask the machine's system for something, which is Linux on x86-64 and ARM64
inline bool Codegen::isSystemKnown(const llvm::Triple& triple) {
    return triple.isOSLinux() && !triple.isX32() && (triple.getArch() == llvm::Triple::x86_64 || triple.getArch() == llvm::Triple::aarch64);
}

// a system call, which is one instruction: its number and inputs go in the registers the kernel reads, and its answer comes back in one, below 0 for what went wrong
inline llvm::Value* Codegen::emitSyscall(const Sema::SystemCall& asked, CallExpr& call) {
    std::vector<llvm::Value*> values;
    size_t next = 1;
    for (const char* input = asked.inputs; *input; input++) {
        // the environment is the one libc keeps, which it was given at the start
        if (*input == 'e') {
            auto* environ = module->getOrInsertGlobal("environ", irbuilder.getPtrTy());
            values.push_back(irbuilder.CreatePtrToInt(irbuilder.CreateLoad(irbuilder.getPtrTy(), environ), irbuilder.getInt64Ty()));
            continue;
        }
        Expr& arg = *call.args[next++].value;
        if (*input == 'i') {
            values.push_back(emitExpr(arg));
            continue;
        }
        // a fixed array's elements are where it is, and its count is in its type
        if (auto* fixed = asArray(unview(arg.type))) {
            values.push_back(irbuilder.CreatePtrToInt(guardedPlace(arg, false).first, irbuilder.getInt64Ty()));
            if (*input == 'm') values.push_back(irbuilder.getInt64(fixed->size));
            continue;
        }
        // an array is where it is, like an input that borrows it
        llvm::Value* value = irbuilder.CreateLoad(lower(unview(arg.type)), guardedPlace(arg, false).first);
        llvm::Value* data = irbuilder.CreateExtractValue(value, {0});
        if (*input == 'l') data = addressList(value, lower(elementOf(unview(arg.type))));
        values.push_back(irbuilder.CreatePtrToInt(data, irbuilder.getInt64Ty()));
        if (*input == 'b' || *input == 'm') values.push_back(irbuilder.CreateExtractValue(value, {1}));
    }
    llvm::Triple triple(module->getTargetTriple());
    usesSystem = true;
    // a build for any other system is reported once everything is lowered
    if (!isSystemKnown(triple)) return irbuilder.getInt64(-1);
    bool isArm = triple.getArch() == llvm::Triple::aarch64;
    static const char* const x86[] = {"di", "si", "dx", "r10", "r8", "r9"};
    static const char* const arm[] = {"x0", "x1", "x2", "x3", "x4", "x5"};
    std::string registers = isArm ? "={x0},{x8}" : "={ax},{ax}";
    for (size_t i = 0; i < values.size(); i++) registers += std::string(",{") + (isArm ? arm : x86)[i] + "}";
    registers += isArm ? ",~{memory},~{cc}" : ",~{rcx},~{r11},~{memory},~{dirflag},~{fpsr},~{flags}";
    values.insert(values.begin(), irbuilder.getInt64(isArm ? asked.arm64 : asked.x86));
    auto* type = llvm::FunctionType::get(irbuilder.getInt64Ty(), std::vector<llvm::Type*>(values.size(), irbuilder.getInt64Ty()), false);
    llvm::Value* answer = irbuilder.CreateCall(type, llvm::InlineAsm::get(type, isArm ? "svc #0" : "syscall", registers, true), values);
    if (asked.isNever) neverAfter();
    return answer;
}

// the addresses of a list of strings, in a list of their own on the stack that ends in a null, which is how C passes them, where each string already ends in its 0
inline llvm::Value* Codegen::addressList(llvm::Value* strings, llvm::Type* string) {
    llvm::Value* data = irbuilder.CreateExtractValue(strings, {0});
    llvm::Value* count = irbuilder.CreateExtractValue(strings, {1});
    // room for each address, and the null after them
    llvm::Value* list = irbuilder.CreateAlloca(irbuilder.getPtrTy(), irbuilder.CreateAdd(count, irbuilder.getInt64(1)));
    forEach(count, [&](llvm::Value* i) {
        llvm::Value* one = irbuilder.CreateLoad(string, irbuilder.CreateGEP(string, data, i));
        llvm::Value* address = irbuilder.CreateExtractValue(one, {0});
        irbuilder.CreateStore(address, irbuilder.CreateGEP(irbuilder.getPtrTy(), list, i));
    });
    irbuilder.CreateStore(llvm::ConstantPointerNull::get(irbuilder.getPtrTy()), irbuilder.CreateGEP(irbuilder.getPtrTy(), list, count));
    return list;
}
