#pragma once

#include "core.hpp"

// a type name from another language, or one cherimoya used to have, like int, u8, double, string, or boolf, or nothing for any other name
inline std::optional<Sema::TypeHabit> Sema::typeHabit(std::string_view name) {
    const std::string integers = "'[T :: Int]' takes any integer";
    const std::string floats = "'[T :: Float]' takes any float";
    // an integer by its width and sign, named the way cherimoya names it
    auto integer = [&](unsigned bits, bool isSigned) {
        std::string width = std::to_string(bits);
        return TypeHabit{"i" + width + (isSigned ? "" : "u"), (bits == 8 ? "an " : "a ") + width + "-bit " + (isSigned ? "signed" : "unsigned") + " integer", integers};
    };
    if (name == "int" || name == "long" || name == "isize") return integer(64, true);
    if (name == "short") return integer(16, true);
    if (name == "byte") return integer(8, false);
    if (name == "unsigned") return integer(32, false);
    if (name == "usize" || name == "size_t") return integer(64, false);
    // Rust's u8 through u128, and C's int8_t through uint64_t
    for (unsigned bits : {8u, 16u, 32u, 64u, 128u}) {
        std::string width = std::to_string(bits);
        if (name == "u" + width || name == "uint" + width + "_t") return integer(bits, false);
        if (name == "int" + width + "_t") return integer(bits, true);
    }
    if (name == "float" || name == "double") return TypeHabit{"f64", "a 64-bit float", floats};
    if (name == "char") return TypeHabit{"ascii", "an ASCII character", "'[T :: Char]' takes 'ascii' or 'rune'"};
    if (name == "boolf") return TypeHabit{"fool", "a fuzzy boolean", ""};
    if (name == "boolean") return TypeHabit{"bool", "a boolean", ""};
    if (name == "string" || name == "str") return TypeHabit{"arr[i8u]", "a string of UTF-8 bytes", "'arr[ascii]' and 'arr[rune]' are the other kinds, and 'arr[C]' with '[C :: Char]' takes either"};
    return std::nullopt;
}

// what a protocol for a kind of value takes, and what to write where it's used as a type, which it can't be yet, or nothing for any other name
inline std::optional<std::pair<std::string, std::string>> Sema::protocolTakes(std::string_view name) {
    auto bounded = [&](std::string takes, std::string protocol, std::string like) {
        return std::pair<std::string, std::string>{takes, "bound a type parameter by it, like '[T :: " + protocol + "]', or use a type like '" + like + "'"};
    };
    if (name == "Int") return bounded("any signed integer", "Int", "i64");
    if (name == "IntU") return bounded("any unsigned integer", "IntU", "i64u");
    if (name == "IntW") return bounded("any signed wrapping integer", "IntW", "i64w");
    if (name == "IntUW") return bounded("any unsigned wrapping integer", "IntUW", "i64uw");
    if (name == "Integer") return bounded("any integer", "Integer", "i64");
    if (name == "Float") return bounded("any float", "Float", "f64");
    if (name == "FloatN") return bounded("any float that can be NaN", "FloatN", "f64n");
    if (name == "Floating") return bounded("any float, NaN or not", "Floating", "f64");
    if (name == "Char") return bounded("'ascii' or 'rune'", "Char", "ascii");
    if (name == "String") return std::pair<std::string, std::string>{"any kind of string", "take an 'arr[C]' with '[C :: Char]', or use 'arr[i8u]', 'arr[ascii]', or 'arr[rune]'"};
    if (name == "Signed") return std::pair<std::string, std::string>{"any signed integer", "bound a type parameter by 'Int', or use a type like 'i64'"};
    if (name == "Unsigned") return std::pair<std::string, std::string>{"any unsigned integer", "bound a type parameter by 'IntU', or use a type like 'i64u'"};
    return std::nullopt;
}

