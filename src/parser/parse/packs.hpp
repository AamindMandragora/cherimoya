#pragma once

#include "core.hpp"

// the arrow after an element's name, <- or ->
inline Span Parser::arrowAfter(const Token& name) {
    std::string_view text = engine.getManager().text();
    size_t at = name.loc + name.text.size();
    while (at < text.size() && text[at] == ' ') at++;
    return {at, at + 2};
}

// parses an expression inside brackets or parentheses, where the outside's comprehension state doesn't apply
inline std::unique_ptr<Expr> Parser::parseNested() {
    return withArrowStops(false, [&] { return parseExpr(0); });
}

// parses one argument, which a name and <- in front of it name: the b <- 2 in f(b <- 2)
inline Elem Parser::parseArg() {
    std::optional<Token> name = std::nullopt;
    if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::LArrow) {
        name = advance();
        advance();
    }
    return {name, parseNested()};
}

// parses a parenthesized argument list, a call's or an attribute's
inline std::vector<Elem> Parser::parseArgList() {
    std::vector<Elem> args;
    if (peek().kind != TokenKind::RParen) {
        args.push_back(parseArg());
        while (peek().kind == TokenKind::Comma) {
            advance();
            args.push_back(parseArg());
        }
    }
    expect(codes::argumentList, TokenKind::RParen, "')' after the arguments in 'f(a, b)'");
    return args;
}

// parses a string with values in it, from its first piece, where each value is an expression between two pieces
inline std::unique_ptr<Expr> Parser::parseText(const Token& open) {
    std::vector<std::string_view> pieces;
    std::vector<std::unique_ptr<Expr>> values;
    // a piece without the quote or brace at each end, where a string that's never closed has none at its last
    auto contents = [](const Token& piece) {
        std::string_view text = piece.text.substr(1);
        bool isClosed = !text.empty() && (text.back() == '"' || text.back() == '{');
        return isClosed ? text.substr(0, text.size() - 1) : text;
    };
    pieces.push_back(contents(open));
    while (true) {
        values.push_back(parseNested());
        // a value can say its type, which is how scan's format names what it reads, "{x :: i64}"
        if (peek().kind == TokenKind::ColonColon && values.back()->kind != ExprKind::Error) {
            advance();
            auto annotation = parseType();
            Span span{values.back()->span.start, annotation->span.end};
            values.back() = std::make_unique<AnnExpr>(std::move(values.back()), std::move(annotation), span);
        }
        // what's left of a value that went wrong is skipped, up to the piece after it
        bool isPiece = peek().kind == TokenKind::TextMiddle || peek().kind == TokenKind::TextEnd;
        if (!isPiece && values.back()->kind != ExprKind::Error) expected(codes::textValueEnd, "'}' after the value in a string, as in \"x is {x}\"", peek());
        for (int depth = 0; !isPiece && peek().kind != TokenKind::Eof;) {
            bool isNext = peek().kind == TokenKind::TextMiddle || peek().kind == TokenKind::TextEnd;
            if (isNext && depth == 0) break;
            depth += depthChange(peek().kind);
            advance();
        }
        if (peek().kind == TokenKind::Eof) break;
        const Token& piece = advance();
        pieces.push_back(contents(piece));
        if (piece.kind == TokenKind::TextEnd) break;
    }
    // a string that's never closed is already reported
    if (pieces.size() == values.size()) pieces.push_back("");
    return std::make_unique<TextExpr>(std::move(pieces), std::move(values), Span{open.loc, prevEnd()});
}

// scans to the matching ) and decides from what's inside and what follows whether this is a fold, a grouping, or an error
inline std::unique_ptr<Expr> Parser::parseParen(const Token& open) {
    size_t openIdx = cursor - 1;
    size_t close = findClose(openIdx);
    auto after = at(close + 1).kind;
    bool closed = tokens[close].kind == TokenKind::RParen;
    // skips the whole parenthesized list after reporting an error about it
    auto skip = [&](Code code, std::string_view error, std::vector<Fix> fixes = {}) -> std::unique_ptr<Expr> {
        auto span = Span{open.loc, tokSpan(tokens[close]).end};
        engine.printError(code, error, span, {}, std::move(fixes));
        cursor = closed ? close + 1 : close;
        return std::make_unique<ErrorExpr>(span);
    };
    // a pattern's -> starts its arm's body, so ( ) -> is only a closure outside a pattern
    if (closed && after == TokenKind::RArrow && !arrowStops) {
        return parseClosure(open.loc, {});
    }
    // the parentheses of an empty pack or a tuple become a pack's brackets
    auto brackets = [&](std::string title) { return std::vector<Fix>{{std::move(title), {{tokSpan(open), "["}, {tokSpan(tokens[close]), "]"}}}}; };
    if (closed && close == openIdx + 1) {
        return skip(codes::emptyPack, "cherimoya uses '[]' for an empty pack instead of '()' as follows: let empty <- [];", brackets("Write '[]'"));
    }
    if (closed && close == openIdx + 2 && tokens[openIdx + 1].op != nullptr) {
        std::string op(tokens[openIdx + 1].text);
        return skip(codes::bareOperator, "cherimoya requires a bare operator to be a fold's reducer, please write '(" + op + ", seed)[xs]' since '(" + op + ")' on its own is reserved");
    }
    if (hasTopLevel(openIdx, close, TokenKind::Comma)) {
        if (closed && after == TokenKind::LBracket) return parseFold(open, close);
        return skip(codes::tupleParens, "cherimoya uses packs for tuples instead of parentheses as follows: [a, b]", closed ? brackets("Write it as a pack, '[...]'") : std::vector<Fix>{});
    }
    // a grouping, or an annotation if :: follows, whose span takes in its parentheses
    auto inner = parseNested();
    if (peek().kind == TokenKind::ColonColon) {
        advance();
        auto type = parseType();
        auto end = expect(codes::annotationShape, TokenKind::RParen, "')' after the annotation in '(value :: Type)'");
        return std::make_unique<AnnExpr>(std::move(inner), std::move(type), Span{open.loc, end.loc + end.text.length()});
    }
    auto end = expect(codes::groupingShape, TokenKind::RParen, "')' to close the parenthesized expression");
    inner->span = {open.loc, tokSpan(end).end};
    return inner;
}

