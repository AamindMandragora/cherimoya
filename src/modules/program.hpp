#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "parser.hpp"
#include "prelude.hpp"
#include "stdlib.hpp"

// where cheri keeps a copy of a file it has built in, the prelude or a module of stdcheri, for the editor to open
inline std::string builtinPath(const std::string& file) {
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path dir = cache && *cache ? std::filesystem::path(cache) : std::filesystem::path(home ? home : ".") / ".cache";
    return (dir / "cheri" / file).string();
}

// what an import names: the module's file, by its number, or nothing where there's none at the path it was looked for, or where importing it would go in a circle
struct Import {
    std::optional<size_t> file;
    std::string path;
    bool isCycle = false;
};

// one file's tree, and what each of its imports names
struct Module {
    std::string name;
    std::vector<Token> tokens;
    std::vector<Span> comments;
    std::vector<std::unique_ptr<Stmt>> program;
    std::unordered_map<const ImportDecl*, Import> imports;
};

// one module to check: its tree, its file's number, and what its imports name, or null where it was parsed alone
struct Unit {
    std::vector<std::unique_ptr<Stmt>>* program;
    size_t file;
    const std::unordered_map<const ImportDecl*, Import>* imports;
};

// a project's file, cheri.toml, which names the folder its modules are found from, the one it's in unless it says otherwise
struct Project {
    std::filesystem::path root;
    // what's wrong with the file, with its line, or nothing
    std::string problem;
};

// a module's name as it's written in an import, std.float
inline std::string nameOf(const ImportDecl& import) {
    std::string name;
    for (auto& part : import.path) name += (name.empty() ? "" : ".") + std::string(part.text);
    return name;
}

// the import declarations at the top of a file
inline std::vector<const ImportDecl*> importsIn(const std::vector<std::unique_ptr<Stmt>>& program) {
    std::vector<const ImportDecl*> imports;
    for (auto& stmt : program) {
        if (stmt->kind != StmtKind::Decl) continue;
        auto& decl = *static_cast<const DeclStmt&>(*stmt).decl;
        if (decl.kind == DeclKind::Import) imports.push_back(&static_cast<const ImportDecl&>(decl));
    }
    return imports;
}

// reads a project file, which is the part of TOML it needs: 'key = "value"' on a line, with # comments
inline Project readProject(const std::filesystem::path& file, const std::string& text) {
    Project project{file.parent_path(), ""};
    size_t line = 0;
    for (size_t from = 0; from < text.size();) {
        size_t end = std::min(text.find('\n', from), text.size());
        std::string written = text.substr(from, end - from);
        from = end + 1;
        line++;
        auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
        auto trimmed = [&](std::string s) {
            while (!s.empty() && isSpace(s.back())) s.pop_back();
            while (!s.empty() && isSpace(s.front())) s.erase(s.begin());
            return s;
        };
        std::string entry = trimmed(written);
        if (entry.empty() || entry[0] == '#') continue;
        size_t equals = entry.find('=');
        std::string key = trimmed(entry.substr(0, equals));
        std::string value = equals == std::string::npos ? "" : trimmed(entry.substr(equals + 1));
        size_t close = value.size() > 1 && value[0] == '"' ? value.find('"', 1) : std::string::npos;
        std::string after = close == std::string::npos ? "" : trimmed(value.substr(close + 1));
        std::string at = file.string() + " at line " + std::to_string(line) + ": ";
        if (close == std::string::npos || (!after.empty() && after[0] != '#')) {
            project.problem = at + "cherimoya expected 'key = \"value\"', got '" + entry + "' instead";
            return project;
        }
        value = value.substr(1, close - 1);
        if (key == "root") project.root = (file.parent_path() / value).lexically_normal();
        else if (key != "name") {
            project.problem = at + "cherimoya expected 'name' or 'root', got '" + key + "' instead";
            return project;
        }
    }
    return project;
}

// a file being built and every module it imports, directly or through another, each read, lexed, and parsed once, with all their text in one source manager
class Program {
public:
    using Reader = std::function<std::optional<std::string>(const std::string&)>;

    // every module by its file's number, the one being built first, where each keeps its address, since trees point into their tokens
    std::vector<std::unique_ptr<Module>> modules;
    // the modules in the order they're checked and run, each after the ones it imports, so the one being built is last
    std::vector<size_t> order;
    // what's wrong with the project's file, or nothing
    std::string problem;

private:
    // a file found by its imports, before any is loaded
    struct Found {
        SourceFile file;
        std::string text;
        std::vector<std::pair<std::string, Import>> imports;
    };
    std::vector<Found> found;
    std::unordered_map<std::string, size_t> numbers;
    std::filesystem::path root;
    Reader read;

    // one spelling for a path, however it was written
    static std::string keyOf(const std::filesystem::path& path) {
        std::error_code ec;
        auto whole = std::filesystem::weakly_canonical(path, ec);
        return (ec ? path : whole).string();
    }

    // the standard module a file being built is, when it's one of cheri's own, in its source or the copy the editor opens, which can call what only the standard library can, or "" for any other
    static std::string standardNameOf(const std::string& path) {
        if (path.empty()) return "";
        std::filesystem::path file = keyOf(path);
        std::string name = "std." + file.stem().string();
        bool isKnown = std::any_of(std::begin(stdModules), std::end(stdModules), [&](auto& module) { return name == module.first; });
        std::string folder = file.parent_path().string();
        bool isCheris = folder == keyOf(stdSource) || folder == keyOf(builtinPath("std"));
        return isKnown && isCheris ? name : "";
    }

