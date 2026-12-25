#pragma once

#include "core.hpp"

// the first pass over a list of statements: finds the value of every constant let in it, then declares every function in it, so a signature's array sizes can use the constants, and the functions can be used before they're defined
inline void Sema::hoist(std::vector<std::unique_ptr<Stmt>>& stmts) {
    for (auto& s : stmts) {
        if (s->kind != StmtKind::Let) continue;
        auto& let = static_cast<LetStmt&>(*s);
        if (let.pattern->kind != PatternKind::Binder || (let.type && isMut(*let.type))) continue;
        if (auto value = fold(*let.init, true)) scope->insertConstant(static_cast<BinderPattern&>(*let.pattern).name.text, *value);
    }
    isHoisting = true;
    hoistTypes(stmts);
    // a type with a drop owns what it holds, which decides how every signature passes it, so it's known before any of them is worked out
    for (auto& s : stmts) {
        auto fn = fnOf(s.get());
        if (!fn || fn->name.text != "drop" || !fn->generics.empty() || fn->inputs.size() != 1 || !fn->inputs[0].type) continue;
        // one written with a mode is still the type's, which reports how it should take it
        const Type* input = fn->inputs[0].type.get();
        while (input->kind == TypeKind::Mode || input->kind == TypeKind::Qualified) input = input->kind == TypeKind::Mode ? static_cast<const ModeType*>(input)->inner.get() : static_cast<const QualifiedType*>(input)->inner.get();
        if (!input || input->kind != TypeKind::Named) continue;
        auto& written = static_cast<const NamedType&>(*input);
        Symbol* declared = written.path.size() == 1 && written.args.empty() ? scope->lookupTypeSymbol(written.path[0].text) : nullptr;
        NamedSemaType* named = declared ? asNamed(declared->type) : nullptr;
        if (named && named->form != NamedForm::Protocol && !named->isGeneric() && moduleOf(named) == currentModule) named->hasDrop = true;
    }
    for (auto& s : stmts) {
        auto found = fnOf(s.get());
        for (Stmt* attr = s.get(); attr && attr->kind == StmtKind::Attr; attr = static_cast<AttrStmt&>(*attr).target.get()) {
            if (static_cast<AttrStmt&>(*attr).name.text == "test") checkTest(static_cast<AttrStmt&>(*attr), found);
        }
        if (found == nullptr) continue;
        auto& fn = *found;
        // a name that's an operator defines it, and anything else, like a keyword, the parser already reported
        if (fn.name.kind != TokenKind::Identifier) {
            if (fn.name.op != nullptr) declareOperator(fn, &stmts);
            continue;
        }
        // a cmp orders the type it compares, which every type can have one of, and a partialCmp orders it partly, while one that doesn't take two values of one type is a function like any other, which a module can have
        FunctionSemaType* type = nullptr;
        if (fn.name.text == "cmp" || fn.name.text == "partialCmp") {
            type = declareCmp(fn, &stmts);
            if (type == nullptr) continue;
        }
        // a generic's signature sees its type parameters
        if (type) {
        } else if (fn.generics.empty()) {
            type = signatureOf(fn);
        } else {
            declareGeneric(fn, &stmts);
            // what its parameters are bounded by is in force for its signature, which can name a type with bounds of its own
            withTypes(fn, [&] {
                resolveDefaults(fn.generics, genericParams[&fn]);
                resolveBounds(fn.generics, genericParams[&fn]);
                size_t mark = assumed.size();
                assumeBounds(genericParams[&fn]);
                type = signatureOf(fn);
                unassume(mark);
            });
        }
        // a name can be declared again for other inputs, which overloads it, but not for the same ones, where a function with none can be for another output
        Symbol* same = nullptr;
        for (Symbol* earlier : scope->localFunctions(fn.name.text)) {
            auto& taken = static_cast<FunctionSemaType*>(earlier->type)->params;
            bool isSame = type && taken.size() == type->params.size() && std::equal(taken.begin(), taken.end(), type->params.begin(), [&](SemaType* a, SemaType* b) { return unview(a) == unview(b); });
            // one with no inputs, or one that makes a type from a literal, is picked by what it yields, so it's the same only when that is too
            if (isSame && (taken.empty() || isMakerShaped(fn, type) || isInputShaped(fn, type))) isSame = unview(static_cast<FunctionSemaType*>(earlier->type)->returns) == unview(type->returns);
            if (isSame && !isGeneric(fn) && !isGeneric(*earlier->function)) same = earlier;
        }
        if (same) {
            std::string name(fn.name.text);
            engine.printError(codes::operatorTwice, "cherimoya requires '" + name + "' to be defined once for the same types, please remove this definition or change its inputs", tokSpan(fn.name), {{"'" + name + "' is defined for them here", same->span}});
            continue;
        }
        auto symbol = makeSymbol(fn.name.text, SymbolKind::Function, type, {false}, tokSpan(fn.name));
        symbol->function = &fn;
        // a type's default, which arr[n, T]() and default() make
        if (fn.name.text == "default" && fn.inputs.empty() && fn.generics.empty() && type && !asView(type->returns) && !isPoisoned(type->returns)) writtenDefaults[type->returns] = symbol;
        if (fn.name.text == "output" && type) declareShow(fn, symbol);
        if (fn.name.text == "input" && type) declareInput(fn, symbol);
        if (fn.name.text == "drop" && type) declareDrop(fn, symbol);
        if ((fn.name.text == "fromInt" || fn.name.text == "fromFloat") && type) declareMaker(fn, symbol);
        scope->insert(symbol);
        fn.decl = symbol;
        auto together = scope->localFunctions(fn.name.text);
        if (together.size() > 1) overloaded.insert(together.begin(), together.end());
    }
    isHoisting = false;
    checkWaitingBounds();
}

