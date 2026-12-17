#pragma once

#include "core.hpp"

// gives a view the chain of guards on what it's inside of, where a view with none never gets a slot, unless an earlier binding gave it one
inline void Codegen::setGuards(Symbol* symbol, llvm::Value* guards) {
    auto found = guardSlots.find(symbol);
    if (found == guardSlots.end()) {
        if (llvm::isa<llvm::ConstantPointerNull>(guards)) return;
        llvm::Value* slot;
        if (symbol->owner == 0) {
            slot = new llvm::GlobalVariable(*module, irbuilder.getPtrTy(), false, llvm::GlobalValue::InternalLinkage, noGuard(), symbolPrefix + "." + std::string(symbol->name) + ".guards");
        } else {
            slot = makeAlloca(irbuilder.getPtrTy(), std::string(symbol->name) + ".guards");
        }
        found = guardSlots.emplace(symbol, slot).first;
    }
    irbuilder.CreateStore(guards, found->second);
}

// the guards on what a place is inside of, past what the place itself names: a view's, or a view a call just yielded
inline llvm::Value* Codegen::rootGuards(Expr& place) {
    const Expr* e = stripped(&place);
    while (e->kind == ExprKind::Index) e = stripped(static_cast<const IndexExpr*>(e)->object.get());
    if (e->kind == ExprKind::Identifier) {
        auto found = guardSlots.find(static_cast<const IdentifierExpr*>(e)->decl);
        if (found != guardSlots.end()) return irbuilder.CreateLoad(irbuilder.getPtrTy(), found->second);
    }
    if ((e->kind == ExprKind::Call || e->kind == ExprKind::Pipe) && calledGuards.count(e)) return calledGuards[e];
    return noGuard();
}

// a guard on a whole part, in front of the ones outside it, when its type has a predicate, which writing through anything inside it can break
inline llvm::Value* Codegen::guardWhole(llvm::Value* address, SemaType* type, Span span, llvm::Value* outside) {
    return guardWhole(address, type, quoted(span), outside);
}

inline llvm::Value* Codegen::guardWhole(llvm::Value* address, SemaType* type, const std::string& what, llvm::Value* outside) {
    NamedSemaType* named = asNamed(type);
    if (named == nullptr || named->predicate == nullptr || address == nullptr) return outside;
    return makeGuard(address, *named, brokenMessage(what, *named), outside);
}

// finds a place a view is made of, and the guards on everything with a predicate it's inside of, innermost first, where isWhole guards the place itself too, for a view whose type isn't the place's
inline std::pair<llvm::Value*, llvm::Value*> Codegen::guardedPlace(Expr& place, bool isWhole) {
    auto objects = sema.invariantObjects(place);
    for (auto& [object, named] : objects) objectAddresses[object] = nullptr;
    llvm::Value* address = placeAddress(place);
    llvm::Value* guards = rootGuards(place);
    // the chain runs inside out, so it's built from the outermost object in
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        llvm::Value* at = objectAddresses[it->first];
        if (at) guards = makeGuard(at, *it->second, brokenMessage(it->first->span, *it->second), guards);
    }
    for (auto& [object, named] : objects) objectAddresses.erase(object);
    if (isWhole) guards = guardWhole(address, place.type, place.span, guards);
    return {address, guards};
}

// traps unless a value holds a type's predicate, a refinement's or a product's invariant, where span is what the message calls the value
inline void Codegen::checkRefinement(llvm::Value* value, NamedSemaType& refinement, Span span) {
    if (refinement.predicate == nullptr || refinement.binder == nullptr) return;
    llvm::AllocaInst* slot = makeAlloca(value->getType(), "checked");
    irbuilder.CreateStore(value, slot);
    llvm::Value* holds = irbuilder.CreateCall(holdsFunction(refinement), {slot});
    trapIf(irbuilder.CreateNot(holds), brokenMessage(span, refinement), span);
}

// what a trap says about a value that doesn't hold its type's predicate
inline std::string Codegen::brokenMessage(Span span, NamedSemaType& named) {
    return brokenMessage(quoted(span), named);
}

inline std::string Codegen::brokenMessage(const std::string& what, NamedSemaType& named) {
    return what + " isn't a " + named.name + ", since it doesn't hold " + quoted(named.predicate->span);
}

// the function that tells whether the value at an address holds a type's predicate, which is defined once every function is, so the predicate runs in a function of its own wherever it's checked
inline llvm::Function* Codegen::holdsFunction(NamedSemaType& named) {
    auto found = holdsFunctions.find(&named);
    if (found != holdsFunctions.end()) return found->second;
    auto* type = llvm::FunctionType::get(irbuilder.getInt1Ty(), {irbuilder.getPtrTy()}, false);
    llvm::Function* f = llvm::Function::Create(type, llvm::Function::InternalLinkage, symbolPrefix + "." + named.name + ".holds", *module);
    holdsOrder.push_back(&named);
    return holdsFunctions[&named] = f;
}

