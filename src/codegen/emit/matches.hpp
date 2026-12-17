#pragma once

#include "core.hpp"

// tests a value against a pattern, branching to fail when it doesn't match and going on in a new block when it does: a literal compares, nan asks whether it's a NaN, a guard and a set-builder's predicates are their own conditions, a range has the value or not, and a pack tests its length on the heap and then each part
inline void Codegen::testPattern(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, TokenKind equality, llvm::BasicBlock* fail) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    auto check = [&](llvm::Value* cond) {
        llvm::BasicBlock* pass = llvm::BasicBlock::Create(context, "match.pass", f);
        irbuilder.CreateCondBr(cond, pass, fail);
        irbuilder.SetInsertPoint(pass);
    };
    // a literal or a range on a Maybe tests that it's a Some, then compares what it holds, through every Maybe around it
    for (size_t layer = sema.someLayers(&pattern); layer > 0; layer--) {
        SumSemaType& maybe = *asSum(type);
        check(irbuilder.CreateICmpEQ(tagOf(maybe, value), llvm::ConstantInt::get(tagType(maybe), SumSemaType::someIndex)));
        value = irbuilder.CreateExtractValue(payloadOf(maybe, value, SumSemaType::someIndex), {0});
        address = nullptr;
        type = maybe.some;
    }
    // a variant tests its tag, and then its payload, like a pack of what it holds
    if (auto variant = sema.patternVariant(&pattern)) {
        SumSemaType& sum = *asSum(type);
        check(irbuilder.CreateICmpEQ(tagOf(sum, value), llvm::ConstantInt::get(tagType(sum), variant->first)));
        if (variant->second == nullptr) return;
        llvm::Value* payload = payloadOf(sum, value, variant->first);
        llvm::Value* payloadAt = address ? payloadAddress(sum, address) : nullptr;
        testPattern(*static_cast<VariantPattern&>(pattern).payload, payload, payloadAt, variant->second, equality, fail);
        return;
    }
    switch (pattern.kind) {
        case PatternKind::Literal: {
            Expr& literal = *static_cast<LiteralPattern&>(pattern).literal;
            if (literal.kind == ExprKind::FloatLiteral && static_cast<FloatLiteralExpr&>(literal).isNan) {
                FloatSemaType& floating = *asFloat(type);
                llvm::Value* wide = isFp8(floating) ? widen(value, floating) : value;
                check(irbuilder.CreateFCmpUNO(wide, wide));
                return;
            }
            check(compareAny(equality, value, type, emitExpr(literal), literal.type));
            return;
        }
        case PatternKind::Guard:
            check(withTemporaries([&] { return emitExpr(*static_cast<GuardPattern&>(pattern).cond); }));
            return;
        case PatternKind::Range: {
            auto& range = *static_cast<RangePattern&>(pattern).range;
            check(rangeHas(emitExpr(range), *asRange(range.type), value));
            return;
        }
        // the set-builder's name holds the value, or its address when it's a view, before its predicates read it
        case PatternKind::SetBuilder: {
            auto& builder = static_cast<SetBuilderPattern&>(pattern);
            bindArm(*builder.binder, value, address, type);
            for (auto& predicate : builder.predicates) check(withTemporaries([&] { return emitExpr(*predicate); }));
            return;
        }
        case PatternKind::Pack: {
            auto& elems = static_cast<PackPattern&>(pattern).elems;
            if (HandleSemaType* heap = asHeapArray(type)) {
                check(irbuilder.CreateICmpEQ(irbuilder.CreateExtractValue(value, {1}), irbuilder.getInt64(elems.size())));
                llvm::Value* data = irbuilder.CreateExtractValue(value, {0});
                llvm::Type* element = lower(heap->element);
                for (size_t i = 0; i < elems.size(); i++) {
                    llvm::Value* partAddress = irbuilder.CreateGEP(element, data, irbuilder.getInt64(i));
                    testPattern(*elems[i].pattern, irbuilder.CreateLoad(element, partAddress), partAddress, heap->element, equality, fail);
                }
                return;
            }
            TupleSemaType* tuple = asTuple(type);
            for (size_t i = 0; i < elems.size(); i++) {
                size_t at = fieldAt(static_cast<PackPattern&>(pattern), i);
                SemaType* part = tuple ? tuple->elements[at] : asArray(type)->element;
                llvm::Value* partAddress = nullptr;
                if (address) partAddress = partAt(type, address, at);
                testPattern(*elems[i].pattern, irbuilder.CreateExtractValue(value, {static_cast<unsigned>(at)}), partAddress, part, equality, fail);
            }
            return;
        }
        default:
            return;
    }
}