// checks an input's default against the input's type, where it sees the inputs before it and nothing a yield could target, since it runs before the function does
inline void Sema::checkDefault(Expr& fallback, SemaType* type) {
    auto saved = std::move(targets);
    targets.clear();
    auto actual = checkExpr(fallback, type);
    if (!isCompatible(type, actual, &fallback)) mismatch(type, actual, fallback.span);
    targets = std::move(saved);
}

// checks a @test: it goes in a .toya file, on a function that takes and yields nothing, and its arguments are named, traps a string the trap's message has to hold, and timeout a whole number of seconds, where a test that passes all of that is recorded
inline void Sema::checkTest(AttrStmt& attr, FnDecl* fn) {
    if (role != Role::Tests) {
        engine.printError(codes::testInToya, "cherimoya requires tests to be in a .toya file, please move it to one", tokSpan(attr.name));
        return;
    }
    if (fn == nullptr) {
        engine.printError(codes::testOnFunction, "cherimoya requires '@test' to be on a function, please put it before one like 'let () -> name -> ()'", tokSpan(attr.name));
        return;
    }
    if (!fn->inputs.empty() || !fn->outputs.empty()) {
        engine.printError(codes::testWithSignature, "cherimoya doesn't support tests with inputs and outputs yet, which it will fuzz against their contracts", tokSpan(fn->name));
        return;
    }
    std::string name;
    for (auto outer : enclosing) name += std::string(outer) + ".";
    Test test{fn, name + std::string(fn->name.text), std::nullopt, std::nullopt};
    bool isValid = true;
    std::vector<std::string_view> seen;
    for (auto& arg : attr.args) {
        if (!arg.name) {
            engine.printError(codes::testArgument, "cherimoya requires '@test' arguments to be named, please write 'traps <- \"message\"' or 'timeout <- 5'", arg.value->span);
            isValid = false;
            continue;
        }
        std::string_view key = arg.name->text;
        bool isTraps = key == "traps";
        if (!isTraps && key != "timeout") {
            engine.printError(codes::testArgument, "cherimoya requires '@test' arguments to be 'traps' or 'timeout', please remove '" + std::string(key) + " <-'", tokSpan(*arg.name));
            isValid = false;
            continue;
        }
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
            engine.printError(codes::testArgument, "cherimoya requires each '@test' argument once, please remove the second '" + std::string(key) + "'", tokSpan(*arg.name));
            isValid = false;
            continue;
        }
        seen.push_back(key);
        if (isTraps) {
            if (arg.value->kind == ExprKind::StringLiteral) {
                test.traps = stringLiteralValue(static_cast<StringLiteralExpr&>(*arg.value).literal);
            } else {
                engine.printError(codes::testArgumentValue, "cherimoya requires 'traps' to be a string, please write the text its trap's message should contain, like 'traps <- \"overflowed\"'", arg.value->span);
                isValid = false;
            }
            continue;
        }
        // a timeout is an integer literal above 0, which a day's worth of seconds or a little more always fits
        std::optional<uint64_t> seconds;
        if (arg.value->kind == ExprKind::IntLiteral) {
            auto [radix, digits] = literalDigits(static_cast<IntLiteralExpr&>(*arg.value).literal);
            uint64_t value = 0;
            for (char c : digits) {
                value = value * radix + hexValue(c);
                if (value > 1000000000) break;
            }
            if (value > 0 && value <= 1000000000) seconds = value;
        }
        if (seconds) {
            test.timeout = seconds;
        } else {
            engine.printError(codes::testArgumentValue, "cherimoya requires 'timeout' to be a whole number of seconds above 0, please write one like 'timeout <- 5'", arg.value->span);
            isValid = false;
        }
    }
    if (isValid) tests.push_back(test);
}

