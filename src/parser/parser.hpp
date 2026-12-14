#pragma once

#include <algorithm>
#include "lexer.hpp"
#include "ast.hpp"

// a parser reads a vector of tokens with a cursor, the index of the next token, and reports to the diagnostic engine
class Parser {
    const std::vector<Token>& tokens;
    DiagnosticEngine& engine;
    size_t cursor;
    // set while parsing the top of a statement or a comprehension clause, where <- is an assignment or a membership clause instead of a construction
    bool arrowStops;
    // the loops around what's being parsed, innermost last, each with its binder's name if it's a for-each with one, so 'continue' can be pointed at it
    struct Loop {
        bool isForEach;
        std::string_view binder;
    };
    std::vector<Loop> loops;
    // whether a >> closing another language's nested type arguments, A<B<C>>, has closed the inner one, so its second half closes the outer
    bool isHalfClosed = false;
    // how many of another language's angle brackets a type's arguments are inside
    size_t angleDepth = 0;

    // returns the token at an index, or EOF if that's past the end
    const Token& at(size_t index) {
        return tokens[std::min(index, tokens.size() - 1)];
    }

    // returns the token being pointed at by the cursor
    const Token& peek() {
        return tokens[cursor];
    }

    // returns the token n past the cursor, or EOF if that's past the end
    const Token& peekAt(size_t n) {
        return at(cursor + n);
    }

    // returns the token being pointed at by the cursor and increments the latter, never moving past EOF
    const Token& advance() {
        auto& tok = tokens[cursor];
        if (tok.kind != TokenKind::Eof) cursor++;
        return tok;
    }

    // checks whether a token closes something or ends a statement, which is where the code around a mistake picks back up, so recovery leaves it for that code to find
    bool isBoundary(TokenKind kind) {
        return kind == TokenKind::Semi || kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace || kind == TokenKind::Eof;
    }

    // consumes the token if it's what we expected, and otherwise reports it, where what names the token and where it belongs
    Token expect(Code code, TokenKind kind, std::string_view what) {
        if (peek().kind == kind) return advance();
        expected(code, what, peek());
        return isBoundary(peek().kind) ? peek() : advance();
    }

    // reports that something else belonged where tok is
    void expected(Code code, std::string_view what, const Token& tok) {
        engine.printError(code, "cherimoya expected " + std::string(what) + ", got " + describe(tok) + " instead", tokSpan(tok));
    }

    // names a token for a diagnostic: its text up to the end of its first line, or the end of the file, where a keyword says it's one, since it looks like a name that should have worked
    std::string describe(const Token& tok) {
        if (tok.kind == TokenKind::Eof) return "the end of the file";
        auto keyword = keywordTable().find(tok.text);
        std::string kind = keyword != keywordTable().end() && keyword->second != TokenKind::TypeName && keyword->second == tok.kind ? "the keyword " : "";
        return kind + "'" + std::string(tok.text.substr(0, tok.text.find('\n'))) + "'";
    }

