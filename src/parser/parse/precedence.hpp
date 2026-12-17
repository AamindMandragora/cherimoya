#pragma once

#include "core.hpp"

// turns a precedence level from the operator table (1 tightest, 17 loosest) into a binding power, spaced by 10
inline int Parser::bindingPower(int level) {
    return (18 - level) * 10;
}

// returns how strongly a token binds to the expression to its left
inline int Parser::leftBindingPower(const Token& tok) {
    switch (tok.kind) {
        // level 1: call, index, and member
        case TokenKind::LParen:
        case TokenKind::LBracket:
        case TokenKind::Dot:
            return bindingPower(1);

        // level 1: construction, unless the <- starts a membership clause
        case TokenKind::LArrow:
            return arrowStops ? 0 : bindingPower(1);

        default:
            break;
    }
    // every other operator reads its level from the table, and compounds and the other flow tokens have none
    if (tok.op == nullptr || tok.op->level == 0) return 0;
    return bindingPower(tok.op->level);
}

// checks whether two operators on the same level need parentheses, which they do when their associativities differ or either one is non-associative
inline bool Parser::needsParens(const OpInfo* prev, const Token& op) {
    if (prev == nullptr || prev->level != op.op->level) return false;
    return prev->assoc != op.op->assoc || prev->assoc == Assoc::None;
}

// where the last operand of an operator expression starts, the y in x a y, or nothing for anything else
inline std::optional<SourceLoc> Parser::lastOperandStart(const Expr& e) {
    if (e.kind == ExprKind::Binary) return static_cast<const BinaryExpr&>(e).rhs->span.start;
    if (e.kind == ExprKind::ExtraBinary) return static_cast<const ExtraBinaryExpr&>(e).rhs->span.start;
    if (e.kind == ExprKind::Pipe) return static_cast<const PipeExpr&>(e).rhs->span.start;
    return std::nullopt;
}

// the two ways to parenthesize x a y b z once z is parsed: around everything before b, or around y b z, where before is everything before b
inline std::vector<Fix> Parser::groupings(const std::string& a, const std::string& b, Span before, std::optional<SourceLoc> lastOperand, SourceLoc end) {
    std::vector<Fix> fixes{{"Write '(x " + a + " y) " + b + " z'", {insertion(before.start, "("), insertion(before.end, ")")}}};
    if (lastOperand) fixes.push_back({"Write 'x " + a + " (y " + b + " z)'", {insertion(*lastOperand, "("), insertion(end, ")")}});
    return fixes;
}
