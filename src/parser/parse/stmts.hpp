#pragma once

#include "core.hpp"

// parses -| and its optional target after an optional value: an identifier, repeat, or match
inline std::unique_ptr<Stmt> Parser::parseYield(std::unique_ptr<Expr> value) {
    auto arrow = advance();
    auto start = value ? value->span.start : arrow.loc;
    std::optional<Token> target = std::nullopt;
    auto next = peek().kind;
    if (next == TokenKind::Identifier || next == TokenKind::KwRepeat || next == TokenKind::KwMatch) {
        target = advance();
    }
    // -| () goes back to a loop's header for its next pass, and -| outer () to a named loop's
    bool isHeader = peek().kind == TokenKind::LParen && peekAt(1).kind == TokenKind::RParen && (!target || target->kind == TokenKind::Identifier);
    if (isHeader) {
        advance();
        advance();
    }
    auto yield = std::make_unique<YieldStmt>(std::move(value), target, Span{start, prevEnd()});
    yield->isHeader = isHeader;
    return yield;
}

// checks if an expression can be assigned to: names, fields, indexes, dereferences, and _
inline bool Parser::isPlace(const Expr& e) {
    switch (e.kind) {
        case ExprKind::Identifier:
        case ExprKind::Member:
        case ExprKind::Index:
        case ExprKind::Wildcard:
            return true;
        default:
            return false;
    }
}

// the value after a <-|, as the match it stands for, whose arms sema makes
inline std::unique_ptr<Expr> Parser::passed(std::unique_ptr<Expr> value) {
    Span span = value->span;
    auto match = std::make_unique<MatchExpr>(std::nullopt, std::nullopt, std::move(value), std::vector<MatchArm>{}, span);
    match->isPassing = true;
    return match;
}

// a scope at the start of a statement takes no ; and yields its value if -| follows it
inline std::unique_ptr<Stmt> Parser::scopeStmt(std::unique_ptr<Expr> scope) {
    if (peek().kind == TokenKind::Yield) return parseYield(std::move(scope));
    auto span = scope->span;
    return std::make_unique<ExprStmt>(std::move(scope), span);
}

// parses let pattern :: type <- init; or a function, which starts let ( or let [generics] (
inline std::unique_ptr<Stmt> Parser::parseLet() {
    auto start = advance();
    bool function = peek().kind == TokenKind::LParen;
    if (peek().kind == TokenKind::LBracket) {
        size_t close = findClose(cursor);
        function = at(close + 1).kind == TokenKind::LParen;
    }
    if (function) return declStmt(parseFnDecl(start, false));
    auto pattern = parsePattern();
    std::unique_ptr<Type> type = nullptr;
    if (peek().kind == TokenKind::ColonColon) {
        advance();
        type = parseType();
    }
    std::unique_ptr<Expr> init;
    bool isPassing = peek().kind == TokenKind::PassOn;
    if (peek().kind == TokenKind::LArrow || isPassing) {
        advance();
        init = parseNested();
    } else {
        std::vector<Fix> fixes;
        if (peek().kind == TokenKind::Semi) fixes.push_back({"Leave it uninitialized with '<- _'", {insertion(peek().loc, " <- _")}});
        engine.printError(codes::bindingInitializer, "cherimoya requires a binding to have an initializer, please write '<- _' to leave it uninitialized", tokSpan(peek()), {}, std::move(fixes));
        init = std::make_unique<ErrorExpr>(tokSpan(peek()));
    }
    expectSemi(init.get());
    if (isPassing) init = passed(std::move(init));
    auto let = std::make_unique<LetStmt>(std::move(pattern), std::move(type), std::move(init), Span{start.loc, prevEnd()});
    let->isPassing = isPassing;
    return let;
}

// parses wit {predicate}; or wit {T :: Protocol};
inline std::unique_ptr<Stmt> Parser::parseWit() {
    auto start = advance();
    expect(codes::witShape, TokenKind::LBrace, "'{' after 'wit' in 'wit {predicate};'");
    auto predicate = parseNested();
    std::unique_ptr<Type> bound = nullptr;
    if (peek().kind == TokenKind::ColonColon) {
        advance();
        bound = parseType();
    }
    expect(codes::witShape, TokenKind::RBrace, "'}' after the obligation in 'wit {predicate};'");
    expectSemi(nullptr);
    return std::make_unique<WitStmt>(std::move(predicate), std::move(bound), Span{start.loc, prevEnd()});
}

