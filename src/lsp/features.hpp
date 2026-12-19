#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <llvm/Support/JSON.h>
#include "document.hpp"
#include "prelude.hpp"

using llvm::json::Array;
using llvm::json::Object;
using llvm::json::Value;

// the kinds of token the server colors, in the order the legend tells the editor, which is what a token's type number indexes
enum class TokenType : uint32_t { Keyword, Type, Number, String, Comment, Operator, Function, Parameter, Variable, EnumMember };
inline const std::vector<std::string> tokenTypes = {"keyword", "type", "number", "string", "comment", "operator", "function", "parameter", "variable", "enumMember"};

// the modifiers a token can have, as bits: where a name is declared, a name that can't be assigned to, which is every binding and parameter that isn't mut, and a ## comment, which documents what's below it
enum TokenModifier : uint32_t { Declaration = 1, Readonly = 2, Documentation = 4 };
inline const std::vector<std::string> tokenModifiers = {"declaration", "readonly", "documentation"};

// an offset in a document, or in a module it imports, as the editor's position in that file
inline Value positionAt(const Document& document, size_t offset) {
    Position position = document.lines->position(offset);
    position.line -= document.lines->position(document.manager.allFiles()[document.manager.fileAt(offset)].start).line;
    return Object{{"line", position.line}, {"character", position.character}};
}

// a span as the editor's range, from the position it starts at to the one it ends at
inline Value rangeOf(const Document& document, Span span) {
    return Object{{"start", positionAt(document, span.start)}, {"end", positionAt(document, span.end)}};
}

// where cheri keeps a copy of a file it has built in, the prelude or a module of stdcheri, for the editor to open
inline std::string builtinPath(const std::string& file) {
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path dir = cache && *cache ? std::filesystem::path(cache) : std::filesystem::path(home ? home : ".") / ".cache";
    return (dir / "cheri" / file).string();
}

// writes the copy of a built-in file the editor opens, if it isn't there yet or is out of date, and says whether it's there
inline bool writeBuiltin(const std::string& file, std::string_view source) {
    std::string path = builtinPath(file);
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    if (readFile(path) == std::string(source)) return true;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << source;
    return bool(out);
}

// the URI of the file an offset is in, the document's or a module's it imports
inline std::string uriAt(const Document& document, size_t offset) {
    size_t number = document.manager.fileAt(offset);
    if (number == 0) return document.uri;
    auto& file = document.manager.allFiles()[number];
    if (file.module.compare(0, 4, "std.") == 0) {
        writeBuiltin(file.path, document.manager.text().substr(file.start, file.end - file.start));
        return uriOf(builtinPath(file.path));
    }
    return uriOf(std::filesystem::absolute(file.path).lexically_normal().string());
}

// a span in a document, or in a module it imports, as the editor's location
inline Value locationOf(const Document& document, Span span) {
    return Object{{"uri", uriAt(document, span.start)}, {"range", rangeOf(document, span)}};
}

// the use of a name at an offset, or null if there's no name there, where an offset just past a name still counts, since that's where the cursor sits after typing it
inline const Use* useAt(const Document& document, size_t offset) {
    for (auto& use : document.sema.allUses()) {
        if (use.span.start <= offset && offset <= use.span.end) return &use;
    }
    return nullptr;
}

// checks whether one span is inside another and smaller, the way an inner scope is inside an outer one
inline bool isInside(Span inner, Span outer) {
    return outer.start <= inner.start && inner.end <= outer.end && inner.length() < outer.length();
}

// the owner number of the function body an offset is in, the innermost one, or 0 at the top of the file
inline size_t ownerAt(const Document& document, size_t offset) {
    const Body* innermost = nullptr;
    for (auto& body : document.sema.allBodies()) {
        if (body.span.start <= offset && body.span.end >= offset) {
            if (!innermost || isInside(body.span, innermost->span)) innermost = &body;
        }
    }
    return innermost ? innermost->owner : 0;
}

// checks whether a symbol can be named at an offset: inside its scope, after its declaration unless it's a function or a type, which are hoisted, and, for a local, only inside its own function, since a nested function can't reach the one around it
inline bool isVisible(const Document& document, const Symbol& symbol, size_t offset) {
    if (offset < symbol.scope.start || offset > symbol.scope.end) return false;
    bool isHoisted = symbol.kind == SymbolKind::Function || symbol.kind == SymbolKind::Type || symbol.kind == SymbolKind::Variant;
    if (!isHoisted && offset < symbol.span.end) return false;
    if (isHoisted || symbol.owner == 0) return true;
    return ownerAt(document, offset) == symbol.owner;
}

// a span's text, cut at its first line break with ... after it, so something written over several lines fits on one
inline std::string excerpt(const Document& document, Span span) {
    std::string_view text = document.manager.text().substr(span.start, span.length());
    size_t newline = text.find('\n');
    return newline == std::string_view::npos ? std::string(text) : std::string(text.substr(0, newline)) + " ...";
}

// a definition written across lines, joined onto one with its comments left out, Some[T] | None[E], or its first line and ... when that's too long to read at a glance
inline std::string joined(const Document& document, Span span) {
    std::string_view text = document.manager.text();
    std::string line;
    for (size_t i = span.start; i < span.end; i++) {
        auto comment = std::find_if(document.comments.begin(), document.comments.end(), [&](Span c) { return c.start == i; });
        if (comment != document.comments.end()) {
            i = comment->end - 1;
            continue;
        }
        bool isSpace = std::isspace(static_cast<unsigned char>(text[i]));
        if (isSpace && (line.empty() || line.back() == ' ')) continue;
        line += isSpace ? ' ' : text[i];
    }
    while (!line.empty() && (line.back() == ' ' || line.back() == ';')) line.pop_back();
    return line.size() <= 100 ? line : excerpt(document, span);
}

// how one of a function's inputs is written in its signature, n :: i64, with unscoped when it takes over what it's given, and its default after it, b :: i64 <- 1
inline std::string inputText(const Document& document, const Symbol& function, size_t i) {
    auto& input = function.function->inputs[i];
    std::string mode = input.decl && input.decl->isOwned ? "unscoped " : "";
    std::string text = std::string(input.name.text) + " :: " + mode + static_cast<const FunctionSemaType&>(*function.type).params[i]->toString();
    return input.fallback ? text + " <- " + excerpt(document, input.fallback->span) : text;
}

