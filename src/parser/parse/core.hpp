#pragma once

#include <algorithm>
#include "lexer.hpp"
#include "../ast.hpp"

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

    // one element of a pack before it's known whether the pack is a range: a value, a name, an exclusivity marker, or ...
    struct RawElem {
        std::optional<Token> name;
        std::unique_ptr<Expr> value;
        std::optional<Token> marker;
        bool hasEllipsis;
        Span span;
        bool isMatched = false;
    };

    // the tokens: moving through them, expecting them, and describing them, in parse/tokens.hpp
    const Token& at(size_t index);
    const Token& peek();
    const Token& peekAt(size_t n);
    const Token& advance();
    bool isBoundary(TokenKind kind);
    Token expect(Code code, TokenKind kind, std::string_view what);
    void expected(Code code, std::string_view what, const Token& tok);
    std::string describe(const Token& tok);
    std::string describe(const Expr& e);
    Span tokSpan(const Token& tok);
    SourceLoc prevEnd();
    int depthChange(TokenKind kind);
    size_t findClose(size_t open);
    bool hasTopLevel(size_t open, size_t close, TokenKind kind);
    void expectSemi(const Expr* expr);
    std::unique_ptr<Expr> passed(std::unique_ptr<Expr> value);

    // how strongly operators bind, in parse/precedence.hpp
    int bindingPower(int level);
    int leftBindingPower(const Token& tok);
    bool needsParens(const OpInfo* prev, const Token& op);
    std::optional<SourceLoc> lastOperandStart(const Expr& e);
    std::vector<Fix> groupings(const std::string& a, const std::string& b, Span before, std::optional<SourceLoc> lastOperand, SourceLoc end);

    // other languages' habits, read as what they mean, in parse/habits.hpp
    bool isDottedRange();
    std::unique_ptr<Expr> parseDottedRange(std::unique_ptr<Expr> first);
    bool isLoopIn();
    std::pair<std::unique_ptr<Pattern>, std::unique_ptr<Expr>> parseLoopIn(const Token& open);
    bool isColonSlice(size_t open);
    std::unique_ptr<Expr> parseColonSlice(std::unique_ptr<Expr> object, const Token& open);
    std::unique_ptr<Stmt> parseWhile();
    std::unique_ptr<Stmt> parseFor();
    std::unique_ptr<Stmt> parseCStyleFor(const Token& word, size_t close);
    std::unique_ptr<Stmt> skipLoop(const Token& word);
    std::unique_ptr<Stmt> parseLoopExit();

    // parentheses, arguments, folds, and packs, in parse/packs.hpp
    Span arrowAfter(const Token& name);
    std::unique_ptr<Expr> parseNested();
    Elem parseArg();
    std::vector<Elem> parseArgList();
    std::unique_ptr<Expr> parseText(const Token& open);
    std::unique_ptr<Expr> parseParen(const Token& open);
    std::unique_ptr<Expr> parseFold(const Token& open, size_t close);
    RawElem parseElem();
    std::vector<ComprClause> parseClauses();
    std::unique_ptr<Expr> parsePack(const Token& open);

    // types, in parse/types.hpp
    bool startsType(const Token& tok);
    GenericArg parseGenericArg();
    std::unique_ptr<Type> parseNamedType();
    std::unique_ptr<Type> parseRefinement(std::unique_ptr<Type> inner);

    // patterns, which are read as expressions first, in parse/patterns.hpp
    std::unique_ptr<Pattern> toPattern(std::unique_ptr<Expr> e);

    // statements, blocks, matches, and loops, in parse/stmts.hpp
    std::unique_ptr<Stmt> parseYield(std::unique_ptr<Expr> value);
    bool isPlace(const Expr& e);
    std::unique_ptr<Stmt> scopeStmt(std::unique_ptr<Expr> scope);
    std::unique_ptr<Stmt> parseLet();
    std::unique_ptr<Stmt> parseWit();
    std::unique_ptr<Stmt> parseAssert();
    std::optional<Token> parseScopeName(TokenKind a, TokenKind b);
    std::unique_ptr<Expr> parseMatch(const Token& start);
    std::unique_ptr<Expr> parseRepeat(const Token& start);
    std::unique_ptr<BlockExpr> parseLoopBody(const Pattern* binder);
    std::unique_ptr<Expr> parseChunk(const Token& start);
    std::unique_ptr<Stmt> parseAttr();

    // functions, type definitions, and modules, in parse/declarations.hpp
    std::vector<Param> parseParamList();
    std::unique_ptr<Expr> parseClosure(SourceLoc start, std::vector<std::unique_ptr<Expr>> captures);
    std::vector<GenericParam> parseGenericParams();
    bool isFnName(const Token& tok);
    std::unique_ptr<FnDecl> parseFnDecl(const Token& start, bool member);
    Variant parseVariant();
    bool isSumAhead();
    std::unique_ptr<TypeDecl> parseTypeDecl();
    std::vector<ModuleItem> parseModuleItems();
    std::unique_ptr<Decl> parseExport();
    std::unique_ptr<Decl> parseImport();
    std::unique_ptr<Stmt> declStmt(std::unique_ptr<Decl> decl);

    std::vector<Loop> loops;
    // whether a >> closing another language's nested type arguments, A<B<C>>, has closed the inner one, so its second half closes the outer
    bool isHalfClosed = false;
    // how many of another language's angle brackets a type's arguments are inside
    size_t angleDepth = 0;

    // how strongly another language's range, 0..n, binds to its start: looser than ||, as in Rust, and tighter than a pipe
    static constexpr int dottedPower = 35;

    // removes the name from an element that can't have one: the name, its arrow, and the space after them
    template <typename Elem>
    Fix unnaming(const Elem& e) {
        std::string_view text = engine.getManager().text();
        std::string arrow = e.isMatched ? "->" : "<-";
        size_t end = text.find(arrow, e.name->loc + e.name->text.size()) + 2;
        while (end < text.size() && text[end] == ' ') end++;
        return {"Remove '" + std::string(e.name->text) + " " + arrow + "'", {{{e.name->loc, end}, ""}}};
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

public:
    Parser(const std::vector<Token>& t, DiagnosticEngine& e) : tokens(t), engine(e), cursor(0), arrowStops(false) {}

    // checks if we've reached the EOF token
    bool atEnd() {
        return tokens[cursor].kind == TokenKind::Eof;
    }

    std::vector<std::unique_ptr<Stmt>> parseProgram();

    std::unique_ptr<FnDecl> reparse(const FnDecl& fn);

    std::unique_ptr<TypeDecl> reparse(const TypeDecl& decl);

    std::unique_ptr<Type> parseType(bool refinable = true);

    std::unique_ptr<Pattern> parsePattern(bool isArm = false);

    std::vector<std::unique_ptr<Stmt>> parseStmts(TokenKind end);

    std::unique_ptr<BlockExpr> parseBlock(std::optional<Token> name);

    std::unique_ptr<Stmt> parseStmt();

    std::unique_ptr<Expr> parseExpr(int rbp = 0, const OpInfo* parent = nullptr, SourceLoc parentStart = 0);
};