    // a path the way it's shown, from where cheri runs when it's under there
    static std::string shown(const std::filesystem::path& path) {
        std::error_code ec;
        auto from = std::filesystem::relative(path, ec);
        return ec || from.empty() || *from.begin() == ".." ? path.generic_string() : from.generic_string();
    }

    // the names of the modules a file imports, read before its text has its place among the others, where one that shows something, in a string or by name, or by a <-| in start, which writes its reason, needs std.text too
    static std::vector<std::string> importedBy(const std::string& text) {
        SourceManager manager;
        manager.loadString(text);
        DiagnosticEngine engine(manager, nullptr);
        auto tokens = Lexer(engine).lex();
        auto program = Parser(tokens, engine).parseProgram();
        std::vector<std::string> names;
        for (const ImportDecl* import : importsIn(program)) names.push_back(nameOf(*import));
        bool isShowing = std::any_of(tokens.begin(), tokens.end(), [](const Token& token) { return token.kind == TokenKind::TextStart || token.kind == TokenKind::PassOn || token.kind == TokenKind::CompoundPassOn || token.text == "output" || token.text == "outputArr" || token.text == "Printable" || token.text == "input" || token.text == "Scannable"; });
        // the prelude only declares what showing is
        if (isShowing && text != preludeSource) names.push_back("std.text");
        return names;
    }

    // finds the module an import names, a standard one inside cheri and any other under the root, and gives it a number the first time
    Import find(const std::string& name) {
        bool isStandard = name.compare(0, 4, "std.") == 0;
        std::string relative = name;
        std::replace(relative.begin(), relative.end(), '.', '/');
        relative += ".moya";
        if (isStandard) {
            if (auto it = numbers.find(name); it != numbers.end()) return {it->second, relative};
            for (auto& [known, text] : stdModules) {
                if (name != known) continue;
                numbers[name] = found.size();
                found.push_back({{name, relative, 0, 0}, text, {}});
                return {found.size() - 1, relative};
            }
            return {std::nullopt, relative};
        }
        auto path = root / relative;
        std::string key = keyOf(path);
        if (auto it = numbers.find(key); it != numbers.end()) {
            // the file being built is named by the first module to import it
            auto& file = found[it->second].file;
            if (file.module.empty()) file.module = name;
            return {it->second, shown(path)};
        }
        auto text = read(path.string());
        if (!text) return {std::nullopt, shown(path)};
        numbers[key] = found.size();
        found.push_back({{name, shown(path), 0, 0}, std::move(*text), {}});
        return {found.size() - 1, shown(path)};
    }

    // puts a module after the ones it imports, where an import of one that's still being visited goes in a circle
    void visit(size_t i, std::vector<int>& states) {
        states[i] = 1;
        for (auto& [name, import] : found[i].imports) {
            if (!import.file) continue;
            if (states[*import.file] == 1) import.isCycle = true;
            else if (states[*import.file] == 0) visit(*import.file, states);
        }
        states[i] = 2;
        order.push_back(i);
    }

public:
    // loads a file, whose text is given, since an editor's isn't always what's saved, and every module it imports
    void load(DiagnosticEngine& engine, const std::string& path, const std::string& text, Reader reader = readFile) {
        read = std::move(reader);
        auto folder = std::filesystem::absolute(path.empty() ? "." : path);
        if (!path.empty()) folder = folder.parent_path();
        root = folder;
        // the nearest project file, in the file's folder or one around it, says where modules are found from
        for (auto at = folder.lexically_normal(); ; at = at.parent_path()) {
            if (auto project = read((at / "cheri.toml").string())) {
                auto made = readProject(at / "cheri.toml", *project);
                root = made.root;
                problem = made.problem;
                break;
            }
            if (at == at.parent_path()) break;
        }
        if (!path.empty()) numbers[keyOf(path)] = 0;
        found.push_back({{standardNameOf(path), path, 0, 0}, text, {}});
        for (size_t i = 0; i < found.size(); i++) {
            std::vector<std::pair<std::string, Import>> imports;
            for (auto& name : importedBy(found[i].text)) imports.push_back({name, find(name)});
            found[i].imports = std::move(imports);
        }
        std::vector<int> states(found.size(), 0);
        visit(0, states);
        std::vector<std::pair<SourceFile, std::string>> sources;
        for (auto& each : found) sources.push_back({each.file, std::move(each.text)});
        engine.getManager().loadFiles(std::move(sources));
        // every text has its place now, so each is parsed for real, in the order they're checked, so an imported module's mistakes come first
        for (auto& each : found) modules.push_back(std::make_unique<Module>(Module{each.file.module, {}, {}, {}, {}}));
        for (size_t i : order) {
            Module& module = *modules[i];
            Lexer lexer(engine, i);
            module.tokens = lexer.lex();
            module.comments = lexer.allComments();
            module.program = Parser(module.tokens, engine).parseProgram();
            auto imports = importsIn(module.program);
            for (size_t k = 0; k < imports.size() && k < found[i].imports.size(); k++) module.imports[imports[k]] = found[i].imports[k].second;
        }
        found.clear();
    }

    // the module being built
    Module& main() { return *modules[0]; }

    // the modules in the order they're checked and run
    std::vector<Unit> units() {
        std::vector<Unit> all;
        for (size_t i : order) all.push_back({&modules[i]->program, i, &modules[i]->imports});
        return all;
    }
};