// checks whether an input is unscoped, which takes over what it's given
inline bool Sema::isUnscoped(const Param& p) {
    return modeOf(p.type.get()) == TokenKind::KwUnscoped;
}

// checks whether an input takes over what it's given, scoped or unscoped, so its caller's argument moves in
inline bool Sema::isTaking(const Param& p) {
    return isUnscoped(p) || modeOf(p.type.get()) == TokenKind::KwScoped;
}

// checks a function, where a generic's body sees its type parameters, and one that reports an error isn't copied
inline void Sema::checkFn(FnDecl& fn) {
    if (genericParams.count(&fn) == 0) return checkBody(fn);
    size_t before = engine.errorCount();
    withTypes(fn, [&] { checkBody(fn); });
    if (engine.errorCount() > before) failed.insert(&fn);
}

// the last pass for a function: its parameters, their defaults, and their refinements, its obligations, then its body in a scope of its own, and then its ownership, over its control-flow graph
inline void Sema::checkBody(FnDecl& fn) {
    if (fn.decl == nullptr) return;
    // the signature was resolved when the function was hoisted, so its parameters and outputs are only ever reported once
    auto signature = static_cast<FunctionSemaType*>(fn.decl->type);
    size_t saved = owner;
    owner = ++functions;
    bodies.push_back({fn.span, owner});
    effectOwners.push_back(&fn);
    if (!copyOf.count(&fn)) effectChecked.push_back(&fn);
    auto savedFresh = std::move(fresh);
    fresh.clear();
    if (fn.body) labels.push_back({fn.body->span, fn.name.text});
    inScope(fn.span, [&] {
        for (size_t i = 0; i < fn.inputs.size(); i++) {
            auto& p = fn.inputs[i];
            // an input that's a view has the type of what it views, and one that takes something over has to move it before the function ends
            SemaType* type = unview(signature->params[i]);
            if (p.fallback) checkDefault(*p.fallback, type);
            // a scoped input is freed wherever it isn't moved, like a binding, and an unscoped one has to be moved on
            bool isTakenOver = isTaking(p) && owns(type);
            // another input given by default to one that takes it over would be freed twice
            const Expr* given = p.fallback.get();
            while (given && given->kind == ExprKind::Ann) given = static_cast<const AnnExpr*>(given)->expr.get();
            bool isPlace = given && !variantOf(given) && (given->kind == ExprKind::Identifier || given->kind == ExprKind::Index);
            if (isTakenOver && isPlace && !isPoisoned(given->type)) {
                std::string name = textOf(given->span);
                engine.printError(codes::moveBorrowed, "cherimoya requires a default to make its own value for an input that takes it over, please make '" + std::string(p.name.text) + "' borrow it instead, as ':: " + type->toString() + "', since '" + name + "' already has an owner", given->span);
            }
            auto param = makeSymbol(p.name.text, SymbolKind::Param, type, mutabilityOf(p.type.get(), type), tokSpan(p.name), isTakenOver);
            param->isScoped = isTakenOver && !isUnscoped(p);
            if (isTakenOver && isUnscoped(p)) facts.mustMove.insert(param);
            // an input holding addresses names places its caller keeps where they are, so it names itself
            if (holdsAddress(type)) facts.views[param] = {Path{param, {}}};
            if (asView(signature->params[i])) {
                param->isView = true;
                facts.views[param] = {Path{param, {}}};
                if (modeOf(p.type.get()) == TokenKind::KwPeek) writtenViews.insert(param);
            }
            p.decl = param;
            scope->insert(param);
            if (p.type) checkRefinements(*p.type, param);
        }
        // outputs are only visible to contracts, so they get a scope the body never sees, where each of several outputs is its element of the tuple the function yields
        inScope(fn.span, [&] {
            TupleSemaType* yielded = asTuple(signature->returns);
            ArraySemaType* uniform = asArray(signature->returns);
            for (size_t i = 0; i < fn.outputs.size(); i++) {
                auto& o = fn.outputs[i];
                if (o.fallback) {
                    size_t from = o.type ? o.type->span.end : tokSpan(o.name).end;
                    engine.printError(codes::outputDefault, "cherimoya requires defaults to be on a function's inputs, please remove '<- " + textOf(o.fallback->span) + "'", o.fallback->span, {}, {{"Remove the default", {{{from, o.fallback->span.end}, ""}}}});
                }
                SemaType* type = fn.outputs.size() == 1 ? unview(signature->returns) : yielded ? yielded->elements[i] : uniform ? uniform->element : context.semaError;
                auto output = makeSymbol(o.name.text, SymbolKind::Param, type, {false}, tokSpan(o.name), false);
                scope->insert(output);
                if (o.type) checkRefinements(*o.type, output);
            }
            if (fn.obligations) expectBool(*fn.obligations, "a function's obligations");
        });
        // the body is the function's own scope, so a yield at its top level yields the function's result
        if (fn.body) {
            auto output = signature->returns;
            auto name = tokSpan(fn.name);
            targets.push_back(Target{TargetKind::Function, fn.name.text, output, nullptr, {}, false, name, {}, nullptr});
            enclosing.push_back(fn.name.text);
            bool completes = checkStmts(fn.body->stmts);
            enclosing.pop_back();
            targets.pop_back();
            // the checked body becomes a control-flow graph, which ownership is worked out over: what moves, what's freed where, and what views keep in place
            Ownership(engine, facts, drops, replaces).check(fn, fn.name.text);
            output = unview(output);
            fn.body->type = output;
            if (completes && output == context.semaNever) {
                engine.printError(codes::neverFinishes, "cherimoya requires every path through '" + std::string(fn.name.text) + "' to never finish, please end it with a call that doesn't, like 'exit(1)', since it yields 'never'",
                    Span{fn.body->span.end - 1, fn.body->span.end}, {{"'" + std::string(fn.name.text) + "' is declared to yield 'never' here", name}});
            } else if (completes && output != context.semaVoid && !isPoisoned(output)) {
                engine.printError(codes::everyPathYields, "cherimoya requires every path through '" + std::string(fn.name.text) + "' to yield '" + output->toString() + "', please end it with a yield",
                    Span{fn.body->span.end - 1, fn.body->span.end}, {{"'" + std::string(fn.name.text) + "' is declared to yield '" + output->toString() + "' here", name}});
            }
        }
    });
    owner = saved;
    effectOwners.pop_back();
    fresh = std::move(savedFresh);
}

