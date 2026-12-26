#pragma once

#include "core.hpp"

// how a <-| passes on the None of a Maybe of type given, written at span, to the function it's in, which has to yield a Maybe the None fits, or be start
inline Sema::Passing Sema::passingOf(SemaType* given, Span span) {
    if (isPoisoned(given)) return {Sema::PassKind::Invalid, nullptr};
    if (!asMaybe(given)) {
        engine.printError(codes::passesMaybe, "cherimoya expected a Maybe after '<-|', got '" + given->toString() + "' instead", span);
        return {Sema::PassKind::Invalid, nullptr};
    }
    auto givenMaybe = asMaybe(given);
    auto function = std::find_if(targets.rbegin(), targets.rend(), [](const Target& t) { return t.kind == TargetKind::Function; });
    if (function == targets.rend()) {
        engine.printError(codes::passesIntoMaybe, "cherimoya requires '<-|' to be in a function, please match it instead, since a None here has nowhere to go", span);
        return {Sema::PassKind::Invalid, nullptr};
    }
    auto f = *function;
    if (f.label.value() == "start") {
        return {Sema::PassKind::Exit, nullptr};
    }
    if (!asMaybe(unview(f.expected))) {
        engine.printError(codes::passesIntoMaybe, "cherimoya requires '" + std::string(f.label.value()) + "' to yield a Maybe to pass a None on with '<-|', please match it instead, since '" + std::string(f.label.value()) + "' yields '" + unview(f.expected)->toString() + "'", span);
        return {Sema::PassKind::Invalid, nullptr};
    }
    auto fMaybe = asMaybe(unview(f.expected));
    if (givenMaybe->none == context.semaVoid && fMaybe->none == context.semaVoid) {
        return {Sema::PassKind::Bare, nullptr};
    }
    if (givenMaybe->none == context.semaVoid || fMaybe->none == context.semaVoid) {
        std::string name(f.label.value());
        if (givenMaybe->none == context.semaVoid) {
            engine.printError(codes::passesReason, "cherimoya requires this None to have a reason to pass it on to '" + name + "', please match it and give one, since '" + name + "' yields '" + fMaybe->toString() + "'", span);
        } else {
            engine.printError(codes::passesReason, "cherimoya requires '" + name + "' to yield a Maybe with a reason to pass this None on, please match it instead, since its '" + givenMaybe->none->toString() + "' would be lost", span);
        }
        return {Sema::PassKind::Invalid, nullptr};
    }
    if (givenMaybe->none == fMaybe->none) {
        return {Sema::PassKind::Same, nullptr};
    }
    auto fromErrors = scope->lookupFunctions("fromError");
    for (auto fE : fromErrors) {
        auto fEtype = static_cast<FunctionSemaType*>(fE->type);
        if (fEtype->params.size() == 1 && unview(fEtype->params[0]) == givenMaybe->none && fEtype->returns == fMaybe->none) {
            return {Sema::PassKind::Converted, fE};
        }
    }
    engine.printError(codes::passesFromError, "cherimoya requires a 'fromError' that makes '" + fMaybe->none->toString() + "' from '" + givenMaybe->none->toString() + "' to pass this None on, please define 'let (e :: " + givenMaybe->none->toString() + ") -> fromError -> (r :: " + fMaybe->none->toString() + ")'", span);
    return {Sema::PassKind::Invalid, nullptr};
}

// a name no program can write, which the arms a <-| stands for bind what they take out of its Maybe to
inline constexpr std::string_view passedName = "<-|";