    // names an expression for a diagnostic by its kind
    std::string describe(const Expr& e) {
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
    Span tokSpan(const Token& tok) {
        return {tok.loc, tok.loc + tok.text.length()};
    }

    // gets where the last consumed token ends
    SourceLoc prevEnd() {
        auto& tok = tokens[cursor == 0 ? 0 : cursor - 1];
        return tok.loc + tok.text.length();
    }

    // turns a precedence level from the operator table (1 tightest, 17 loosest) into a binding power, spaced by 10
    int bindingPower(int level) {
        return (18 - level) * 10;
    }

    // returns how strongly a token binds to the expression to its left
    int leftBindingPower(const Token& tok) {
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

    // how strongly another language's range, 0..n, binds to its start: looser than ||, as in Rust, and tighter than a pipe
    static constexpr int dottedPower = 35;

    // checks whether a range the way another language writes it starts here, after a value: two dots that touch, or '...'
    bool isDottedRange() {
        if (peek().kind == TokenKind::Ellipsis) return true;
        return peek().kind == TokenKind::Dot && peekAt(1).kind == TokenKind::Dot && peekAt(1).loc == peek().loc + 1;
    }

    // reads 0..n, 0..<n, 0..=n, 0...n, or 0.. as the range it means, reporting it with a fix for each way it could be meant, where 0..n stops below n in Rust and includes it in Kotlin and Haskell, so it gets both, and a range alone in brackets, [0..n], is fixed inside them
    std::unique_ptr<Expr> parseDottedRange(std::unique_ptr<Expr> first) {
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

    // the arrow after an element's name, <- or ->
    Span arrowAfter(const Token& name) {
        std::string_view text = engine.getManager().text();
        size_t at = name.loc + name.text.size();
        while (at < text.size() && text[at] == ' ') at++;
        return {at, at + 2};
    }

    // removes the name from an element that can't have one: the name, its arrow, and the space after them
    template <typename Elem>
    Fix unnaming(const Elem& e) {
        std::string_view text = engine.getManager().text();
        std::string arrow = e.isMatched ? "->" : "<-";
        size_t end = text.find(arrow, e.name->loc + e.name->text.size()) + 2;
        while (end < text.size() && text[end] == ' ') end++;
        return {"Remove '" + std::string(e.name->text) + " " + arrow + "'", {{{e.name->loc, end}, ""}}};
    }

    // checks whether two operators on the same level need parentheses, which they do when their associativities differ or either one is non-associative
    bool needsParens(const OpInfo* prev, const Token& op) {
        if (prev == nullptr || prev->level != op.op->level) return false;
        return prev->assoc != op.op->assoc || prev->assoc == Assoc::None;
    }

    // where the last operand of an operator expression starts, the y in x a y, or nothing for anything else
    std::optional<SourceLoc> lastOperandStart(const Expr& e) {
        if (e.kind == ExprKind::Binary) return static_cast<const BinaryExpr&>(e).rhs->span.start;
        if (e.kind == ExprKind::ExtraBinary) return static_cast<const ExtraBinaryExpr&>(e).rhs->span.start;
        if (e.kind == ExprKind::Pipe) return static_cast<const PipeExpr&>(e).rhs->span.start;
        return std::nullopt;
    }

    // the two ways to parenthesize x a y b z once z is parsed: around everything before b, or around y b z, where before is everything before b
    std::vector<Fix> groupings(const std::string& a, const std::string& b, Span before, std::optional<SourceLoc> lastOperand, SourceLoc end) {
        std::vector<Fix> fixes{{"Write '(x " + a + " y) " + b + " z'", {insertion(before.start, "("), insertion(before.end, ")")}}};
        if (lastOperand) fixes.push_back({"Write 'x " + a + " (y " + b + " z)'", {insertion(*lastOperand, "("), insertion(end, ")")}});
        return fixes;
    }

    // how a token changes the bracket depth: an opening bracket goes one deeper and a closing one comes back out
    int depthChange(TokenKind kind) {
        if (kind == TokenKind::LParen || kind == TokenKind::LBracket || kind == TokenKind::LBrace) return 1;
        if (kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace) return -1;
        return 0;
    }

    // finds the token that closes the bracket at index open, or EOF if it's never closed
    size_t findClose(size_t open) {
        int depth = 0;
        for (size_t i = open; i < tokens.size(); i++) {
            if (tokens[i].kind == TokenKind::Eof) return i;
            depth += depthChange(tokens[i].kind);
            if (depth == 0) return i;
        }
        return tokens.size() - 1;
    }

    // checks for a token of a kind between open and close that isn't nested inside another bracket
    bool hasTopLevel(size_t open, size_t close, TokenKind kind) {
        int depth = 0;
        for (size_t i = open + 1; i < close; i++) {
            depth += depthChange(tokens[i].kind);
            if (depth == 0 && tokens[i].kind == kind) return true;
        }
        return false;
    }


    // parses with arrowStops set one way, then puts it back, for the places that decide whether <- ends an expression
    template <typename F>
    auto withArrowStops(bool stops, F parse) {
        bool saved = arrowStops;
        arrowStops = stops;
        auto result = parse();
        arrowStops = saved;
        return result;
    }

    // parses an expression inside brackets or parentheses, where the outside's comprehension state doesn't apply
    std::unique_ptr<Expr> parseNested() {
        return withArrowStops(false, [&] { return parseExpr(0); });
    }

    // parses one argument, which a name and <- in front of it name: the b <- 2 in f(b <- 2)
    Elem parseArg() {
        std::optional<Token> name = std::nullopt;
        if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::LArrow) {
            name = advance();
            advance();
        }
        return {name, parseNested()};
    }

    // parses a parenthesized argument list, a call's or an attribute's
    std::vector<Elem> parseArgList() {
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

    // scans to the matching ) and decides from what's inside and what follows whether this is a fold, a grouping, or an error
    std::unique_ptr<Expr> parseParen(const Token& open) {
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
    std::unique_ptr<Expr> parseFold(const Token& open, size_t close) {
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

    // one element of a pack before it's known whether the pack is a range: a value, a name, an exclusivity marker, or ...
    struct RawElem {
        std::optional<Token> name;
        std::unique_ptr<Expr> value;
        std::optional<Token> marker;
        bool hasEllipsis;
        Span span;
        bool isMatched = false;
    };

    // parses one pack element, catching the arrows that don't belong in a pack
    RawElem parseElem() {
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
    std::vector<ComprClause> parseClauses() {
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
    std::unique_ptr<Expr> parsePack(const Token& open) {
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

    // checks whether a token can start a type
    bool startsType(const Token& tok) {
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
    GenericArg parseGenericArg() {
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
    std::unique_ptr<Type> parseNamedType() {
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
    std::unique_ptr<Type> parseRefinement(std::unique_ptr<Type> inner) {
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

    // parses name :: type <- default up to the closing ), where a missing type is left to inference and the default is optional
    std::vector<Param> parseParamList() {
        std::vector<Param> params = {};
        while (peek().kind != TokenKind::RParen && peek().kind != TokenKind::Eof) {
            auto name = expect(codes::parameterList, TokenKind::Identifier, "a parameter name in '(name :: Type)'");
            std::unique_ptr<Type> type = nullptr;
            if (peek().kind == TokenKind::ColonColon) {
                advance();
                type = parseType();
            }
            std::unique_ptr<Expr> fallback = nullptr;
            if (peek().kind == TokenKind::LArrow) {
                advance();
                fallback = parseNested();
            }
            params.push_back(Param{name, std::move(type), std::move(fallback)});
            if (peek().kind != TokenKind::Comma) break;
            advance();
        }
        expect(codes::parameterList, TokenKind::RParen, "')' after the parameters in '(name :: Type, name :: Type)'");
        return params;
    }

    // parses (params) -> (outputs) { body } after the (, with outputs optional and captures already parsed
    std::unique_ptr<Expr> parseClosure(SourceLoc start, std::vector<std::unique_ptr<Expr>> captures) {
        auto params = parseParamList();
        expect(codes::closureShape, TokenKind::RArrow, "'->' after the closure's parameters in '(params) -> (outputs) { body }'");
        std::optional<std::vector<Param>> outputs = std::nullopt;
        if (peek().kind == TokenKind::LParen) {
            advance();
            outputs = parseParamList();
        }
        auto body = parseBlock(std::nullopt);
        return std::make_unique<ClosureExpr>(std::move(captures), std::move(params), std::move(outputs), std::move(body), Span{start, prevEnd()});
    }

    // reinterprets an expression as a pattern, since every pattern is written like an expression
    std::unique_ptr<Pattern> toPattern(std::unique_ptr<Expr> e) {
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

    // parses -| and its optional target after an optional value: an identifier, repeat, or match
    std::unique_ptr<Stmt> parseYield(std::unique_ptr<Expr> value) {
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

    // expects the ; that ends a statement, without consuming something else in its place or piling onto an earlier error
    void expectSemi(const Expr* expr) {
        if (peek().kind == TokenKind::Semi) {
            advance();
            return;
        }
        if (expr != nullptr && expr->kind == ExprKind::Error) return;
        expected(codes::statementEnd, "';' after the statement", peek());
    }

    // checks if an expression can be assigned to: names, fields, indexes, dereferences, and _
    bool isPlace(const Expr& e) {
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

    // a scope at the start of a statement takes no ; and yields its value if -| follows it
    std::unique_ptr<Stmt> scopeStmt(std::unique_ptr<Expr> scope) {
        if (peek().kind == TokenKind::Yield) return parseYield(std::move(scope));
        auto span = scope->span;
        return std::make_unique<ExprStmt>(std::move(scope), span);
    }

    // parses let pattern :: type <- init; or a function, which starts let ( or let [generics] (
    std::unique_ptr<Stmt> parseLet() {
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
        if (peek().kind == TokenKind::LArrow) {
            advance();
            init = parseNested();
        } else {
            std::vector<Fix> fixes;
            if (peek().kind == TokenKind::Semi) fixes.push_back({"Leave it uninitialized with '<- _'", {insertion(peek().loc, " <- _")}});
            engine.printError(codes::bindingInitializer, "cherimoya requires a binding to have an initializer, please write '<- _' to leave it uninitialized", tokSpan(peek()), {}, std::move(fixes));
            init = std::make_unique<ErrorExpr>(tokSpan(peek()));
        }
        expectSemi(init.get());
        return std::make_unique<LetStmt>(std::move(pattern), std::move(type), std::move(init), Span{start.loc, prevEnd()});
    }

    // parses wit {predicate}; or wit {T :: Protocol};
    std::unique_ptr<Stmt> parseWit() {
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
    std::unique_ptr<Stmt> parseAssert() {
        auto start = advance();
        expect(codes::assertShape, TokenKind::LParen, "'(' after 'assert' in 'assert (condition);'");
        auto cond = parseNested();
        expect(codes::assertShape, TokenKind::RParen, "')' after the condition in 'assert (condition);'");
        expectSemi(nullptr);
        return std::make_unique<AssertStmt>(std::move(cond), Span{start.loc, prevEnd()});
    }

    // takes the explicit name that goes right after a scope keyword, if the token after it is one of the given kinds
    std::optional<Token> parseScopeName(TokenKind a, TokenKind b) {
        if (peek().kind == TokenKind::Identifier && (peekAt(1).kind == a || peekAt(1).kind == b)) return advance();
        return std::nullopt;
    }

    // parses match name (equality, subject) { arms }, where a subjectless match's arms are (condition) or _, deep by default
    std::unique_ptr<Expr> parseMatch(const Token& start) {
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
    std::unique_ptr<Expr> parseRepeat(const Token& start) {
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
    std::unique_ptr<BlockExpr> parseLoopBody(const Pattern* binder) {
        std::string_view name = binder && binder->kind == PatternKind::Binder ? static_cast<const BinderPattern*>(binder)->name.text : "";
        loops.push_back({binder != nullptr, name});
        auto body = parseBlock(std::nullopt);
        loops.pop_back();
        return body;
    }

    // checks for other languages' 'x in xs', 'x of xs', or 'x : xs' just inside a loop's header
    bool isLoopIn() {
        auto word = peekAt(1);
        bool isWord = word.kind == TokenKind::Identifier && (word.text == "in" || word.text == "of");
        return peek().kind == TokenKind::Identifier && (isWord || word.kind == TokenKind::Colon);
    }

    // parses 'x in xs)' after a loop header's '(' as the for-each it means, pointing at '<-'
    std::pair<std::unique_ptr<Pattern>, std::unique_ptr<Expr>> parseLoopIn(const Token& open) {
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
    bool isColonSlice(size_t open) {
        size_t close = findClose(open);
        bool isStep = at(open + 1).kind == TokenKind::ColonColon || at(close - 1).kind == TokenKind::ColonColon;
        return isStep || hasTopLevel(open, close, TokenKind::Colon);
    }

    // parses xs[a:b] as the slice it means, xs[a, ..., <b], where one with a step, xs[a:b:s], is strided, which waits, so it's only reported
    std::unique_ptr<Expr> parseColonSlice(std::unique_ptr<Expr> object, const Token& open) {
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
    std::unique_ptr<Stmt> parseWhile() {
        auto word = advance();
        engine.printError(codes::whileLoop, "cherimoya uses 'repeat (condition)' for a while loop instead of 'while' as follows: repeat (i < n) { ... }", tokSpan(word), {}, {{"Write 'repeat'", {{tokSpan(word), "repeat"}}}});
        return scopeStmt(parseRepeat(word));
    }

    // parses other languages' 'for x in xs { }', with or without parentheses and with 'in', 'of', or ':', as the for-each it means, and a C-style 'for (i = 0; i < n; i++)' as a counting loop over a range
    std::unique_ptr<Stmt> parseFor() {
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
    std::unique_ptr<Stmt> parseCStyleFor(const Token& word, size_t close) {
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
    std::unique_ptr<Stmt> skipLoop(const Token& word) {
        while (peek().kind != TokenKind::LBrace && !isBoundary(peek().kind)) advance();
        if (peek().kind == TokenKind::LBrace) {
            size_t close = findClose(cursor);
            if (tokens[close].kind == TokenKind::RBrace) cursor = close + 1;
        }
        Span span{word.loc, prevEnd()};
        return std::make_unique<ExprStmt>(std::make_unique<ErrorExpr>(span), span);
    }

    // parses other languages' 'break;' and 'continue;' in a loop as the yields they mean, which take no ';': -| repeat leaves it, and a yield to a for-each's binder or to the header, -| (), goes on to its next pass
    std::unique_ptr<Stmt> parseLoopExit() {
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

    // parses chunk name { body }
    std::unique_ptr<Expr> parseChunk(const Token& start) {
        auto name = parseScopeName(TokenKind::LBrace, TokenKind::LBrace);
        auto body = parseBlock(std::nullopt);
        return std::make_unique<ChunkExpr>(name, std::move(body), Span{start.loc, prevEnd()});
    }

    // parses [name :: bound & bound <- fallback, ...] after a function's let or a type's name
    std::vector<GenericParam> parseGenericParams() {
        std::vector<GenericParam> params;
        expect(codes::genericParameters, TokenKind::LBracket, "'[' to start the generic parameters in '[T :: Bound <- Fallback]'");
        while (peek().kind != TokenKind::RBracket && peek().kind != TokenKind::Eof) {
            auto name = expect(codes::genericParameters, TokenKind::Identifier, "a generic parameter name in '[T :: Bound <- Fallback]'");
            std::vector<std::unique_ptr<Type>> bounds;
            if (peek().kind == TokenKind::ColonColon) {
                advance();
                bounds.push_back(parseType(false));
                while (peek().kind == TokenKind::Amp) {
                    advance();
                    bounds.push_back(parseType(false));
                }
            }
            std::optional<GenericArg> fallback = std::nullopt;
            if (peek().kind == TokenKind::LArrow) {
                advance();
                fallback = parseGenericArg();
            }
            params.push_back(GenericParam{name, std::move(bounds), std::move(fallback)});
            if (peek().kind != TokenKind::Comma) break;
            advance();
        }
        expect(codes::genericParameters, TokenKind::RBracket, "']' after the generic parameters in '[T :: Bound <- Fallback]'");
        return params;
    }

    // checks whether a token can name a function: an identifier or an overloadable operator, built-in or extra
    bool isFnName(const Token& tok) {
        return tok.kind == TokenKind::Identifier || (tok.op != nullptr && tok.op->isOverloadable);
    }

    // parses everything after let in [generics] (inputs) -> name -> (outputs) wit {obligations} body, where a member has no body, an extern ends with ;, and anything else has a block
    std::unique_ptr<FnDecl> parseFnDecl(const Token& start, bool member) {
        size_t first = cursor;
        std::vector<GenericParam> generics;
        if (peek().kind == TokenKind::LBracket) generics = parseGenericParams();
        expect(codes::signatureShape, TokenKind::LParen, "'(' before the inputs in 'let (inputs) -> name -> (outputs) { body }'");
        auto inputs = parseParamList();
        expect(codes::signatureShape, TokenKind::RArrow, "'->' after the inputs in 'let (inputs) -> name -> (outputs) { body }'");
        // a token that isn't a name stands in for one, unless it's the -> after a name that's missing
        auto name = peek();
        if (!isFnName(name)) expected(codes::signatureShape, "a function name (an identifier or an overloadable operator) in 'let (inputs) -> name -> (outputs) { body }'", name);
        if (name.kind != TokenKind::RArrow) advance();
        expect(codes::signatureShape, TokenKind::RArrow, "'->' after the function's name in 'let (inputs) -> name -> (outputs) { body }'");
        expect(codes::signatureShape, TokenKind::LParen, "'(' before the outputs in 'let (inputs) -> name -> (outputs) { body }'");
        auto outputs = parseParamList();
        std::unique_ptr<Expr> obligations = nullptr;
        if (peek().kind == TokenKind::KwWit) {
            advance();
            expect(codes::signatureShape, TokenKind::LBrace, "'{' after 'wit' in 'wit {obligations}'");
            obligations = parseNested();
            expect(codes::signatureShape, TokenKind::RBrace, "'}' after the obligations in 'wit {obligations}'");
        }
        std::unique_ptr<BlockExpr> body = nullptr;
        if (!member) {
            if (peek().kind == TokenKind::Semi) {
                advance();
            } else {
                body = parseBlock(std::nullopt);
            }
        }
        auto fn = std::make_unique<FnDecl>(std::move(generics), std::move(inputs), name, std::move(outputs), std::move(obligations), std::move(body), Span{start.loc, prevEnd()});
        fn->tokens = &tokens;
        fn->first = first;
        return fn;
    }

    // parses one alternative of a sum: a name, with an optional payload of types, Rect[f64, f64], or of named values, Rect[w :: f64, h :: f64]
    Variant parseVariant() {
        if (peek().kind != TokenKind::Identifier) {
            auto wrong = peek();
            engine.printError(codes::sumVariant, "cherimoya requires each variant of a sum to be a name with an optional payload, please write 'Name', 'Name[T, U]', or 'Name[a :: T, b :: U]'", tokSpan(wrong));
            // skips to the next variant or the end of the definition
            while (peek().kind != TokenKind::Bar && peek().kind != TokenKind::Semi && peek().kind != TokenKind::Eof && peek().kind != TokenKind::RBrace) {
                if (peek().kind == TokenKind::LBracket || peek().kind == TokenKind::LParen) cursor = findClose(cursor);
                advance();
            }
            return Variant{Token(TokenKind::Error, "", wrong.loc), {}, {}};
        }
        Variant variant{advance(), {}, {}};
        if (peek().kind != TokenKind::LBracket) return variant;
        advance();
        while (peek().kind != TokenKind::RBracket && peek().kind != TokenKind::Eof) {
            // a payload value has a name when one comes before its type, w :: f64
            std::optional<Token> name = std::nullopt;
            if (peek().kind == TokenKind::Identifier && peekAt(1).kind == TokenKind::ColonColon) {
                name = advance();
                advance();
            }
            variant.names.push_back(name);
            variant.payload.push_back(parseType());
            if (peek().kind != TokenKind::Comma) break;
            advance();
        }
        expect(codes::sumVariant, TokenKind::RBracket, "']' after the variant's payload in 'Name[T, U]'");
        return variant;
    }

    // checks whether a type definition's right side has a | outside any brackets before it ends, which makes it a sum or an enum
    bool isSumAhead() {
        int depth = 0;
        for (size_t i = cursor; i < tokens.size(); i++) {
            auto kind = tokens[i].kind;
            if (kind == TokenKind::Eof || (depth == 0 && kind == TokenKind::Semi)) return false;
            depth += depthChange(kind);
            if (depth < 0) return false;
            if (depth == 0 && kind == TokenKind::Bar) return true;
        }
        return false;
    }

    // parses type name[generics] <- rhs; and decides the form from the right side
    std::unique_ptr<Decl> parseTypeDecl() {
        auto start = advance();
        auto name = expect(codes::typeDefinition, TokenKind::Identifier, "the type's name in 'type Name <- definition;'");
        std::vector<GenericParam> generics;
        if (peek().kind == TokenKind::LBracket) generics = parseGenericParams();
        expect(codes::typeDefinition, TokenKind::LArrow, "'<-' after the type's name in 'type Name <- definition;'");
        auto form = TypeForm::Newtype;
        std::unique_ptr<Type> rhs = nullptr;
        std::vector<Variant> variants;
        std::vector<std::unique_ptr<FnDecl>> members;
        // a protocol: a pack of signatures, recognized by the leading let
        if (peek().kind == TokenKind::LBracket && peekAt(1).kind == TokenKind::KwLet) {
            form = TypeForm::Protocol;
            advance();
            while (peek().kind == TokenKind::KwLet) {
                auto let = advance();
                members.push_back(parseFnDecl(let, true));
                if (peek().kind != TokenKind::Comma) break;
                advance();
            }
            expect(codes::protocolShape, TokenKind::RBracket, "']' after the protocol's signatures in 'type Name <- [let ..., let ...];'");
        } else if (isSumAhead()) {
            // a sum or an enum: more than one alternative
            variants.push_back(parseVariant());
            while (peek().kind == TokenKind::Bar) {
                advance();
                variants.push_back(parseVariant());
            }
            bool payloads = std::any_of(variants.begin(), variants.end(), [](const Variant& v) { return !v.payload.empty(); });
            form = payloads ? TypeForm::Sum : TypeForm::Enum;
        } else {
            rhs = parseType();
            if (rhs->kind == TypeKind::Record) {
                form = TypeForm::Product;
            } else if (rhs->kind == TypeKind::Refined) {
                bool record = static_cast<RefinedType&>(*rhs).inner->kind == TypeKind::Record;
                form = record ? TypeForm::Product : TypeForm::Refinement;
            }
        }
        expectSemi(nullptr);
        return std::make_unique<TypeDecl>(name, std::move(generics), form, std::move(rhs), std::move(variants), std::move(members), Span{start.loc, prevEnd()});
    }

    // parses [name, name[field, field], ...] for export and import lists
    std::vector<ModuleItem> parseModuleItems() {
        std::vector<ModuleItem> items;
        expect(codes::moduleItems, TokenKind::LBracket, "'[' before the items in 'export [items];' or 'import [items] <- module;'");
        while (peek().kind != TokenKind::RBracket && peek().kind != TokenKind::Eof) {
            auto name = advance();
            if (!isFnName(name) && name.kind != TokenKind::TypeName) expected(codes::moduleItems, "a name to export or import", name);
            std::vector<Token> fields;
            if (peek().kind == TokenKind::LBracket) {
                advance();
                while (peek().kind == TokenKind::Identifier) {
                    fields.push_back(advance());
                    if (peek().kind != TokenKind::Comma) break;
                    advance();
                }
                expect(codes::moduleItems, TokenKind::RBracket, "']' after the fields in 'Name[field, field]'");
            }
            items.push_back(ModuleItem{name, std::move(fields)});
            if (peek().kind != TokenKind::Comma) break;
            advance();
        }
        expect(codes::moduleItems, TokenKind::RBracket, "']' after the items in '[Name, Name[field]]'");
        return items;
    }

    // parses export [items];
    std::unique_ptr<Decl> parseExport() {
        auto start = advance();
        auto items = parseModuleItems();
        expectSemi(nullptr);
        return std::make_unique<ExportDecl>(std::move(items), Span{start.loc, prevEnd()});
    }

    // parses import [items] <- dotted.path;
    std::unique_ptr<Decl> parseImport() {
        auto start = advance();
        auto items = parseModuleItems();
        expect(codes::importPath, TokenKind::LArrow, "'<-' before the module in 'import [items] <- module.path;'");
        std::vector<Token> path{expect(codes::importPath, TokenKind::Identifier, "a module name in 'import [items] <- module.path;'")};
        while (peek().kind == TokenKind::Dot) {
            advance();
            path.push_back(expect(codes::importPath, TokenKind::Identifier, "a module name after '.' in 'module.path'"));
        }
        expectSemi(nullptr);
        return std::make_unique<ImportDecl>(std::move(items), std::move(path), Span{start.loc, prevEnd()});
    }

    // wraps a declaration so it can sit wherever a statement can
    std::unique_ptr<Stmt> declStmt(std::unique_ptr<Decl> decl) {
        auto span = decl->span;
        return std::make_unique<DeclStmt>(std::move(decl), span);
    }

    // parses @name(args) and the statement it applies to, or ; when it applies to the whole file
    std::unique_ptr<Stmt> parseAttr() {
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

public:
    Parser(const std::vector<Token>& t, DiagnosticEngine& e) : tokens(t), engine(e), cursor(0), arrowStops(false) {}

    // checks if we've reached the EOF token
    bool atEnd() {
        return tokens[cursor].kind == TokenKind::Eof;
    }

    // the entry point for the parser, a program is a series of statements, most of them declarations
    std::vector<std::unique_ptr<Stmt>> parseProgram() {
        return parseStmts(TokenKind::Eof);
    }

    // parses a function again from its own tokens, which gives a generic's copy a tree of its own with the same spans
    std::unique_ptr<FnDecl> reparse(const FnDecl& fn) {
        cursor = fn.first;
        return parseFnDecl(tokens[fn.first - 1], false);
    }

    // parses a type: modes and qualifiers in front, then a handle, a tuple or record, or a named type, then an optional refinement, where refinable is off for types in value position, since a { can't follow there
    std::unique_ptr<Type> parseType(bool refinable = true) {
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

    // parses a pattern, written like an expression and then reinterpreted, where a top-level <- ends it
    std::unique_ptr<Pattern> parsePattern(bool isArm = false) {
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

    // parses statements up to end or the end of the file, where a stray closing bracket, which recovery leaves in place, is skipped once it's been reported
    std::vector<std::unique_ptr<Stmt>> parseStmts(TokenKind end) {
        std::vector<std::unique_ptr<Stmt>> stmts;
        while (peek().kind != end && !atEnd()) {
            size_t before = cursor;
            stmts.push_back(parseStmt());
            if (cursor == before) advance();
        }
        return stmts;
    }

    // parses the sequence of statements in between {}
    std::unique_ptr<BlockExpr> parseBlock(std::optional<Token> name) {
        auto start = name ? name->loc : peek().loc;
        expect(codes::blockShape, TokenKind::LBrace, "'{' to start a block in '{ statements }'");
        auto stmts = parseStmts(TokenKind::RBrace);
        expect(codes::blockShape, TokenKind::RBrace, "'}' after the statements in '{ statements }'");
        return std::make_unique<BlockExpr>(name, std::move(stmts), Span{start, prevEnd()});
    }

    // wrapper function to parse any kind of statement, where an expression comes first and decides between assignment, yield, and expression statement
    std::unique_ptr<Stmt> parseStmt() {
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
        // an assignment or a compound assignment
        if (peek().kind == TokenKind::LArrow || peek().kind == TokenKind::CompoundAssign) {
            auto arrow = advance();
            std::optional<Token> op = std::nullopt;
            if (arrow.kind == TokenKind::CompoundAssign) op = arrow;
            if (!isPlace(*expr)) engine.printError(codes::assignmentPlace, "cherimoya requires the left side of an assignment to be a place, please assign to a name, field, index, dereference, or _", expr->span);
            auto value = parseNested();
            // a name given a pack and then yielded meant the construction, None <- [e] -|, which only parentheses keep from being an assignment
            if (!op && peek().kind == TokenKind::Yield && expr->kind == ExprKind::Identifier && value->kind == ExprKind::Pack) {
                std::string written = std::string(engine.getManager().text().substr(start, value->span.end - start));
                engine.printError(codes::constructionYield, "cherimoya requires a yielded construction to be in parentheses, please write '(" + written + ") -|', since a name and '<-' at the start of a statement assign to it", Span{start, value->span.end}, {},
                    {{"Put it in parentheses", {{Span{start, start}, "("}, {Span{value->span.end, value->span.end}, ")"}}}});
                auto made = std::make_unique<ConstructExpr>(std::move(expr), std::move(value), Span{start, prevEnd()});
                return parseYield(std::move(made));
            }
            expectSemi(value.get());
            return std::make_unique<AssignStmt>(std::move(expr), op, std::move(value), Span{start, prevEnd()});
        }
        // a yield with a value
        if (peek().kind == TokenKind::Yield) return parseYield(std::move(expr));
        // an expression statement
        expectSemi(expr.get());
        return std::make_unique<ExprStmt>(std::move(expr), Span{start, prevEnd()});
    }

    // repeatedly consumes tokens, recursing with higher and higher rbp until the next token doesn't have a strong enough lbp, at which point the highest level returns and its caller picks up where it left off, where parent is the operator whose right side this is, so the mixing and pipe rules can see across the recursion
    std::unique_ptr<Expr> parseExpr(int rbp = 0, const OpInfo* parent = nullptr, SourceLoc parentStart = 0) {
        auto tok = advance();
        std::unique_ptr<Expr> left;

        // the token that starts an expression, its null denotation
        switch (tok.kind) {
            // a malformed token, which the lexer already reported
            case TokenKind::Error:
                left = std::make_unique<ErrorExpr>(tokSpan(tok));
                break;
            case TokenKind::IntLiteral:
                left = std::make_unique<IntLiteralExpr>(tok.text, tokSpan(tok));
                break;
            case TokenKind::FloatLiteral:
                left = std::make_unique<FloatLiteralExpr>(tok.text, tokSpan(tok));
                break;
            case TokenKind::KwTrue:
                left = std::make_unique<BoolLiteralExpr>(true, tokSpan(tok));
                break;
            case TokenKind::KwFalse:
                left = std::make_unique<BoolLiteralExpr>(false, tokSpan(tok));
                break;
            case TokenKind::KwNan: {
                auto nan = std::make_unique<FloatLiteralExpr>(tok.text, tokSpan(tok));
                nan->isNan = true;
                left = std::move(nan);
                break;
            }
            case TokenKind::KwIndet: {
                auto indet = std::make_unique<BoolLiteralExpr>(false, tokSpan(tok));
                indet->isIndet = true;
                left = std::move(indet);
                break;
            }
            case TokenKind::StringLiteral:
                left = std::make_unique<StringLiteralExpr>(tok.text, tokSpan(tok));
                break;
            case TokenKind::CharLiteral:
                left = std::make_unique<CharLiteralExpr>(tok.text, tokSpan(tok));
                break;

            // a name, where if ( gets pointed at match since there is no if
            case TokenKind::Identifier:
                if (tok.text == "if" && peek().kind == TokenKind::LParen) {
                    engine.printError(codes::noIf, "cherimoya uses 'match' for conditional flow instead of 'if' as follows: match { (condition) -> { ... } _ -> { ... } }", tokSpan(tok));
                    // skips the condition and the block after it so they don't report errors of their own
                    size_t close = findClose(cursor);
                    if (tokens[close].kind == TokenKind::RParen) cursor = close + 1;
                    if (peek().kind == TokenKind::LBrace) {
                        close = findClose(cursor);
                        if (tokens[close].kind == TokenKind::RBrace) cursor = close + 1;
                    }
                    left = std::make_unique<ErrorExpr>(Span{tok.loc, prevEnd()});
                    break;
                }
                left = std::make_unique<IdentifierExpr>(tok.text, tokSpan(tok));
                break;

            // the place intrinsics are keywords, but they're called like functions, so they become the callee's name
            case TokenKind::KwTake:
            case TokenKind::KwSwap:
            case TokenKind::KwReplace:
                left = std::make_unique<IdentifierExpr>(tok.text, tokSpan(tok));
                break;

            case TokenKind::Underscore:
                left = std::make_unique<WildcardExpr>(tokSpan(tok));
                break;

            // a method with no object, which is what a pipe gives one: the .len in xs |> .len
            case TokenKind::Dot: {
                auto name = expect(codes::pipedMethod, TokenKind::Identifier, "a method name after '.' in 'x |> .method'");
                // a name that isn't one is already reported, so sema doesn't look it up as a method too
                if (name.kind != TokenKind::Identifier) left = std::make_unique<ErrorExpr>(Span{tok.loc, tokSpan(name).end});
                else left = std::make_unique<MemberExpr>(nullptr, name.text, Span{tok.loc, tokSpan(name).end});
                break;
            }

            // a closure, fold, grouping, or annotation
            case TokenKind::LParen:
                left = parseParen(tok);
                break;

            // a pack, range, or comprehension
            case TokenKind::LBracket:
                left = parsePack(tok);
                break;

            // a type in value position, which gets called to convert or allocate: i32(x), arr[mut T](n), ptr[T](v)
            case TokenKind::TypeName:
            case TokenKind::KwArr:
            case TokenKind::KwPtr:
            case TokenKind::KwPeek:
            case TokenKind::KwMut:
            case TokenKind::KwUnscoped:
            case TokenKind::KwScoped: {
                cursor--;
                auto type = parseType(false);
                auto span = type->span;
                left = std::make_unique<TypeExprExpr>(std::move(type), span);
                break;
            }

            // scopes
            case TokenKind::LBrace:
                cursor--;
                left = parseBlock(std::nullopt);
                break;
            case TokenKind::KwMatch:
                left = parseMatch(tok);
                break;
            case TokenKind::KwRepeat:
                left = parseRepeat(tok);
                break;
            case TokenKind::KwChunk:
                left = parseChunk(tok);
                break;

            // an entry value, at the same level as the prefix operators, level 3
            case TokenKind::KwOld: {
                auto operand = parseExpr(bindingPower(3));
                auto span = Span{tok.loc, operand->span.end};
                left = std::make_unique<OldExpr>(std::move(operand), span);
                break;
            }

            // a place's address, at the prefix operators' level too, so addr xs = addr ys compares two addresses
            case TokenKind::KwAddr: {
                auto operand = parseExpr(bindingPower(3));
                auto span = Span{tok.loc, operand->span.end};
                left = std::make_unique<AddrExpr>(std::move(operand), span);
                break;
            }

            default:
                // a prefix operator reads its level from the table, which is level 3
                if (tok.op != nullptr && tok.op->prefixLevel > 0) {
                    auto operand = parseExpr(bindingPower(tok.op->prefixLevel));
                    auto span = Span{tok.loc, operand->span.end};
                    left = std::make_unique<UnaryExpr>(tok, std::move(operand), span);
                    break;
                }
                expected(codes::expressionExpected, "an expression", tok);
                left = std::make_unique<ErrorExpr>(tokSpan(tok));
                // a closing bracket or semicolon is left for the code around this to find
                if (isBoundary(tok.kind) && tok.kind != TokenKind::Eof) cursor--;
                break;
        }

        // the loop over infix operators, their left denotations, where prev is the last binary operator at this depth and pipe is the last pipe
        const OpInfo* prev = parent;
        const OpInfo* pipe = parent != nullptr && parent->category == OpCategory::Pipe ? parent : nullptr;
        while (true) {
            auto op = peek();
            bool isDotted = isDottedRange();
            auto lbp = isDotted ? dottedPower : leftBindingPower(op);
            if (lbp <= rbp) break;
            if (isDotted) {
                left = parseDottedRange(std::move(left));
                continue;
            }
            advance();
            auto start = left->span.start;

            switch (op.kind) {
                // a call, or a capture closure when a pack is followed by (params) ->
                case TokenKind::LParen: {
                    size_t close = findClose(cursor - 1);
                    bool arrow = tokens[close].kind == TokenKind::RParen && at(close + 1).kind == TokenKind::RArrow;
                    if (left->kind == ExprKind::Pack && arrow) {
                        std::vector<std::unique_ptr<Expr>> captures;
                        for (auto& e : static_cast<PackExpr&>(*left).elems) {
                            if (e.name) engine.printError(codes::captureUnnamed, "cherimoya requires captures to be unnamed, please remove '" + std::string(e.name->text) + (e.isMatched ? " ->'" : " <-'"), tokSpan(*e.name), {}, {unnaming(e)});
                            captures.push_back(std::move(e.value));
                        }
                        left = parseClosure(start, std::move(captures));
                        break;
                    }
                    auto args = parseArgList();
                    left = std::make_unique<CallExpr>(std::move(left), std::move(args), Span{start, prevEnd()});
                    break;
                }

                // an index, slice, dereference, or generic arguments
                case TokenKind::LBracket: {
                    if (isColonSlice(cursor - 1)) {
                        left = parseColonSlice(std::move(left), op);
                        break;
                    }
                    auto contents = parsePack(op);
                    std::vector<std::unique_ptr<Expr>> args;
                    std::vector<std::optional<Token>> names;
                    bool hasRest = false;
                    if (contents->kind == ExprKind::Pack) {
                        auto& pack = static_cast<PackExpr&>(*contents);
                        hasRest = pack.hasRest;
                        for (auto& e : pack.elems) {
                            // a name matched with -> is a variant pattern's field, which is only wrong once sema sees it isn't one
                            if (e.name && !e.isMatched) engine.printError(codes::indexUnnamed, "cherimoya requires index arguments to be unnamed, please remove '" + std::string(e.name->text) + " <-'", tokSpan(*e.name), {}, {unnaming(e)});
                            names.push_back(e.isMatched ? e.name : std::nullopt);
                            args.push_back(std::move(e.value));
                        }
                    } else {
                        args.push_back(std::move(contents));
                    }
                    auto index = std::make_unique<IndexExpr>(std::move(left), std::move(args), Span{start, prevEnd()});
                    if (std::any_of(names.begin(), names.end(), [](const std::optional<Token>& name) { return name.has_value(); })) index->names = std::move(names);
                    index->hasRest = hasRest;
                    left = std::move(index);
                    break;
                }

                case TokenKind::Dot: {
                    auto name = expect(codes::fieldAccess, TokenKind::Identifier, "a field name after '.' in 'value.field'");
                    // a name that isn't one is already reported, so sema doesn't look the field up too
                    if (name.kind != TokenKind::Identifier) {
                        left = std::make_unique<ErrorExpr>(Span{start, tokSpan(name).end});
                    } else if (peek().kind == TokenKind::LParen) {
                        left = std::make_unique<MemberExpr>(std::move(left), name.text, Span{start, tokSpan(name).end});
                    } else {
                        // a name that isn't called is a field, read like an index
                        auto field = std::make_unique<IndexExpr>(std::move(left), std::vector<std::unique_ptr<Expr>>{}, Span{start, tokSpan(name).end});
                        field->field = name;
                        left = std::move(field);
                    }
                    break;
                }

                // construction, which always builds from a pack
                case TokenKind::LArrow: {
                    std::unique_ptr<Expr> pack;
                    if (peek().kind == TokenKind::LBracket) {
                        auto bracket = advance();
                        pack = parsePack(bracket);
                    } else {
                        engine.printError(codes::constructionPack, "cherimoya requires construction to build from a pack, please write 'T <- [...]'", tokSpan(op));
                        pack = parseExpr(bindingPower(1));
                    }
                    left = std::make_unique<ConstructExpr>(std::move(left), std::move(pack), Span{start, prevEnd()});
                    break;
                }

                // a binary operator, reading its level and associativity from the table
                default: {
                    // a mix that needs parentheses is reported once the right side is parsed, so its fixes know where that side ends, where the mix is with the last operator at this depth, or with the parent whose right side this is, since a tighter operator in between, the + in a $ b + c >>= d, takes the parent's place as the last one, and then the left side runs from the parent's and the last operand is everything at this depth
                    bool isParentMixed = !needsParens(prev, op) && needsParens(parent, op);
                    const OpInfo* mixed = needsParens(prev, op) ? prev : isParentMixed ? parent : nullptr;
                    Span before = isParentMixed ? Span{parentStart, left->span.end} : left->span;
                    auto lastOperand = isParentMixed ? std::optional<SourceLoc>(left->span.start) : lastOperandStart(*left);
                    auto reportMixed = [&]() {
                        if (!mixed) return;
                        std::string a = mixed->spelling, b(op.text);
                        engine.printError(codes::operatorMixing, "cherimoya requires parentheses to mix '" + a + "' and '" + b + "', please write '(x " + a + " y) " + b + " z' or 'x " + a + " (y " + b + " z)'",
                            tokSpan(op), {}, groupings(a, b, before, lastOperand, prevEnd()));
                    };
                    prev = op.op;
                    int nextBP = op.op->assoc == Assoc::Right ? lbp - 1 : lbp;

                    // pipes, which can't be mixed at the same depth
                    if (op.op->category == OpCategory::Pipe) {
                        const OpInfo* other = pipe != nullptr && pipe->kind != op.kind ? pipe : nullptr;
                        pipe = op.op;
                        auto rhs = parseExpr(nextBP, op.op, start);
                        left = std::make_unique<PipeExpr>(op, std::move(left), std::move(rhs), Span{start, prevEnd()});
                        if (other) {
                            engine.printError(codes::pipeMixing, "cherimoya requires parentheses to mix '|>' and '<|', please write '(x |> f) <| y' or 'x |> (f <| y)'",
                                tokSpan(op), {}, groupings(other->spelling, std::string(op.text), before, lastOperand, prevEnd()));
                        }
                        reportMixed();
                        break;
                    }

                    // chained comparisons collect every built-in comparison at this depth into one node
                    if (op.op->assoc == Assoc::Chain) {
                        std::vector<std::unique_ptr<Expr>> operands;
                        std::vector<Token> ops{op};
                        operands.push_back(std::move(left));
                        operands.push_back(parseExpr(nextBP, op.op, start));
                        while (peek().op != nullptr && peek().op->assoc == Assoc::Chain) {
                            ops.push_back(advance());
                            operands.push_back(parseExpr(nextBP, op.op, start));
                        }
                        left = std::make_unique<ChainExpr>(std::move(operands), std::move(ops), Span{start, prevEnd()});
                        reportMixed();
                        break;
                    }

                    auto rhs = parseExpr(nextBP, op.op, start);
                    auto span = Span{start, rhs->span.end};
                    if (op.op->category == OpCategory::Extra) {
                        left = std::make_unique<ExtraBinaryExpr>(op, std::move(left), std::move(rhs), span);
                    } else {
                        left = std::make_unique<BinaryExpr>(op, std::move(left), std::move(rhs), span);
                    }
                    reportMixed();
                    break;
                }
            }
        }
        return left;
    }
};
