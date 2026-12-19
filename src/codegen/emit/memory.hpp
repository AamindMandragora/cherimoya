#pragma once

#include "core.hpp"

// stores a value with each bool in it as its whole byte, part by part, so a copy of the bytes later on reads what was stored,
// where a bool stored as one bit leaves the rest of its byte unknown to the optimizer, which then shows it to gdb as optimized out
inline void Codegen::storeWhole(llvm::Value* value, llvm::Value* address) {
    llvm::Type* type = value->getType();
    if (type->isIntegerTy(1)) {
        irbuilder.CreateStore(irbuilder.CreateZExt(value, irbuilder.getInt8Ty()), address);
    } else if (auto* parts = llvm::dyn_cast<llvm::StructType>(type)) {
        for (unsigned i = 0; i < parts->getNumElements(); i++) storeWhole(irbuilder.CreateExtractValue(value, {i}), irbuilder.CreateStructGEP(parts, address, i));
    } else {
        irbuilder.CreateStore(value, address);
    }
}

// allocates count values of an element type through the runtime, zeroed when asked, which traps when they don't fit, saying what was being made: out of memory making 'arr[i64](n)'
inline llvm::Value* Codegen::allocate(llvm::Value* count, llvm::Type* element, bool isZeroed, Span span) {
    auto* type = llvm::FunctionType::get(irbuilder.getPtrTy(), {irbuilder.getInt64Ty(), irbuilder.getInt64Ty(), irbuilder.getInt32Ty(), irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
    auto alloc = module->getOrInsertFunction("cheri_alloc", type);
    uint64_t line = lineOf(span);
    return irbuilder.CreateCall(alloc, {count, sizeOf(element), irbuilder.getInt32(isZeroed), irbuilder.CreateGlobalString("out of memory making " + quoted(span)), irbuilder.getInt64(line)});
}

// an array on the heap as one value, its elements' address and how many there are
inline llvm::Value* Codegen::heapArray(llvm::Type* type, llvm::Value* data, llvm::Value* length) {
    return irbuilder.CreateInsertValue(irbuilder.CreateInsertValue(llvm::PoisonValue::get(type), data, {0}), length, {1});
}

// gives one piece of memory back, where null is nothing
inline void Codegen::freeMemory(llvm::Value* memory) {
    irbuilder.CreateCall(module->getOrInsertFunction("free", llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy()}, false)), {memory});
}

// frees what a value owns, all the way down: an array on the heap frees each element that owns something, then its memory, a pointer its value, then its memory, and a fixed array each element, where a pointer that's null, which only a top-level binding that hasn't been written yet holds, frees nothing
inline void Codegen::drop(llvm::Value* value, SemaType* type, bool isFreed) {
    if (!owns(type)) return;
    // Some[T] is the T it holds
    if (NamedSemaType* named = asNamed(type); named && named->form == NamedForm::Some) return drop(value, named->base, isFreed);
    // a drop written for the type, or for one it's made from, runs first, while what it holds is still there
    for (NamedSemaType* named = asNamed(type); named; named = asNamed(named->base)) {
        if (named->dropper) callDefinition(named->dropper, {value});
    }
    // a defined type is freed by a function of its own, which a type holding itself calls from inside
    if (NamedSemaType* named = asNamed(type); named && isFreed) {
        irbuilder.CreateCall(ownedFunction(*named, false), {value});
        return;
    }
    llvm::FunctionCallee release = module->getOrInsertFunction("free", llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy()}, false));
    if (HandleSemaType* handle = asHandle(type)) {
        bool isArray = handle->handle == HandleKind::Array;
        llvm::Value* data = isArray ? irbuilder.CreateExtractValue(value, {0}) : value;
        if (owns(handle->element)) {
            llvm::Type* element = lower(handle->element);
            if (isArray) {
                forEach(irbuilder.CreateExtractValue(value, {1}), [&](llvm::Value* i) { drop(irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, data, i)), handle->element); });
            } else {
                llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
                llvm::BasicBlock* held = llvm::BasicBlock::Create(context, "drop.held", f);
                llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "drop.done", f);
                irbuilder.CreateCondBr(irbuilder.CreateIsNull(data), done, held);
                irbuilder.SetInsertPoint(held);
                drop(irbuilder.CreateLoad(element, data), handle->element);
                irbuilder.CreateBr(done);
                irbuilder.SetInsertPoint(done);
            }
        }
        // a handle on the stack frees what its elements own, but its own memory goes with the function's frame
        if (isFreed) irbuilder.CreateCall(release, {data});
        return;
    }
    // a sum frees what its variant's payload owns, where a Maybe[ptr[T]] is the pointer, which frees nothing when it's null
    if (SumSemaType* sum = asSum(type)) {
        if (isNullable(*sum)) return drop(value, sum->some, isFreed);
        forOwningVariants(*sum, value, [&](size_t i, llvm::Value* payload) {
            auto& elements = sum->variants[i].elements;
            for (size_t j = 0; j < elements.size(); j++) {
                if (owns(elements[j])) drop(irbuilder.CreateExtractValue(payload, {static_cast<unsigned>(j)}), elements[j]);
            }
        });
        return;
    }
    // a tuple frees each element that owns something
    if (TupleSemaType* tuple = asTuple(type)) {
        for (size_t i = 0; i < tuple->elements.size(); i++) {
            if (owns(tuple->elements[i])) drop(irbuilder.CreateExtractValue(value, {static_cast<unsigned>(i)}), tuple->elements[i]);
        }
        return;
    }
    auto& array = *asArray(type);
    llvm::AllocaInst* slot = makeAlloca(lower(&array), "dropped");
    irbuilder.CreateStore(value, slot);
    llvm::Type* element = lower(array.element);
    forEach(irbuilder.getInt64(array.size), [&](llvm::Value* i) { drop(irbuilder.CreateLoad(element, irbuilder.CreateGEP(lower(&array), slot, {irbuilder.getInt64(0), i})), array.element); });
}