// parses (reducer, seed)[sequence], where the reducer may be a bare operator and a one-element sequence is unwrapped
inline std::unique_ptr<Expr> Parser::parseFold(const Token& open, size_t close) {
    std::unique_ptr<Expr> reducer;
    if (peek().op != nullptr && peekAt(1).kind == TokenKind::Comma) {
        auto op = advance();
        reducer = std::make_unique<OpRefExpr>(op, tokSpan(op));
    } else {
        reducer = parseNested();
    }
    expect(codes::foldShape, TokenKind::Comma, "',' after the fold's reducer in '(reducer, seed)[xs]'");
    auto seed = parseNested();
    if (peek().kind != TokenKind::RParen) {
        engine.printError(codes::foldShape, "cherimoya requires a fold to take exactly a reducer and a seed, please write '(reducer, seed)[xs]'", tokSpan(peek()));
        if (close > cursor) cursor = close;
    }
    advance();
    auto bracket = expect(codes::foldShape, TokenKind::LBracket, "'[' after the fold's seed in '(reducer, seed)[xs]'");
    auto sequence = parsePack(bracket);
    if (sequence->kind == ExprKind::Pack) {
        auto& pack = static_cast<PackExpr&>(*sequence);
        if (pack.elems.size() == 1 && !pack.elems[0].name) sequence = std::move(pack.elems[0].value);
    }
    auto span = Span{open.loc, prevEnd()};
    return std::make_unique<FoldExpr>(std::move(reducer), std::move(seed), std::move(sequence), span);
}

// parses one pack element, catching the arrows that don't belong in a pack
inline Parser::RawElem Parser::parseElem() {
    RawElem elem{std::nullopt, nullptr, std::nullopt, false, tokSpan(peek())};
    auto start = peek().loc;
    if (peek().kind == TokenKind::Ellipsis) {
        advance();
        elem.hasEllipsis = true;
    } else if (peek().kind == TokenKind::Gt || peek().kind == TokenKind::Lt) {
        elem.marker = advance();
        elem.value = parseNested();
    } else if (peek().kind == TokenKind::LArrow) {
        engine.printError(codes::negativeMarker, "cherimoya uses '< -' for an exclusivity marker on a negative bound instead of '<-' as follows: [5, ..., < -1]", tokSpan(peek()));
        advance();
        elem.value = parseNested();
    } else if (peek().kind == TokenKind::Identifier && (peekAt(1).kind == TokenKind::LArrow || peekAt(1).kind == TokenKind::RArrow)) {
        // a name and <- give a field its value, and a name and -> say what a record pattern's field matches
        elem.name = advance();
        elem.isMatched = advance().kind == TokenKind::RArrow;
        elem.value = parseNested();
    } else {
        elem.value = parseNested();
    }
    // an element can say its type, which in a pattern is how a destructured name says it's mut or what it holds, [q :: mut, r :: i8]
    if (peek().kind == TokenKind::ColonColon && elem.value) {
        advance();
        auto type = parseType();
        Span annotated{elem.value->span.start, prevEnd()};
        elem.value = std::make_unique<AnnExpr>(std::move(elem.value), std::move(type), annotated);
    }
    if (peek().kind == TokenKind::RArrow) {
        engine.printError(codes::mapArrow, "cherimoya uses a pack of pairs for a map instead of '->' as follows: [[key, value], [key, value]]", tokSpan(peek()));
        advance();
        parseNested();
    }
    elem.span = {start, prevEnd()};
    return elem;
}