// an input's default as it's written after the input, " <- 10", found from the function the input belongs to, or "" for anything without one
inline std::string defaultOf(const Document& document, const Symbol& param) {
    for (auto& symbol : document.sema.allSymbols()) {
        if (symbol.kind != SymbolKind::Function) continue;
        for (auto& input : symbol.function->inputs) {
            if (input.decl == &param && input.fallback) return " <- " + excerpt(document, input.fallback->span);
        }
    }
    return "";
}

// shows a symbol the way it's declared: a function as let (a :: i64, b :: i64 <- 1) -> f -> (r :: i64), a binding as let x :: mut i8, and a parameter as n :: i64, or b :: i64 <- 1 when it's an input with a default
inline std::string render(const Document& document, const Symbol& symbol) {
    std::string name(symbol.name);
    std::string mut = symbol.isMutable() ? "mut " : "";
    // an input that takes over what it's given says so
    std::string mode = symbol.kind == SymbolKind::Param && symbol.isOwned ? (symbol.isScoped ? "scoped " : "unscoped ") : "";
    if (symbol.kind == SymbolKind::Param) return std::string(symbol.name) + " :: " + mode + mut + symbol.type->toString() + defaultOf(document, symbol);
    if (symbol.kind == SymbolKind::Binding) return "let " + std::string(symbol.name) + " :: " + (symbol.isView ? "peek " : "") + mut + symbol.type->toString();
    // a variant shows its sum's name and what it holds, Shape.Rect[w :: f64, h :: f64]
    if (symbol.kind == SymbolKind::Variant) {
        std::string text = symbol.type->toString() + "." + name;
        SumSemaType* sum = asSum(symbol.type);
        auto at = sum ? sum->variant(name) : std::nullopt;
        if (!at || sum->variants[*at].elements.empty()) return text;
        auto& variant = sum->variants[*at];
        text += "[";
        for (size_t i = 0; i < variant.elements.size(); i++) text += (i ? ", " : "") + (variant.names.empty() ? "" : variant.names[i] + " :: ") + variant.elements[i]->toString();
        return text + "]";
    }
    // a type shows its definition as it's written, without the ;
    if (symbol.kind == SymbolKind::Type) {
        // a generic's type parameter is only its name, since it could be any type
        if (asParam(symbol.type)) return name;
        // one whose import failed has no definition to show
        NamedSemaType* named = symbol.type ? asNamed(symbol.type) : nullptr;
        if (!named || !named->decl) return name;
        const TypeDecl* decl = named->decl;
        return joined(document, decl->rhs ? Span{decl->span.start, decl->rhs->span.end} : decl->span);
    }
    auto& fn = *symbol.function;
    auto& type = static_cast<const FunctionSemaType&>(*symbol.type);
    std::string inputs;
    for (size_t i = 0; i < fn.inputs.size(); i++) {
        inputs += inputText(document, symbol, i) + (i + 1 == fn.inputs.size() ? "" : ", ");
    }
    std::string outputs;
    for (size_t i = 0; i < fn.outputs.size(); i++) {
        if (fn.outputs.size() == 1) {
            outputs = std::string(fn.outputs[i].name.text) + " :: " + type.returns->toString();
        } else {
            outputs += std::string(fn.outputs[i].name.text) + (i + 1 == fn.outputs.size() ? "" : ", ");
        }
    }
    // a generic shows its type parameters first, let [T] (a :: T) -> f -> (r :: T)
    std::string generics;
    for (size_t i = 0; i < fn.generics.size(); i++) generics += (i ? ", " : "[") + std::string(fn.generics[i].name.text) + (i + 1 == fn.generics.size() ? "] " : "");
    // its effects, worked out or written, which a pure function has none of
    std::string effects = document.sema.effectsOf(&fn);
    return "let " + generics + "(" + inputs + ") -> " + name + " -> " + (effects == "pure" ? "" : effects + " ") + "(" + outputs + ")";
}

