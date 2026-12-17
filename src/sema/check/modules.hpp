#pragma once

#include "core.hpp"

// the module a defined type is from, which a copy of a generic one shares with its generic
inline size_t Sema::moduleOf(const NamedSemaType* named) {
    return named->symbol ? named->symbol->module : 0;
}

// a module's name the way an error says it, where the file being built goes by its path when nothing imports it
inline std::string Sema::moduleName(size_t module) {
    auto& file = engine.getManager().allFiles()[module];
    return file.module.empty() ? file.path : file.module;
}

// whether a symbol can be used where the check is: it's this module's, or its own module exports it, or a copy is being checked for types it's defined for
inline bool Sema::isExported(const Symbol* symbol) {
    bool isWitness = std::find(witnesses.begin(), witnesses.end(), symbol->module) != witnesses.end();
    return symbol->module == currentModule || isWitness || langSymbols.count(symbol) || exported.count(symbol);
}

// whether a defined record's field is one this module can't use, since the module it's from doesn't export it with the type
inline bool Sema::isFieldHidden(SemaType* type, const std::string& field) {
    NamedSemaType* named = asNamed(type);
    if (named == nullptr || named->form != NamedForm::Product || moduleOf(named) == currentModule) return false;
    auto fields = exportedFields.find(named->origin ? named->origin : named);
    return fields == exportedFields.end() || fields->second.count(field) == 0;
}

// reports a use of a field its module doesn't export, and says whether it was one
inline bool Sema::refuseHidden(SemaType* type, const std::string& field, Span span) {
    if (!isFieldHidden(type, field)) return false;
    std::string name = asNamed(type)->symbol ? std::string(asNamed(type)->symbol->name) : type->toString();
    engine.printError(codes::notExported, "cherimoya requires '" + field + "' to be exported by '" + moduleName(moduleOf(asNamed(type))) + "' to use it here, please list it there with its type, like 'export [" + name + "[" + field + "]];'", span);
    return true;
}

// declares a name an import couldn't bring, whose type is already reported, so using it isn't reported again
inline void Sema::declareMissing(const ModuleItem& item) {
    if (item.name.op) return;
    Symbol* binding = makeSymbol(item.name.text, SymbolKind::Binding, context.semaError, {false}, tokSpan(item.name));
    Symbol* type = makeSymbol(item.name.text, SymbolKind::Type, context.semaError, {false}, tokSpan(item.name));
    if (!scope->local(binding->name)) scope->insert(binding);
    if (!scope->localType(type->name)) scope->insertType(type);
}

