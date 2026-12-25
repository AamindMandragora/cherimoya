#pragma once

#include "core.hpp"

// checks a list of statements in three passes: function signatures, then everything else in order, then function bodies, so a body sees every name declared around it no matter where it is, then returns whether control can reach the end of the list, warning once about statements after one that always yields
inline bool Sema::checkStmts(std::vector<std::unique_ptr<Stmt>>& stmts) {
    hoist(stmts);
    bool completes = true;
    bool warned = false;
    for (size_t i = 0; i < stmts.size(); i++) {
        auto& s = stmts[i];
        if (fnOf(s.get()) != nullptr) continue;
        if (!completes && !warned) {
            // the fix removes every statement from here on but the functions, which are hoisted, so something before the yield can still call them
            Fix fix{"Remove the statements that never run", {}};
            for (size_t j = i; j < stmts.size(); j++) {
                if (fnOf(stmts[j].get()) == nullptr) fix.edits.push_back(removal(engine.getManager().text(), stmts[j]->span));
            }
            engine.printWarning(codes::unreachableStatement, "cherimoya never runs this statement, since every path before it yields", s->span, {}, {fix});
            warned = true;
        }
        // whatever owning value the statement made and didn't move is its temporary, freed once the statement is done with it
        size_t mark = fresh.size();
        if (checkStmt(*s)) completes = false;
        for (size_t j = mark; j < fresh.size(); j++) {
            temporaries.insert(fresh[j]);
            callsWritten(fresh[j]->type, false);
        }
        fresh.resize(std::min(mark, fresh.size()));
    }
    for (auto& s : stmts) {
        if (auto fn = fnOf(s.get())) checkFn(*fn);
        if (auto decl = typeDeclOf(s.get())) checkDefaults(*decl);
    }
    checkCopies(&stmts);
    return completes;
}

// checks statements as a scope a yield can target, in a new lexical scope, and gives the type of what reaches its end, where what names the scope for diagnostics
inline SemaType* Sema::checkScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, const std::optional<Token>& name, Span span, std::string_view what, SemaType* expected) {
    targets.push_back(Target{kind, labelOf(name), expected, nullptr, {}, false, span, {}, nullptr});
    if (name) labels.push_back({span, name->text});
    bool completes = true;
    inScope(span, [&] { completes = checkStmts(stmts); });
    auto target = targets.back();
    targets.pop_back();
    return finish(target, completes, what);
}

// checks a block, which is a match arm's body when kind is Arm
inline SemaType* Sema::checkBlock(BlockExpr& block, TargetKind kind, SemaType* expected) {
    block.type = checkScope(block.stmts, kind, block.name, block.span, "this block", expected);
    return block.type;
}

// works out a scope's type once it's checked: what was yielded to it, joined with void if control can fall off its end, or never if nothing reaches past it at all
inline SemaType* Sema::finish(const Target& target, bool completes, std::string_view what) {
    if (target.yielded == nullptr) return completes ? context.semaVoid : context.semaNever;
    if (!completes || target.yielded == context.semaVoid || isPoisoned(target.yielded)) return target.yielded;
    engine.printError(codes::everyPathYields, "cherimoya requires every path through " + std::string(what) + " to yield '" + target.yielded->toString() + "', please end it with a yield",
        Span{target.span.end - 1, target.span.end}, {{"this yield gives it '" + target.yielded->toString() + "'", target.first}});
    return context.semaError;
}

// finds the target a yield goes to, searching outward from the innermost and never past the nearest function
inline Target* Sema::resolveTarget(const YieldStmt& y) {
    for (size_t i = targets.size(); i-- > 0;) {
        auto& target = targets[i];
        // -| () goes back to the innermost loop's header, and -| outer () to the header of the loop named outer
        if (y.isHeader) {
            if (target.kind == TargetKind::Loop && (!y.target || target.label == y.target->text)) return &target;
        } else {
            if (!y.target) return &target;
            auto kind = y.target->kind;
            if (kind == TokenKind::KwMatch && target.kind == TargetKind::Match) return &target;
            if (kind == TokenKind::KwRepeat && target.kind == TargetKind::Loop) return &target;
            if (kind == TokenKind::Identifier && (target.label == y.target->text || target.binder == y.target->text)) return &target;
        }
        if (target.kind == TargetKind::Function) break;
    }
    return nullptr;
}