// binds the names an arm's pattern binds: a name holds its part's value, or its part's address when it's a view, where an array on the heap's parts are where its handle points
inline void Codegen::bindArm(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, llvm::Value* guards, const std::string& what) {
    if (guards == nullptr) guards = noGuard();
    // a trap calls the part by what it takes apart at the top, and by its pattern inside
    std::string called = what.empty() ? quoted(pattern.span) : what;
    if (pattern.kind == PatternKind::Binder) {
        Symbol* symbol = static_cast<BinderPattern&>(pattern).decl;
        if (symbol) irbuilder.CreateStore(symbol->isView ? address : value, makeSlot(symbol));
        if (symbol && symbol->isView) setGuards(symbol, guardWhole(address, type, called, guards));
        return;
    }
    // a set-builder's name was bound for its predicates, and gets its guards once its arm is the one that runs
    if (pattern.kind == PatternKind::SetBuilder) {
        bindArm(*static_cast<SetBuilderPattern&>(pattern).binder, value, address, type, guards, what);
        return;
    }
    // a variant's names are in its payload, which the arm only reaches once the tag says it holds it
    if (pattern.kind == PatternKind::Variant) {
        auto variant = sema.patternVariant(&pattern);
        if (!variant || variant->second == nullptr) return;
        SumSemaType& sum = *asSum(type);
        llvm::Value* payloadAt = address ? payloadAddress(sum, address) : nullptr;
        bindArm(*static_cast<VariantPattern&>(pattern).payload, payloadOf(sum, value, variant->first), payloadAt, variant->second, guards, what);
        return;
    }
    if (pattern.kind != PatternKind::Pack) return;
    // what's taken apart is inside of this part, which writing through its names can break
    if (address) guards = guardWhole(address, type, called, guards);
    auto& elems = static_cast<PackPattern&>(pattern).elems;
    HandleSemaType* heap = asHeapArray(type);
    TupleSemaType* tuple = asTuple(type);
    for (size_t i = 0; i < elems.size(); i++) {
        size_t field = heap ? i : fieldAt(static_cast<PackPattern&>(pattern), i);
        unsigned at = static_cast<unsigned>(field);
        SemaType* partType = heap ? heap->element : tuple ? tuple->elements[field] : asArray(type)->element;
        llvm::Value* partAddress = nullptr;
        llvm::Value* part = nullptr;
        if (heap) {
            partAddress = irbuilder.CreateGEP(lower(heap->element), irbuilder.CreateExtractValue(value, {0}), irbuilder.getInt64(i));
            part = irbuilder.CreateLoad(lower(heap->element), partAddress);
        } else {
            part = irbuilder.CreateExtractValue(value, {at});
            if (address) partAddress = partAt(type, address, field);
        }
        bindArm(*elems[i].pattern, part, partAddress, partType, guards);
    }
}

