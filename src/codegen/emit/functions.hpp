#pragma once

#include "core.hpp"

// starts a function's debug info, where the debugger names it by its symbol without the module's prefix, so a nested function is outer.inner and a default is clamp.lo<-, and what's emitted before its first statement, like storing its inputs, has no line, so a breakpoint on the function lands after its inputs are stored, the way clang does it
inline void Codegen::beginFunction(llvm::Function* f, SemaType* returns, const std::vector<SemaType*>& params, Span span, bool isArtificial) {
    if (!debug) return;
    // one from another module keeps the module's name, list.push
    std::string name = f->getName().str();
    bool isOwn = name.compare(0, symbolPrefix.size() + 1, symbolPrefix + ".") == 0;
    debug->beginFunction(f, name.substr(isOwn ? symbolPrefix.size() + 1 : std::string("cheri.").size()), returns, params, span, isArtificial);
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
}

inline void Codegen::endFunction() {
    if (!debug) return;
    debug->endFunction();
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
}

// the LLVM function a call reaches, which is always declared by the time any body is emitted
inline llvm::Function* Codegen::functionOf(Symbol* symbol) {
    auto found = declared.find(symbol);
    if (found == declared.end()) llvm_unreachable("every function is declared before any body");
    return found->second;
}

// creates the LLVM function for a declaration, named prefix.name, and one for each of its defaults, named prefix.name.input<-, which reads as the input's default and can't collide with a nested function, since no name holds <-, then declares the functions nested in its defaults and its body under its own name
inline void Codegen::declare(FnDecl& fn, std::string prefix) {
    auto type = withGuards(fn, llvm::cast<llvm::FunctionType>(lower(fn.decl->type)));
    std::string name = prefix + "." + std::string(fn.decl->name);
    // an operator can be defined for several types, so each definition is named by the types it takes, +[Vec2, Vec2]
    if (fn.name.op || sema.isOverloaded(fn.decl)) {
        auto& params = static_cast<FunctionSemaType*>(fn.decl->type)->params;
        name += "[";
        for (size_t i = 0; i < params.size(); i++) name += (i ? ", " : "") + unview(params[i])->toString();
        name += "]";
    }
    llvm::Function* f = llvm::Function::Create(type, llvm::Function::ExternalLinkage, name, *module);
    if (fn.isNever) f->setDoesNotReturn();
    declared[fn.decl] = f;
    functions.push_back(&fn);
    for (size_t i = 0; i < fn.inputs.size(); i++) {
        auto& input = fn.inputs[i];
        if (!input.fallback) continue;
        std::vector<llvm::Type*> before(type->param_begin(), type->param_begin() + i);
        // a default gives the value, which an input that borrows it is lent by the call
        auto defaultType = llvm::FunctionType::get(lower(unview(static_cast<FunctionSemaType*>(fn.decl->type)->params[i])), before, false);
        defaults[&input] = llvm::Function::Create(defaultType, llvm::Function::InternalLinkage, name + "." + std::string(input.name.text) + "<-", *module);
        collectExpr(*input.fallback, name);
    }
    if (fn.body) collectStmts(fn.body->stmts, name);
}

// a function's type with a hidden input after the rest for each view input, the guards on what its argument is inside of, which an extern doesn't get, since its caller checks them once it returns
inline llvm::FunctionType* Codegen::withGuards(FnDecl& fn, llvm::FunctionType* type) {
    if (!fn.body) return type;
    std::vector<llvm::Type*> params(type->param_begin(), type->param_end());
    for (SemaType* param : static_cast<FunctionSemaType*>(fn.decl->type)->params) {
        if (asView(param)) params.push_back(irbuilder.getPtrTy());
    }
    return llvm::FunctionType::get(type->getReturnType(), params, false);
}

// finds the functions declared anywhere in a list of statements, including inside scopes nested in expressions, and declares them under prefix
inline void Codegen::collectStmts(std::vector<std::unique_ptr<Stmt>>& stmts, const std::string& prefix) {
    for (auto& stmt : stmts) collectStmt(*stmt, prefix);
}

