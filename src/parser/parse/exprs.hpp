#pragma once

#include "core.hpp"

// repeatedly consumes tokens, recursing with higher and higher rbp until the next token doesn't have a strong enough lbp, at which point the highest level returns and its caller picks up where it left off, where parent is the operator whose right side this is, so the mixing and pipe rules can see across the recursion
inline std::unique_ptr<Expr> Parser::parseExpr(int rbp, const OpInfo* parent, SourceLoc parentStart) {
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
        case TokenKind::TextStart:
            left = parseText(tok);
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