// what a user wrote to document a symbol: every ## above its declaration at its level, then the # comments right above it, then a comment at the end of the line it's declared on, each without its marks and the space after them
inline std::string docOf(const Document& document, const Symbol& symbol) {
    std::string_view text = document.manager.text();
    const Module& module = document.moduleAt(symbol.span.start);
    auto lineOf = [&](size_t offset) { return document.lines->position(offset).line; };
    // a ## documents a group of declarations, where a # documents one
    auto isGroup = [&](Span comment) { return comment.length() >= 2 && text[comment.start + 1] == '#'; };
    // a comment's words, without its # or ## and the space after it
    auto words = [&](Span comment) {
        size_t marks = isGroup(comment) ? 2 : 1;
        std::string_view body = text.substr(comment.start + marks, comment.length() - marks);
        if (!body.empty() && body.front() == ' ') body.remove_prefix(1);
        while (!body.empty() && (body.back() == '\r' || body.back() == ' ')) body.remove_suffix(1);
        return std::string(body);
    };
    auto isAlone = [&](Span comment) {
        for (size_t i = comment.start; i > 0 && text[i - 1] != '\n'; i--) {
            if (!std::isspace(static_cast<unsigned char>(text[i - 1]))) return false;
        }
        return true;
    };
    // the first thing on a line other than whitespace, or nothing for a blank line, which ends a run of comments
    auto firstOn = [&](uint32_t line) {
        for (size_t i = document.lines->offset(Position{line, 0}); i < text.size() && text[i] != '\n'; i++) {
            if (!std::isspace(static_cast<unsigned char>(text[i]))) return text[i];
        }
        return '\0';
    };
    // a comment is at a declaration's level when every bracket opened between them closes there too, so a ## over a function isn't its locals' and one in an earlier body isn't a later declaration's
    auto isLevelWith = [&](Span comment, size_t at) {
        int depth = 0;
        for (auto& token : module.tokens) {
            if (token.loc < comment.end) continue;
            if (token.loc >= at) break;
            if (token.kind == TokenKind::LParen || token.kind == TokenKind::LBracket || token.kind == TokenKind::LBrace) depth++;
            if (token.kind == TokenKind::RParen || token.kind == TokenKind::RBracket || token.kind == TokenKind::RBrace) depth--;
            if (depth < 0) return false;
        }
        return depth == 0;
    };
    std::map<uint32_t, Span> alone;
    for (Span comment : module.comments) {
        if (isAlone(comment)) alone[lineOf(comment.start)] = comment;
    }
    // a function is declared from its let, and anything else from its name
    size_t start = symbol.function ? symbol.function->span.start : symbol.span.start;
    uint32_t startLine = lineOf(start);
    // every ## above it up to a blank line, where ## lines one after another are one comment
    std::string groups;
    uint32_t previous = 0;
    for (uint32_t line = startLine; line > 0 && firstOn(line - 1) != '\0'; line--) {
        auto found = alone.find(line - 1);
        if (found == alone.end() || !isGroup(found->second) || !isLevelWith(found->second, start)) continue;
        std::string piece = words(found->second);
        groups = groups.empty() ? piece : piece + (previous == line ? "\n" : "\n\n") + groups;
        previous = line - 1;
    }
    // the # lines right above it, reaching over its attributes, like @test
    std::vector<std::string> above;
    for (uint32_t line = startLine; line > 0; line--) {
        auto found = alone.find(line - 1);
        if (found != alone.end() && !isGroup(found->second)) {
            above.push_back(words(found->second));
        } else if (found != alone.end() || firstOn(line - 1) != '@') {
            break;
        }
    }
    std::string own;
    for (size_t i = above.size(); i > 0; i--) own += (own.empty() ? "" : "\n") + above[i - 1];
    std::string doc = groups.empty() ? own : own.empty() ? groups : groups + "\n\n" + own;
    // the trailing comment is on the name's line, after it, with no other declaration in between, so a parameter's comment isn't its function's too, where a function's own outputs and locals are part of its declaration
    uint32_t nameLine = lineOf(symbol.span.start);
    for (Span comment : module.comments) {
        if (comment.start < symbol.span.end || lineOf(comment.start) != nameLine) continue;
        bool isTheirs = false;
        for (auto& use : document.sema.allUses()) {
            bool isOwn = symbol.function && isInside(use.span, symbol.function->span);
            if (use.isDeclaration && !isOwn && use.symbol != &symbol && use.span.start >= symbol.span.end && use.span.start < comment.start) isTheirs = true;
        }
        if (!isTheirs) doc += (doc.empty() ? "" : "\n\n") + words(comment);
        break;
    }
    return doc;
}

// a symbol's documentation as the editor's markdown, or nothing when it has none
inline Value docValue(const Document& document, const Symbol& symbol) {
    std::string doc = docOf(document, symbol);
    if (doc.empty()) return nullptr;
    return Object{{"kind", "markdown"}, {"value", doc}};
}

// one diagnostic as the editor's, where a warning is severity 2, an error is 1, the code shows beside the message, and each note is related information pointing at its own span
inline Value diagnosticOf(const Document& document, const Diagnostic& diagnostic) {
    Array related;
    for (auto& note : diagnostic.notes) {
        related.push_back(Object{{"location", locationOf(document, note.span)}, {"message", note.message}});
    }
    return Object{{"range", rangeOf(document, diagnostic.span)}, {"severity", diagnostic.isWarning ? 2 : 1}, {"code", std::string(diagnostic.code.id)}, {"source", "cheri"}, {"message", diagnostic.message}, {"relatedInformation", std::move(related)}};
}

// every diagnostic in a document as the editor's
inline Array diagnostics(const Document& document) {
    Array result;
    // a module it imports shows its own when it's opened
    for (auto& diagnostic : document.engine.all()) {
        if (document.manager.fileAt(diagnostic.span.start) == 0) result.push_back(diagnosticOf(document, diagnostic));
    }
    return result;
}

// the quick fixes for every diagnostic that touches a range, each one an edit to the document, where a diagnostic's only fix is preferred, so the editor can apply it on its own
inline Array codeActions(const Document& document, Span range) {
    Array result;
    for (auto& diagnostic : document.engine.all()) {
        if (diagnostic.span.end < range.start || diagnostic.span.start > range.end) continue;
        for (auto& fix : diagnostic.fixes) {
            Array edits;
            for (auto& edit : fix.edits) edits.push_back(Object{{"range", rangeOf(document, edit.span)}, {"newText", edit.text}});
            result.push_back(Object{
                {"title", fix.title},
                {"kind", "quickfix"},
                {"isPreferred", diagnostic.fixes.size() == 1},
                {"diagnostics", Array{diagnosticOf(document, diagnostic)}},
                {"edit", Object{{"changes", Object{{document.uri, std::move(edits)}}}}},
            });
        }
    }
    return result;
}

