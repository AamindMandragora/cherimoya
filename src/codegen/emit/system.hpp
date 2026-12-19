#pragma once

#include "core.hpp"

#include <llvm/IR/InlineAsm.h>

// whether cheri knows how to ask the machine's system for something, which is Linux on x86-64 and ARM64
inline bool Codegen::isSystemKnown(const llvm::Triple& triple) {
    return triple.isOSLinux() && !triple.isX32() && (triple.getArch() == llvm::Triple::x86_64 || triple.getArch() == llvm::Triple::aarch64);
}

// a system call, which is one instruction: its number and inputs go in the registers the kernel reads, and its answer comes back in one, below 0 for what went wrong
inline llvm::Value* Codegen::emitSyscall(const Sema::SystemCall& asked, CallExpr& call) {
    std::vector<llvm::Value*> values;
    for (size_t i = 1; i < call.args.size(); i++) {
        Expr& arg = *call.args[i].value;
        if (asked.inputs[i - 1] == 'i') {
            values.push_back(emitExpr(arg));
            continue;
        }
        // bytes are where they are, like an input that borrows them
        llvm::Value* value = irbuilder.CreateLoad(lower(unview(arg.type)), guardedPlace(arg, false).first);
        values.push_back(irbuilder.CreatePtrToInt(irbuilder.CreateExtractValue(value, {0}), irbuilder.getInt64Ty()));
        if (asked.inputs[i - 1] == 'b') values.push_back(irbuilder.CreateExtractValue(value, {1}));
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
    return irbuilder.CreateCall(type, llvm::InlineAsm::get(type, isArm ? "svc #0" : "syscall", registers, true), values);
}