// checks whether a yield goes on to its loop's next pass, as -| () and a yield to a for-each's binder do, instead of leaving it
inline bool Sema::isSkip(const YieldStmt& y, const Target& target) {
    if (target.kind != TargetKind::Loop) return false;
    return y.isHeader || (y.target && y.target->kind == TokenKind::Identifier && target.label != y.target->text);
}

// checks a yield against its target, and records its type for the target's own type
inline void Sema::checkYield(YieldStmt& y) {
    // the target is found first, so the value can take the type it wants: a function's output, or whatever an earlier yield gave a scope
    auto target = resolveTarget(y);
    bool skips = target && isSkip(y, *target);
    SemaType* wanted = nullptr;
    if (target && !skips) wanted = target->kind == TargetKind::Function ? unview(target->expected) : target->expected ? target->expected : target->yielded;
    bool isView = target && target->kind == TargetKind::Function && asView(target->expected);
    auto value = y.value ? checkExpr(*y.value, wanted) : context.semaVoid;
    auto span = y.value ? y.value->span : y.span;
    // a function that yields a view hands back where something already is, which has to be one of its inputs that are views, since anything else is gone once it returns, and anything else is moved out
    bool isOfSlice = y.value && (isSlice(*y.value) || (y.value->kind == ExprKind::Identifier && sliceViews.count(static_cast<IdentifierExpr&>(*y.value).decl)));
    if (isView && isOfSlice && !isPoisoned(value)) {
        unsupported(codes::sliceYield, "yielding a slice out of a function", span);
    } else if (y.value && isView && !isPoisoned(value)) {
        auto viewed = pathsOf(*y.value);
        bool isInput = viewed && std::all_of(viewed->begin(), viewed->end(), [&](const Path& path) {
            return path.root->kind == SymbolKind::Param && path.root->owner == owner && (path.root->isView || (!path.root->isOwned && owns(path.root->type)));
        });
        if (!isInput) engine.printError(codes::yieldViewOfInput, "cherimoya requires '" + std::string(*target->label) + "' to yield a view of one of its inputs, please yield a view of one, or a copy", span);
    } else if (y.value && target && target->kind == TargetKind::Function && holdsAddress(target->expected) && !isPoisoned(value)) {
        // and one that yields addresses names only places its caller gave it, since the rest are gone once it returns
        auto named = addressesOf(*y.value);
        bool isInput = named && std::all_of(named->begin(), named->end(), [&](const Path& path) {
            return path.root->kind == SymbolKind::Param && path.root->owner == owner && (path.root->isView || holdsAddress(path.root->type) || (!path.root->isOwned && owns(path.root->type)));
        });
        if (!isInput) engine.printError(codes::yieldAddressOfInput, "cherimoya requires '" + std::string(*target->label) + "' to yield an address of one of its inputs, please yield the address of one", span);
        // a handle holding them still moves out, like any it yields
        consume(*y.value);
    } else if (y.value) {
        consume(*y.value);
    }
    // the value can hold scopes that push targets of their own, which can move the stack, so the target is found again instead of kept
    target = resolveTarget(y);
    if (target == nullptr) {
        if (y.isHeader) {
            std::string named = y.target ? " named '" + std::string(y.target->text) + "'" : "";
            std::string written = y.target ? std::string(y.target->text) + " ()" : "()";
            engine.printError(codes::yieldTarget, "cherimoya expected a loop" + named + " around '-| " + written + "', got none instead", y.span);
        } else if (!y.target) {
            engine.printError(codes::yieldOutside, "cherimoya requires a yield to be inside a function or scope, please move it into one", y.span);
        } else {
            std::string name(y.target->text);
            engine.printError(codes::yieldTarget, "cherimoya expected a function or scope named '" + name + "' around this yield, got none instead", tokSpan(*y.target));
        }
        return;
    }
    // going on to a loop's next pass carries nothing, since a loop's passes have no value
    if (skips) {
        y.skipped = target->loop;
        std::string to = y.isHeader ? (y.target ? std::string(y.target->text) + " ()" : "()") : std::string(y.target->text);
        if (y.value) engine.printError(codes::skipValue, "cherimoya requires a yield to '" + to + "' to have no value, please remove it, since it only goes on to the loop's next pass", y.value->span);
        return;
    }
    if (isPoisoned(value)) return;
    // a function's yields have to match its output
    if (target->kind == TargetKind::Function) {
        SemaType* expected = unview(target->expected);
        if (expected == context.semaNever && value != context.semaNever) {
            engine.printError(codes::neverFinishes, "cherimoya requires '" + std::string(*target->label) + "' to never finish, please remove this yield, since it yields 'never'", span, {{"'" + std::string(*target->label) + "' is declared to yield 'never' here", target->span}});
            return;
        }
        if (!isCompatible(expected, value, y.value.get())) {
            engine.printError(codes::yieldType, "cherimoya expected a yield of type '" + expected->toString() + "' to '" + std::string(*target->label) + "', got '" + value->toString() + "' instead",
                span, {{"'" + std::string(*target->label) + "' is declared to yield '" + expected->toString() + "' here", target->span}});
        }
        return;
    }
    // a value out of a loop with a header leaves it as a Some, once the loop knows what it gives
    if (target->kind == TargetKind::Loop && !target->isInfinite && y.value && value != context.semaVoid) target->values.push_back(y.value.get());
    // a scope wanted as a type its yields convert into gives that type, so i64 and None can both leave one wanted as a Maybe[i64]
    if (target->expected && value != context.semaNever && isCompatible(target->expected, value, y.value.get())) value = target->expected;
    contribute(*target, value, span);
}