// every token's color, as the editor wants them: five numbers per token, the line it's on relative to the last token's, its start relative to the last token's when they share a line, its length, its type, and its modifiers
inline Array semanticTokens(const Document& document) {
    struct Piece {
        Span span;
        TokenType type;
        uint32_t modifiers;
    };
    std::vector<Piece> pieces;
    std::string_view text = document.manager.text();
    for (auto& comment : document.comments) {
        bool isGroup = comment.length() >= 2 && text[comment.start + 1] == '#';
        pieces.push_back({comment, TokenType::Comment, isGroup ? static_cast<uint32_t>(TokenModifier::Documentation) : 0});
    }
    // a name is colored by what sema says it is, and a name sema couldn't resolve is just a variable
    std::map<size_t, const Use*> uses;
    for (auto& use : document.sema.allUses()) uses[use.span.start] = &use;
    for (auto& token : document.tokens) {
        Span span{token.loc, token.loc + token.text.size()};
        auto kind = static_cast<int>(token.kind);
        if (kind >= static_cast<int>(TokenKind::KwLet) && kind <= static_cast<int>(TokenKind::KwNan)) {
            pieces.push_back({span, TokenType::Keyword, 0});
        } else if (token.kind == TokenKind::TypeName) {
            pieces.push_back({span, TokenType::Type, 0});
        } else if (token.kind == TokenKind::IntLiteral || token.kind == TokenKind::FloatLiteral) {
            pieces.push_back({span, TokenType::Number, 0});
        } else if (token.kind == TokenKind::CharLiteral || token.kind == TokenKind::StringLiteral || token.kind == TokenKind::TextStart || token.kind == TokenKind::TextMiddle || token.kind == TokenKind::TextEnd) {
            pieces.push_back({span, TokenType::String, 0});
        } else if (token.op != nullptr) {
            pieces.push_back({span, TokenType::Operator, 0});
        } else if (token.kind == TokenKind::Identifier) {
            auto found = uses.find(token.loc);
            if (found == uses.end()) {
                pieces.push_back({span, TokenType::Variable, 0});
                continue;
            }
            const Symbol& symbol = *found->second->symbol;
            uint32_t mod = 0;
            if (found->second->isDeclaration) mod |= TokenModifier::Declaration;
            if (!symbol.isMutable() && symbol.kind != SymbolKind::Function && symbol.kind != SymbolKind::Type) mod |= TokenModifier::Readonly;
            if (symbol.kind == SymbolKind::Binding) pieces.push_back({span, TokenType::Variable, mod});
            else if (symbol.kind == SymbolKind::Param) pieces.push_back({span, TokenType::Parameter, mod});
            else if (symbol.kind == SymbolKind::Function) pieces.push_back({span, TokenType::Function, mod});
            else if (symbol.kind == SymbolKind::Type) pieces.push_back({span, TokenType::Type, mod});
            else if (symbol.kind == SymbolKind::Variant) pieces.push_back({span, TokenType::EnumMember, 0});
        }
    }
    std::sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.span.start < b.span.start; });
    Array data;
    Position previous{0, 0};
    for (auto& piece : pieces) {
        Position start = document.lines->position(piece.span.start);
        Position end = document.lines->position(piece.span.end);
        // a token is one line long, so one that runs past its line, like an unclosed string, is colored to the end of its first line
        uint32_t length = end.line == start.line ? end.character - start.character : document.lines->position(document.lines->offset({start.line, UINT32_MAX})).character - start.character;
        data.push_back(start.line - previous.line);
        data.push_back(start.line == previous.line ? start.character - previous.character : start.character);
        data.push_back(length);
        data.push_back(static_cast<int>(piece.type));
        data.push_back(piece.modifiers);
        previous = start;
    }
    return data;
}

// what a built-in type spelling means, worked out from the spelling itself: i8uw is an 8-bit unsigned integer that wraps, and f16n is IEEE half precision that can hold a NaN
inline std::string typeHelp(std::string_view type) {
    if (type == "bool") return "`true` or `false`.";
    if (type == "ascii") return "One ASCII character, 0 to 7F, held in a byte.";
    if (type == "tool") return "`true`, `false`, or `indet`, ordered `false < indet < true`, where `&&` is the minimum, `||` the maximum, and `!` swaps `true` and `false`. A condition takes a `bool`, so a `tool` is matched to decide what `indet` does.";
    if (type == "rune") return "One Unicode scalar value, 0 to 10FFFF but not the surrogates D800 to DFFF, held in 4 bytes.";
    if (type == "fool") return "A fuzzy boolean, a truth value from 0 to 1 in 256 steps, held in a byte, where `&&` is the minimum, `||` the maximum, and `*` the product.";
    if (type[0] == 'i') {
        // the width is the digits after the i, and the suffix is u for unsigned and w for wrapping
        size_t digits = 1;
        while (digits < type.size() && std::isdigit(static_cast<unsigned char>(type[digits]))) digits++;
        std::string_view suffix = type.substr(digits);
        bool isSigned = suffix.find('u') == std::string_view::npos;
        bool isWrapping = suffix.find('w') != std::string_view::npos;
        std::string behavior = isWrapping ? "that wraps on overflow, keeping the low bits like the hardware does" : "that traps on overflow";
        std::string width(type.substr(1, digits - 1));
        // 8 is the one width said with a vowel sound
        return (width == "8" ? "An " : "A ") + width + "-bit " + (isSigned ? "signed" : "unsigned") + " integer " + behavior + ".";
    }
    // a float is its encoding, then an n if it can hold a NaN
    bool isNanFree = type.back() != 'n';
    std::string_view encoding = isNanFree ? type : type.substr(0, type.size() - 1);
    std::string what;
    if (encoding == "f8" || encoding == "f8e4m3") what = "An 8-bit float with 4 exponent bits and 3 mantissa bits, E4M3, which has no infinity and reaches 448";
    else if (encoding == "f8e5m2") what = "An 8-bit float with 5 exponent bits and 2 mantissa bits, E5M2, laid out like IEEE and reaching 57344";
    else if (encoding == "f16") what = "IEEE half precision";
    else if (encoding == "f16e8m7") what = "bfloat16, a 16-bit float with f32's 8 exponent bits and 7 mantissa bits";
    else if (encoding == "f32") what = "IEEE single precision";
    else if (encoding == "f64") what = "IEEE double precision";
    else what = "IEEE quad precision";
    return what + (isNanFree ? ", which traps when an operation makes a NaN." : ", which can hold a NaN and orders it below every number.");
}