// parses assert (cond);
inline std::unique_ptr<Stmt> Parser::parseAssert() {
    auto start = advance();
    expect(codes::assertShape, TokenKind::LParen, "'(' after 'assert' in 'assert (condition);'");
    auto cond = parseNested();
    expect(codes::assertShape, TokenKind::RParen, "')' after the condition in 'assert (condition);'");
    expectSemi(nullptr);
    return std::make_unique<AssertStmt>(std::move(cond), Span{start.loc, prevEnd()});
}

// takes the explicit name that goes right after a scope keyword, if the token after it is one of the given kinds
inline std::optional<Token> Parser::parseScopeName(TokenKind a, TokenKind b) {
    if (peek().kind == TokenKind::Identifier && (peekAt(1).kind == a || peekAt(1).kind == b)) return advance();
    return std::nullopt;
}

// parses match name (equality, subject) { arms }, where a subjectless match's arms are (condition) or _, deep by default
inline std::unique_ptr<Expr> Parser::parseMatch(const Token& start) {
    auto name = parseScopeName(TokenKind::LParen, TokenKind::LBrace);
    std::unique_ptr<Expr> subject = nullptr;
    std::optional<Token> equality = std::nullopt;
    if (peek().kind == TokenKind::LParen) {
        advance();
        if (peek().op != nullptr && peekAt(1).kind == TokenKind::Comma) {
            equality = advance();
            advance();
            if (equality->kind != TokenKind::Eq && equality->kind != TokenKind::EqEq) {
                engine.printError(codes::matchEquality, "cherimoya requires a match's equality to be '=' or '==', please write 'match (=, subject)' or 'match (==, subject)'", tokSpan(*equality));
            }
        }
        subject = parseNested();
        expect(codes::matchShape, TokenKind::RParen, "')' after the subject in 'match (subject) { arms }'");
    }
    expect(codes::matchShape, TokenKind::LBrace, "'{' before the arms in 'match (subject) { arms }'");
    std::vector<MatchArm> arms = {};
    while (peek().kind != TokenKind::RBrace && peek().kind != TokenKind::Eof) {
        auto armStart = peek().loc;
        std::unique_ptr<Pattern> pattern;
        if (subject == nullptr && peek().kind == TokenKind::LParen) {
            advance();
            auto cond = parseNested();
            expect(codes::matchArm, TokenKind::RParen, "')' after the guard in '(condition) -> { body }'");
            pattern = std::make_unique<GuardPattern>(std::move(cond), Span{armStart, prevEnd()});
        } else {
            pattern = parsePattern(true);
            if (subject == nullptr && pattern->kind != PatternKind::Wildcard && pattern->kind != PatternKind::Error) {
                engine.printError(codes::subjectlessArm, "cherimoya requires a subjectless match's arms to be '(condition)' or '_', please write '(condition) -> { body }'", pattern->span);
            }
        }
        expect(codes::matchArm, TokenKind::RArrow, "'->' after the pattern in 'pattern -> { body }'");
        auto body = parseBlock(std::nullopt);
        arms.push_back(MatchArm{std::move(pattern), std::move(body), Span{armStart, prevEnd()}});
    }
    expect(codes::matchShape, TokenKind::RBrace, "'}' after the arms in 'match (subject) { arms }'");
    return std::make_unique<MatchExpr>(name, equality, std::move(subject), std::move(arms), Span{start.loc, prevEnd()});
}

