#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "parser.hpp"
#include "program.hpp"
#include "sema.hpp"

// a position the way the editor counts it: a line and a column from 0, where the column counts UTF-16 code units, since that's how VS Code measures text
struct Position {
    uint32_t line;
    uint32_t character;
};

// where every line of a text starts, which turns byte offsets into positions and back
class LineIndex {
    std::string_view text;
    std::vector<size_t> starts;

    // how many UTF-16 code units a UTF-8 byte adds: a continuation byte adds none, a 4-byte character's lead byte adds a surrogate pair, and anything else adds one
    static uint32_t units(unsigned char byte) {
        if ((byte & 0xC0) == 0x80) return 0;
        return byte >= 0xF0 ? 2 : 1;
    }
public:
    explicit LineIndex(std::string_view t) : text(t) {
        starts.push_back(0);
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '\n') starts.push_back(i + 1);
        }
    }

    // the position of a byte offset, found by the last line starting at or before it
    Position position(size_t offset) const {
        offset = std::min(offset, text.size());
        size_t line = std::upper_bound(starts.begin(), starts.end(), offset) - starts.begin() - 1;
        uint32_t character = 0;
        for (size_t i = starts[line]; i < offset; i++) character += units(text[i]);
        return {static_cast<uint32_t>(line), character};
    }

    // the byte offset of a position, where a position past a line's end is that line's end and a line past the last is the end of the text
    size_t offset(Position position) const {
        if (position.line >= starts.size()) return text.size();
        size_t i = starts[position.line];
        uint32_t character = 0;
        while (i < text.size() && text[i] != '\n' && character < position.character) {
            character += units(text[i]);
            i++;
            while (i < text.size() && units(text[i]) == 0) i++;
        }
        return i;
    }
};

// the path a file's URI names, with its %20s read back, or nothing for one that isn't a file, like an editor's unsaved one
inline std::string pathOf(const std::string& uri) {
    if (uri.compare(0, 7, "file://") != 0) return "";
    std::string path;
    for (size_t i = 7; i < uri.size(); i++) {
        bool isEscape = uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(static_cast<unsigned char>(uri[i + 1])) && std::isxdigit(static_cast<unsigned char>(uri[i + 2]));
        path += isEscape ? static_cast<char>(std::stoi(uri.substr(i + 1, 2), nullptr, 16)) : uri[i];
        if (isEscape) i += 2;
    }
    return path;
}

// the URI of a file's path, with what a URI can't hold escaped
inline std::string uriOf(const std::string& path) {
    static const char* digits = "0123456789ABCDEF";
    std::string uri = "file://";
    for (unsigned char c : path) {
        if (std::isalnum(c) || std::strchr("/-._~:", c)) uri += static_cast<char>(c);
        else uri += std::string("%") + digits[c >> 4] + digits[c & 15];
    }
    return uri;
}

// one version of an open document and everything the front end learned about it and the modules it imports, which owns the text that its tokens, its tree, and its symbols all point into
class Document {
    // loads the document and what it imports
    static Program load(DiagnosticEngine& engine, const std::string& uri, const std::string& text, Program::Reader reader) {
        Program loaded;
        loaded.load(engine, pathOf(uri), text, std::move(reader));
        return loaded;
    }
public:
    std::string uri;
    SourceManager manager;
    // the server prints nothing, since its stdout carries the protocol, so diagnostics are only recorded
    DiagnosticEngine engine{manager, nullptr};
    Program loaded;
    // the document's own, where the modules it imports have theirs
    std::vector<Token>& tokens;
    std::vector<Span>& comments;
    std::vector<std::unique_ptr<Stmt>>& program;
    Sema sema{engine};
    std::unique_ptr<LineIndex> lines;

    // runs the whole front end over a version of the document, as a file of tests when it's a .toya, and as a module otherwise, since the editor's open file isn't always the program's
    Document(std::string u, const std::string& text, Program::Reader reader = readFile)
        : uri(std::move(u)), loaded(load(engine, uri, text, std::move(reader))), tokens(loaded.main().tokens), comments(loaded.main().comments), program(loaded.main().program) {
        bool isTests = uri.size() >= 5 && uri.compare(uri.size() - 5, 5, ".toya") == 0;
        sema.check(loaded.units(), isTests ? Role::Tests : Role::Module);
        sema.keepMain(size());
        lines = std::make_unique<LineIndex>(manager.text());
    }

    // how long the document's own text is, which comes before what it imports
    size_t size() const { return manager.allFiles()[0].end; }

    // the offset of a position in the document, which a position past its end is at the end of
    size_t offset(Position position) const { return std::min(lines->offset(position), size()); }

    // the module an offset is in, which is the document for one of its own
    const Module& moduleAt(size_t at) const { return *loaded.modules[manager.fileAt(at)]; }
};