// emits a match as a chain of tests where each arm checks its pattern and either runs its body or falls to the next arm's test, and every arm shares the match's end and result so a bare yield and -| match land in the same spot
inline llvm::Value* Codegen::emitMatch(MatchExpr& match) {
    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
    // a subject whose arms view its parts is found where it is, so they can hold their addresses
    bool isViewed = match.subject && std::any_of(match.arms.begin(), match.arms.end(), [&](const MatchArm& arm) { return bindsView(*arm.pattern); });
    llvm::Value* address = nullptr;
    llvm::Value* guards = noGuard();
    if (isViewed) std::tie(address, guards) = guardedPlace(*match.subject, false);
    llvm::Value* subject = isViewed ? irbuilder.CreateLoad(lower(match.subject->type), address) : match.subject ? emitExpr(*match.subject) : nullptr;
    // a literal pattern compares deeply by default, so floats compare by value, or shallowly with match (=, x), so floats compare bit for bit
    TokenKind equality = match.equality && match.equality->kind == TokenKind::Eq ? TokenKind::Eq : TokenKind::EqEq;
    llvm::BasicBlock* end = llvm::BasicBlock::Create(context, "match.end", f);
    llvm::AllocaInst* result = carriesValue(match.type) ? makeAlloca(lower(match.type), "result") : nullptr;
    exits.push_back(Exit{TargetKind::Match, labelOf(match.name), end, result, temporaries.size(), nullptr, nullptr});
    SemaType* type = match.subject ? match.subject->type : nullptr;
    // a value made for the match that an arm takes isn't freed with its statement, so each arm that doesn't take it frees it as it ends or leaves
    bool isTaken = sema.isTakenTemporary(&match);
    for (auto& arm : match.arms) {
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "match.arm", f);
        llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "match.next", f);
        // the test, which goes on to the next arm's the moment any part of the pattern fails
        testPattern(*arm.pattern, subject, address, type, equality, next);
        irbuilder.CreateBr(body);
        // the body: the names the pattern binds hold what they matched, or own their parts in an arm that takes the subject, then the statements run as their own scope
        irbuilder.SetInsertPoint(body);
        if (debug) debug->enterScope(arm.body->span);
        bool isTaking = sema.isTakingArm(&arm);
        if (type && isTaking) {
            bindParts(*arm.pattern, subject, type, false);
        } else if (type) {
            bindArm(*arm.pattern, subject, address, type, guards, quoted(match.subject->span));
        }
        exits.push_back(Exit{TargetKind::Arm, std::nullopt, end, result, temporaries.size(), nullptr, nullptr});
        bool isFreed = isTaken && !isTaking;
        if (isFreed) temporaries.push_back({{subject, type, false}});
        emitStmts(arm.body->stmts);
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&arm.body->stmts));
        if (isFreed) {
            if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
            temporaries.pop_back();
        }
        exits.pop_back();
        if (debug) debug->leaveScope();
        if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(end);
        // the next arm's test goes where a failed test lands
        irbuilder.SetInsertPoint(next);
    }
    exits.pop_back();
    // past the last arm, no arm matched: sema made every match with a value cover everything, so only a void match can get here
    if (carriesValue(match.type)) {
        irbuilder.CreateUnreachable();
    } else {
        if (isTaken) drop(subject, type);
        dropAll(sema.dropsAt(&match));
        irbuilder.CreateBr(end);
    }
    irbuilder.SetInsertPoint(end);
    return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
}

// the part an element of a pack pattern takes apart: a record pattern's field, by its name, or otherwise its position
inline size_t Codegen::fieldAt(const PackPattern& pack, size_t i) {
    const std::vector<size_t>* parts = sema.partsOf(&pack);
    return parts ? (*parts)[i] : i;
}

// whether any name a pattern binds is a view
inline bool Codegen::bindsView(const Pattern& pattern) {
    if (pattern.kind == PatternKind::Pack) {
        auto& elems = static_cast<const PackPattern&>(pattern).elems;
        return std::any_of(elems.begin(), elems.end(), [&](const PackPatternElem& elem) { return bindsView(*elem.pattern); });
    }
    if (pattern.kind == PatternKind::SetBuilder) return bindsView(*static_cast<const SetBuilderPattern&>(pattern).binder);
    if (pattern.kind == PatternKind::Variant) {
        auto& payload = static_cast<const VariantPattern&>(pattern).payload;
        return payload && bindsView(*payload);
    }
    if (pattern.kind != PatternKind::Binder) return false;
    Symbol* symbol = static_cast<const BinderPattern&>(pattern).decl;
    return symbol && symbol->isView;
}

