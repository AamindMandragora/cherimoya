#pragma once

#include "core.hpp"

// checks whether a range the way another language writes it starts here, after a value: two dots that touch, or '...'
inline bool Parser::isDottedRange() {
    if (peek().kind == TokenKind::Ellipsis) return true;
    return peek().kind == TokenKind::Dot && peekAt(1).kind == TokenKind::Dot && peekAt(1).loc == peek().loc + 1;
}

// reads 0..n, 0..<n, 0..=n, 0...n, or 0.. as the range it means, reporting it with a fix for each way it could be meant, where 0..n stops below n in Rust and includes it in Kotlin and Haskell, so it gets both, and a range alone in brackets, [0..n], is fixed inside them
inline std::unique_ptr<Expr> Parser::parseDottedRange(std::unique_ptr<Expr> first) {
    auto dots = advance();
    std::string spelling = "...";
    std::optional<Token> marker;
    bool isAmbiguous = false;
    if (dots.kind == TokenKind::Dot) {
        advance();
        spelling = "..";
        if (peek().kind == TokenKind::Lt) {
            marker = advance();
            spelling = "..<";
        } else if (peek().kind == TokenKind::Eq) {
            advance();
            spelling = "..=";
        } else {
            isAmbiguous = true;
        }
    }
    std::unique_ptr<Expr> last;
    if (!isBoundary(peek().kind) && peek().kind != TokenKind::Comma) last = parseExpr(dottedPower);
    Span span{first->span.start, last ? last->span.end : prevEnd()};
    std::string_view text = engine.getManager().text();
    std::string from(text.substr(first->span.start, first->span.length()));
    std::string to = last ? std::string(text.substr(last->span.start, last->span.length())) : "";
    // a range alone in brackets keeps them, so only what's inside is rewritten
    size_t before = span.start;
    while (before > 0 && text[before - 1] == ' ') before--;
    size_t after = span.end;
    while (after < text.size() && text[after] == ' ') after++;
    bool isBracketed = before > 0 && text[before - 1] == '[' && after < text.size() && text[after] == ']';
    auto written = [&](const std::string& end) { return isBracketed ? from + ", ..., " + end : "[" + from + ", ..., " + end + "]"; };
    auto shown = [&](const std::string& end) { return "[" + from + ", ..., " + end + "]"; };
    std::vector<Fix> fixes;
    std::string example;
    if (!last) {
        example = "'[" + from + ", ...]'";
        fixes.push_back({"Write it as '[" + from + ", ...]'", {{span, isBracketed ? from + ", ..." : "[" + from + ", ...]"}}});
    } else if (isAmbiguous) {
        example = "'" + shown("<" + to) + "' stops below " + to + ", and '" + shown(to) + "' includes it";
        fixes.push_back({"Stop below '" + to + "'", {{span, written("<" + to)}}});
        fixes.push_back({"Include '" + to + "'", {{span, written(to)}}});
    } else {
        std::string end = marker ? "<" + to : to;
        example = "'" + shown(end) + "'";
        fixes.push_back({"Write it as '" + shown(end) + "'", {{span, written(end)}}});
    }
    engine.printError(codes::dottedRange, "cherimoya uses '[a, ..., b]' for a range instead of 'a" + spelling + (last ? "b" : "") + "' as follows: " + example, span, {}, fixes);
    // it's read as the range it most likely means, so nothing after it reports again
    if (isAmbiguous) marker = Token(TokenKind::Lt, "<", dots.loc, nullptr);
    std::vector<RangeElem> elems;
    elems.push_back({std::move(first), std::nullopt});
    elems.push_back({nullptr, std::nullopt});
    if (last) elems.push_back({std::move(last), marker});
    auto range = std::make_unique<RangeExpr>(std::move(elems), span);
    range->isDotted = true;
    return range;
}

// checks for other languages' 'x in xs', 'x of xs', or 'x : xs' just inside a loop's header
inline bool Parser::isLoopIn() {
    auto word = peekAt(1);
    bool isWord = word.kind == TokenKind::Identifier && (word.text == "in" || word.text == "of");
    return peek().kind == TokenKind::Identifier && (isWord || word.kind == TokenKind::Colon);
}

