#pragma once

#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "codes.hpp"
#include "type.hpp"

class FnDecl;

enum class SymbolKind {
    Binding,
    Param,
    Function,
    Type,
    Variant
};

// a symbol is one declared name, physically owned by sema so pointers to it never dangle, owner numbers the function body that declared it
struct Symbol {
    std::string_view name;
    SymbolKind kind;
    SemaType* type;
    // what of it can be written, the binding itself first and then each level in, an array's elements or a pointer's value, outermost first, so replacing it checks mutability[0], and writing an element d levels in checks mutability[d]
    std::vector<bool> mutability;
    // whether it frees what it holds, when that owns memory: a binding does, and so does an unscoped input, while any other input and a match's binder borrow, so whatever they were given is freed by whoever gave it
    bool isOwned;
    Span span;
    size_t owner;
    // the span of the lexical scope it's declared in, which is where it can be named, for anything but a function only after its declaration
    Span scope;
    // the declaration a function symbol comes from, or null for anything else
    const FnDecl* function;
    // whether it's a view, peek, which holds the address of what it views and reads and writes through it
    bool isView = false;
    // whether it's an input that takes over what it's given and frees what it doesn't move, scoped, rather than one that has to move it on, unscoped
    bool isScoped = false;
    // the module it's declared in, by its file's number
    size_t module = 0;

    // checks whether the binding itself can be replaced
    bool isMutable() const { return mutability[0]; }
};

// a lexical scope maps names to the symbols declared in it, and falls back to its parent for everything else, and knows the integer every constant let in it folds to from the start, the way it knows its functions
class Scope {
    DiagnosticEngine& engine;
    std::unordered_map<std::string_view, Symbol*> symbols;
    std::unordered_map<std::string_view, uint64_t> constants;
    // the types defined here, by their symbols, which live apart from values, so a type and a value can share a name
    std::unordered_map<std::string_view, Symbol*> types;
    // the variants of the sums defined here, by name, where two sums can each have a variant with the same name, which the type expected where it's used picks between
    std::unordered_map<std::string_view, std::vector<Symbol*>> variants;
    // the functions declared here under a name more than one is declared under, each for different inputs, in order
    std::unordered_map<std::string_view, std::vector<Symbol*>> overloads;
    Scope* parent;
    Span span;
public:
    Scope(Scope* p, DiagnosticEngine& e, Span s) : engine(e), parent(p), span(s) {}

    // the value of the innermost constant with this name, or nothing when the innermost name isn't one, which a symbol declared here can be
    std::optional<uint64_t> lookupConstant(std::string_view name) {
        auto it = constants.find(name);
        if (it != constants.end()) return it->second;
        if (symbols.count(name)) return std::nullopt;
        return parent == nullptr ? std::nullopt : parent->lookupConstant(name);
    }

    // records a constant let's value before it's checked, so array sizes anywhere in the scope can use it
    void insertConstant(std::string_view name, uint64_t value) {
        constants.emplace(name, value);
    }

    // finds the innermost type defined with this name, or null if nothing defines one
    SemaType* lookupType(std::string_view name) {
        auto it = types.find(name);
        if (it != types.end()) return it->second->type;
        return parent == nullptr ? nullptr : parent->lookupType(name);
    }

    // the symbol that defines a type with this name, innermost first, which for a generic's parameter is the parameter
    Symbol* lookupTypeSymbol(std::string_view name) {
        auto it = types.find(name);
        if (it != types.end()) return it->second;
        return parent == nullptr ? nullptr : parent->lookupTypeSymbol(name);
    }

    // defines a type here, where like a value, an inner scope may shadow an outer one but one scope can't define a name twice
    void insertType(Symbol* symbol) {
        auto it = types.find(symbol->name);
        if (it != types.end()) {
            std::string named(symbol->name);
            engine.printError(codes::namesDistinct, "cherimoya requires names in one scope to be distinct, please rename this '" + named + "' or remove the first one", symbol->span, {{"'" + named + "' was first declared here", it->second->span}});
        } else {
            types[symbol->name] = symbol;
        }
        symbol->scope = span;
    }