// gives a target one more way to finish: the first one sets its type, and every later one has to agree
inline void Sema::contribute(Target& target, SemaType* value, Span span) {
    if (value == context.semaNever) return;
    if (target.yielded == nullptr || isPoisoned(target.yielded)) {
        target.yielded = value;
        target.first = span;
    } else if (target.yielded != value && !isPoisoned(value)) {
        engine.printError(codes::yieldsAgree, "cherimoya requires every yield to one scope to have the same type, please make this one '" + target.yielded->toString() + "'",
            span, {{"this yield gives it '" + target.yielded->toString() + "'", target.first}});
    }
}

// checks a chunk, which is checked like a block, since it only differs once it has an allocator
inline SemaType* Sema::checkChunk(ChunkExpr& c) {
    c.body->type = checkScope(c.body->stmts, TargetKind::Chunk, c.name, c.span, "this chunk");
    return c.body->type;
}

// checks one statement, and returns whether control never continues past it
inline bool Sema::checkStmt(Stmt& s) {
    switch (s.kind) {
        case StmtKind::Let: {
            auto& let = static_cast<LetStmt&>(s);
            checkLet(let);
            return let.init->type == context.semaNever;
        }
        case StmtKind::Assign: {
            auto& assign = static_cast<AssignStmt&>(s);
            if (assign.place->kind == ExprKind::Wildcard) {
                auto value = checkExpr(*assign.value);
                assign.place->type = value;
                if (holdsError(value)) refuseDiscard(*assign.value, value, s.span);
                return value == context.semaNever;
            }
            // the place is checked first, so the value can take its type: x <- 5 and x +<- 1 both make the literal x's type
            auto place = checkPlace(*assign.place);
            auto value = checkExpr(*assign.value, place);
            // place op<- value is place <- place op value, which has to give back the place's type, where a defined operator is called on them, and borrows or takes over each the way any call does
            Symbol* definition = assign.op ? findOperator(*assign.op->op->base, {assign.place.get(), assign.value.get()}) : nullptr;
            if (!definition) consume(*assign.value);
            // a binding that owns what it holds frees it first, unless it moved, which the control-flow graph works out, and writing through a view frees what the place it views held, while a borrowed binding can't be replaced, since its owner frees what it holds, and writing over what owns memory frees it, which nothing a view points into can have happen to it
            if (assign.place->kind == ExprKind::Identifier && owns(place)) {
                Symbol* symbol = static_cast<IdentifierExpr&>(*assign.place).decl;
                if (symbol && symbol->isView && (symbol->kind != SymbolKind::Param || writtenViews.count(symbol))) {
                    replaces.insert(&assign);
                } else if (symbol && !symbol->isOwned) {
                    std::string name(symbol->name);
                    std::string fix = symbol->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : "please assign what it matched instead";
                    engine.printError(codes::replaceBorrowed, "cherimoya requires '" + name + "' to be owned to replace it, " + fix, assign.place->span, {{"'" + name + "' is declared here", symbol->span}});
                } else if (symbol) {
                    escaped.insert(symbol);
                }
            }
            if (owns(place)) {
                if (auto harmed = pathsOf(*assign.place)) facts.assignHarms[&assign] = *harmed;
            }
            invariantsWritten(assign);
            Span spelled = assign.op ? Span{assign.op->loc, assign.op->loc + assign.op->text.length()} : Span{0, 0};
            // a refinement's operators work on its base, so the new value is its base's, which is checked once it's written
            auto isGivenBack = [&](SemaType* result) {
                NamedSemaType* refined = asNamed(place);
                bool isRechecked = refined && refined->form == NamedForm::Refinement && refined->base && isCompatible(refined->base, result);
                return isRechecked || isCompatible(place, result);
            };
            // the call is recorded for the place, since the value can be a call of its own
            if (definition) {
                facts.operatorAssigns.insert(&assign);
                SemaType* result = callOperator(&assign, *assign.place, spelled, *definition, {assign.place.get(), assign.value.get()});
                if (!isGivenBack(result)) mismatch(place, result, assign.value->span);
            } else if (assign.op && assign.op->op->base->category == OpCategory::Extra) {
                if (!isPoisoned(place) && !isPoisoned(value)) undefinedOperator(*assign.op->op->base, place, value, spelled);
            } else if (assign.op) {
                auto result = binaryType(*assign.op->op->base, place, assign.place->span, value, assign.value->span);
                if (!isGivenBack(result)) mismatch(place, result, assign.value->span);
            } else if (!isCompatible(place, value, assign.value.get())) {
                mismatch(place, value, assign.value->span);
            }
            return value == context.semaNever;
        }
        // a value can't be dropped on the floor: it has to be used or explicitly discarded
        case StmtKind::Expr: {
            auto& expr = *static_cast<ExprStmt&>(s).expr;
            auto type = checkExpr(expr);
            if (type == context.semaVoid || isPoisoned(type)) return type == context.semaNever;
            if (holdsError(type)) {
                refuseDiscard(expr, type, s.span);
                return false;
            }
            engine.printError(codes::valueDiscarded, "cherimoya requires a value to be used or discarded, please write '_ <- " + textOf(expr.span) + ";'", expr.span, {}, {{"Discard it with '_ <- '", {insertion(expr.span.start, "_ <- ")}}});
            return false;
        }
        case StmtKind::Yield:
            checkYield(static_cast<YieldStmt&>(s));
            return true;
        case StmtKind::Wit: {
            auto& wit = static_cast<WitStmt&>(s);
            if (wit.bound) {
                checkWitness(wit);
                break;
            }
            expectBool(*wit.predicate, "a 'wit' obligation");
            break;
        }
        case StmtKind::Assert:
            expectBool(*static_cast<AssertStmt&>(s).cond, "an assertion");
            break;
        case StmtKind::Decl: {
            auto& decl = *static_cast<DeclStmt&>(s).decl;
            switch (decl.kind) {
                case DeclKind::Type:
                    checkTypeDecl(static_cast<TypeDecl&>(decl));
                    break;
                // what a module imports and exports is declared before and after the rest of it
                case DeclKind::Export:
                case DeclKind::Import:
                    if (scope == moduleScopes.at(currentModule).get()) break;
                    engine.printError(codes::moduleTop, "cherimoya requires imports and exports to be at the top of a file, please move this out of what it's in", decl.span);
                    if (decl.kind == DeclKind::Import) {
                        for (auto& item : static_cast<ImportDecl&>(decl).items) declareMissing(item);
                    }
                    break;
                default:
                    break;
            }
            break;
        }
        case StmtKind::Attr: {
            auto& attr = static_cast<AttrStmt&>(s);
            return attr.target && checkStmt(*attr.target);
        }
        default:
            break;
    }
    return false;
}