// parses 'x in xs)' after a loop header's '(' as the for-each it means, pointing at '<-'
inline std::pair<std::unique_ptr<Pattern>, std::unique_ptr<Expr>> Parser::parseLoopIn(const Token& open) {
    auto named = advance();
    auto word = advance();
    auto source = parseNested();
    auto close = peek();
    expect(codes::repeatShape, TokenKind::RParen, "')' after the loop header in 'repeat (binder) <- source { body }'");
    std::string binder(named.text);
    std::string from(engine.getManager().text().substr(source->span.start, source->span.length()));
    std::vector<Fix> fixes;
    if (close.kind == TokenKind::RParen) fixes.push_back({"Write 'repeat (" + binder + ") <- " + from + "'", {{Span{named.loc + named.text.size(), source->span.start}, ") <- "}, {tokSpan(close), ""}}});
    engine.printError(codes::loopIn, "cherimoya uses '<-' between a loop's binder and its source instead of '" + std::string(word.text) + "' as follows: repeat (" + binder + ") <- " + from + " { ... }",
        Span{open.loc, prevEnd()}, {}, fixes);
    return {std::make_unique<BinderPattern>(named, tokSpan(named)), std::move(source)};
}

// checks for other languages' slices, xs[a:b], xs[a:], xs[:b], or xs[::s], between the brackets that open at open
inline bool Parser::isColonSlice(size_t open) {
    size_t close = findClose(open);
    bool isStep = at(open + 1).kind == TokenKind::ColonColon || at(close - 1).kind == TokenKind::ColonColon;
    return isStep || hasTopLevel(open, close, TokenKind::Colon);
}

// parses xs[a:b] as the slice it means, xs[a, ..., <b], where one with a step, xs[a:b:s], is strided, which waits, so it's only reported
inline std::unique_ptr<Expr> Parser::parseColonSlice(std::unique_ptr<Expr> object, const Token& open) {
    std::unique_ptr<Expr> parts[3];
    size_t part = 0;
    while (peek().kind != TokenKind::RBracket && !isBoundary(peek().kind)) {
        if (peek().kind == TokenKind::Colon || peek().kind == TokenKind::ColonColon) {
            part += advance().kind == TokenKind::Colon ? 1 : 2;
            continue;
        }
        if (part > 2 || parts[part]) break;
        parts[part] = parseNested();
    }
    auto close = expect(codes::colonSlice, TokenKind::RBracket, "']' after the slice");
    Span span{object->span.start, prevEnd()};
    std::string_view text = engine.getManager().text();
    auto spelled = [&](const std::unique_ptr<Expr>& e) { return std::string(text.substr(e->span.start, e->span.length())); };
    std::string written = spelled(object);
    // a step makes it strided, which waits
    if (parts[2]) {
        engine.printError(codes::stridedSlice, "cherimoya doesn't support strided slices yet, please loop over a strided range and index the array, like 'repeat (i) <- [0, 2, ..., <" + written + ".len()] { ... }'", Span{open.loc, prevEnd()});
        return std::make_unique<ErrorExpr>(span);
    }
    std::string inner;
    if (parts[0] && parts[1]) {
        inner = spelled(parts[0]) + ", ..., <" + spelled(parts[1]);
    } else if (parts[1]) {
        inner = "..., <" + spelled(parts[1]);
    } else {
        inner = (parts[0] ? spelled(parts[0]) : "0") + ", ...";
    }
    std::vector<Fix> fixes;
    if (close.kind == TokenKind::RBracket) fixes.push_back({"Write '" + written + "[" + inner + "]'", {{Span{open.loc + 1, close.loc}, inner}}});
    engine.printError(codes::colonSlice, "cherimoya uses '[a, ..., <b]' for a slice instead of 'xs[a:b]' as follows: " + written + "[" + inner + "]", Span{open.loc, prevEnd()}, {}, fixes);
    // it's read as the slice it means, so nothing after it reports again
    std::vector<RangeElem> elems;
    if (parts[0] || !parts[1]) elems.push_back({parts[0] ? std::move(parts[0]) : std::make_unique<IntLiteralExpr>("0", Span{open.loc, open.loc}), std::nullopt});
    elems.push_back({nullptr, std::nullopt});
    if (parts[1]) {
        auto from = parts[1]->span.start;
        elems.push_back({std::move(parts[1]), Token(TokenKind::Lt, "<", from)});
    }
    std::vector<std::unique_ptr<Expr>> args;
    args.push_back(std::make_unique<RangeExpr>(std::move(elems), Span{open.loc + 1, close.loc}));
    return std::make_unique<IndexExpr>(std::move(object), std::move(args), span);
}