// finds the function a statement declares, looking through any attributes on it, or null if it isn't one
inline FnDecl* Sema::fnOf(Stmt* stmt) {
    while (stmt != nullptr && stmt->kind == StmtKind::Attr) stmt = static_cast<AttrStmt&>(*stmt).target.get();
    if (stmt == nullptr || stmt->kind != StmtKind::Decl) return nullptr;
    auto& decl = *static_cast<DeclStmt&>(*stmt).decl;
    return decl.kind == DeclKind::Fn ? &static_cast<FnDecl&>(decl) : nullptr;
}

// a function's signature: each input's type, as it's passed, then what it yields
inline FunctionSemaType* Sema::signatureOf(FnDecl& fn) {
    std::vector<SemaType*> signature;
    for (auto& p : fn.inputs) {
        isResolvingInput = true;
        if (p.type) habitSpan = Span{p.name.loc, p.type->span.end};
        auto type = p.type ? resolveType(*p.type) : nullptr;
        habitSpan.reset();
        isResolvingInput = false;
        if (type == nullptr) {
            engine.printError(codes::signatureTyped, "cherimoya requires every parameter to have a type, please write '" + std::string(p.name.text) + " :: i64'", tokSpan(p.name));
            type = context.semaError;
        }
        signature.push_back(passedAs(p, type));
    }
    signature.push_back(outputType(fn));
    return context.functionType(signature);
}

// a view is passed as the address of what it views, which its signature says, and so is an input of an owning type, which borrows it, since it's a view without saying so
inline SemaType* Sema::passedAs(const Param& p, SemaType* type) {
    if (isPoisoned(type)) return type;
    bool isBorrowed = owns(type) && !isTaking(p);
    return modeOf(p.type.get()) == TokenKind::KwPeek || isBorrowed ? context.viewType(type) : type;
}

