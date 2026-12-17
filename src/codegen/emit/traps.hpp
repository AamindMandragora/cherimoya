#pragma once

#include "core.hpp"

// finds or declares the runtime's trap, which prints a message with its line and aborts, and never returns
inline llvm::Function* Codegen::trap() {
    llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
    llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction("cheri_trap", type).getCallee());
    // telling LLVM the call never returns lets it drop everything after a trap
    f->addFnAttr(llvm::Attribute::NoReturn);
    return f;
}

// stops the program with a message and the line it's on when fails is true at run time
inline void Codegen::trapIf(llvm::Value* fails, const std::string& message, Span span) {
    uint64_t line = lineOf(span);
    trapIf(fails, [&] { irbuilder.CreateCall(trap(), {irbuilder.CreateGlobalString(message), irbuilder.getInt64(line)}); });
}

// finds or declares the runtime's trap for an index past the end of an array, which prints the index and the length, since they're only known at run time
inline llvm::Function* Codegen::indexTrap() {
    llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getInt64Ty(), irbuilder.getInt64Ty(), irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
    llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction("cheri_trap_index", type).getCallee());
    f->addFnAttr(llvm::Attribute::NoReturn);
    return f;
}

// the runtime's traps for a slice past the end of its array and for one that counts down, which never return
inline llvm::Function* Codegen::sliceTrap(bool isDown) {
    std::vector<llvm::Type*> inputs{irbuilder.getInt64Ty(), irbuilder.getInt64Ty()};
    if (!isDown) inputs.insert(inputs.end(), {irbuilder.getInt64Ty(), irbuilder.getPtrTy()});
    inputs.push_back(irbuilder.getInt64Ty());
    llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), inputs, false);
    llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction(isDown ? "cheri_trap_slice_down" : "cheri_trap_slice", type).getCallee());
    f->addFnAttr(llvm::Attribute::NoReturn);
    return f;
}

// the line a trap names, with its file's number in the high half, which is 0 for the file being built
inline uint64_t Codegen::lineOf(Span span) {
    return uint64_t(manager.fileAt(span.start)) << 32 | manager.getLineCol(span.start).line;
}

// the names of the program's files, by their numbers, which the runtime reads when something traps
inline void Codegen::writeFileNames() {
    std::vector<llvm::Constant*> names;
    for (auto& file : manager.allFiles()) names.push_back(irbuilder.CreateGlobalString(file.path, "file", 0, module.get()));
    auto* type = llvm::ArrayType::get(irbuilder.getPtrTy(), names.size());
    new llvm::GlobalVariable(*module, type, true, llvm::GlobalValue::ExternalLinkage, llvm::ConstantArray::get(type, names), "cheri_files");
}

// the source text of a span, which an assertion's trap message is
inline std::string Codegen::sourceText(Span span) {
    return std::string(manager.text().substr(span.start, span.length()));
}

// the source text of a span, quoted, for trap messages like 'x * y' overflowed i8
inline std::string Codegen::quoted(Span span) {
    return "'" + sourceText(span) + "'";
}