// parses other languages' 'while (c) { }' as the loop it means, pointing at 'repeat'
inline std::unique_ptr<Stmt> Parser::parseWhile() {
    auto word = advance();
    engine.printError(codes::whileLoop, "cherimoya uses 'repeat (condition)' for a while loop instead of 'while' as follows: repeat (i < n) { ... }", tokSpan(word), {}, {{"Write 'repeat'", {{tokSpan(word), "repeat"}}}});
    return scopeStmt(parseRepeat(word));
}

// parses other languages' 'for x in xs { }', with or without parentheses and with 'in', 'of', or ':', as the for-each it means, and a C-style 'for (i = 0; i < n; i++)' as a counting loop over a range
inline std::unique_ptr<Stmt> Parser::parseFor() {
    auto word = advance();
    bool isParenthesized = peek().kind == TokenKind::LParen;
    size_t close = isParenthesized ? findClose(cursor) : cursor;
    if (isParenthesized && hasTopLevel(cursor, close, TokenKind::Semi)) return parseCStyleFor(word, close);
    if (isParenthesized) advance();
    // types and declaration words before the binder, like 'const' or 'auto&', are left behind
    size_t in = cursor;
    while (at(in).kind != TokenKind::Eof && at(in).kind != TokenKind::LBrace && !(at(in + 1).kind == TokenKind::Identifier && (at(in + 1).text == "in" || at(in + 1).text == "of")) && at(in + 1).kind != TokenKind::Colon) in++;
    bool isForEach = at(in).kind == TokenKind::Identifier && at(in + 1).kind != TokenKind::Eof && at(in + 1).kind != TokenKind::LBrace;
    if (!isForEach) {
        engine.printError(codes::forLoop, "cherimoya uses 'repeat (x) <- xs' for a for-each loop instead of 'for x in xs' as follows: repeat (x) <- xs { ... }", tokSpan(word));
        return skipLoop(word);
    }
    bool isSimple = in == cursor || std::all_of(tokens.begin() + cursor, tokens.begin() + in, [](const Token& t) { return t.kind == TokenKind::Identifier || t.kind == TokenKind::TypeName || t.kind == TokenKind::KwLet || t.kind == TokenKind::KwMut || t.kind == TokenKind::Amp; });
    cursor = in;
    auto named = advance();
    advance();
    auto source = parseNested();
    auto end = peek();
    if (isParenthesized) expect(codes::repeatShape, TokenKind::RParen, "')' after the loop header");
    std::string binder(named.text);
    std::string from(engine.getManager().text().substr(source->span.start, source->span.length()));
    std::vector<Fix> fixes;
    if (isSimple) {
        std::vector<Edit> edits{{Span{word.loc, source->span.start}, "repeat (" + binder + ") <- "}};
        if (isParenthesized && end.kind == TokenKind::RParen) edits.push_back({tokSpan(end), ""});
        fixes.push_back({"Write 'repeat (" + binder + ") <- " + from + "'", edits});
    }
    engine.printError(codes::forLoop, "cherimoya uses 'repeat (x) <- xs' for a for-each loop instead of 'for x in xs' as follows: repeat (" + binder + ") <- " + from + " { ... }", Span{word.loc, prevEnd()}, {}, fixes);
    auto pattern = std::make_unique<BinderPattern>(named, tokSpan(named));
    auto body = parseLoopBody(pattern.get());
    auto repeat = std::make_unique<RepeatExpr>(std::nullopt, std::move(pattern), std::move(source), nullptr, nullptr, std::move(body), Span{word.loc, prevEnd()});
    return scopeStmt(std::move(repeat));
}

