#pragma once

#include "core.hpp"

// the label a scope can be yielded to by, which is its name if it has one
inline std::optional<std::string_view> Codegen::labelOf(const std::optional<Token>& name) {
    if (name) return name->text;
    return std::nullopt;
}

// finds a yield's target with sema's rules: bare goes to the innermost, -| match and -| repeat to the innermost of their kind, and a name to that label
inline Codegen::Exit& Codegen::resolveExit(YieldStmt& yield) {
    for (size_t i = exits.size(); i-- > 0;) {
        Exit& exit = exits[i];
        if (!yield.target) return exit;
        auto kind = yield.target->kind;
        if (kind == TokenKind::KwMatch && exit.kind == TargetKind::Match) return exit;
        if (kind == TokenKind::KwRepeat && exit.kind == TargetKind::Loop) return exit;
        if (kind == TokenKind::Identifier && exit.label == yield.target->text) return exit;
    }
    llvm_unreachable("sema resolved every yield");
}

// checks whether a scope's type is a value that has to be carried out of it, which void and never aren't
inline bool Codegen::carriesValue(SemaType* type) {
    if (type->kind != SemaTypeKind::Primitive) return true;
    auto primitive = static_cast<PrimitiveSemaType*>(type)->primitive;
    return primitive != PrimitiveKind::Void && primitive != PrimitiveKind::Never;
}

// emits one statement into the current block, with a frame for the temporaries it makes, which are freed once it's done, unless it left by a yield, which freed them on its way out
inline void Codegen::emitStmt(Stmt& s) {
    temporaries.emplace_back();
    emitStatement(s);
    if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
    temporaries.pop_back();
}