// makes the arms of the match a <-| stands for, Some[v] -> { v -| } and the None arm passingOf asks for, or gives false where it can't, whose reason was already reported
inline bool Sema::makePassingArms(MatchExpr& m, SemaType* subject) {
    Passing passing = passingOf(subject, m.subject->span);
    if (passing.kind == PassKind::Invalid) return false;
    SumSemaType* maybe = asMaybe(subject);
    // everything made sits at the end of what's passed on, where nothing written is
    Span at{m.subject->span.end, m.subject->span.end};
    Token named(TokenKind::Identifier, passedName, at.start);
    auto variant = [&](std::string_view name, bool isHolding) {
        std::unique_ptr<PackPattern> payload;
        if (isHolding) {
            std::vector<PackPatternElem> elems;
            elems.push_back({std::nullopt, std::make_unique<BinderPattern>(named, at)});
            payload = std::make_unique<PackPattern>(std::move(elems), at);
        }
        return std::make_unique<VariantPattern>(Token(TokenKind::Identifier, name, at.start), std::move(payload), at);
    };
    auto block = [&](std::vector<std::unique_ptr<Stmt>> stmts) { return std::make_unique<BlockExpr>(std::nullopt, std::move(stmts), at); };
    // a Some gives its value, or nothing when it holds nothing
    bool hasValue = maybe->some != context.semaVoid;
    std::vector<std::unique_ptr<Stmt>> some;
    if (hasValue) some.push_back(std::make_unique<YieldStmt>(std::make_unique<IdentifierExpr>(passedName, at), std::nullopt, at));
    m.arms.push_back({variant("Some", hasValue), block(std::move(some)), at});
    // a None leaves the function, as it is, made by a fromError, with no reason, or out of start as an exit code
    bool hasReason = maybe->none != context.semaVoid;
    auto function = std::find_if(targets.rbegin(), targets.rend(), [](const Target& t) { return t.kind == TargetKind::Function; });
    Token out(TokenKind::Identifier, *function->label, at.start);
    std::unique_ptr<BlockExpr> none;
    if (passing.kind == PassKind::Exit) {
        none = exitBlock(hasReason ? maybe->none : nullptr, at);
    } else {
        std::unique_ptr<Expr> value = std::make_unique<IdentifierExpr>("None", at);
        if (passing.kind != PassKind::Bare) {
            std::unique_ptr<Expr> reason = std::make_unique<IdentifierExpr>(passedName, at);
            if (passing.kind == PassKind::Converted) {
                std::vector<Elem> args;
                args.push_back({std::nullopt, std::move(reason)});
                reason = std::make_unique<CallExpr>(std::make_unique<IdentifierExpr>("fromError", at), std::move(args), at);
            }
            std::vector<Elem> elems;
            elems.push_back({std::nullopt, std::move(reason)});
            value = std::make_unique<ConstructExpr>(std::move(value), std::make_unique<PackExpr>(std::move(elems), at), at);
        }
        std::vector<std::unique_ptr<Stmt>> stmts;
        stmts.push_back(std::make_unique<YieldStmt>(std::move(value), out, at));
        none = block(std::move(stmts));
    }
    m.arms.push_back({variant("None", hasReason), std::move(none), at});
    return true;
}

// what a <-| in start does with a None: writes its reason to stderr, then exits with its variant's place counting from 1, or 1 when it has no reason or isn't a sum
inline std::unique_ptr<BlockExpr> Sema::exitBlock(SemaType* reason, Span at) {
    Token out(TokenKind::Identifier, "start", at.start);
    auto integer = [&](size_t n) { return std::make_unique<IntLiteralExpr>(exitCodes.emplace_back(std::to_string(n)), at); };
    auto block = [&](std::vector<std::unique_ptr<Stmt>> stmts) { return std::make_unique<BlockExpr>(std::nullopt, std::move(stmts), at); };
    std::vector<std::unique_ptr<Stmt>> stmts;
    // _ <- syscall("write", 2, "error: {reason}\n");
    std::vector<std::unique_ptr<Expr>> values;
    std::vector<std::string_view> pieces;
    if (reason) {
        values.push_back(std::make_unique<IdentifierExpr>(passedName, at));
        pieces = {"error: ", "\\n"};
    } else {
        pieces = {"error: None\\n"};
    }
    std::vector<Elem> args;
    args.push_back({std::nullopt, std::make_unique<StringLiteralExpr>("\"write\"", at)});
    args.push_back({std::nullopt, integer(2)});
    args.push_back({std::nullopt, std::make_unique<TextExpr>(std::move(pieces), std::move(values), at)});
    auto write = std::make_unique<CallExpr>(std::make_unique<IdentifierExpr>("syscall", at), std::move(args), at);
    madeSyscalls.insert(write.get());
    stmts.push_back(std::make_unique<AssignStmt>(std::make_unique<WildcardExpr>(at), std::nullopt, std::move(write), at));
    // the code, from which variant it is
    SumSemaType* sum = reason ? asSum(reason) : nullptr;
    std::unique_ptr<Expr> code;
    if (sum && !sum->isMaybe()) {
        std::vector<MatchArm> arms;
        for (size_t i = 0; i < sum->variants.size(); i++) {
            auto& v = sum->variants[i];
            std::unique_ptr<PackPattern> payload;
            if (!v.elements.empty()) {
                std::vector<PackPatternElem> elems;
                for (size_t j = 0; j < v.elements.size(); j++) elems.push_back({std::nullopt, std::make_unique<WildcardPattern>(at)});
                payload = std::make_unique<PackPattern>(std::move(elems), at);
            }
            std::vector<std::unique_ptr<Stmt>> yields;
            yields.push_back(std::make_unique<YieldStmt>(integer(i + 1), std::nullopt, at));
            arms.push_back({std::make_unique<VariantPattern>(Token(TokenKind::Identifier, v.name, at.start), std::move(payload), at), block(std::move(yields)), at});
        }
        code = std::make_unique<MatchExpr>(std::nullopt, std::nullopt, std::make_unique<IdentifierExpr>(passedName, at), std::move(arms), at);
    } else {
        code = integer(1);
    }
    stmts.push_back(std::make_unique<YieldStmt>(std::move(code), out, at));
    return block(std::move(stmts));
}
