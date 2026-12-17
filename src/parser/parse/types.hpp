#pragma once

#include "core.hpp"

// checks whether a token can start a type
inline bool Parser::startsType(const Token& tok) {
    switch (tok.kind) {
        case TokenKind::TypeName:
        case TokenKind::Identifier:
        case TokenKind::KwPtr:
        case TokenKind::KwArr:
        case TokenKind::KwAddr:
        case TokenKind::KwMut:
        case TokenKind::KwPeek:
        case TokenKind::KwUnscoped:
        case TokenKind::KwScoped:
        case TokenKind::KwWit:
        case TokenKind::LBracket:
            return true;
        default:
            return false;
    }
}

// parses one generic argument: a type, or a comptime value when it can't be a type (arr[16, T], arr[N * 2, T])
inline GenericArg Parser::parseGenericArg() {
    bool nameOnly = peek().kind == TokenKind::Identifier;
    if (nameOnly) {
        auto next = peekAt(1).kind;
        nameOnly = next == TokenKind::Comma || next == TokenKind::RBracket || next == TokenKind::LBracket || next == TokenKind::Dot;
        // inside another language's angle brackets, a name closes them or opens its own, Result<i64, Option<bool>>
        if (angleDepth > 0) nameOnly = nameOnly || next == TokenKind::Gt || next == TokenKind::Shr || (next == TokenKind::Lt && startsType(peekAt(2)));
        // a dotted path called on something is a call or a method call, a value, like the xs.len() in arr[xs.len() + 1, i64](0), since a type is never called there
        if (next == TokenKind::Dot) {
            size_t at = 1;
            while (peekAt(at).kind == TokenKind::Dot && peekAt(at + 1).kind == TokenKind::Identifier) at += 2;
            if (peekAt(at).kind == TokenKind::LParen) nameOnly = false;
        }
    }
    // a type spelling called on something is a conversion, a value, like the i64u(n) in arr[i64u(n), i64](0)
    bool isConversion = peek().kind == TokenKind::TypeName && peekAt(1).kind == TokenKind::LParen;
    if (nameOnly || (startsType(peek()) && peek().kind != TokenKind::Identifier && !isConversion)) {
        return {parseType(), nullptr};
    }
    return {nullptr, parseNested()};
}

// parses a dotted path and its generic arguments: std.mem.Allocator, Map[K, V]
inline std::unique_ptr<Type> Parser::parseNamedType() {
    auto start = peek().loc;
    std::vector<Token> path{advance()};
    while (peek().kind == TokenKind::Dot && peekAt(1).kind == TokenKind::Identifier) {
        advance();
        path.push_back(advance());
    }
    std::vector<GenericArg> args;
    // where the type ends, which for the inner of A<B<C>> is the first half of the >>
    std::optional<SourceLoc> end;
    if (peek().kind == TokenKind::LBracket) {
        advance();
        if (peek().kind != TokenKind::RBracket) {
            args.push_back(parseGenericArg());
            while (peek().kind == TokenKind::Comma) {
                advance();
                args.push_back(parseGenericArg());
            }
        }
        expect(codes::genericArguments, TokenKind::RBracket, "']' after the generic arguments in 'Name[A, B]'");
    } else if (peek().kind == TokenKind::Lt && startsType(peekAt(1))) {
        // another language's Name<A, B> is Name[A, B], where a >> closes two at once, this one with its second half
        auto open = advance();
        angleDepth++;
        args.push_back(parseGenericArg());
        while (peek().kind == TokenKind::Comma) {
            advance();
            args.push_back(parseGenericArg());
        }
        angleDepth--;
        std::optional<SourceLoc> close;
        if (isHalfClosed) {
            close = prevEnd() - 1;
            isHalfClosed = false;
        } else if (peek().kind == TokenKind::Gt) {
            close = advance().loc;
        } else if (peek().kind == TokenKind::Shr) {
            close = advance().loc;
            isHalfClosed = true;
        } else {
            expect(codes::genericArguments, TokenKind::Gt, "'>' after the type's arguments, written 'Name[A, B]'");
        }
        if (close) end = *close + 1;
        if (close) {
            std::string_view text = engine.getManager().text();
            std::string fixed = std::string(text.substr(start, open.loc - start)) + "[" + std::string(text.substr(open.loc + 1, *close - open.loc - 1)) + "]";
            // a pair nested inside is fixed by its own edit, so the message shows its brackets the way they'll be
            for (char& c : fixed) c = c == '<' ? '[' : c == '>' ? ']' : c;
            engine.printError(codes::angleArguments, "cherimoya uses '[...]' for a type's arguments instead of '<...>' as follows: " + fixed, Span{start, *close + 1}, {}, {{"Write '" + fixed + "'", {{tokSpan(open), "["}, {Span{*close, *close + 1}, "]"}}}});
        }
    }
    return std::make_unique<NamedType>(std::move(path), std::move(args), Span{start, end ? *end : prevEnd()});
}

// parses a refinement after its base type, naming the binder in type definitions: {p : 0 <= p}, or not on parameters: {a >= 0}
inline std::unique_ptr<Type> Parser::parseRefinement(std::unique_ptr<Type> inner) {
    auto start = inner->span.start;
    expect(codes::refinementShape, TokenKind::LBrace, "'{' to start the refinement in 'T {predicate}'");
    std::optional<Token> binder = std::nullopt;
    if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::Colon) {
        binder = advance();
        advance();
    }
    auto predicate = parseNested();
    expect(codes::refinementShape, TokenKind::RBrace, "'}' after the refinement's predicate in 'T {predicate}'");
    return std::make_unique<RefinedType>(std::move(inner), binder, std::move(predicate), Span{start, prevEnd()});
}