// checks the entry point of a program that will run: a top-level start, declared the way the runtime calls it
inline void Sema::checkStart(Scope& global) {
    Symbol* entry = global.lookup("start");
    if (entry == nullptr) {
        auto& file = engine.getManager().allFiles()[0];
        std::string_view text = engine.getManager().text().substr(0, file.end);
        std::string lead = text.empty() ? "" : text.back() == '\n' ? "\n" : "\n\n";
        engine.printError(codes::startMissing, "cherimoya requires a program to have a 'start' function, please add 'let () -> start -> (code :: i64) { 0 -| }'", Span{0, 0}, {},
            {{"Add a 'start' function", {insertion(text.size(), lead + "let () -> start -> (code :: i64) { 0 -| }\n")}}});
        return;
    }
    if (isPoisoned(entry->type)) return;
    if (entry->kind != SymbolKind::Function || entry->type != context.functionType({context.semaI64})) {
        engine.printError(codes::startSignature, "cherimoya requires 'start' to be declared as 'let () -> start -> (code :: i64)', please change its inputs and outputs", entry->span);
    }
}

// checks one file parsed alone, which can import nothing
inline void Sema::check(std::vector<std::unique_ptr<Stmt>>& program, Role checked) {
    check({Unit{&program, 0, nullptr}}, checked);
}

// checks a program's modules, each as one list of statements and after the ones it imports, with the one being built last, as the role says: a program has to have a start to run, and a file of tests can't have one, and gets a warning when it has no tests
inline void Sema::check(const std::vector<Unit>& units, Role checked) {
    isPrelude = engine.getManager().text() == preludeSource;
    Scope lang(nullptr, engine, Span{0, 0});
    declareLang(lang);
    for (size_t i = 0; i < units.size(); i++) {
        auto& unit = units[i];
        auto& file = engine.getManager().allFiles()[unit.file];
        bool isLast = i + 1 == units.size();
        currentModule = unit.file;
        role = isLast ? checked : Role::Module;
        // what comes along with an import, a sum's variants, is in a scope around the module's own names, which hide it
        importScopes.push_back(std::make_unique<Scope>(&lang, engine, Span{file.start, file.end}));
        moduleScopes[unit.file] = std::make_unique<Scope>(importScopes.back().get(), engine, Span{file.start, file.end});
        scope = moduleScopes[unit.file].get();
        declareImports(unit, *importScopes.back());
        checkStmts(*unit.program);
        declareExports(unit);
        checkWaiting(units, i + 1);
    }
    Scope& global = *scope;
    // a lang item's uses are the prelude's to show, so the language server finds it there
    uses.erase(std::remove_if(uses.begin(), uses.end(), [&](const Use& use) { return langSymbols.count(use.symbol); }), uses.end());
    inferEffects();
    if (role == Role::Program) checkStart(global);
    // a handle of a known size that never leaves its binding's scope, or a temporary of one, can live on the stack, since nothing outlives the function that made it
    auto fits = [&](const Expr* e) {
        auto count = madeCount(*e);
        uint64_t element = count ? byteSize(asHandle(e->type)->element) : 0;
        return count && (element == 0 || *count <= stackLimit / element);
    };
    for (auto& [symbol, made] : stackCandidates) {
        if (escaped.count(symbol) || !fits(made)) continue;
        stackOwners.insert(symbol);
        stackMade[made] = *madeCount(*made);
    }
    for (const Expr* temporary : temporaries) {
        if (asHandle(temporary->type) && fits(temporary)) stackMade[temporary] = *madeCount(*temporary);
    }
    if (role == Role::Tests) {
        if (Symbol* entry = global.lookup("start")) {
            engine.printError(codes::testsStart, "cherimoya requires a .toya file to have no 'start', since cheri test runs its tests instead, please rename it", entry->span);
        }
        if (tests.empty()) engine.printWarning(codes::testsMissing, "cherimoya never runs a test in this file, since none is marked '@test', please mark one", Span{0, 0});
        // a nested test is found when the function around it is checked, after the top-level ones, so they're put back in the order they're written
        std::sort(tests.begin(), tests.end(), [](const Test& a, const Test& b) { return a.fn->span.start < b.fn->span.start; });
    }
    scope = nullptr;
    moduleScopes.clear();
    importScopes.clear();
}