// declares what a module imports in its scope, before anything of its own: a function by every way it's declared, a type with its variants, which a name of the module's own hides, and a binding, with its value when it's known
inline void Sema::declareImports(const Unit& unit, Scope& along) {
    for (const ImportDecl* import : importsIn(*unit.program)) {
        Span path{import->path.front().loc, import->path.back().loc + import->path.back().text.size()};
        std::string from = nameOf(*import);
        auto named = unit.imports ? unit.imports->find(import) : decltype(unit.imports->find(import)){};
        bool isKnown = unit.imports && named != unit.imports->end();
        if (!isKnown || !named->second.file) {
            bool isStandard = from.compare(0, 4, "std.") == 0;
            std::string fix = isStandard ? "please import one stdcheri has" : "please create '" + (isKnown ? named->second.path : from + ".moya") + "' or name another";
            engine.printError(codes::moduleMissing, "cherimoya requires a module to exist to import it, " + fix, path);
            for (auto& item : import->items) declareMissing(item);
            continue;
        }
        size_t file = *named->second.file;
        // what it names is its own already, so nothing stands in for it
        if (file == currentModule) {
            engine.printError(codes::moduleCycle, "cherimoya requires modules not to import themselves, please remove this, since '" + from + "' already has its own names", path);
            continue;
        }
        if (named->second.isCycle) {
            engine.printError(codes::moduleCycle, "cherimoya requires modules not to import each other in a circle, please move what both need into a module of its own, since '" + from + "' needs this one first", path);
            for (auto& item : import->items) declareMissing(item);
            continue;
        }
        Scope& theirs = *moduleScopes.at(file);
        for (auto& item : import->items) {
            std::string name(item.name.text);
            Span span = tokSpan(item.name);
            if (!item.fields.empty()) {
                Span fields{item.fields.front().loc - 1, item.fields.back().loc + item.fields.back().text.size() + 1};
                engine.printError(codes::importFields, "cherimoya requires an import to name a type alone, please remove the fields, since the ones '" + from + "' exports come with '" + name + "'", fields);
            }
            // an operator comes with the types it's for, so naming one only asks that it's there
            if (item.name.op) {
                bool isThere = std::any_of(operators[item.name.op->spelling].begin(), operators[item.name.op->spelling].end(), [&](Symbol* s) { return s->module == file && exported.count(s); });
                for (Symbol* s : genericOperators[item.name.op->spelling]) isThere = isThere || (s->module == file && exported.count(s));
                if (!isThere) engine.printError(codes::notExported, "cherimoya requires '" + name + "' to be exported by '" + from + "' to import it, please add it to that module's 'export'", span);
                continue;
            }
            auto bring = [&](Symbol* symbol, auto insert) {
                if (!exported.count(symbol)) return false;
                // a symbol keeps the scope it was declared in
                Span declared = symbol->scope;
                insert(symbol);
                symbol->scope = declared;
                uses.push_back({span, symbol, false});
                if (currentModule == 0) imported.push_back(symbol);
                return true;
            };
            bool isFound = false;
            if (Symbol* type = theirs.localType(name)) {
                isFound = bring(type, [&](Symbol* s) { scope->insertType(s); });
                for (Symbol* variant : theirs.localVariants()) {
                    if (!isFound || variant->type != type->type) continue;
                    Span declared = variant->scope;
                    along.insertVariant(variant);
                    variant->scope = declared;
                    if (currentModule == 0) imported.push_back(variant);
                }
            }
            auto values = theirs.localFunctions(name);
            if (values.empty()) {
                if (Symbol* binding = theirs.local(name)) values.push_back(binding);
            }
            for (Symbol* symbol : values) {
                bool isBrought = bring(symbol, [&](Symbol* s) { scope->insert(s); });
                if (isBrought && symbol->kind == SymbolKind::Binding) {
                    if (auto value = theirs.lookupConstant(name)) scope->insertConstant(symbol->name, *value);
                }
                isFound = isFound || isBrought;
            }
            if (isFound) continue;
            bool isDeclared = theirs.localType(name) || !values.empty();
            std::string fix = isDeclared ? "please add it to that module's 'export'" : "please check its name, since nothing there is called that";
            engine.printError(codes::notExported, "cherimoya requires '" + name + "' to be exported by '" + from + "' to import it, " + fix, span);
            declareMissing(item);
        }
    }
}

