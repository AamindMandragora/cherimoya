#pragma once

#include "core.hpp"

// the name a call calls, which is inside the brackets a generic's types are written in, f[i64](x)
inline IdentifierExpr& Codegen::calledName(Expr& callee) {
    if (callee.kind == ExprKind::Index) return static_cast<IdentifierExpr&>(*static_cast<IndexExpr&>(callee).object);
    return static_cast<IdentifierExpr&>(callee);
}

// the function a call or a pipe calls by name, when it yields a view, or null for anything else
inline Symbol* Codegen::viewCallee(Expr& e) {
    Expr* callee = nullptr;
    if (e.kind == ExprKind::Call) callee = static_cast<CallExpr&>(e).callee.get();
    if (e.kind == ExprKind::Pipe) {
        auto& pipe = static_cast<PipeExpr&>(e);
        callee = pipe.op.kind == TokenKind::PipeFwd ? pipe.rhs.get() : pipe.lhs.get();
        if (callee->kind == ExprKind::Call) callee = static_cast<CallExpr&>(*callee).callee.get();
    }
    if (callee != nullptr && callee->kind == ExprKind::Index) callee = static_cast<IndexExpr&>(*callee).object.get();
    if (callee == nullptr || callee->kind != ExprKind::Identifier) return nullptr;
    Symbol* function = static_cast<IdentifierExpr&>(*callee).decl;
    if (function == nullptr || function->kind != SymbolKind::Function) return nullptr;
    return asView(static_cast<FunctionSemaType*>(function->type)->returns) ? function : nullptr;
}

// a use of an operator's definition, a call of it with the operands as its arguments, which reads what it yields when that's a view
inline llvm::Value* Codegen::callOperator(Expr& e, Symbol* definition, const std::vector<Expr*>& operands) {
    llvm::Value* result = emitArguments(definition, operands, operands, e);
    if (result && asView(static_cast<FunctionSemaType*>(definition->type)->returns)) return irbuilder.CreateLoad(lower(e.type), result);
    return result;
}

// a call's value when the function yields a view, which reads what it views, since a view reads as the thing it views, or the value it yields otherwise
inline llvm::Value* Codegen::readView(Expr& e, llvm::Value* result) {
    if (result == nullptr || !viewCallee(e)) return result;
    return irbuilder.CreateLoad(lower(e.type), result);
}

// the address a call that yields a view yields, which is the place it views
inline llvm::Value* Codegen::emitView(Expr& e, Symbol* function) {
    std::vector<Expr*> written;
    std::vector<Expr*>* inputs;
    if (e.kind == ExprKind::Call) {
        auto& call = static_cast<CallExpr&>(e);
        for (auto& arg : call.args) written.push_back(arg.value.get());
        inputs = &call.inputs;
    } else {
        auto& pipe = static_cast<PipeExpr&>(e);
        bool isForward = pipe.op.kind == TokenKind::PipeFwd;
        Expr* callee = isForward ? pipe.rhs.get() : pipe.lhs.get();
        written.push_back(isForward ? pipe.lhs.get() : pipe.rhs.get());
        if (callee->kind == ExprKind::Call) {
            for (auto& arg : static_cast<CallExpr&>(*callee).args) written.push_back(arg.value.get());
        }
        inputs = &pipe.inputs;
    }
    Located located(irbuilder, debug.get(), e.span);
    return emitArguments(function, written, *inputs, e);
}