    // the variants with this name in the innermost scope that declares the name, as a variant or as anything else, so a binding shadows an outer variant and a variant an outer binding, or nothing when a binding is innermost
    std::vector<Symbol*> lookupVariants(std::string_view name) {
        auto it = variants.find(name);
        if (it != variants.end()) return it->second;
        if (symbols.count(name)) return {};
        return parent == nullptr ? std::vector<Symbol*>{} : parent->lookupVariants(name);
    }

    // declares a sum's variant here, which can share its name with another sum's but not with a binding or a function
    void insertVariant(Symbol* symbol) {
        auto it = symbols.find(symbol->name);
        if (it != symbols.end()) {
            std::string name(symbol->name);
            engine.printError(codes::namesDistinct, "cherimoya requires names in one scope to be distinct, please rename this '" + name + "' or remove the first one", symbol->span, {{"'" + name + "' was first declared here", it->second->span}});
        } else {
            variants[symbol->name].push_back(symbol);
        }
        symbol->scope = span;
    }

    // finds the innermost symbol with this name, or null if nothing declares it, or a variant does first
    Symbol* lookup(std::string_view name) {
        auto it = symbols.find(name);
        if (it != symbols.end()) return it->second;
        if (variants.count(name)) return nullptr;
        return (parent == nullptr) ? nullptr : parent->lookup(name);
    }

    // the functions a name calls in the innermost scope that declares it, more than one where it's overloaded, or nothing where it's innermost declared as something else
    std::vector<Symbol*> lookupFunctions(std::string_view name) {
        if (auto overloaded = overloads.find(name); overloaded != overloads.end()) return overloaded->second;
        if (auto it = symbols.find(name); it != symbols.end()) return it->second->kind == SymbolKind::Function ? std::vector<Symbol*>{it->second} : std::vector<Symbol*>{};
        if (variants.count(name)) return {};
        return parent == nullptr ? std::vector<Symbol*>{} : parent->lookupFunctions(name);
    }

    // the symbol, the type, and the variants declared in this scope itself, or null where there's none by the name
    Symbol* local(std::string_view name) {
        auto it = symbols.find(name);
        return it == symbols.end() ? nullptr : it->second;
    }
    Symbol* localType(std::string_view name) {
        auto it = types.find(name);
        return it == types.end() ? nullptr : it->second;
    }
    std::vector<Symbol*> localVariants() {
        std::vector<Symbol*> all;
        for (auto& [name, list] : variants) all.insert(all.end(), list.begin(), list.end());
        return all;
    }

    // the functions declared under a name in this scope itself
    std::vector<Symbol*> localFunctions(std::string_view name) {
        if (auto overloaded = overloads.find(name); overloaded != overloads.end()) return overloaded->second;
        auto it = symbols.find(name);
        return it != symbols.end() && it->second->kind == SymbolKind::Function ? std::vector<Symbol*>{it->second} : std::vector<Symbol*>{};
    }

    // declares a symbol here, where an inner scope may shadow an outer name but one scope can't declare a name twice, except a function, which overloads the name for other inputs
    void insert(Symbol* symbol) {
        auto it = symbols.find(symbol->name);
        auto variant = variants.find(symbol->name);
        if (it != symbols.end() && it->second->kind == SymbolKind::Function && symbol->kind == SymbolKind::Function) {
            auto& list = overloads[symbol->name];
            if (list.empty()) list.push_back(it->second);
            list.push_back(symbol);
        } else if (variant != variants.end()) {
            std::string name(symbol->name);
            engine.printError(codes::namesDistinct, "cherimoya requires names in one scope to be distinct, please rename this '" + name + "' or remove the first one", symbol->span, {{"'" + name + "' was first declared here as a variant", variant->second[0]->span}});
            symbols[symbol->name] = symbol;
        } else if (it != symbols.end()) {
            std::string name(symbol->name);
            engine.printError(codes::namesDistinct, "cherimoya requires names in one scope to be distinct, please rename this '" + name + "' or remove the first one",
                symbol->span, {{"'" + name + "' was first declared here", it->second->span}});
        } else {
            symbols[symbol->name] = symbol;
        }
        symbol->scope = span;
    }
};