// emits what one statement does
inline void Codegen::emitStatement(Stmt& s) {
    Located located(irbuilder, debug.get(), s.span);
    switch (s.kind) {
        // a yield to the function returns, and a yield to anything else stores its value in the target's result and jumps to its end
        case StmtKind::Yield: {
            auto& yield = static_cast<YieldStmt&>(s);
            // going on to a loop's next pass frees what the passes' scopes hold and jumps to where the next one starts
            if (yield.skipped) {
                auto exit = std::find_if(exits.rbegin(), exits.rend(), [&](const Exit& e) { return e.loop == yield.skipped; });
                dropTemporaries(exit->frames);
                dropAll(sema.dropsAt(&yield));
                irbuilder.CreateBr(exit->next);
                break;
            }
            // a function that yields a view yields the address of what it views
            bool isView = resolveExit(yield).kind == TargetKind::Function && returnsView;
            llvm::Value* value = yield.value ? (isView ? placeAddress(*yield.value) : emitExpr(*yield.value)) : nullptr;
            // the value itself can end in a yield elsewhere, like a match whose arms all leave, and then there's nothing left to do
            if (irbuilder.GetInsertBlock()->getTerminator()) break;
            Exit& exit = resolveExit(yield);
            // leaving frees the temporaries of every statement it leaves, and every binding sema found holding a value in the scopes it leaves
            dropTemporaries(exit.frames);
            dropAll(sema.dropsAt(&yield));
            if (exit.kind == TargetKind::Function) {
                if (value) {
                    irbuilder.CreateRet(value);
                } else {
                    irbuilder.CreateRetVoid();
                }
                break;
            }
            if (value && exit.result) irbuilder.CreateStore(value, exit.result);
            irbuilder.CreateBr(exit.end);
            break;
        }
        // a binding gets a slot, which <- _ leaves unwritten
        case StmtKind::Let: {
            auto& let = static_cast<LetStmt&>(s);
            // a pack takes the value apart, and when any of its names views its part, it's taken apart where it is, so those names hold their parts' addresses and the rest copy theirs
            if (let.pattern->kind == PatternKind::Pack) {
                bool isView = bindsView(*let.pattern);
                if (!isView) {
                    bindParts(*let.pattern, emitExpr(*let.init), let.init->type, false);
                    break;
                }
                auto [address, guards] = guardedPlace(*let.init, false);
                bindParts(*let.pattern, address, let.init->type, true, guards, quoted(let.init->span));
                break;
            }
            // let _ <- init binds nothing, but init still has to run
            if (let.pattern->kind != PatternKind::Binder) {
                emitExpr(*let.init);
                break;
            }
            Symbol* symbol = static_cast<BinderPattern&>(*let.pattern).decl;
            // a binding outside every function is a global, and an immutable one whose initializer folds to a constant needs no code at all, while anything else is stored each time its let runs, which a top-level loop can make more than once
            // a view holds the address of the place it's made from
            if (symbol->isView) {
                // a view of something with a predicate that isn't its type, like a refinement viewed as its base, guards it too
                auto [address, guards] = guardedPlace(*let.init, symbol->type != let.init->type);
                irbuilder.CreateStore(address, symbol->owner == 0 ? static_cast<llvm::Value*>(makeGlobal(symbol)) : makeSlot(symbol));
                setGuards(symbol, guards);
                break;
            }
            if (symbol->owner == 0) {
                llvm::GlobalVariable* global = makeGlobal(symbol);
                if (let.init->kind == ExprKind::Wildcard) break;
                llvm::Value* value = emitExpr(*let.init);
                // a top-level loop can run a let more than once, so a global frees what it held first, which starts out as zero, and zero frees nothing
                if (owns(symbol->type)) drop(irbuilder.CreateLoad(lower(symbol->type), global), symbol->type);
                auto* constant = llvm::dyn_cast<llvm::Constant>(value);
                if (constant && !symbol->isMutable()) {
                    global->setInitializer(constant);
                    global->setConstant(true);
                } else {
                    irbuilder.CreateStore(value, global);
                }
                break;
            }
            llvm::AllocaInst* slot = makeSlot(symbol);
            if (let.init->kind != ExprKind::Wildcard) irbuilder.CreateStore(emitExpr(*let.init), slot);
            break;
        }
        // _ <- value discards, place <- value stores, and place op<- value is place <- place op value, where &&<- and ||<- short-circuit like && and ||, so their value is only evaluated once the place's value doesn't decide the answer
        case StmtKind::Assign: {
            auto& assign = static_cast<AssignStmt&>(s);
            TokenKind op = assign.op ? assign.op->op->base->kind : TokenKind::Error;
            if (assign.place->kind == ExprKind::Wildcard) {
                emitExpr(*assign.value);
                break;
            }
            // the place is found first, so an element's index runs, and is checked, before the value, the order they're written in
            SemaType* type = assign.place->type;
            // what the place is inside of that has an invariant is found on the way to it, so it's checked again without running the place twice
            auto invariants = sema.invariantsOf(&assign);
            if (invariants) {
                for (auto& [object, named] : *invariants) objectAddresses[object] = nullptr;
            }
            llvm::Value* address = placeAddress(*assign.place);
            // a write through a view checks what the view is inside of, whose guards it was given
            llvm::Value* guards = rootGuards(*assign.place);
            if (op == TokenKind::AmpAmp || op == TokenKind::BarBar) {
                llvm::Value* current = irbuilder.CreateLoad(lower(type), address);
                irbuilder.CreateStore(shortCircuit(op == TokenKind::AmpAmp, current, type, *assign.value), address);
                break;
            }
            // a defined operator is called on the place, which was already found, and the value, and gives the place's new value
            Symbol* definition = sema.operatorOf(&assign);
            llvm::Value* value;
            if (definition) {
                foundPlace = FoundPlace{assign.place.get(), address, guards};
                value = callOperator(*assign.place, definition, {assign.place.get(), assign.value.get()});
            } else {
                value = emitExpr(*assign.value);
            }
            if (assign.op && !definition) {
                llvm::Value* current = irbuilder.CreateLoad(lower(type), address);
                value = op == TokenKind::CaretCaret ? exclusiveOr(current, value, type)
                    : arithmetic(op, current, value, type, Span{assign.place->span.start, assign.value->span.end});
            }
            // what an owning place held is freed before the new value goes in: an element or a pointer's value always holds something, and a binding does unless it moved
            if (owns(type) && (assign.place->kind == ExprKind::Index || sema.isReplacing(&assign))) drop(irbuilder.CreateLoad(lower(type), address), type);
            irbuilder.CreateStore(value, address);
            if (invariants) {
                for (auto& [object, named] : *invariants) {
                    llvm::Value* at = objectAddresses[object];
                    if (at) checkRefinement(irbuilder.CreateLoad(lower(named), at), *named, object->span);
                }
                for (auto& [object, named] : *invariants) objectAddresses.erase(object);
            }
            checkGuards(guards, assign.place->span);
            break;
        }
        // an expression statement is only there for what it does, since sema made every value be used or discarded
        case StmtKind::Expr:
            emitExpr(*static_cast<ExprStmt&>(s).expr);
            break;
        // nested functions are defined on their own once every signature exists, so there's nothing to emit where they're written
        case StmtKind::Decl:
            break;
        // an attribute's target is an ordinary statement
        case StmtKind::Attr: {
            auto& attr = static_cast<AttrStmt&>(s);
            if (attr.target) emitStatement(*attr.target);
            break;
        }
        // wit obligations are for the verifier, and never run
        case StmtKind::Wit:
            break;
        // assert (cond) checks cond at run time, and traps with the assertion's line and source text when it's false
        case StmtKind::Assert: {
            llvm::Value* cond = emitExpr(*static_cast<AssertStmt&>(s).cond);
            trapIf(irbuilder.CreateNot(cond), sourceText(s.span), s.span);
            break;
        }
        default:
            llvm_unreachable("sema rejected every other statement");
    }
}

// emits a list of statements, stopping once one of them leaves, since sema already warned that the rest can't run
inline void Codegen::emitStmts(std::vector<std::unique_ptr<Stmt>>& stmts) {
    for (auto& stmt : stmts) {
        if (irbuilder.GetInsertBlock()->getTerminator()) break;
        emitStmt(*stmt);
    }
}

// emits a block or a chunk as its own scope, which span covers: yields to it store into result and jump to end, and its value is loaded there
inline llvm::Value* Codegen::emitScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, std::optional<Token> name, SemaType* type, Span span) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    llvm::BasicBlock* end = llvm::BasicBlock::Create(context, kind == TargetKind::Chunk ? "chunk.end" : "block.end", f);
    llvm::AllocaInst* result = carriesValue(type) ? makeAlloca(lower(type), "result") : nullptr;
    exits.push_back(Exit{kind, labelOf(name), end, result, temporaries.size(), nullptr, nullptr});
    if (debug) debug->enterScope(span);
    emitStmts(stmts);
    if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&stmts));
    if (debug) debug->leaveScope();
    exits.pop_back();
    if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(end);
    irbuilder.SetInsertPoint(end);
    return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
}
