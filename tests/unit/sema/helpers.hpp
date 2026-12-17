#pragma once

#include <string>

#include "parser.hpp"
#include "sema.hpp"

// lexes, parses, and checks one input as a whole file, a module unless the role says otherwise, owning everything the symbols and types point into
struct Checked {
    SourceManager sm;
    DiagnosticEngine diag{sm};
    std::vector<Token> tokens;
    std::vector<std::unique_ptr<Stmt>> program;
    Sema sema{diag};
    explicit Checked(const std::string& input, Role role = Role::Module) {
        sm.loadString(input);
        tokens = Lexer(diag).lex();
        program = Parser(tokens, diag).parseProgram();
        sema.check(program, role);
    }
};

// checks input as a whole program and returns how many errors lexing, parsing, and sema reported
inline size_t semaErrors(const std::string& input) {
    return Checked(input).diag.errorCount();
}

// checks input as a whole program and returns the code of every diagnostic it reported, in order
inline std::vector<std::string> semaCodes(const std::string& input) {
    Checked checked(input);
    std::vector<std::string> codes;
    for (auto& diagnostic : checked.diag.all()) codes.emplace_back(diagnostic.code.id);
    return codes;
}

// checks input as a whole program and returns how many warnings sema reported
inline size_t semaWarnings(const std::string& input) {
    return Checked(input).diag.warningCount();
}

// checks input as a whole program that will run, so it also needs a start, and returns how many diagnostics it produced
inline size_t entryErrors(const std::string& input) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm);
    Lexer lexer(diag);
    auto tokens = lexer.lex();
    Parser parser(tokens, diag);
    auto program = parser.parseProgram();
    Sema sema(diag);
    sema.check(program, Role::Program);
    return diag.errorCount();
}

// checks input as a whole program and returns the type of the last symbol named name, or "" if there isn't one
inline std::string symbolType(const std::string& input, std::string_view name) {
    Checked checked(input);
    std::string type;
    for (auto& symbol : checked.sema.allSymbols()) if (symbol.name == name) type = symbol.type->toString();
    return type;
}

// checks input as a .toya file and describes every test it found, as its name, then the text its trap has to hold and its timeout when it has them
inline std::vector<std::string> testsIn(const std::string& input) {
    Checked checked(input, Role::Tests);
    std::vector<std::string> found;
    for (auto& test : checked.sema.allTests()) {
        found.push_back(test.name + (test.traps ? " traps " + *test.traps : "") + (test.timeout ? " timeout " + std::to_string(*test.timeout) : ""));
    }
    return found;
}

// checks input as a .toya file and returns how many errors it reported
inline size_t testErrors(const std::string& input) {
    return Checked(input, Role::Tests).diag.errorCount();
}

// the message of the first diagnostic a program gives, or "" when it gives none
inline std::string firstMessage(const std::string& input) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm, nullptr);
    auto tokens = Lexer(diag).lex();
    auto program = Parser(tokens, diag).parseProgram();
    Sema sema(diag);
    sema.check(program, Role::Module);
    return diag.all().empty() ? "" : diag.all()[0].message;
}

// checks input as a whole program, then applies one fix of the first diagnostic that has any, giving the fixed text, or "" when nothing has a fix
inline std::string fixed(const std::string& input, size_t which = 0, bool isEntry = false) {
    SourceManager sm;
    sm.loadString(input);
    DiagnosticEngine diag(sm, nullptr);
    auto tokens = Lexer(diag).lex();
    auto program = Parser(tokens, diag).parseProgram();
    Sema sema(diag);
    sema.check(program, isEntry ? Role::Program : Role::Module);
    for (auto& diagnostic : diag.all()) {
        if (diagnostic.fixes.size() > which) return applyEdits(input, diagnostic.fixes[which].edits);
    }
    return "";
}