// a C-style 'for (init; cond; step)' counts with a range, which the fix writes when it's the plain 'i = a; i < b; i++' shape
inline std::unique_ptr<Stmt> Parser::parseCStyleFor(const Token& word, size_t close) {
    std::vector<std::vector<Token>> parts(1);
    for (size_t i = cursor + 1; i < close; i++) {
        if (tokens[i].kind == TokenKind::Semi) {
            parts.emplace_back();
        } else {
            parts.back().push_back(tokens[i]);
        }
    }
    std::string_view text = engine.getManager().text();
    auto spell = [&](const std::vector<Token>& part, size_t from) {
        return std::string(text.substr(part[from].loc, part.back().loc + part.back().text.size() - part[from].loc));
    };
    auto glued = [](const std::vector<Token>& part) {
        std::string s;
        for (auto& t : part) s += t.text;
        return s;
    };
    std::string example = "repeat (i) <- [0, ..., <n]";
    std::vector<Fix> fixes;
    // the binder is the name just before the first '=' or '<-'
    if (parts.size() == 3 && !parts[1].empty()) {
        auto& init = parts[0];
        auto assign = std::find_if(init.begin(), init.end(), [](const Token& t) { return t.kind == TokenKind::Eq || t.kind == TokenKind::LArrow; });
        bool hasInit = assign != init.begin() && assign != init.end() && assign + 1 != init.end() && (assign - 1)->kind == TokenKind::Identifier;
        if (hasInit) {
            std::string i((assign - 1)->text);
            std::string first = spell(init, assign - init.begin() + 1);
            auto& cond = parts[1];
            bool isBelow = cond.size() > 2 && cond[0].text == i && (cond[1].kind == TokenKind::Lt || cond[1].kind == TokenKind::Le);
            std::string step = glued(parts[2]);
            bool isStep = step == i + "++" || step == "++" + i || step == i + "+=1" || step == i + "+<-1" || step == i + "=" + i + "+1" || step == i + "<-" + i + "+1";
            if (isBelow && isStep) {
                std::string last = (cond[1].kind == TokenKind::Lt ? "<" : "") + spell(cond, 2);
                example = "repeat (" + i + ") <- [" + first + ", ..., " + last + "]";
                fixes.push_back({"Write '" + example + "'", {{Span{word.loc, tokens[close].loc + 1}, example}}});
            }
        }
    }
    engine.printError(codes::cStyleFor, "cherimoya uses a range for a counting loop instead of a C-style 'for' as follows: " + example + " { ... }", Span{word.loc, tokens[close].loc + 1}, {}, fixes);
    cursor = close + 1;
    return skipLoop(word);
}

// skips a loop's body after an error that already said what it should be, so the body doesn't report errors of its own
inline std::unique_ptr<Stmt> Parser::skipLoop(const Token& word) {
    while (peek().kind != TokenKind::LBrace && !isBoundary(peek().kind)) advance();
    if (peek().kind == TokenKind::LBrace) {
        size_t close = findClose(cursor);
        if (tokens[close].kind == TokenKind::RBrace) cursor = close + 1;
    }
    Span span{word.loc, prevEnd()};
    return std::make_unique<ExprStmt>(std::make_unique<ErrorExpr>(span), span);
}

// parses other languages' 'break;' and 'continue;' in a loop as the yields they mean, which take no ';': -| repeat leaves it, and a yield to a for-each's binder or to the header, -| (), goes on to its next pass
inline std::unique_ptr<Stmt> Parser::parseLoopExit() {
    auto word = advance();
    auto semi = advance();
    auto& loop = loops.back();
    bool isBreak = word.text == "break";
    std::string fix = "-| " + (isBreak ? std::string("repeat") : loop.binder.empty() ? std::string("()") : std::string(loop.binder));
    std::vector<Fix> fixes{{"Write '" + fix + "'", {{Span{word.loc, tokSpan(semi).end}, fix}}}};
    if (isBreak) {
        engine.printError(codes::breakKeyword, "cherimoya uses '-|' to leave a loop instead of 'break' as follows: -| repeat", tokSpan(word), {}, fixes);
    } else if (loop.binder.empty()) {
        engine.printError(codes::continueKeyword, "cherimoya uses '-| ()' to skip to the loop's next pass instead of 'continue' as follows: -| ()", tokSpan(word), {}, fixes);
    } else {
        engine.printError(codes::continueKeyword, "cherimoya uses '-| x' to skip to the loop's next element instead of 'continue' as follows: " + fix, tokSpan(word), {}, fixes);
    }
    std::optional<Token> to;
    if (isBreak) to = Token(TokenKind::KwRepeat, "repeat", word.loc);
    if (!isBreak && !loop.binder.empty()) to = Token(TokenKind::Identifier, loop.binder, word.loc);
    auto yield = std::make_unique<YieldStmt>(nullptr, to, tokSpan(word));
    yield->isHeader = !isBreak && loop.binder.empty();
    return yield;
}