// emits a predicate's function, with the predicate's name for the value holding the address it's given, where defining one can need another, for a product holding a refined field
inline void Codegen::defineHolds(NamedSemaType& named) {
    llvm::Function* f = holdsFunctions.at(&named);
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    beginFunction(f, nullptr, {}, named.predicate->span, true);
    llvm::AllocaInst* slot = makeAlloca(lower(named.binder->type), named.binder->name);
    irbuilder.CreateStore(irbuilder.CreateLoad(lower(named.binder->type), f->getArg(0)), slot);
    locals[named.binder] = slot;
    llvm::Value* holds = withTemporaries([&] { return emitExpr(*named.predicate); });
    Located located(irbuilder, debug.get(), named.predicate->span);
    if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateRet(holds);
    endFunction();
}

// a guard says what a view is inside of that has a predicate, which writing through the view can break: the object's address, its predicate's function, the trap's message, and the guards outside it, where a guard with no object joins two chains, for a view a call yields from more than one input
inline llvm::StructType* Codegen::guardType() {
    return llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy()});
}

// makes a guard for an object with a predicate, in front of the chain outside it
inline llvm::Value* Codegen::makeGuard(llvm::Value* object, NamedSemaType& named, const std::string& message, llvm::Value* outside) {
    llvm::StructType* type = guardType();
    llvm::AllocaInst* guard = makeAlloca(type, "guard");
    irbuilder.CreateStore(object, irbuilder.CreateStructGEP(type, guard, 0));
    irbuilder.CreateStore(holdsFunction(named), irbuilder.CreateStructGEP(type, guard, 1));
    irbuilder.CreateStore(irbuilder.CreateGlobalString(message), irbuilder.CreateStructGEP(type, guard, 2));
    irbuilder.CreateStore(outside, irbuilder.CreateStructGEP(type, guard, 3));
    irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 4));
    return guard;
}

// joins two chains of guards, so both are checked, where an empty one joins as the other
inline llvm::Value* Codegen::joinGuards(llvm::Value* a, llvm::Value* b) {
    if (llvm::isa<llvm::ConstantPointerNull>(a)) return b;
    if (llvm::isa<llvm::ConstantPointerNull>(b)) return a;
    llvm::StructType* type = guardType();
    llvm::AllocaInst* guard = makeAlloca(type, "guards");
    irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 0));
    irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 1));
    irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 2));
    irbuilder.CreateStore(a, irbuilder.CreateStructGEP(type, guard, 3));
    irbuilder.CreateStore(b, irbuilder.CreateStructGEP(type, guard, 4));
    return guard;
}

// the chain with no guards in it
inline llvm::Constant* Codegen::noGuard() {
    return llvm::ConstantPointerNull::get(irbuilder.getPtrTy());
}

// checks every guard in a chain after a write, trapping at the write's line with the first one that doesn't hold
inline void Codegen::checkGuards(llvm::Value* chain, Span span) {
    if (llvm::isa<llvm::ConstantPointerNull>(chain)) return;
    irbuilder.CreateCall(guardsFunction(), {chain, irbuilder.getInt64(manager.getLineCol(span.start).line)});
}

// the function that walks a chain of guards, cheri.guards, which checks each object, then the chains it joins, outside in
inline llvm::Function* Codegen::guardsFunction() {
    std::string name = symbolPrefix + ".guards";
    if (llvm::Function* existing = module->getFunction(name)) return existing;
    auto* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
    llvm::Function* f = llvm::Function::Create(type, llvm::Function::InternalLinkage, name, *module);
    llvm::IRBuilder<> b(context);
    llvm::BasicBlock* entry = llvm::BasicBlock::Create(context, "entry", f);
    llvm::BasicBlock* visit = llvm::BasicBlock::Create(context, "visit", f);
    llvm::BasicBlock* check = llvm::BasicBlock::Create(context, "check", f);
    llvm::BasicBlock* fail = llvm::BasicBlock::Create(context, "fail", f);
    llvm::BasicBlock* onward = llvm::BasicBlock::Create(context, "onward", f);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", f);
    llvm::StructType* guard = guardType();
    llvm::Value* line = f->getArg(1);
    b.SetInsertPoint(entry);
    b.CreateBr(visit);
    b.SetInsertPoint(visit);
    llvm::PHINode* at = b.CreatePHI(b.getPtrTy(), 2);
    at->addIncoming(f->getArg(0), entry);
    b.CreateCondBr(b.CreateIsNull(at), done, check);
    b.SetInsertPoint(check);
    llvm::Value* object = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 0));
    llvm::Value* holds = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 1));
    // a guard that joins two chains has no object of its own
    llvm::BasicBlock* test = llvm::BasicBlock::Create(context, "test", f, fail);
    b.CreateCondBr(b.CreateIsNull(object), onward, test);
    b.SetInsertPoint(test);
    llvm::Value* isHeld = b.CreateCall(llvm::FunctionType::get(b.getInt1Ty(), {b.getPtrTy()}, false), holds, {object});
    b.CreateCondBr(isHeld, onward, fail);
    b.SetInsertPoint(fail);
    b.CreateCall(trap(), {b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 2)), line});
    b.CreateUnreachable();
    b.SetInsertPoint(onward);
    b.CreateCall(f, {b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 4)), line});
    at->addIncoming(b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 3)), onward);
    b.CreateBr(visit);
    b.SetInsertPoint(done);
    b.CreateRetVoid();
    return f;
}