// looks through one statement for nested functions, following any expression that can hold statements
inline void Codegen::collectStmt(Stmt& s, const std::string& prefix) {
    switch (s.kind) {
        case StmtKind::Decl: {
            auto& decl = *static_cast<DeclStmt&>(s).decl;
            // a protocol's defaults are emitted as the copies the types following it were given
            if (decl.kind == DeclKind::Type) {
                for (auto& member : static_cast<TypeDecl&>(decl).members) {
                    for (FnDecl* copy : sema.copiesOf(*member)) declare(*copy, prefix);
                }
                break;
            }
            if (decl.kind != DeclKind::Fn) break;
            // a generic is emitted as its copies, under the same prefix
            auto& fn = static_cast<FnDecl&>(decl);
            if (!sema.isGenericFn(fn)) {
                declare(fn, prefix);
                break;
            }
            for (FnDecl* copy : sema.copiesOf(fn)) declare(*copy, prefix);
            break;
        }
        case StmtKind::Attr: {
            auto& attr = static_cast<AttrStmt&>(s);
            if (attr.target) collectStmt(*attr.target, prefix);
            break;
        }
        case StmtKind::Let:
            collectExpr(*static_cast<LetStmt&>(s).init, prefix);
            break;
        case StmtKind::Assign:
            collectExpr(*static_cast<AssignStmt&>(s).value, prefix);
            break;
        case StmtKind::Expr:
            collectExpr(*static_cast<ExprStmt&>(s).expr, prefix);
            break;
        case StmtKind::Yield: {
            auto& yield = static_cast<YieldStmt&>(s);
            if (yield.value) collectExpr(*yield.value, prefix);
            break;
        }
        case StmtKind::Assert:
            collectExpr(*static_cast<AssertStmt&>(s).cond, prefix);
            break;
        default:
            break;
    }
}

// looks through one expression for scopes, since a block, match, loop, or chunk anywhere in it can declare functions
inline void Codegen::collectExpr(Expr& e, const std::string& prefix) {
    switch (e.kind) {
        case ExprKind::Block:
            collectStmts(static_cast<BlockExpr&>(e).stmts, prefix);
            break;
        case ExprKind::Match: {
            auto& match = static_cast<MatchExpr&>(e);
            if (match.subject) collectExpr(*match.subject, prefix);
            for (auto& arm : match.arms) {
                if (arm.pattern->kind == PatternKind::Guard) collectExpr(*static_cast<GuardPattern&>(*arm.pattern).cond, prefix);
                collectExpr(*arm.body, prefix);
            }
            break;
        }
        case ExprKind::Repeat: {
            auto& repeat = static_cast<RepeatExpr&>(e);
            if (repeat.source) collectExpr(*repeat.source, prefix);
            if (repeat.cond) collectExpr(*repeat.cond, prefix);
            collectStmts(repeat.body->stmts, prefix);
            break;
        }
        case ExprKind::Chunk:
            collectStmts(static_cast<ChunkExpr&>(e).body->stmts, prefix);
            break;
        case ExprKind::Unary:
            collectExpr(*static_cast<UnaryExpr&>(e).operand, prefix);
            break;
        case ExprKind::Addr:
            collectExpr(*static_cast<AddrExpr&>(e).operand, prefix);
            break;
        case ExprKind::Binary: {
            auto& binary = static_cast<BinaryExpr&>(e);
            collectExpr(*binary.lhs, prefix);
            collectExpr(*binary.rhs, prefix);
            break;
        }
        case ExprKind::ExtraBinary: {
            auto& extra = static_cast<ExtraBinaryExpr&>(e);
            collectExpr(*extra.lhs, prefix);
            collectExpr(*extra.rhs, prefix);
            break;
        }
        case ExprKind::Text:
            for (auto& value : static_cast<TextExpr&>(e).values) collectExpr(*value, prefix);
            break;
        case ExprKind::Chain:
            for (auto& operand : static_cast<ChainExpr&>(e).operands) collectExpr(*operand, prefix);
            break;
        case ExprKind::Ann:
            collectExpr(*static_cast<AnnExpr&>(e).expr, prefix);
            break;
        case ExprKind::Call:
            for (auto& arg : static_cast<CallExpr&>(e).args) collectExpr(*arg.value, prefix);
            break;
        case ExprKind::Pipe: {
            auto& pipe = static_cast<PipeExpr&>(e);
            collectExpr(*pipe.lhs, prefix);
            collectExpr(*pipe.rhs, prefix);
            break;
        }
        default:
            break;
    }
}