// what a keyword means, from the language's own description of it, where the ones that wait for a later feature say so
inline std::string keywordHelp(std::string_view keyword) {
    static const std::map<std::string_view, std::string> help = {
        {"let", "Declares a binding, `let x <- 5;`, or a function, `let (n :: i64) -> f -> (r :: i64) { ... }`."},
        {"type", "Defines a type, which cheri doesn't support yet."},
        {"export", "Lists what a module shares with other modules, which cheri doesn't support yet."},
        {"import", "Brings in names from another module, which cheri doesn't support yet."},
        {"match", "Picks the first arm whose pattern matches its subject, `match (x) { 0 -> { ... } _ -> { ... } }`, or, with no subject, the first arm whose guard holds."},
        {"repeat", "A loop: `repeat (x) <- xs { ... }` runs once for each element of an array or a range, where `x` views an array's element, which `(x :: mut)` writes, and is a range's value, `repeat (cond) { ... }` runs while `cond` holds, and `repeat { ... }` runs until a yield leaves it. `-| repeat` leaves a loop, and `-| x` or `-| ()` goes on to its next pass."},
        {"chunk", "A scope that runs like a block, and will get its own allocator."},
        {"unscoped", "Owns heap memory that has to be moved before its scope ends: yielded, bound somewhere else, or passed to another unscoped input. An input declared `(xs :: unscoped arr[i64])` takes over what it's given, so `xs <- grow(xs);` hands an array to a function and gets it back. Only inputs can be unscoped so far."},
        {"scoped", "An input that takes over what it's given, `(xs :: scoped arr[i64])`, so the caller's argument moves in, and frees whatever of it the function doesn't move on, the way a binding frees what it holds at the end of its scope. It's for an input the function keeps on some paths but not others, like a `Maybe` it takes apart or a value it stores only when it's new. An input with no mode borrows instead, and an `unscoped` one has to be moved on every path."},
        {"peek", "A view of a place, `let v :: peek <- xs[1];`, which reads and writes as what it views, `v <- 5` with `peek mut`, and never owns or frees it. An input or an output can be one too, `(n :: peek mut i64)`. While a view is still used, nothing it points into can be freed or moved."},
        {"mut", "Makes a binding or parameter assignable: `let x :: mut <- 0;`. Before a handle it lets the handle be rebound, and after one, `arr[mut T]`, it makes the elements mutable."},
        {"ptr", "A handle to one value on the heap, `ptr[T](value)`, never null. `p[]` reads it, `p[] <- v` writes it when it's `ptr[mut T]`, and `=` and `==` compare their values, while `addr p = addr q` asks whether two are the same memory. Freed at the end of its owner's scope."},
        {"arr", "An array: `arr[N, T]` holds N values of type T inline, like `[1, 2, 3]`, indexed from 0 by an unsigned integer as `xs[i]`, and `xs.len()` gives N. `arr[N, mut T]` lets its elements be written. `arr[n, mut T](fill)` makes n copies of fill, `arr[n, mut T]()` n defaults, and `arr[n, mut T](_)` leaves them uninitialized, as a fixed array when n is known when the program compiles, and otherwise as `arr[T]`, an array on the heap, freed at the end of its owner's scope, which `arr[T](xs)` also makes from a fixed array."},
        {"addr", "The address of a place, `addr x`, an `addr[T]`, which says whether two places are the same one, `addr xs = addr ys`, and orders them with `<`. A handle's address is what it holds: an array's elements and how many there are, or what a pointer points at. It can't be read or written through, and while it's still used, nothing it names can be freed or moved."},
        {"take", "`take(slot)` moves the value out of a place and returns it, leaving the place to be reassigned. cheri doesn't support it yet."},
        {"swap", "`swap(a, b);` exchanges the values in two places. cheri doesn't support it yet."},
        {"replace", "`replace(slot, new)` stores `new` in a place and returns what was there. cheri doesn't support it yet."},
        {"wit", "A value or obligation only the verifier sees, which is checked like any other but never runs."},
        {"assert", "Checks a condition when the program runs, and traps with its line when it's false: `assert (n > 0);`."},
        {"old", "In an output refinement, a parameter's value on entry: `{count(g) = count(old g)}`."},
        {"true", "One of the two `bool` values, or a `tool`'s or `fool`'s highest."},
        {"false", "One of the two `bool` values, or a `tool`'s or `fool`'s lowest."},
        {"indet", "The `tool` value between `false` and `true`, which says a question isn't decided."},
        {"nan", "Not a number, which only a NaN-carrying float, like `f64n`, holds. As a pattern, it matches every NaN."},
    };
    auto found = help.find(keyword);
    return found == help.end() ? "" : found->second;
}

// what a built-in word means, a type spelling or a keyword, or "" for anything else
inline std::string builtinHelp(std::string_view word) {
    // range is a name sema resolves rather than a keyword, so a binding called range still hovers as itself
    if (word == "range") return "A range of integers, characters, floats, or fools, `range[T]`, written `[0, ..., <n]` or `[0, 2, ..., 10]`, and worked out from its first element, its stride, and its end instead of stored. `r.len()` counts it, `r[i]` and `r.has(x)` read it, `repeat (i) <- r { ... }` loops over it, and `xs[a, ..., <b]` slices an array by it. A range of floats with no stride, `[0.0, ..., 1.0]`, is an interval, which can only say what it holds.";
    auto kind = lookupKeyword(word);
    if (!kind) return "";
    return *kind == TokenKind::TypeName ? typeHelp(word) : keywordHelp(word);
}

// what an attribute does, the name after an @, or "" for one cheri doesn't know
inline std::string attributeHelp(std::string_view name) {
    if (name == "test") return "Marks a function in a `.toya` file as a test, which `cheri test` runs in its own process. `traps <- \"text\"` makes it pass by trapping with a message that holds the text, and `timeout <- 5` fails it after that many seconds.";
    return "";
}

// where the editor opens the prelude, a copy of it in cheri's cache, since cheri embeds it rather than installing it
inline std::string preludePath() {
    return builtinPath("prelude.moya");
}

// the prelude as a document of its own, checked once, whose declarations show and open like the user's
inline const Document& preludeDocument() {
    static Document prelude("file://" + preludePath(), preludeSource);
    return prelude;
}

// what the prelude declares with a name, a type or a variant, or null, where a name the user's program declares is its own instead, which useAt finds first
inline const Symbol* preludeSymbol(std::string_view name) {
    for (auto& use : preludeDocument().sema.allUses()) {
        if (use.isDeclaration && use.symbol->name == name && (use.symbol->kind == SymbolKind::Type || use.symbol->kind == SymbolKind::Variant)) return use.symbol;
    }
    return nullptr;
}

// where the prelude declares a name, writing the copy the editor opens if it isn't there yet or is out of date, or null where it can't be written
inline Value preludeLocation(const Symbol& symbol) {
    if (!writeBuiltin("prelude.moya", preludeSource)) return nullptr;
    return locationOf(preludeDocument(), symbol.span);
}

// the token at an offset, or null where there's none, where an offset just past a token still counts
inline const Token* tokenAt(const Document& document, size_t offset) {
    for (auto& token : document.tokens) {
        if (token.kind != TokenKind::Eof && token.loc <= offset && offset <= token.loc + token.text.size()) return &token;
    }
    return nullptr;
}

