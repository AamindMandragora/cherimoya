#pragma once

#include "core.hpp"

// parses name :: type <- default up to the closing ), where a missing type is left to inference and the default is optional
inline std::vector<Param> Parser::parseParamList() {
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
inline std::unique_ptr<Expr> Parser::parseClosure(SourceLoc start, std::vector<std::unique_ptr<Expr>> captures) {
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

// parses [name :: bound & bound <- fallback, ...] after a function's let or a type's name
inline std::vector<GenericParam> Parser::parseGenericParams() {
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
inline bool Parser::isFnName(const Token& tok) {
    return tok.kind == TokenKind::Identifier || (tok.op != nullptr && tok.op->isOverloadable);
}

// parses everything after let in [generics] (inputs) -> name -> (outputs) wit {obligations} body, where a member has no body, an extern ends with ;, and anything else has a block
inline std::unique_ptr<FnDecl> Parser::parseFnDecl(const Token& start, bool member) {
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
    // its effects, which are worked out when they aren't written, -> io & alloc (outputs)
    std::vector<Token> effects;
    while (peek().kind == TokenKind::Identifier) {
        effects.push_back(advance());
        if (peek().kind != TokenKind::Amp) break;
        advance();
    }
    // a function that never finishes yields never in place of its outputs
    bool isNever = peek().kind == TokenKind::KwNever;
    std::vector<Param> outputs;
    if (isNever) {
        advance();
    } else {
        expect(codes::signatureShape, TokenKind::LParen, "'(' before the outputs in 'let (inputs) -> name -> (outputs) { body }'");
        outputs = parseParamList();
    }
    std::unique_ptr<Expr> obligations = nullptr;
    if (peek().kind == TokenKind::KwWit) {
        advance();
        expect(codes::signatureShape, TokenKind::LBrace, "'{' after 'wit' in 'wit {obligations}'");
        obligations = parseNested();
        expect(codes::signatureShape, TokenKind::RBrace, "'}' after the obligations in 'wit {obligations}'");
    }
    // a protocol's member has a body only when it's a default, which a type that follows the protocol gets unless it defines its own
    std::unique_ptr<BlockExpr> body = nullptr;
    if (!member) {
        if (peek().kind == TokenKind::Semi) {
            advance();
        } else {
            body = parseBlock(std::nullopt);
        }
    } else if (peek().kind == TokenKind::LBrace) {
        body = parseBlock(std::nullopt);
    }
    auto fn = std::make_unique<FnDecl>(std::move(generics), std::move(inputs), name, std::move(outputs), std::move(obligations), std::move(body), Span{start.loc, prevEnd()});
    fn->tokens = &tokens;
    fn->first = first;
    fn->effects = std::move(effects);
    fn->isNever = isNever;
    return fn;
}

// parses one alternative of a sum: a name, with an optional payload of types, Rect[f64, f64], or of named values, Rect[w :: f64, h :: f64]
inline Variant Parser::parseVariant() {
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
inline bool Parser::isSumAhead() {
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
inline std::unique_ptr<TypeDecl> Parser::parseTypeDecl() {
    size_t first = cursor;
    auto start = advance();
    auto name = expect(codes::typeDefinition, TokenKind::Identifier, "the type's name in 'type Name <- definition;'");
    std::vector<GenericParam> generics;
    if (peek().kind == TokenKind::LBracket) generics = parseGenericParams();
    expect(codes::typeDefinition, TokenKind::LArrow, "'<-' after the type's name in 'type Name <- definition;'");
    auto form = TypeForm::Newtype;
    std::unique_ptr<Type> rhs = nullptr;
    std::vector<Variant> variants;
    std::vector<std::unique_ptr<FnDecl>> members;
    std::vector<std::unique_ptr<Type>> bundled;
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
        if (peek().kind == TokenKind::Amp) {
            // a bundle of protocols, A & B, is one that requires each and has nothing of its own
            form = TypeForm::Protocol;
            bundled.push_back(std::move(rhs));
            while (peek().kind == TokenKind::Amp) {
                advance();
                bundled.push_back(parseType(false));
            }
        } else if (rhs->kind == TypeKind::Record) {
            form = TypeForm::Product;
        } else if (rhs->kind == TypeKind::Refined) {
            bool record = static_cast<RefinedType&>(*rhs).inner->kind == TypeKind::Record;
            form = record ? TypeForm::Product : TypeForm::Refinement;
        }
    }
    expectSemi(nullptr);
    auto decl = std::make_unique<TypeDecl>(name, std::move(generics), form, std::move(rhs), std::move(variants), std::move(members), Span{start.loc, prevEnd()});
    decl->bundled = std::move(bundled);
    decl->tokens = &tokens;
    decl->first = first;
    return decl;
}

// parses [name, name[field, field], ...] for export and import lists
inline std::vector<ModuleItem> Parser::parseModuleItems() {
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
inline std::unique_ptr<Decl> Parser::parseExport() {
    auto start = advance();
    auto items = parseModuleItems();
    expectSemi(nullptr);
    return std::make_unique<ExportDecl>(std::move(items), Span{start.loc, prevEnd()});
}

// parses import [items] <- dotted.path;
inline std::unique_ptr<Decl> Parser::parseImport() {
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
inline std::unique_ptr<Stmt> Parser::declStmt(std::unique_ptr<Decl> decl) {
    auto span = decl->span;
    return std::make_unique<DeclStmt>(std::move(decl), span);
}

// parses a function again from its own tokens, which gives a generic's copy a tree of its own with the same spans
inline std::unique_ptr<FnDecl> Parser::reparse(const FnDecl& fn) {
    cursor = fn.first;
    return parseFnDecl(tokens[fn.first - 1], false);
}

// parses a type definition again from its own tokens, for a generic type's copy
inline std::unique_ptr<TypeDecl> Parser::reparse(const TypeDecl& decl) {
    cursor = decl.first;
    return parseTypeDecl();
}