// calls a function by name: the arguments are evaluated in the order they're written, then each input that didn't get one takes its default, which is a call of its own on the inputs before it, in order
inline llvm::Value* Codegen::emitArguments(Symbol* function, std::vector<Expr*> written, const std::vector<Expr*>& inputs, Expr& call) {
    Expr* callExpr = &call;
    Span callSpan = call.span;
    std::sort(written.begin(), written.end(), [](Expr* a, Expr* b) { return a->span.start < b->span.start; });
    std::unordered_map<Expr*, llvm::Value*> values;
    auto& params = static_cast<FunctionSemaType*>(function->type)->params;
    // a compound assignment's place is already found, and is read once the value is worked out
    auto found = std::exchange(foundPlace, std::nullopt);
    for (Expr* arg : written) {
        if (found && arg == found->place) continue;
        // an input that's a view gets the address of the place it's given, or of a slot holding a value that isn't one
        size_t slot = std::find(inputs.begin(), inputs.end(), arg) - inputs.begin();
        // a fixed array lent as an array on the heap is a handle made for the call, which a view input gets the address of
        if (sema.isLent(arg)) {
            auto& levels = function->function->inputs[slot].decl->mutability;
            llvm::Value* handle = lend(*arg, levels.size() > 1 && levels[1]);
            llvm::AllocaInst* held = makeAlloca(handle->getType(), "lent");
            irbuilder.CreateStore(handle, held);
            values[arg] = held;
            // only a name is lent to be written, so its guards are its own, and the array's, when its type has a predicate
            if (stripped(arg)->kind == ExprKind::Identifier) argumentGuards[arg] = guardWhole(placeAddress(*arg), arg->type, arg->span, rootGuards(*arg));
            continue;
        }
        if (slot < params.size() && asView(params[slot])) {
            // a view of something with a predicate that isn't the input's type, like a refinement lent as its base, guards it too
            auto [address, guards] = guardedPlace(*arg, unview(params[slot]) != arg->type);
            values[arg] = address;
            argumentGuards[arg] = guards;
            continue;
        }
        values[arg] = emitExpr(*arg);
    }
    if (found) {
        size_t slot = std::find(inputs.begin(), inputs.end(), found->place) - inputs.begin();
        bool isView = asView(params[slot]) != nullptr;
        values[found->place] = isView ? found->address : irbuilder.CreateLoad(lower(found->place->type), found->address);
        if (isView) argumentGuards[found->place] = found->guards;
    }
    std::vector<llvm::Value*> args;
    for (size_t i = 0; i < inputs.size(); i++) {
        if (inputs[i]) {
            args.push_back(values[inputs[i]]);
            continue;
        }
        // a default that owns something and goes to an input that borrows it is the call's temporary, freed with the rest of its statement's
        auto& input = function->function->inputs[i];
        llvm::Value* made = emitCall(defaults[&input], args);
        args.push_back(made);
        SemaType* type = unview(params[i]);
        if (asView(params[i])) {
            llvm::AllocaInst* held = makeAlloca(lower(type), "default");
            irbuilder.CreateStore(args.back(), held);
            args.back() = held;
        }
        // a default that's another input, or part of one, is that input's to free
        Expr& written = *const_cast<Expr*>(stripped(input.fallback.get()));
        bool isMade = sema.variantOf(&written) || sema.wrapsOf(&written) || sema.widenedTo(&written);
        bool isBorrowed = !isMade && (written.kind == ExprKind::Identifier || written.kind == ExprKind::Index || viewCallee(written));
        if (owns(type) && !input.decl->isOwned && !isBorrowed && !temporaries.empty()) temporaries.back().push_back({made, type, false});
    }
    // each view input's guards follow the inputs, where a default's have none
    std::vector<llvm::Value*> guards;
    for (size_t i = 0; i < inputs.size(); i++) {
        if (!asView(params[i])) continue;
        auto found = inputs[i] ? argumentGuards.find(inputs[i]) : argumentGuards.end();
        guards.push_back(found != argumentGuards.end() ? found->second : noGuard());
    }
    // a view the call yields could be inside of any argument it views, and anything outside it
    llvm::Value* yielded = noGuard();
    if (asView(static_cast<FunctionSemaType*>(function->type)->returns)) {
        for (Expr* arg : written) {
            auto found = argumentGuards.find(arg);
            if (found == argumentGuards.end()) continue;
            // a lent array's value is the handle made for the call, whose guards already have the array's own
            yielded = joinGuards(yielded, sema.isLent(arg) ? found->second : guardWhole(values[arg], arg->type, arg->span, found->second));
        }
        calledGuards[callExpr] = yielded;
    }
    for (Expr* arg : written) argumentGuards.erase(arg);
    bool isExtern = function->function->body == nullptr;
    if (!isExtern) args.insert(args.end(), guards.begin(), guards.end());
    llvm::Value* result = emitCall(functionOf(function), args);
    // an extern can't check what its inputs are inside of, so its caller does once it returns
    if (isExtern) {
        for (llvm::Value* chain : guards) checkGuards(chain, callSpan);
    }
    return result;
}

// calls a function, where a void function's call has no value
inline llvm::Value* Codegen::emitCall(llvm::Function* f, std::vector<llvm::Value*> args) {
    llvm::Value* result = irbuilder.CreateCall(f, args);
    if (f->doesNotReturn()) neverAfter();
    return f->getReturnType()->isVoidTy() ? nullptr : result;
}

// ends the block after what never comes back, and goes on in one nothing reaches, so the rest of the expression it's in still has somewhere to go
inline void Codegen::neverAfter() {
    irbuilder.CreateUnreachable();
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "never", irbuilder.GetInsertBlock()->getParent()));
}

// calls an operator's or a cmp's definition on values already worked out, where a view input gets a slot holding what it views and no guards
inline llvm::Value* Codegen::callDefinition(Symbol* definition, const std::vector<llvm::Value*>& values) {
    auto& signature = static_cast<FunctionSemaType&>(*definition->type);
    std::vector<llvm::Value*> args;
    size_t views = 0;
    for (size_t i = 0; i < values.size(); i++) {
        if (!asView(signature.params[i])) {
            args.push_back(values[i]);
            continue;
        }
        llvm::AllocaInst* held = makeAlloca(values[i]->getType(), "operand");
        irbuilder.CreateStore(values[i], held);
        args.push_back(held);
        views++;
    }
    for (size_t i = 0; i < views; i++) args.push_back(noGuard());
    return emitCall(functionOf(definition), args);
}