// what a name under the cursor is, shown as its declaration in a cherimoya code block and its documentation under it, or what a built-in type or keyword means, or null where there's neither
inline Value hover(const Document& document, size_t offset) {
    const Use* use = useAt(document, offset);
    if (use == nullptr) {
        for (size_t i = 0; i < document.tokens.size(); i++) {
            auto& token = document.tokens[i];
            Span span{token.loc, token.loc + token.text.size()};
            if (span.start > offset || offset > span.end) continue;
            // a name right after an @ is an attribute, shown with its @
            bool isAttribute = i > 0 && document.tokens[i - 1].kind == TokenKind::At && document.tokens[i - 1].loc + 1 == token.loc;
            // a name the prelude declares shows as it's declared there, with what it says about it
            if (const Symbol* declared = isAttribute ? nullptr : preludeSymbol(token.text)) {
                const Document& prelude = preludeDocument();
                std::string doc = docOf(prelude, *declared);
                std::string value = "```cherimoya\n" + render(prelude, *declared) + "\n```" + (doc.empty() ? "" : "\n" + doc);
                return Object{{"contents", Object{{"kind", "markdown"}, {"value", value}}}, {"range", rangeOf(document, span)}};
            }
            std::string help = isAttribute ? attributeHelp(token.text) : builtinHelp(token.text);
            if (help.empty()) continue;
            std::string shown = (isAttribute ? "@" : "") + std::string(token.text);
            return Object{{"contents", Object{{"kind", "markdown"}, {"value", "```cherimoya\n" + shown + "\n```\n" + help}}}, {"range", rangeOf(document, span)}};
        }
        return nullptr;
    }
    // the declaration, then what the user wrote about it
    std::string doc = docOf(document, *use->symbol);
    std::string value = "```cherimoya\n" + render(document, *use->symbol) + "\n```" + (doc.empty() ? "" : "\n" + doc);
    return Object{{"contents", Object{{"kind", "markdown"}, {"value", value}}}, {"range", rangeOf(document, use->span)}};
}

// where the name under the cursor is declared, or null where there's no name
inline Value definition(const Document& document, size_t offset) {
    const Use* use = useAt(document, offset);
    // a module's name in an import opens its file, at its start
    for (auto& [import, found] : document.loaded.modules[0]->imports) {
        if (import->path.empty() || !found.file) continue;
        const Token& last = import->path.back();
        if (offset < import->path.front().loc || offset > last.loc + last.text.size()) continue;
        size_t start = document.manager.allFiles()[*found.file].start;
        return locationOf(document, Span{start, start});
    }
    // a name the prelude declares opens there
    if (use == nullptr) {
        const Token* token = tokenAt(document, offset);
        const Symbol* declared = token && token->kind == TokenKind::Identifier ? preludeSymbol(token->text) : nullptr;
        return declared ? preludeLocation(*declared) : nullptr;
    }
    return locationOf(document, use->symbol->span);
}

// every place the name under the cursor appears, with or without its declaration
inline Array references(const Document& document, size_t offset, bool includeDeclaration) {
    Array result;
    const Use* target = useAt(document, offset);
    if (target == nullptr) return result;
    for (auto& use : document.sema.allUses()) {
        if (use.symbol == target->symbol && !(use.isDeclaration && !includeDeclaration)) {
            result.push_back(locationOf(document, use.span));
        }
    }
    return result;
}

// renames the name under the cursor and every use of it, or explains why not: the new name has to be a name, it can't clash with another in the same scope, and it can't change what any use means by shadowing or being shadowed
inline Value rename(const Document& document, size_t offset, const std::string& newName, std::string& error) {
    const Use* target = useAt(document, offset);
    if (!target) {
        error = "there's no name here to rename";
        return nullptr;
    }
    const Symbol& symbol = *target->symbol;
    if (symbol.module != 0) {
        error = "'" + std::string(symbol.name) + "' is declared in another module, so rename it there";
        return nullptr;
    }
    // the new name has to lex as exactly one identifier, which rules out keywords, types, _, and anything with spaces or symbols in it
    SourceManager manager;
    manager.loadString(newName);
    DiagnosticEngine engine(manager, nullptr);
    auto tokens = Lexer(engine).lex();
    if (!(tokens.size() == 2 && tokens[0].kind == TokenKind::Identifier && tokens[1].kind == TokenKind::Eof && tokens[0].text == newName)) {
        error = "'" + newName + "' isn't a name, so it can't replace '" + std::string(symbol.name) + "'";
        return nullptr;
    }
    for (auto& other : document.sema.allSymbols()) {
        if (&other == &symbol || other.name != newName) continue;
        // types and values are named apart, so a type and a value can share a name
        if ((other.kind == SymbolKind::Type) != (symbol.kind == SymbolKind::Type)) continue;
        if (other.scope.start == symbol.scope.start && other.scope.end == symbol.scope.end) {
            error = "'" + newName + "' is already declared in the same scope";
            return nullptr;
        }
        for (auto& use : document.sema.allUses()) {
            if (use.symbol == &symbol && isVisible(document, other, use.span.start) && isInside(other.scope, symbol.scope)) {
                error = "renaming would make a use of '" + std::string(symbol.name) + "' mean the other '" + newName + "' instead";
                return nullptr;
            }
            if (use.symbol == &other && isVisible(document, symbol, use.span.start) && isInside(symbol.scope, other.scope)) {
                error = "renaming would make a use of '" + newName + "' mean the renamed '" + std::string(symbol.name) + "' instead";
                return nullptr;
            }
        }
    }
    Array edits;
    for (auto& use : document.sema.allUses()) {
        if (use.symbol == &symbol) {
            edits.push_back(Object{{"range", rangeOf(document, use.span)}, {"newText", newName}});
        }
    }
    return Object{{"changes", Object{{document.uri, std::move(edits)}}}};
}

// one function in the outline, with the functions nested in its body as its children
inline Value outlineOf(const Document& document, const FnDecl& fn);

// the names a let's pattern binds, each its own entry in the outline, where a pack's names are each of its elements'
inline void outlineOf(const Document& document, const LetStmt& let, const Pattern& pattern, Array& result) {
    if (pattern.kind == PatternKind::Pack) {
        for (auto& elem : static_cast<const PackPattern&>(pattern).elems) outlineOf(document, let, *elem.pattern, result);
        return;
    }
    if (pattern.kind != PatternKind::Binder) return;
    auto& binder = static_cast<const BinderPattern&>(pattern);
    if (!binder.decl) return;
    result.push_back(Object{{"name", std::string(binder.name.text)}, {"detail", render(document, *binder.decl)}, {"kind", 13}, {"range", rangeOf(document, let.span)}, {"selectionRange", rangeOf(document, binder.span)}});
}

