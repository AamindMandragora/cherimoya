#pragma once

#include "core.hpp"

// the module std.io is, or null when the program doesn't have it
inline Scope* Sema::ioScope() {
    auto& files = engine.getManager().allFiles();
    for (size_t i = 0; i < files.size(); i++) {
        if (files[i].module == "std.io" && moduleScopes.count(i)) return moduleScopes.at(i).get();
    }
    return nullptr;
}

// checks scan("{x :: i64}, {y :: i64}"), and scanl, fscan, and fscanl, which read a record of the values the format names, or gives null where the name is another function
inline SemaType* Sema::checkScan(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span) {
    if (callee.kind != ExprKind::Identifier) return nullptr;
    std::string_view name = static_cast<IdentifierExpr&>(callee).name;
    bool isFile = name == "fscan" || name == "fscanl";
    if (name != "scan" && name != "scanl" && !isFile) return nullptr;
    Scope* io = ioScope();
    auto own = scope->lookupFunctions(name);
    if (!io || own.size() != 1 || io->localFunctions(name).empty() || own[0] != io->localFunctions(name).front()) return nullptr;
    uses.push_back({callee.span, own[0], false});
    callee.type = own[0]->type;
    size_t wanted = isFile ? 2 : 1;
    if (args.size() != wanted || std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); })) {
        for (auto& arg : args) checkExpr(*arg.value);
        engine.printError(codes::argumentCount, "cherimoya expected " + std::string(isFile ? "a file and a format" : "a format") + " in the call to '" + std::string(name) + "', got " + std::to_string(args.size()) + " values instead", span);
        return context.semaError;
    }
    ScanCall made;
    made.isLine = name == "scanl" || name == "fscanl";
    SemaType* file = asNamed(io->lookupType("File"));
    if (isFile) {
        made.file = args[0].value;
        SemaType* given = checkPlace(*made.file);
        if (isPoisoned(given)) return context.semaError;
        if (unview(given) != file) {
            mismatch(file, given, made.file->span);
            return context.semaError;
        }
    } else {
        made.input = io->lookup("stdin");
    }
    Expr& format = *args.back().value;
    std::vector<std::unique_ptr<Expr>> none;
    if (format.kind == ExprKind::StringLiteral) {
        made.pieces.push_back(stringLiteralValue(static_cast<StringLiteralExpr&>(format).literal));
    } else if (format.kind == ExprKind::Text) {
        for (auto piece : static_cast<TextExpr&>(format).pieces) made.pieces.push_back(textOfContents(piece));
    } else {
        checkExpr(format);
        engine.printError(codes::scanFormat, "cherimoya requires a scan's format to be written where it's called, please write it as a string, like '" + std::string(name) + "(\"{x :: i64}\")', since what it reads is worked out from it", format.span);
        return context.semaError;
    }
    // each value names a field and says its type, which has to be Scannable
    std::vector<SemaType*> types;
    std::vector<std::string> names;
    auto& values = format.kind == ExprKind::Text ? static_cast<TextExpr&>(format).values : none;
    bool isWrong = false;
    for (auto& value : values) {
        auto* annotated = value->kind == ExprKind::Ann ? static_cast<AnnExpr*>(value.get()) : nullptr;
        if (!annotated || annotated->expr->kind != ExprKind::Identifier) {
            engine.printError(codes::scanFormat, "cherimoya requires each value in a scan's format to be a name and its type, please write it like '{x :: i64}', since that's the field it's read into", value->span);
            isWrong = true;
            continue;
        }
        std::string field(static_cast<IdentifierExpr&>(*annotated->expr).name);
        SemaType* type = resolveType(*annotated->annotation);
        annotated->type = type;
        annotated->expr->type = type;
        if (isPoisoned(type)) {
            isWrong = true;
            continue;
        }
        if (std::find(names.begin(), names.end(), field) != names.end()) {
            engine.printError(codes::scanFormat, "cherimoya requires each value in a scan's format to have a name of its own, please rename this '" + field + "'", annotated->expr->span);
            isWrong = true;
            continue;
        }
        if (!isReadable(type)) {
            Given following;
            following.types[protocols[scanProtocol].params[0]->type] = type;
            requireFollows(type, scanProtocol, following, annotated->annotation->span);
            isWrong = true;
            continue;
        }
        Symbol* reader = scanning == 0 ? readerOf(type, value->span) : nullptr;
        made.readers.push_back(reader);
        made.isWords.push_back(stringElement(type) != nullptr);
        types.push_back(type);
        names.push_back(field);
    }
    if (isWrong) return context.semaError;
    format.type = textType();
    SemaType* record = context.recordType(types, names);
    SemaType* why = io->lookupType("ScanError");
    SemaType* result = context.maybeType(record, why);
    for (std::string_view part : {"isEnded", "matchPiece", "word", "endLine", "skipLine"}) made.parts.push_back(io->localFunctions(part).front());
    for (Symbol* part : made.parts) callsFunction(part);
    for (Symbol* reader : made.readers) callsFunction(reader);
    if (scanning == 0) scanCalls[&call] = std::move(made);
    return result;
}