// parses all three kinds of loop: (binder) <- source is for-each, (cond) alone is while, and nothing is infinite
inline std::unique_ptr<Expr> Parser::parseRepeat(const Token& start) {
    auto name = parseScopeName(TokenKind::LParen, TokenKind::LBrace);
    std::unique_ptr<Pattern> binder = nullptr;
    std::unique_ptr<Type> binderType = nullptr;
    std::unique_ptr<Expr> source = nullptr;
    std::unique_ptr<Expr> cond = nullptr;
    if (peek().kind == TokenKind::LParen) {
        auto open = advance();
        if (isLoopIn()) {
            auto [named, from] = parseLoopIn(open);
            binder = std::move(named);
            source = std::move(from);
        } else {
            auto inner = parseNested();
            // a binder can say how it holds each element, (x :: mut)
            if (peek().kind == TokenKind::ColonColon) {
                advance();
                binderType = parseType();
            }
            expect(codes::repeatShape, TokenKind::RParen, "')' after the loop header in 'repeat (binder) <- source { body }'");
            if (peek().kind == TokenKind::LArrow) {
                advance();
                binder = toPattern(std::move(inner));
                source = parseNested();
            } else {
                cond = std::move(inner);
            }
        }
    }
    std::unique_ptr<Expr> invariant = nullptr;
    if (peek().kind == TokenKind::KwWit) {
        advance();
        expect(codes::repeatShape, TokenKind::LBrace, "'{' after 'wit' in 'wit {invariant}'");
        invariant = parseNested();
        expect(codes::repeatShape, TokenKind::RBrace, "'}' after the invariant in 'wit {invariant}'");
    }
    auto body = parseLoopBody(binder.get());
    auto repeat = std::make_unique<RepeatExpr>(name, std::move(binder), std::move(source), std::move(cond), std::move(invariant), std::move(body), Span{start.loc, prevEnd()});
    repeat->binderType = std::move(binderType);
    return repeat;
}

// parses a loop's body with the loop on the stack, so a 'continue' in it knows where to skip to
inline std::unique_ptr<BlockExpr> Parser::parseLoopBody(const Pattern* binder) {
    std::string_view name = binder && binder->kind == PatternKind::Binder ? static_cast<const BinderPattern*>(binder)->name.text : "";
    loops.push_back({binder != nullptr, name});
    auto body = parseBlock(std::nullopt);
    loops.pop_back();
    return body;
}

// parses chunk name { body }
inline std::unique_ptr<Expr> Parser::parseChunk(const Token& start) {
    auto name = parseScopeName(TokenKind::LBrace, TokenKind::LBrace);
    auto body = parseBlock(std::nullopt);
    return std::make_unique<ChunkExpr>(name, std::move(body), Span{start.loc, prevEnd()});
}

// parses @name(args) and the statement it applies to, or ; when it applies to the whole file
inline std::unique_ptr<Stmt> Parser::parseAttr() {
    auto start = advance();
    auto name = expect(codes::attributeShape, TokenKind::Identifier, "an attribute name after '@' in '@name(args)'");
    std::vector<Elem> args;
    if (peek().kind == TokenKind::LParen) {
        advance();
        args = parseArgList();
    }
    std::unique_ptr<Stmt> target = nullptr;
    if (peek().kind == TokenKind::Semi) {
        advance();
    } else {
        target = parseStmt();
    }
    return std::make_unique<AttrStmt>(name, std::move(args), std::move(target), Span{start.loc, prevEnd()});
}

// the entry point for the parser, a program is a series of statements, most of them declarations
inline std::vector<std::unique_ptr<Stmt>> Parser::parseProgram() {
    return parseStmts(TokenKind::Eof);
}

// parses statements up to end or the end of the file, where a stray closing bracket, which recovery leaves in place, is skipped once it's been reported
inline std::vector<std::unique_ptr<Stmt>> Parser::parseStmts(TokenKind end) {
    std::vector<std::unique_ptr<Stmt>> stmts;
    while (peek().kind != end && !atEnd()) {
        size_t before = cursor;
        stmts.push_back(parseStmt());
        if (cursor == before) advance();
    }
    return stmts;
}

// parses the sequence of statements in between {}
inline std::unique_ptr<BlockExpr> Parser::parseBlock(std::optional<Token> name) {
    auto start = name ? name->loc : peek().loc;
    expect(codes::blockShape, TokenKind::LBrace, "'{' to start a block in '{ statements }'");
    auto stmts = parseStmts(TokenKind::RBrace);
    expect(codes::blockShape, TokenKind::RBrace, "'}' after the statements in '{ statements }'");
    return std::make_unique<BlockExpr>(name, std::move(stmts), Span{start, prevEnd()});
}