// the functions and bindings among some statements, looking through attributes, for the outline
inline Array outlineOf(const Document& document, const std::vector<std::unique_ptr<Stmt>>& stmts) {
    Array result;
    for (auto& stmt : stmts) {
        const Stmt* top = stmt.get();
        while (top && top->kind == StmtKind::Attr) top = static_cast<const AttrStmt&>(*top).target.get();
        if (!top) continue;
        if (top->kind == StmtKind::Decl) {
            auto& decl = *static_cast<const DeclStmt&>(*top).decl;
            // a function sema declared, which is one whose decl is set, is its own entry
            if (decl.kind == DeclKind::Fn && static_cast<const FnDecl&>(decl).decl) result.push_back(outlineOf(document, static_cast<const FnDecl&>(decl)));
            // a type sema defined is its own entry, kind 23, a struct
            if (decl.kind == DeclKind::Type && static_cast<const TypeDecl&>(decl).named) {
                const Symbol& symbol = *static_cast<const TypeDecl&>(decl).named->symbol;
                result.push_back(Object{{"name", std::string(symbol.name)}, {"detail", render(document, symbol)}, {"kind", 23}, {"range", rangeOf(document, decl.span)}, {"selectionRange", rangeOf(document, symbol.span)}});
            }
        } else if (top->kind == StmtKind::Let) {
            auto& let = static_cast<const LetStmt&>(*top);
            outlineOf(document, let, *let.pattern, result);
        }
    }
    return result;
}

inline Value outlineOf(const Document& document, const FnDecl& fn) {
    Array children = fn.body ? outlineOf(document, fn.body->stmts) : Array{};
    // kind 12 is a function, its range is the whole declaration, and its selection is the name, which is where the cursor jumps
    return Object{{"name", std::string(fn.name.text)}, {"detail", render(document, *fn.decl)}, {"kind", 12}, {"range", rangeOf(document, fn.span)}, {"selectionRange", rangeOf(document, fn.decl->span)}, {"children", std::move(children)}};
}

// the outline: every top-level function and binding, with nested functions under the function around them
inline Array documentSymbols(const Document& document) {
    return outlineOf(document, document.program);
}

// everything that could be typed at the cursor: the names visible there, each with its documentation, then keywords and types, where a name whose type is what the position expects comes first, and a function counts when calling it gives that type
inline Array completion(const Document& document, size_t offset) {
    // the narrowest expected type around the cursor, which is the one for the position it's actually in
    const Expectation* expected = nullptr;
    for (auto& expectation : document.sema.allExpectations()) {
        if (expectation.span.start <= offset && expectation.span.end >= offset && (expected == nullptr || isInside(expectation.span, expected->span))) expected = &expectation;
    }
    // a name visible in more than one scope means the innermost one
    std::map<std::string_view, const Symbol*> visible;
    for (auto& symbol : document.sema.allSymbols()) {
        if (isVisible(document, symbol, offset)) {
            // a later symbol only replaces the kept one when it's declared further in, so an outer name declared later can't hide an inner one
            auto found = visible.find(symbol.name);
            if (found == visible.end() || isInside(symbol.scope, found->second->scope)) visible[symbol.name] = &symbol;
        }
    }
    // what it imports can be named anywhere in it, unless a name of its own hides it
    for (const Symbol* symbol : document.sema.allImported()) visible.emplace(symbol->name, symbol);
    Array result;
    for (auto& [name, symbol] : visible) {
        // what the name gives, where a function gives what calling it does, so it fits when its return type is the expected one
        SemaType* gives = symbol->kind == SymbolKind::Function ? static_cast<FunctionSemaType*>(symbol->type)->returns : symbol->type;
        bool fits = expected && gives == expected->type;
        // kind 3 is a function, 22 a struct, which is the nearest a defined type has, 20 an enum member, which a variant is, and 6 a variable
        int kind = symbol->kind == SymbolKind::Function ? 3 : symbol->kind == SymbolKind::Type ? 22 : symbol->kind == SymbolKind::Variant ? 20 : 6;
        Object item{{"label", std::string(name)}, {"kind", kind}, {"detail", render(document, *symbol)}, {"sortText", (fits ? "0" : "1") + std::string(name)}};
        Value doc = docValue(document, *symbol);
        if (doc.kind() != Value::Null) item["documentation"] = std::move(doc);
        result.push_back(std::move(item));
    }
    for (auto& [word, kind] : keywordTable()) {
        Object documentation{{"kind", "markdown"}, {"value", builtinHelp(word)}};
        result.push_back(Object{{"label", std::string(word)}, {"kind", kind == TokenKind::TypeName ? 22 : 14}, {"sortText", "2" + std::string(word)}, {"documentation", std::move(documentation)}});
    }
    return result;
}

// the signature of the call the cursor is in, the innermost one, with the parameter the cursor is at highlighted, and the function's and each parameter's documentation, or null outside any call
inline Value signatureHelp(const Document& document, size_t offset) {
    const Call* call = nullptr;
    for (auto& candidate : document.sema.allCalls()) {
        if (candidate.span.start < offset && offset <= candidate.span.end && (!call || isInside(candidate.span, call->span))) call = &candidate;
    }
    if (!call) return nullptr;
    const Symbol& function = *call->function;
    std::string label = render(document, function);
    // each parameter is a range of the label, found in order, so a parameter's text that also appears earlier can't be found twice
    Array parameters;
    size_t from = label.find('(') + 1;
    for (size_t i = 0; i < function.function->inputs.size(); i++) {
        std::string text = inputText(document, function, i);
        size_t at = label.find(text, from);
        Object parameter{{"label", Array{static_cast<int64_t>(at), static_cast<int64_t>(at + text.size())}}};
        // a function that was never checked, like one of a module that failed, has no symbols for its inputs
        const Symbol* input = function.function->inputs[i].decl;
        Value doc = input ? docValue(document, *input) : Value(nullptr);
        if (doc.kind() != Value::Null) parameter["documentation"] = std::move(doc);
        parameters.push_back(std::move(parameter));
        from = at + text.size();
    }
    // the cursor is at the input of the argument it's in, and between arguments, at the first input that no argument before it goes to, which is where the next unnamed argument would go
    size_t active = 0;
    std::vector<bool> isFilled(parameters.size(), false);
    std::optional<size_t> inside;
    for (auto& arg : call->args) {
        if (arg.span.start <= offset && offset <= arg.span.end) inside = arg.input;
        if (arg.span.end < offset && arg.input) isFilled[*arg.input] = true;
    }
    while (active < isFilled.size() && isFilled[active]) active++;
    if (inside) active = *inside;
    if (!parameters.empty()) active = std::min(active, parameters.size() - 1);
    Object signature{{"label", label}, {"parameters", std::move(parameters)}};
    Value doc = docValue(document, function);
    if (doc.kind() != Value::Null) signature["documentation"] = std::move(doc);
    return Object{
        {"signatures", Array{std::move(signature)}},
        {"activeSignature", 0},
        {"activeParameter", static_cast<int64_t>(active)},
    };
}