// emits an input's default as a function of the inputs before it, each copied into its slot so the default reads them the way the body does
inline void Codegen::defineDefault(FnDecl& fn, size_t index) {
    llvm::Function* f = defaults[&fn.inputs[index]];
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    auto& params = static_cast<FunctionSemaType*>(fn.decl->type)->params;
    beginFunction(f, unview(params[index]), {params.begin(), params.begin() + index}, fn.inputs[index].fallback->span);
    for (size_t i = 0; i < index; i++) {
        Symbol* symbol = fn.inputs[i].decl;
        (f->args().begin() + i)->setName(symbol->name);
        irbuilder.CreateStore(f->args().begin() + i, makeSlot(symbol, i + 1));
    }
    llvm::Value* value = withTemporaries([&] { return emitExpr(*fn.inputs[index].fallback); });
    // the return is at the default, so even a constant default has an instruction with a line, which a debugger needs before it shows the function's inputs
    Located located(irbuilder, debug.get(), fn.inputs[index].fallback->span);
    // a default that never finishes, like one that traps, leaves nothing to return
    if (!irbuilder.GetInsertBlock()->getTerminator()) {
        if (value) {
            irbuilder.CreateRet(value);
        } else {
            irbuilder.CreateUnreachable();
        }
    }
    endFunction();
}

// emits a function's body: every parameter is copied into a slot so it acts like a binding, then the statements run in the function's own scope
inline void Codegen::define(FnDecl& fn) {
    llvm::Function* f = functionOf(fn.decl);
    llvm::BasicBlock* definition = llvm::BasicBlock::Create(context, "definition", f);
    irbuilder.SetInsertPoint(definition);
    auto& signature = static_cast<FunctionSemaType&>(*fn.decl->type);
    beginFunction(f, signature.returns, signature.params, fn.span);
    returnsView = asView(signature.returns) != nullptr;
    size_t hidden = fn.inputs.size();
    for (size_t i = 0; i < fn.inputs.size(); i++) {
        Symbol* symbol = fn.inputs[i].decl;
        (f->args().begin() + i)->setName(symbol->name);
        irbuilder.CreateStore(f->args().begin() + i, makeSlot(symbol, i + 1));
        // a view input's guards come after every input
        if (asView(signature.params[i])) {
            llvm::Value* guards = f->getArg(hidden++);
            guards->setName(std::string(symbol->name) + ".guards");
            llvm::AllocaInst* slot = makeAlloca(irbuilder.getPtrTy(), std::string(symbol->name) + ".guards");
            irbuilder.CreateStore(guards, slot);
            guardSlots[symbol] = slot;
        }
    }
    // the body is the function's own scope, so a yield at its top level returns
    exits.push_back(Exit{TargetKind::Function, fn.name.text, nullptr, nullptr, temporaries.size(), nullptr, nullptr});
    emitStmts(fn.body->stmts);
    exits.pop_back();
    if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&fn.body->stmts));
    // falling off the end happens at the closing brace, so an empty function still has an instruction with a line
    Located located(irbuilder, debug.get(), Span{fn.body->span.end - 1, fn.body->span.end});
    // a void function can fall off its end, and anything else ending here is a block nothing reaches, like the end of a scope every path left
    if (!irbuilder.GetInsertBlock()->getTerminator()) {
        if (f->getReturnType()->isVoidTy()) {
            irbuilder.CreateRetVoid();
        } else {
            irbuilder.CreateUnreachable();
        }
    }
    endFunction();
}

// says which machine the module is for before anything is emitted, since a sum is as big as its largest payload, which the machine decides
inline void Codegen::target(const llvm::Triple& triple, const llvm::DataLayout& layout) {
    module->setTargetTriple(triple);
    module->setDataLayout(layout);
}