// reports a type named the way another language names it, showing the binding, input, call, or type around it rewritten, with a fix, and gives the type it meant, so nothing after it cascades
inline SemaType* Sema::habitType(std::string_view name, const TypeHabit& habit, Span span) {
    Span around = habitSpan ? *habitSpan : outerType;
    std::string text = textOf(around);
    // a long or multi-line binding would bury the name, so the message shows only the name then
    if (span.start < around.start || span.end > around.end || text.size() > 80 || text.find('\n') != std::string::npos) around = span;
    std::string shown(textOf(around));
    shown.replace(span.start - around.start, span.end - span.start, habit.fixed);
    std::vector<Note> notes;
    if (!habit.protocol.empty()) notes.push_back({habit.protocol, span});
    engine.printError(codes::typeHabit, "cherimoya uses '" + habit.fixed + "' for " + habit.what + " instead of '" + std::string(name) + "' as follows: '" + shown + "'", span, notes,
        {{"Write '" + habit.fixed + "'", {{span, habit.fixed}}}});
    if (IntSemaType* integer = context.intType(habit.fixed)) return integer;
    if (FloatSemaType* floating = context.floatType(habit.fixed)) return floating;
    if (habit.fixed == "ascii") return context.semaAscii;
    if (habit.fixed == "fool") return context.semaFool;
    if (habit.fixed == "bool") return context.semaBool;
    return context.handleType(HandleKind::Array, context.intType("i8u"));
}

// checks whether a name is what another language calls a length: length, size, or count
inline bool Sema::isLengthName(std::string_view name) {
    return name == "length" || name == "size" || name == "count";
}

// reports len(xs) or xs |> len, the way a language where len is a function writes it, with a fix that calls the method instead, where anything but a name, a call, an index, or a literal goes in parentheses before its dot
inline SemaType* Sema::lenFunction(Expr& callee, const std::vector<Argument>& args, Span span, bool isPipe) {
    for (auto& arg : args) checkExpr(*arg.value);
    std::string fixed;
    std::vector<Edit> edits;
    if (isPipe) {
        fixed = textOf({span.start, callee.span.start}) + ".len" + textOf({callee.span.end, span.end});
        edits.push_back({callee.span, ".len"});
    } else {
        Expr& object = *args[0].value;
        bool isAtom = object.kind == ExprKind::Identifier || object.kind == ExprKind::Call || object.kind == ExprKind::Index || object.kind == ExprKind::Member || isLiteral(object);
        fixed = (isAtom ? textOf(object.span) : "(" + textOf(object.span) + ")") + ".len()";
        edits.push_back({span, fixed});
    }
    engine.printError(codes::lenFunction, "cherimoya uses a method for an array's length instead of a function as follows: '" + fixed + "'", callee.span, {}, {{"Call the method, '" + fixed + "'", edits}});
    return context.semaError;
}

// reports range(n), range(a, b), or range(a, b, s), the way Python counts, with a fix that writes the range it means, where a negative step counts down, so it stops above b
inline SemaType* Sema::rangeFunction(const std::vector<Argument>& args, Span span) {
    for (auto& arg : args) checkExpr(*arg.value);
    std::string from = args.size() == 1 ? "0" : textOf(args[0].value->span);
    std::string to = textOf(args[args.size() == 1 ? 0 : 1].value->span);
    std::string fixed = "[" + from + ", ..., <" + to + "]";
    if (args.size() == 3) {
        // a negative step counts down, so it's subtracted and stops above b
        Expr& step = *args[2].value;
        auto value = constantOf(step);
        bool isDown = value && *value < 0;
        std::string stride = isDown && step.kind == ExprKind::Unary ? " - " + textOf(static_cast<UnaryExpr&>(step).operand->span) : " + " + textOf(step.span);
        fixed = "[" + from + ", " + from + stride + ", ..., " + (isDown ? ">" : "<") + to + "]";
    }
    engine.printError(codes::rangeFunction, "cherimoya uses a range for counting instead of a function as follows: '" + fixed + "'", span, {}, {{"Write it as '" + fixed + "'", {{span, fixed}}}});
    return context.semaError;
}
