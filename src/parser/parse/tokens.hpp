#pragma once

#include "core.hpp"

// returns the token at an index, or EOF if that's past the end
inline const Token& Parser::at(size_t index) {
    return tokens[std::min(index, tokens.size() - 1)];
}

// returns the token being pointed at by the cursor
inline const Token& Parser::peek() {
    return tokens[cursor];
}

// returns the token n past the cursor, or EOF if that's past the end
inline const Token& Parser::peekAt(size_t n) {
    return at(cursor + n);
}

// returns the token being pointed at by the cursor and increments the latter, never moving past EOF
inline const Token& Parser::advance() {
    auto& tok = tokens[cursor];
    if (tok.kind != TokenKind::Eof) cursor++;
    return tok;
}

// checks whether a token closes something or ends a statement, which is where the code around a mistake picks back up, so recovery leaves it for that code to find
inline bool Parser::isBoundary(TokenKind kind) {
    return kind == TokenKind::Semi || kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace || kind == TokenKind::TextMiddle || kind == TokenKind::TextEnd || kind == TokenKind::Eof;
}

// consumes the token if it's what we expected, and otherwise reports it, where what names the token and where it belongs
inline Token Parser::expect(Code code, TokenKind kind, std::string_view what) {
    if (peek().kind == kind) return advance();
    expected(code, what, peek());
    return isBoundary(peek().kind) ? peek() : advance();
}

// reports that something else belonged where tok is
inline void Parser::expected(Code code, std::string_view what, const Token& tok) {
    engine.printError(code, "cherimoya expected " + std::string(what) + ", got " + describe(tok) + " instead", tokSpan(tok));
}

// names a token for a diagnostic: its text up to the end of its first line, or the end of the file, where a keyword says it's one, since it looks like a name that should have worked
inline std::string Parser::describe(const Token& tok) {
    if (tok.kind == TokenKind::Eof) return "the end of the file";
    auto keyword = keywordTable().find(tok.text);
    std::string kind = keyword != keywordTable().end() && keyword->second != TokenKind::TypeName && keyword->second == tok.kind ? "the keyword " : "";
    return kind + "'" + std::string(tok.text.substr(0, tok.text.find('\n'))) + "'";
}

// names an expression for a diagnostic by its kind
inline std::string Parser::describe(const Expr& e) {
    switch (e.kind) {
        case ExprKind::Unary: return "a prefix operation";
        case ExprKind::Binary:
        case ExprKind::ExtraBinary: return "a binary operation";
        case ExprKind::Chain: return "a comparison chain";
        case ExprKind::Pipe: return "a pipe";
        case ExprKind::OpRef: return "an operator";
        case ExprKind::Old: return "an 'old' expression";
        case ExprKind::Addr: return "an address";
        case ExprKind::Call: return "a call";
        case ExprKind::Index: return "an index";
        case ExprKind::Member: return "a field access";
        case ExprKind::Construct: return "a construction";
        case ExprKind::Compr: return "a comprehension";
        case ExprKind::Fold: return "a fold";
        case ExprKind::Ann: return "an annotation";
        case ExprKind::TypeExpr: return "a type";
        case ExprKind::Closure: return "a closure";
        case ExprKind::Block: return "a block";
        case ExprKind::Match: return "a match";
        case ExprKind::Repeat: return "a repeat";
        case ExprKind::Chunk: return "a chunk";
        default: return "an expression";
    }
}

// gets the token's span from its location and length
inline Span Parser::tokSpan(const Token& tok) {
    return {tok.loc, tok.loc + tok.text.length()};
}

// gets where the last consumed token ends
inline SourceLoc Parser::prevEnd() {
    auto& tok = tokens[cursor == 0 ? 0 : cursor - 1];
    return tok.loc + tok.text.length();
}

// how a token changes the bracket depth: an opening bracket goes one deeper and a closing one comes back out
inline int Parser::depthChange(TokenKind kind) {
    if (kind == TokenKind::LParen || kind == TokenKind::LBracket || kind == TokenKind::LBrace || kind == TokenKind::TextStart) return 1;
    if (kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace || kind == TokenKind::TextEnd) return -1;
    return 0;
}

// finds the token that closes the bracket at index open, or EOF if it's never closed
inline size_t Parser::findClose(size_t open) {
    int depth = 0;
    for (size_t i = open; i < tokens.size(); i++) {
        if (tokens[i].kind == TokenKind::Eof) return i;
        depth += depthChange(tokens[i].kind);
        if (depth == 0) return i;
    }
    return tokens.size() - 1;
}

// checks for a token of a kind between open and close that isn't nested inside another bracket
inline bool Parser::hasTopLevel(size_t open, size_t close, TokenKind kind) {
    int depth = 0;
    for (size_t i = open + 1; i < close; i++) {
        depth += depthChange(tokens[i].kind);
        if (depth == 0 && tokens[i].kind == kind) return true;
    }
    return false;
}

// expects the ; that ends a statement, without consuming something else in its place or piling onto an earlier error
inline void Parser::expectSemi(const Expr* expr) {
    if (peek().kind == TokenKind::Semi) {
        advance();
        return;
    }
    if (expr != nullptr && expr->kind == ExprKind::Error) return;
    expected(codes::statementEnd, "';' after the statement", peek());
}
