#pragma once

#include "core.hpp"

// reinterprets an expression as a pattern, since every pattern is written like an expression
inline std::unique_ptr<Pattern> Parser::toPattern(std::unique_ptr<Expr> e) {
    auto span = e->span;
    switch (e->kind) {
        case ExprKind::IntLiteral:
        case ExprKind::FloatLiteral:
        case ExprKind::BoolLiteral:
        case ExprKind::StringLiteral:
        case ExprKind::CharLiteral:
            return std::make_unique<LiteralPattern>(std::move(e), span);
        case ExprKind::Unary: {
            auto& unary = static_cast<UnaryExpr&>(*e);
            auto inner = unary.operand->kind;
            if (unary.op.kind == TokenKind::Minus && (inner == ExprKind::IntLiteral || inner == ExprKind::FloatLiteral)) {
                return std::make_unique<LiteralPattern>(std::move(e), span);
            }
            break;
        }
        case ExprKind::Wildcard:
            return std::make_unique<WildcardPattern>(span);
        // a name with its type, q :: mut or r :: i8, which a destructured name carries itself
        case ExprKind::Ann: {
            auto& annotated = static_cast<AnnExpr&>(*e);
            if (annotated.expr->kind != ExprKind::Identifier) break;
            auto& identifier = static_cast<IdentifierExpr&>(*annotated.expr);
            auto binder = std::make_unique<BinderPattern>(Token(TokenKind::Identifier, identifier.name, identifier.span.start), span);
            binder->type = std::move(annotated.annotation);
            return binder;
        }
        case ExprKind::Identifier: {
            auto& identifier = static_cast<IdentifierExpr&>(*e);
            return std::make_unique<BinderPattern>(Token(TokenKind::Identifier, identifier.name, span.start), span);
        }
        // a variant, with its sum's name, Dir.N, or with a payload, Circle[r] or Rect[w -> a, ...], or both, Shape.Circle[r]
        case ExprKind::Index: {
            auto& index = static_cast<IndexExpr&>(*e);
            auto nameOf = [](const Expr& part) { return Token(TokenKind::Identifier, static_cast<const IdentifierExpr&>(part).name, part.span.start); };
            if (index.field) {
                if (index.object->kind != ExprKind::Identifier) break;
                auto made = std::make_unique<VariantPattern>(*index.field, nullptr, span);
                made->sum = nameOf(*index.object);
                return made;
            }
            Expr& object = *index.object;
            auto* qualified = object.kind == ExprKind::Index ? &static_cast<IndexExpr&>(object) : nullptr;
            bool isQualified = qualified && qualified->field && qualified->args.empty() && qualified->object->kind == ExprKind::Identifier;
            if (object.kind != ExprKind::Identifier && !isQualified) break;
            std::vector<PackPatternElem> elems;
            for (size_t i = 0; i < index.args.size(); i++) {
                std::optional<Token> name = i < index.names.size() ? index.names[i] : std::nullopt;
                elems.push_back({name, toPattern(std::move(index.args[i]))});
            }
            auto payload = std::make_unique<PackPattern>(std::move(elems), Span{object.span.end, span.end});
            payload->hasRest = index.hasRest;
            auto made = std::make_unique<VariantPattern>(isQualified ? *qualified->field : nameOf(object), std::move(payload), span);
            if (isQualified) made->sum = nameOf(*qualified->object);
            return made;
        }
        case ExprKind::Pack: {
            std::vector<PackPatternElem> elems;
            auto& pack = static_cast<PackExpr&>(*e);
            for (auto& el : pack.elems) {
                // a record pattern's field flows forward into what it matches, so it's named with ->, where <- would read as giving it a value
                if (el.name && !el.isMatched) {
                    Span arrow = arrowAfter(*el.name);
                    engine.printError(codes::patternFieldArrow, "cherimoya uses '->' for a record pattern's field instead of '<-' as follows: [" + std::string(el.name->text) + " -> " + std::string(engine.getManager().text().substr(el.value->span.start, el.value->span.end - el.value->span.start)) + ", ...]", arrow, {}, {{"Use '->'", {{arrow, "->"}}}});
                }
                elems.push_back({el.name, toPattern(std::move(el.value))});
            }
            auto made = std::make_unique<PackPattern>(std::move(elems), span);
            made->hasRest = pack.hasRest;
            return made;
        }
        case ExprKind::Range: {
            std::unique_ptr<RangeExpr> range(static_cast<RangeExpr*>(e.release()));
            return std::make_unique<RangePattern>(std::move(range), span);
        }
        // a set-builder, with a lone name as its head, which can say its type, and only filter clauses
        case ExprKind::Compr: {
            auto& compr = static_cast<ComprExpr&>(*e);
            bool filters = std::all_of(compr.clauses.begin(), compr.clauses.end(), [](const ComprClause& cl) { return cl.pattern == nullptr; });
            Expr& head = *compr.head;
            bool isName = head.kind == ExprKind::Identifier || (head.kind == ExprKind::Ann && static_cast<AnnExpr&>(head).expr->kind == ExprKind::Identifier);
            if (!isName || !filters) break;
            std::unique_ptr<Pattern> named = toPattern(std::move(compr.head));
            std::unique_ptr<BinderPattern> binder(static_cast<BinderPattern*>(named.release()));
            std::vector<std::unique_ptr<Expr>> predicates;
            for (auto& cl : compr.clauses) predicates.push_back(std::move(cl.expr));
            return std::make_unique<SetBuilderPattern>(std::move(binder), std::move(predicates), span);
        }
        // a variant matched like a call, Some(n) or Ok(x), is matched with its payload in brackets, Some[n], where Ok is a Some and Err a None
        case ExprKind::Call: {
            auto& call = static_cast<CallExpr&>(*e);
            if (call.callee->kind != ExprKind::Identifier) break;
            std::string_view called = static_cast<IdentifierExpr&>(*call.callee).name;
            std::string variant = called == "Ok" ? "Some" : called == "Err" ? "None" : std::string(called);
            std::string_view text = engine.getManager().text();
            std::string values;
            for (size_t i = 0; i < call.args.size(); i++) values += (i ? ", " : "") + std::string(text.substr(call.args[i].value->span.start, call.args[i].value->span.end - call.args[i].value->span.start));
            std::string fixed = variant + "[" + values + "]";
            engine.printError(codes::patternCall, "cherimoya uses '" + fixed + "' for matching a variant instead of '" + std::string(text.substr(span.start, span.end - span.start)) + "' as follows: " + fixed, span, {}, {{"Write '" + fixed + "'", {{span, fixed}}}});
            std::vector<PackPatternElem> elems;
            for (auto& arg : call.args) elems.push_back({std::nullopt, toPattern(std::move(arg.value))});
            auto payload = std::make_unique<PackPattern>(std::move(elems), Span{call.callee->span.end, span.end});
            return std::make_unique<VariantPattern>(Token(TokenKind::Identifier, called, call.callee->span.start), std::move(payload), span);
        }
        case ExprKind::Error:
            return std::make_unique<ErrorPattern>(span);
        default:
            break;
    }
    engine.printError(codes::patternShape, "cherimoya expected a pattern (a literal, a name, _, Variant[p], a pack, a range, or a set-builder), got " + describe(*e) + " instead", span);
    return std::make_unique<ErrorPattern>(span);
}

// parses a pattern, written like an expression and then reinterpreted, where a top-level <- ends it
inline std::unique_ptr<Pattern> Parser::parsePattern(bool isArm) {
    auto pattern = toPattern(withArrowStops(true, [&] { return parseExpr(0); }));
    // a name an arm binds says its own type after it, like a pack's names do, where a let's type comes after its whole pattern instead
    if (isArm && pattern->kind == PatternKind::Binder && peek().kind == TokenKind::ColonColon) {
        advance();
        auto& binder = static_cast<BinderPattern&>(*pattern);
        binder.type = parseType();
        binder.span = Span{binder.span.start, prevEnd()};
    }
    return pattern;
}