// makes cheri_run_test, which the test runtime calls with a test's number, its place among the tests, and which calls that test and returns, where a number that's no test's does nothing
inline void Codegen::emitTestRunner(const std::vector<Test>& tests) {
    auto* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getInt64Ty()}, false);
    llvm::Function* runner = llvm::Function::Create(type, llvm::Function::ExternalLinkage, "cheri_run_test", *module);
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", runner));
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", runner);
    llvm::SwitchInst* which = irbuilder.CreateSwitch(runner->getArg(0), done, tests.size());
    for (size_t i = 0; i < tests.size(); i++) {
        llvm::BasicBlock* run = llvm::BasicBlock::Create(context, "test", runner);
        which->addCase(irbuilder.getInt64(i), run);
        irbuilder.SetInsertPoint(run);
        irbuilder.CreateCall(functionOf(tests[i].fn->decl));
        irbuilder.CreateBr(done);
    }
    irbuilder.SetInsertPoint(done);
    irbuilder.CreateRetVoid();
}

// what a module's symbols start with, cheri. and its name, or the file's for the one being built
inline std::string Codegen::prefixOf(size_t file) {
    return file == 0 ? symbolPrefix : "cheri." + manager.allFiles()[file].module;
}

// lowers a whole checked program: every function is declared first, nested ones included, then every body is defined, then start is exported for the runtime, or, for a file of tests, the runner that calls them
inline std::unique_ptr<llvm::Module> Codegen::generate(const std::vector<Unit>& units, const std::vector<Test>& tests) {
    writeFileNames();
    auto& program = *units.back().program;
    // functions can be declared anywhere at the top, including inside top-level blocks, so the whole program is searched
    for (auto& unit : units) {
        collectStmts(*unit.program, prefixOf(unit.file));
        if (manager.allFiles()[unit.file].module != "std.text") continue;
        for (auto& stmt : *unit.program) {
            FnDecl* fn = sema.functionIn(stmt.get());
            if (fn && fn->generics.empty()) textFunctions[std::string(fn->name.text)] = fn->decl;
        }
    }
    // everything at the top that isn't a function runs once, in order, each module's after the ones it imports, in cheri.module.init, which the runtime calls before start
    llvm::Function* init = llvm::Function::Create(llvm::FunctionType::get(irbuilder.getVoidTy(), false), llvm::Function::ExternalLinkage, symbolPrefix + ".init", *module);
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", init));
    beginFunction(init, nullptr, {}, Span{0, 0}, true);
    for (auto& unit : units) emitStmts(*unit.program);
    irbuilder.CreateRetVoid();
    endFunction();
    llvm::GlobalAlias::create("cheri_init", init);
    // what the top-level bindings own is freed in cheri.module.fini, which the runtime calls once start or a test returns, so a program ends with nothing left on the heap
    llvm::Function* fini = llvm::Function::Create(llvm::FunctionType::get(irbuilder.getVoidTy(), false), llvm::Function::ExternalLinkage, symbolPrefix + ".fini", *module);
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", fini));
    beginFunction(fini, nullptr, {}, Span{0, 0}, true);
    for (Symbol* symbol : owningGlobals) drop(irbuilder.CreateLoad(lower(symbol->type), globals.at(symbol)), symbol->type);
    irbuilder.CreateRetVoid();
    endFunction();
    llvm::GlobalAlias::create("cheri_fini", fini);
    // externs have no body, so they stay declarations for the linker to fill in
    for (FnDecl* fn : functions) {
        if (fn->body) define(*fn);
        for (size_t i = 0; i < fn->inputs.size(); i++) {
            if (fn->inputs[i].fallback) defineDefault(*fn, i);
        }
    }
    // a predicate's function can check another's, so the list grows as they're defined
    for (size_t i = 0; i < holdsOrder.size(); i++) defineHolds(*holdsOrder[i]);
    // the entry point is the start declared at the top of the file, looking through attributes, and not one nested in a top-level block, which gets the same prefix
    for (auto& stmt : program) {
        Stmt* top = stmt.get();
        while (top != nullptr && top->kind == StmtKind::Attr) top = static_cast<AttrStmt&>(*top).target.get();
        if (top == nullptr || top->kind != StmtKind::Decl) continue;
        auto& decl = *static_cast<DeclStmt&>(*top).decl;
        if (decl.kind == DeclKind::Fn && static_cast<FnDecl&>(decl).name.text == "start") llvm::GlobalAlias::create("cheri_start", declared[static_cast<FnDecl&>(decl).decl]);
    }
    if (!tests.empty()) emitTestRunner(tests);
    if (debug) debug->finish();
    return std::move(module);
}