// records what a module exports, each name with everything declared by it, which can be something it imported, and a type's fields, which only the ones listed go with it
inline void Sema::declareExports(const Unit& unit) {
    for (auto& stmt : *unit.program) {
        if (stmt->kind != StmtKind::Decl || static_cast<DeclStmt&>(*stmt).decl->kind != DeclKind::Export) continue;
        for (auto& item : static_cast<ExportDecl&>(*static_cast<DeclStmt&>(*stmt).decl).items) {
            std::string name(item.name.text);
            Span span = tokSpan(item.name);
            std::vector<Symbol*> symbols;
            if (item.name.op) {
                for (auto* table : {&operators[item.name.op->spelling], &genericOperators[item.name.op->spelling], &genericEqualities}) {
                    if (table == &genericEqualities && item.name.op->spelling != "==") continue;
                    for (Symbol* symbol : *table) if (symbol->module == currentModule) symbols.push_back(symbol);
                }
            } else {
                symbols = scope->localFunctions(name);
                if (symbols.empty()) {
                    if (Symbol* binding = scope->local(name)) symbols.push_back(binding);
                }
                // a cmp is the order of the type it compares, which comes with the type
                bool isOrdering = name == "cmp" || name == "partialCmp";
                Symbol* type = scope->localType(name);
                if (type) {
                    symbols.push_back(type);
                    uses.push_back({span, type, false});
                }
                // a name whose import failed stands for a type that's an error, which has no fields to look for
                if (type && asNamed(type->type)) {
                    auto& fields = exportedFields[asNamed(type->type)];
                    TupleSemaType* record = asNamed(type->type)->form == NamedForm::Product ? asTuple(type->type) : nullptr;
                    for (auto& field : item.fields) {
                        std::string fieldName(field.text);
                        if (record && record->isRecord() && record->field(fieldName)) fields.insert(fieldName);
                        else engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + name + "', got '" + fieldName + "' instead", tokSpan(field));
                    }
                } else if (!type && !item.fields.empty() && !symbols.empty()) {
                    engine.printError(codes::fieldUnknown, "cherimoya expected a type before the fields in an export, got '" + name + "' instead", span);
                }
                if (isOrdering && symbols.empty()) continue;
            }
            if (symbols.empty()) {
                engine.printError(codes::exportMissing, "cherimoya requires what a module exports to be declared in it, please declare '" + name + "' at the top of this file or remove it", span);
                continue;
            }
            for (Symbol* symbol : symbols) {
                exported.insert(symbol);
                if (symbol->kind != SymbolKind::Type) uses.push_back({span, symbol, false});
            }
        }
    }
}

// the functions a copy of a generic can call by a protocol's member's name that its generic's module doesn't see, which are what the types it was given have, in the modules that asked for the copy
inline std::vector<Symbol*> Sema::witnessed(std::string_view name) {
    std::vector<Symbol*> found;
    if (witnesses.empty()) return found;
    bool isMember = std::any_of(protocols.begin(), protocols.end(), [&](auto& each) {
        return std::any_of(each.second.members.begin(), each.second.members.end(), [&](Symbol* member) { return !member->function->name.op && member->name == name; });
    });
    if (!isMember) return found;
    auto seen = scope->lookupFunctions(name);
    for (size_t module : witnesses) {
        for (Symbol* symbol : moduleScopes.at(module)->localFunctions(name)) {
            bool isSeen = std::find(seen.begin(), seen.end(), symbol) != seen.end() || std::find(found.begin(), found.end(), symbol) != found.end();
            if (!isSeen) found.push_back(symbol);
        }
    }
    return found;
}

// checks the copies still waiting of every generic, each where its own module's names are, until checking one asks for no more
inline void Sema::checkWaiting(const std::vector<Unit>& units, size_t count) {
    Scope* here = scope;
    size_t module = currentModule;
    for (bool isAny = true; isAny;) {
        isAny = false;
        for (size_t i = 0; i < count; i++) {
            scope = moduleScopes.at(units[i].file).get();
            currentModule = units[i].file;
            isAny = checkCopies(units[i].program) || isAny;
        }
    }
    scope = here;
    currentModule = module;
}

// drops what the editor reads that's about the modules a document imports, whose offsets are past the document's end, but not their uses of names, which a name's references are
inline void Sema::keepMain(size_t end) {
    auto keep = [&](auto& list, auto spanOf) { list.erase(std::remove_if(list.begin(), list.end(), [&](auto& each) { return spanOf(each).start > end; }), list.end()); };
    auto span = [](auto& each) { return each.span; };
    keep(expectations, span);
    keep(calls, span);
    keep(bodies, span);
    keep(inferred, [](const Symbol* symbol) { return symbol->span; });
    keep(steps, span);
    keep(labels, span);
}