// wrapper function to parse any kind of statement, where an expression comes first and decides between assignment, yield, and expression statement
inline std::unique_ptr<Stmt> Parser::parseStmt() {
    switch (peek().kind) {
        case TokenKind::KwLet:
            return parseLet();
        case TokenKind::KwWit:
            return parseWit();
        case TokenKind::KwAssert:
            return parseAssert();
        case TokenKind::KwType:
            return declStmt(parseTypeDecl());
        case TokenKind::KwExport:
            return declStmt(parseExport());
        case TokenKind::KwImport:
            return declStmt(parseImport());
        case TokenKind::At:
            return parseAttr();
        // a bare yield has no value
        case TokenKind::Yield:
            return parseYield(nullptr);
        // scopes at the start of a statement
        case TokenKind::LBrace:
            return scopeStmt(parseBlock(std::nullopt));
        case TokenKind::KwMatch: {
            auto tok = advance();
            return scopeStmt(parseMatch(tok));
        }
        case TokenKind::KwRepeat: {
            auto tok = advance();
            return scopeStmt(parseRepeat(tok));
        }
        case TokenKind::KwChunk: {
            auto tok = advance();
            return scopeStmt(parseChunk(tok));
        }
        default:
            break;
    }
    // other languages' loops at the start of a statement are read as the loops they mean
    if (peek().kind == TokenKind::Identifier) {
        auto word = peek().text;
        auto next = peekAt(1).kind;
        if (word == "while" && next == TokenKind::LParen) return parseWhile();
        if (word == "for" && (next == TokenKind::LParen || next == TokenKind::Identifier)) return parseFor();
        if ((word == "break" || word == "continue") && next == TokenKind::Semi && !loops.empty()) return parseLoopExit();
    }
    // an identifier followed by { at the start of a statement can only be a named block
    if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::LBrace) {
        auto name = advance();
        return scopeStmt(parseBlock(name));
    }
    auto expr = withArrowStops(true, [&] { return parseExpr(0); });
    auto start = expr->span.start;
    // an assignment or a compound assignment, either of which can pass a None on
    auto arrowKind = peek().kind;
    if (arrowKind == TokenKind::LArrow || arrowKind == TokenKind::CompoundAssign || arrowKind == TokenKind::PassOn || arrowKind == TokenKind::CompoundPassOn) {
        auto arrow = advance();
        bool isPassing = arrow.kind == TokenKind::PassOn || arrow.kind == TokenKind::CompoundPassOn;
        std::optional<Token> op = std::nullopt;
        if (arrow.kind == TokenKind::CompoundAssign || arrow.kind == TokenKind::CompoundPassOn) op = arrow;
        if (!isPlace(*expr)) engine.printError(codes::assignmentPlace, "cherimoya requires the left side of an assignment to be a place, please assign to a name, field, index, dereference, or _", expr->span);
        auto value = parseNested();
        // a name given a pack and then yielded meant the construction, None <- [e] -|, which only parentheses keep from being an assignment
        if (!op && !isPassing && peek().kind == TokenKind::Yield && expr->kind == ExprKind::Identifier && value->kind == ExprKind::Pack) {
            std::string written = std::string(engine.getManager().text().substr(start, value->span.end - start));
            engine.printError(codes::constructionYield, "cherimoya requires a yielded construction to be in parentheses, please write '(" + written + ") -|', since a name and '<-' at the start of a statement assign to it", Span{start, value->span.end}, {},
                {{"Put it in parentheses", {{Span{start, start}, "("}, {Span{value->span.end, value->span.end}, ")"}}}});
            auto made = std::make_unique<ConstructExpr>(std::move(expr), std::move(value), Span{start, prevEnd()});
            return parseYield(std::move(made));
        }
        expectSemi(value.get());
        if (isPassing) value = passed(std::move(value));
        auto assign = std::make_unique<AssignStmt>(std::move(expr), op, std::move(value), Span{start, prevEnd()});
        assign->isPassing = isPassing;
        return assign;
    }
    // a yield with a value
    if (peek().kind == TokenKind::Yield) return parseYield(std::move(expr));
    // an expression statement
    expectSemi(expr.get());
    return std::make_unique<ExprStmt>(std::move(expr), Span{start, prevEnd()});
}