// parses a type: modes and qualifiers in front, then a handle, a tuple or record, or a named type, then an optional refinement, where refinable is off for types in value position, since a { can't follow there
inline std::unique_ptr<Type> Parser::parseType(bool refinable) {
    auto start = peek().loc;
    std::unique_ptr<Type> type;
    switch (peek().kind) {
        // modes, with the type left to inference if none follows
        case TokenKind::KwUnscoped:
        case TokenKind::KwScoped:
        case TokenKind::KwPeek:
        case TokenKind::KwWit: {
            auto mode = advance();
            auto inner = startsType(peek()) ? parseType(false) : nullptr;
            type = std::make_unique<ModeType>(mode, std::move(inner), Span{start, prevEnd()});
            break;
        }

        // mut before a handle rebinds it, mut before anything else is a mutable value
        case TokenKind::KwMut: {
            auto qual = advance();
            auto inner = startsType(peek()) ? parseType(false) : nullptr;
            auto pos = inner && inner->kind == TypeKind::Handle ? QualPosition::Handle : QualPosition::Value;
            type = std::make_unique<QualifiedType>(qual, pos, std::move(inner), Span{start, prevEnd()});
            break;
        }

        // handles take what they hold in brackets, like any generic, after a size or an allocator when there is one, arr[3, i64] or arr[i64], where a mut in front of what they hold applies to the elements
        case TokenKind::KwPtr:
        case TokenKind::KwArr:
        case TokenKind::KwAddr: {
            auto handle = advance();
            // an address takes only what it names, addr[i64]
            bool isAddress = handle.kind == TokenKind::KwAddr;
            std::string shape = handle.kind == TokenKind::KwArr ? "'arr[T]' or 'arr[size, T]'" : "'" + std::string(handle.text) + "[T]'";
            expect(codes::handleShape, TokenKind::LBracket, "'[' after '" + std::string(handle.text) + "' in " + shape);
            std::optional<GenericArg> arg = std::nullopt;
            std::unique_ptr<Type> inner;
            auto first = parseGenericArg();
            if (peek().kind == TokenKind::Comma) {
                advance();
                arg = std::move(first);
                inner = parseType(false);
                // an address names a type and nothing else, which is still read whole, so what's after it parses
                if (isAddress) {
                    engine.printError(codes::addressShape, "cherimoya expected only the type the address names in 'addr[T]', got a size or an allocator before it instead", arg->value ? arg->value->span : arg->type->span);
                    arg = std::nullopt;
                }
            } else if (first.type) {
                inner = std::move(first.type);
            } else {
                Span at = first.value ? first.value->span : Span{start, prevEnd()};
                engine.printError(codes::handleShape, "cherimoya expected a type for " + std::string(isAddress ? "the address to name" : "the handle to hold") + " in " + shape + ", got a value instead", at);
                inner = std::make_unique<ErrorType>(at);
            }
            expect(codes::handleShape, TokenKind::RBracket, "']' after " + std::string(isAddress ? "what the address names" : "what the handle holds") + " in " + shape);
            if (inner->kind == TypeKind::Qualified) static_cast<QualifiedType&>(*inner).position = QualPosition::Elements;
            type = std::make_unique<HandleType>(handle, std::move(arg), std::move(inner), Span{start, prevEnd()});
            break;
        }

        // records if the first element is name ::, and tuples otherwise
        case TokenKind::LBracket: {
            advance();
            if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::ColonColon) {
                std::vector<Param> fields;
                while (true) {
                    auto name = expect(codes::recordType, TokenKind::Identifier, "a field name in '[name :: Type]'");
                    expect(codes::recordType, TokenKind::ColonColon, "'::' after the field name in '[name :: Type]'");
                    auto fieldType = parseType();
                    // a field's default, which sema only takes in a type definition's own record
                    std::unique_ptr<Expr> fallback = nullptr;
                    if (peek().kind == TokenKind::LArrow) {
                        advance();
                        fallback = parseNested();
                    }
                    fields.push_back(Param{name, std::move(fieldType), std::move(fallback)});
                    if (peek().kind != TokenKind::Comma) break;
                    advance();
                }
                expect(codes::recordType, TokenKind::RBracket, "']' after the record's fields in '[name :: Type, name :: Type]'");
                type = std::make_unique<RecordType>(std::move(fields), Span{start, prevEnd()});
            } else {
                std::vector<std::unique_ptr<Type>> elems;
                while (peek().kind != TokenKind::RBracket && peek().kind != TokenKind::Eof) {
                    elems.push_back(parseType());
                    if (peek().kind != TokenKind::Comma) break;
                    advance();
                }
                expect(codes::tupleType, TokenKind::RBracket, "']' after the tuple's types in '[A, B]'");
                type = std::make_unique<TupleType>(std::move(elems), Span{start, prevEnd()});
            }
            break;
        }

        case TokenKind::TypeName:
        case TokenKind::Identifier:
            type = parseNamedType();
            break;

        default: {
            // what follows a type, a <- or a comma or a closing bracket, is left for the code around it
            auto tok = peek();
            expected(codes::typeExpected, "a type", tok);
            if (!isBoundary(tok.kind) && tok.kind != TokenKind::LArrow && tok.kind != TokenKind::Comma) advance();
            return std::make_unique<ErrorType>(tokSpan(tok));
        }
    }
    if (refinable && peek().kind == TokenKind::LBrace) type = parseRefinement(std::move(type));
    return type;
}