// the function that frees or copies a defined type that owns something, cheri.module.Name.drop or .copy, made the first time it's needed, so a type that holds itself, through a handle, is a function that calls itself instead of code that never ends
inline llvm::Function* Codegen::ownedFunction(NamedSemaType& named, bool isCopy) {
    auto& functions = isCopy ? copyFunctions : dropFunctions;
    auto found = functions.find(&named);
    if (found != functions.end()) return found->second;
    llvm::Type* type = lower(&named);
    auto* signature = llvm::FunctionType::get(isCopy ? type : irbuilder.getVoidTy(), {type}, false);
    llvm::Function* f = llvm::Function::Create(signature, llvm::Function::InternalLinkage, symbolPrefix + "." + named.name + (isCopy ? ".copy" : ".drop"), *module);
    functions[&named] = f;
    // its body is made right away, away from wherever it was first needed, with no lines of its own
    llvm::IRBuilderBase::InsertPointGuard guard(irbuilder);
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    SemaType* shape = structural(&named);
    if (isCopy) {
        irbuilder.CreateRet(copy(f->getArg(0), shape, named.decl->span));
    } else {
        drop(f->getArg(0), shape);
        irbuilder.CreateRetVoid();
    }
    return f;
}

// a deep copy of a value, which only differs from the value when it owns something: an array on the heap gets new memory holding a copy of each element, a pointer a new value, and a fixed array a copy of each element, where span is what's being made, for the trap when it doesn't fit
inline llvm::Value* Codegen::copy(llvm::Value* value, SemaType* type, Span span) {
    if (!owns(type)) return value;
    // Some[T] is the T it holds
    if (NamedSemaType* named = asNamed(type); named && named->form == NamedForm::Some) return copy(value, named->base, span);
    // a defined type is copied by a function of its own, which a type holding itself calls from inside
    if (NamedSemaType* named = asNamed(type)) return irbuilder.CreateCall(ownedFunction(*named, true), {value});
    // a sum copies what its variant's payload owns into a new value holding the same variant, where a Maybe[ptr[T]] copies the pointer's value unless it's null
    if (SumSemaType* sum = asSum(type)) {
        llvm::AllocaInst* slot = makeAlloca(lower(sum), "copied");
        irbuilder.CreateStore(value, slot);
        if (isNullable(*sum)) {
            llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
            llvm::BasicBlock* held = llvm::BasicBlock::Create(context, "copy.held", f);
            llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "copy.done", f);
            irbuilder.CreateCondBr(irbuilder.CreateIsNull(value), done, held);
            irbuilder.SetInsertPoint(held);
            irbuilder.CreateStore(copy(value, sum->some, span), slot);
            irbuilder.CreateBr(done);
            irbuilder.SetInsertPoint(done);
            return irbuilder.CreateLoad(lower(sum), slot);
        }
        forOwningVariants(*sum, value, [&](size_t i, llvm::Value* payload) {
            auto& elements = sum->variants[i].elements;
            for (size_t j = 0; j < elements.size(); j++) {
                unsigned at = static_cast<unsigned>(j);
                payload = irbuilder.CreateInsertValue(payload, copy(irbuilder.CreateExtractValue(payload, {at}), elements[j], span), {at});
            }
            irbuilder.CreateStore(payload, payloadAddress(*sum, slot));
        });
        return irbuilder.CreateLoad(lower(sum), slot);
    }
    if (HandleSemaType* handle = asHandle(type)) {
        llvm::Type* element = lower(handle->element);
        if (handle->handle == HandleKind::Pointer) {
            llvm::Value* memory = allocate(irbuilder.getInt64(1), element, false, span);
            irbuilder.CreateStore(copy(irbuilder.CreateLoad(element, value), handle->element, span), memory);
            return memory;
        }
        llvm::Value* data = irbuilder.CreateExtractValue(value, {0});
        llvm::Value* length = irbuilder.CreateExtractValue(value, {1});
        llvm::Value* memory = allocate(length, element, false, span);
        if (owns(handle->element)) {
            forEach(length, [&](llvm::Value* i) {
                llvm::Value* original = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, data, i));
                irbuilder.CreateStore(copy(original, handle->element, span), irbuilder.CreateGEP(element, memory, i));
            });
        } else {
            irbuilder.CreateMemCpy(memory, llvm::MaybeAlign(), data, llvm::MaybeAlign(), irbuilder.CreateMul(length, sizeOf(element)));
        }
        return heapArray(lower(type), memory, length);
    }
    if (TupleSemaType* tuple = asTuple(type)) {
        for (size_t i = 0; i < tuple->elements.size(); i++) {
            unsigned at = static_cast<unsigned>(i);
            value = irbuilder.CreateInsertValue(value, copy(irbuilder.CreateExtractValue(value, {at}), tuple->elements[i], span), {at});
        }
        return value;
    }
    auto& array = *asArray(type);
    llvm::Type* arrayType = lower(&array);
    llvm::Type* element = lower(array.element);
    llvm::AllocaInst* original = makeAlloca(arrayType, "original");
    llvm::AllocaInst* copied = makeAlloca(arrayType, "copied");
    irbuilder.CreateStore(value, original);
    forEach(irbuilder.getInt64(array.size), [&](llvm::Value* i) {
        llvm::Value* each = irbuilder.CreateLoad(element, irbuilder.CreateGEP(arrayType, original, {irbuilder.getInt64(0), i}));
        irbuilder.CreateStore(copy(each, array.element, span), irbuilder.CreateGEP(arrayType, copied, {irbuilder.getInt64(0), i}));
    });
    return irbuilder.CreateLoad(arrayType, copied);
}