// binds the names a pattern takes apart from a value of a type, or from the address of one when isAddress, which is how a view's names view its parts: a name holds its part, or its part's address when it's a view, a part bound to _ is freed, since the whole was moved into its parts, and a pack goes on into each element
inline void Codegen::bindParts(Pattern& pattern, llvm::Value* value, SemaType* type, bool isAddress, llvm::Value* guards, const std::string& what) {
    if (guards == nullptr) guards = noGuard();
    // a trap calls the part by what it takes apart at the top, and by its pattern inside
    std::string called = what.empty() ? quoted(pattern.span) : what;
    switch (pattern.kind) {
        case PatternKind::Wildcard:
            if (!isAddress && owns(type)) drop(value, type);
            return;
        case PatternKind::Binder: {
            Symbol* symbol = static_cast<BinderPattern&>(pattern).decl;
            if (symbol == nullptr) return;
            llvm::Value* held = symbol->isView || !isAddress ? value : irbuilder.CreateLoad(lower(type), value);
            if (symbol->isView) setGuards(symbol, guardWhole(value, type, called, guards));
            if (symbol->owner != 0) {
                irbuilder.CreateStore(held, makeSlot(symbol));
                return;
            }
            // a top-level loop can run a let more than once, so a global frees what it held first
            llvm::GlobalVariable* global = makeGlobal(symbol);
            if (owns(type)) drop(irbuilder.CreateLoad(lower(type), global), type);
            irbuilder.CreateStore(held, global);
            return;
        }
        case PatternKind::Pack: {
            auto& pack = static_cast<PackPattern&>(pattern);
            TupleSemaType* tuple = asTuple(type);
            std::vector<bool> isTaken(tuple ? tuple->elements.size() : 0, false);
            if (isAddress) guards = guardWhole(value, type, called, guards);
            for (size_t i = 0; i < pack.elems.size(); i++) {
                size_t field = fieldAt(pack, i);
                if (tuple) isTaken[field] = true;
                SemaType* part = tuple ? tuple->elements[field] : asArray(type)->element;
                llvm::Value* piece;
                if (!isAddress) {
                    piece = irbuilder.CreateExtractValue(value, {static_cast<unsigned>(field)});
                } else {
                    piece = partAt(type, value, field);
                }
                bindParts(*pack.elems[i].pattern, piece, part, isAddress, guards);
            }
            // the fields a record pattern's ... leaves out are freed, like a part bound to _, since the whole was moved into its parts
            for (size_t field = 0; field < isTaken.size() && !isAddress; field++) {
                if (!isTaken[field] && owns(tuple->elements[field])) drop(irbuilder.CreateExtractValue(value, {static_cast<unsigned>(field)}), tuple->elements[field]);
            }
            return;
        }
        // a variant's payload is taken apart like a pack, which an arm that takes its subject only reaches once the tag says it holds it
        case PatternKind::Variant: {
            auto variant = sema.patternVariant(&pattern);
            auto& payload = static_cast<VariantPattern&>(pattern).payload;
            if (!variant || !payload || variant->second == nullptr) return;
            SumSemaType& sum = *asSum(type);
            llvm::Value* inside = isAddress ? payloadAddress(sum, value) : payloadOf(sum, value, variant->first);
            bindParts(*payload, inside, variant->second, isAddress, guards);
            return;
        }
        case PatternKind::SetBuilder:
            bindParts(*static_cast<SetBuilderPattern&>(pattern).binder, value, type, isAddress, guards, what);
            return;
        // a literal or a range binds nothing, so what it matched is freed, like a part bound to _
        case PatternKind::Literal:
        case PatternKind::Range:
            if (!isAddress && owns(type)) drop(value, type);
            return;
        default:
            return;
    }
}