// how many lines a scope has to span before its closing brace is labeled, since a short one's opening is still in view
inline constexpr uint32_t labelLines = 10;

// checks whether nothing but spaces and a comment follows an offset on its line, so a hint there sits at the end of the line
inline bool endsLine(std::string_view text, size_t offset) {
    while (offset < text.size() && (text[offset] == ' ' || text[offset] == '\t')) offset++;
    return offset == text.size() || text[offset] == '\n' || text[offset] == '\r' || text[offset] == '#';
}

// the hints the editor draws into the code in a range, in order: the type of every binding that wasn't given one, which double-clicking writes in, the input each unnamed argument goes to, unless the argument is a name that already says so, the defaults a call leaves out, the type of each step of a pipe spread over lines, at the end of its line, and the name of a long function or named scope after its closing brace
inline Array inlayHints(const Document& document, Span range) {
    std::string_view text = document.manager.text();
    std::vector<std::pair<size_t, Object>> hints;
    // kind 1 is a type and kind 2 a parameter, and padding puts a space between the hint and the code on that side
    auto add = [&](size_t offset, const std::string& label, Object hint) {
        hint["position"] = positionAt(document, offset);
        hint["label"] = label;
        hints.push_back({offset, std::move(hint)});
    };
    for (auto* symbol : document.sema.allInferred()) {
        std::string label = ":: " + symbol->type->toString();
        Object edit{{"range", rangeOf(document, Span{symbol->span.end, symbol->span.end})}, {"newText", " " + label}};
        add(symbol->span.end, label, Object{{"kind", 1}, {"paddingLeft", true}, {"textEdits", Array{std::move(edit)}}});
    }
    for (auto& call : document.sema.allCalls()) {
        auto& inputs = call.function->function->inputs;
        std::vector<bool> isFilled(inputs.size(), false);
        for (size_t i = 0; i < call.args.size(); i++) {
            auto& arg = call.args[i];
            if (arg.input) isFilled[*arg.input] = true;
            // a pipe's value sits outside the parentheses, and a named argument already says where it goes
            if ((call.isPipe && i == 0) || arg.isNamed || !arg.input) continue;
            std::string name(inputs[*arg.input].name.text);
            if (text.substr(arg.span.start, arg.span.length()) == name) continue;
            Object hint{{"kind", 2}, {"paddingRight", true}};
            // naming an argument is only valid when every argument after it is named too, so only then does double-clicking write it in
            bool isLastUnnamed = std::all_of(call.args.begin() + i + 1, call.args.end(), [](const CallArg& later) { return later.isNamed; });
            if (isLastUnnamed) hint["textEdits"] = Array{Object{{"range", rangeOf(document, Span{arg.span.start, arg.span.start})}, {"newText", name + " <- "}}};
            add(arg.span.start, name + " <-", std::move(hint));
        }
        // the defaults a call leaves out go before its ), after a comma when there are arguments inside the parentheses
        if (!call.close) continue;
        std::string left;
        for (size_t i = 0; i < inputs.size(); i++) {
            if (!isFilled[i] && inputs[i].fallback) left += (left.empty() ? "" : ", ") + std::string(inputs[i].name.text) + " <- " + excerpt(document, inputs[i].fallback->span);
        }
        bool hasInside = call.args.size() > (call.isPipe ? 1 : 0);
        if (!left.empty()) add(*call.close, (hasInside ? ", " : "") + left, Object{{"kind", 2}});
    }
    auto& steps = document.sema.allSteps();
    for (auto& step : steps) {
        // a chain's steps all start where it does, and the last one gives the whole pipe's value, which shows wherever that goes, so only a step another one continues gets a hint
        bool isContinued = std::any_of(steps.begin(), steps.end(), [&](const Step& other) { return other.span.start == step.span.start && other.span.end > step.span.end; });
        if (isContinued && endsLine(text, step.span.end)) add(step.span.end, ":: " + step.type->toString(), Object{{"kind", 1}, {"paddingLeft", true}});
    }
    for (auto& label : document.sema.allLabels()) {
        if (document.lines->position(label.span.end).line - document.lines->position(label.span.start).line + 1 < labelLines) continue;
        add(label.span.end, "# " + std::string(label.name), Object{{"paddingLeft", true}});
    }
    std::stable_sort(hints.begin(), hints.end(), [](auto& a, auto& b) { return a.first < b.first; });
    Array result;
    for (auto& [offset, hint] : hints) {
        if (range.start <= offset && offset <= range.end) result.push_back(std::move(hint));
    }
    return result;
}

// a Run test lens above every test, on its name, whose command the editor runs as cherimoya.runTest with the document and the test's name, which runs just that test
inline Array codeLenses(const Document& document) {
    Array result;
    for (auto& test : document.sema.allTests()) {
        Object command{{"title", "Run test"}, {"command", "cherimoya.runTest"}, {"arguments", Array{document.uri, test.name}}};
        result.push_back(Object{{"range", rangeOf(document, Span{test.fn->name.loc, test.fn->name.loc + test.fn->name.text.size()})}, {"command", std::move(command)}});
    }
    return result;
}