// frees what each binding holds, in the order given, which is last declared first
inline void Codegen::dropAll(const std::vector<Symbol*>& symbols) {
    for (Symbol* symbol : symbols) drop(irbuilder.CreateLoad(lower(symbol->type), addressOf(symbol)), symbol->type, !sema.isOnStack(symbol));
}

// frees the temporaries of every frame from depth in, innermost first, which a yield leaving them does, where the frames stay, since the code after the yield is never emitted
inline void Codegen::dropTemporaries(size_t depth) {
    for (size_t i = temporaries.size(); i-- > depth;) {
        for (size_t j = temporaries[i].size(); j-- > 0;) drop(temporaries[i][j].value, temporaries[i][j].type, !temporaries[i][j].isOnStack);
    }
}

// makes a stack slot at the top of the current function, so a slot made in a loop is one slot instead of one per iteration, and mem2reg, which only promotes those, can turn it into registers
inline llvm::AllocaInst* Codegen::makeAlloca(llvm::Type* type, std::string_view name) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::IRBuilder<> entry(&f->getEntryBlock(), f->getEntryBlock().begin());
    return entry.CreateAlloca(type, nullptr, name);
}

// makes a symbol's stack slot, named after it, and describes it to the debugger, where input is an input's number from 1, or 0 for a binding
inline llvm::AllocaInst* Codegen::makeSlot(Symbol* symbol, unsigned input) {
    llvm::AllocaInst* slot = locals[symbol] = makeAlloca(slotType(symbol), symbol->name);
    if (debug) debug->declareVariable(slot, *symbol, input, irbuilder.GetInsertBlock());
    return slot;
}

// what a symbol's slot or global holds: its value, or for a view, the address of what it views
inline llvm::Type* Codegen::slotType(Symbol* symbol) {
    return symbol->isView ? irbuilder.getPtrTy() : lower(symbol->type);
}

// finds where a symbol's value lives: a stack slot for locals and parameters, or a global for top-level bindings, where a view's value lives wherever what it views does, whose address its slot holds
inline llvm::Value* Codegen::addressOf(Symbol* symbol) {
    llvm::Value* slot = nullptr;
    auto local = locals.find(symbol);
    if (local != locals.end()) slot = local->second;
    auto global = globals.find(symbol);
    if (global != globals.end()) slot = global->second;
    if (slot == nullptr) llvm_unreachable("every name has a slot or a global");
    return symbol->isView ? irbuilder.CreateLoad(irbuilder.getPtrTy(), slot) : slot;
}

// makes the global for a top-level binding, named like a function, cheri.module.name, and starting out as zero until the init function writes it
inline llvm::GlobalVariable* Codegen::makeGlobal(Symbol* symbol) {
    llvm::Type* type = slotType(symbol);
    auto* global = new llvm::GlobalVariable(*module, type, false, llvm::GlobalValue::InternalLinkage, llvm::Constant::getNullValue(type), symbolPrefix + "." + std::string(symbol->name));
    globals[symbol] = global;
    if (owns(symbol->type) && !symbol->isView && std::find(owningGlobals.begin(), owningGlobals.end(), symbol) == owningGlobals.end()) owningGlobals.insert(owningGlobals.begin(), symbol);
    if (debug) debug->declareGlobal(global, *symbol);
    return global;
}
