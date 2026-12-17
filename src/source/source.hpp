#pragma once

#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// we use byte offsets as our locations
using SourceLoc = size_t;
// a line and a column, both counted from 1
struct LineCol { uint32_t line, col; };

// one file of a program's source: the module it is, where it was read from, and where its text is in the source manager's, which holds every file's
struct SourceFile {
    std::string module;
    std::string path;
    size_t start;
    size_t end;
};

// the text of a whole file, or nothing when it can't be read, like a missing file or a directory
inline std::optional<std::string> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return std::nullopt;
    file.seekg(0, std::ios::end);
    std::streamsize size = file.tellg();
    if (size < 0) return std::nullopt;
    file.seekg(0, std::ios::beg);
    std::string text(size, '\0');
    file.read(&text[0], size);
    if (!file) return std::nullopt;
    return text;
}

// source manager holds code, every file of a program one after another, the one being built first, so an offset alone says which file it's in
class SourceManager {
    std::string code;
    std::vector<SourceFile> files{{"", "", 0, 0}};
public:
    // loads string as code
    void loadString(const std::string& src) {
        code = src;
        files = {{"", "", 0, code.size()}};
    }
    // reads a file and loads its contents as code, or no code when it can't be read
    void loadFile(const std::string& path) {
        loadString(readFile(path).value_or(""));
        files[0].path = path;
    }
    // loads several files, each with its text, with a newline between each two, so no token runs from one into the next
    void loadFiles(std::vector<std::pair<SourceFile, std::string>> sources) {
        code = "";
        files.clear();
        for (auto& [file, text] : sources) {
            if (!files.empty()) code += '\n';
            file.start = code.size();
            code += text;
            file.end = code.size();
            files.push_back(std::move(file));
        }
    }
    std::string_view text() const { return code; }
    const std::vector<SourceFile>& allFiles() const { return files; }
    // which file an offset is in, by its number, where the one being built is 0
    size_t fileAt(SourceLoc loc) const {
        size_t i = files.size() - 1;
        while (i > 0 && files[i].start > loc) i--;
        return i;
    }
    // converts byte offset to line + col (1-indexed) in its file
    LineCol getLineCol(SourceLoc loc) {
        auto lineCol = LineCol{1, 1};
        // at every newline, reset col and increment line
        for (size_t i = files[fileAt(loc)].start; i < loc; i++) {
            if (code[i] == '\n') {
                lineCol.line++;
                lineCol.col = 1;
            } else {
                lineCol.col++;
            }
        }
        return lineCol;
    }
    // gets n-th line of code in one file
    std::string_view getLineN(uint32_t n, size_t file = 0) {
        std::string_view text = std::string_view(code).substr(files[file].start, files[file].end - files[file].start);
        size_t pos = 0;
        for (uint32_t i = 1; i < n; i++) {
            size_t nextPos = text.find('\n', pos);
            if (nextPos == std::string_view::npos) return std::string_view();
            pos = nextPos + 1;
        }
        size_t lineEnd = text.find('\n', pos);
        if (lineEnd == std::string_view::npos) lineEnd = text.size();
        return text.substr(pos, lineEnd - pos);
    }
};