// parses the clauses after the colon of a comprehension, where a top-level <- starts a membership clause, and a || between clauses is reported and read as && so the rest still parses
inline std::vector<ComprClause> Parser::parseClauses() {
    std::vector<ComprClause> clauses;
    while (true) {
        auto expr = withArrowStops(true, [&] { return parseExpr(bindingPower(12)); });
        if (peek().kind == TokenKind::LArrow) {
            advance();
            auto source = withArrowStops(false, [&] { return parseExpr(bindingPower(12)); });
            clauses.push_back({toPattern(std::move(expr)), std::move(source)});
        } else {
            clauses.push_back({nullptr, std::move(expr)});
        }
        if (peek().kind == TokenKind::BarBar) {
            engine.printError(codes::clauseJoin, "cherimoya requires a comprehension's clauses to be joined with '&&', please wrap the '||' in parentheses, as in [x : x <- xs && (a || b)]", tokSpan(peek()));
        } else if (peek().kind != TokenKind::AmpAmp) {
            break;
        }
        advance();
    }
    return clauses;
}

// parses everything after a [ into a pack, a range (any ...), or a comprehension (a : after the first element)
inline std::unique_ptr<Expr> Parser::parsePack(const Token& open) {
    size_t close = findClose(cursor - 1);
    std::vector<RawElem> elems;
    if (peek().kind != TokenKind::RBracket) {
        elems.push_back(parseElem());
        // a comprehension, once a colon follows the first element
        if (peek().kind == TokenKind::Colon) {
            advance();
            auto& head = elems[0];
            if (head.name || head.marker || head.hasEllipsis) {
                engine.printError(codes::comprehensionHead, "cherimoya requires a comprehension's head to be a plain expression, please remove the name, exclusivity marker, or '...' before ':'", head.span);
            }
            auto clauses = parseClauses();
            if (peek().kind != TokenKind::RBracket) {
                expected(codes::comprehensionShape, "']' after the clauses in '[head : clauses]'", peek());
                if (close > cursor) cursor = close;
            }
            advance();
            auto value = head.value ? std::move(head.value) : std::make_unique<ErrorExpr>(head.span);
            return std::make_unique<ComprExpr>(std::move(value), std::move(clauses), Span{open.loc, prevEnd()});
        }
        while (peek().kind == TokenKind::Comma) {
            advance();
            elems.push_back(parseElem());
        }
    }
    if (peek().kind != TokenKind::RBracket) {
        expected(codes::packShape, "']' after the last element in '[a, b]'", peek());
        if (close > cursor) cursor = close;
    }
    advance();
    auto span = Span{open.loc, prevEnd()};

    // a range has exactly one ..., at most two values before it and one after, and exclusivity markers only on its endpoints
    size_t ellipses = 0;
    size_t at = 0;
    for (size_t i = 0; i < elems.size(); i++) {
        if (elems[i].hasEllipsis) { ellipses++; at = i; }
    }
    // named elements ending with a bare ... are a record pattern's, which leaves the rest of the fields unnamed
    bool isRest = ellipses == 1 && at + 1 == elems.size() && at > 0 && !elems[at].value && !elems[at].marker && !elems[at].name
        && std::all_of(elems.begin(), elems.begin() + at, [](const RawElem& e) { return e.name && !e.hasEllipsis; });
    if (isRest) {
        elems.pop_back();
        ellipses = 0;
    }
    if (ellipses > 0) {
        if (ellipses > 1) {
            engine.printError(codes::rangeShape, "cherimoya requires a range to have exactly one '...', please write '[first, ..., last]'", span);
        } else if (at > 2 || elems.size() - at - 1 > 1) {
            engine.printError(codes::rangeShape, "cherimoya requires a range to have at most two values before '...' and one after, please write '[first, second, ..., last]'", span);
        } else if (elems.size() == 1) {
            engine.printError(codes::rangeShape, "cherimoya requires a range to have at least one bound, please write '[first, ...]' or '[..., last]'", span);
        }
        std::vector<RangeElem> range;
        for (size_t i = 0; i < elems.size(); i++) {
            auto& e = elems[i];
            if (e.name) engine.printError(codes::rangeUnnamed, "cherimoya requires range elements to be unnamed, please remove '" + std::string(e.name->text) + (e.isMatched ? " ->'" : " <-'"), e.span, {}, {unnaming(e)});
            if (e.marker && i != 0 && i != elems.size() - 1) {
                engine.printError(codes::markerPlacement, "cherimoya requires exclusivity markers to be on a range's endpoints, please move it to the first or last value", e.span);
            }
            range.push_back({std::move(e.value), e.marker});
        }
        return std::make_unique<RangeExpr>(std::move(range), span);
    }

    // another language's range alone in brackets, [0..n], is the range, not a pack holding one
    if (elems.size() == 1 && elems[0].value && elems[0].value->kind == ExprKind::Range && static_cast<RangeExpr&>(*elems[0].value).isDotted && !elems[0].name && !elems[0].marker) {
        return std::move(elems[0].value);
    }

    // anything else is a pack
    std::vector<Elem> pack;
    for (auto& e : elems) {
        if (e.marker) engine.printError(codes::markerPlacement, "cherimoya requires exclusivity markers to be inside a range, please add '...' or remove the marker", e.span);
        pack.push_back({e.name, std::move(e.value), e.isMatched});
    }
    auto made = std::make_unique<PackExpr>(std::move(pack), span);
    made->hasRest = isRest;
    return made;
}
