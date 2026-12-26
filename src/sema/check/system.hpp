#pragma once

#include "core.hpp"

// the system calls a standard module can make, where each input is one of these, and the numbers are Linux's:
// 'i' an integer, where 'm', 'n', and 't' can also be fixed arrays, 'b' bytes the system reads, as their address and then how many there are, 'p' a path, bytes ending in a 0, as their address,
// 'm' bytes the system writes, as their address and how many there are, 'n' C ints the system writes, as their address, 't' integers the system reads, as their address,
// 'l' strings ending in a 0, as the address of a list of their addresses ending in a null, and 'e' the environment the program started with, which isn't an argument
inline const Sema::SystemCall* Sema::systemCall(std::string_view name) {
    static const SystemCall calls[] = {
        // files
        {"read", "im", 0, 63}, {"write", "ib", 1, 64}, {"openat", "ipii", 257, 56}, {"close", "i", 3, 57}, {"lseek", "iii", 8, 62}, {"dup3", "iii", 292, 24}, {"pipe2", "ni", 293, 59},
        // folders
        {"getcwd", "m", 79, 17}, {"chdir", "p", 80, 49}, {"mkdirat", "ipi", 258, 34}, {"unlinkat", "ipi", 263, 35}, {"renameat2", "ipipi", 316, 276},
        // processes
        {"clone", "iiiii", 56, 220}, {"execve", "ple", 59, 221}, {"wait4", "inii", 61, 260}, {"exit_group", "i", 231, 94, true}, {"kill", "ii", 62, 129}, {"getpid", "", 39, 172}, {"getppid", "", 110, 173}, {"nanosleep", "ti", 35, 101},
    };
    for (auto& call : calls) if (name == call.name) return &call;
    return nullptr;
}

// the type an argument of a system call's input has, or null for one that isn't an argument
inline SemaType* Sema::systemInputType(char input) {
    switch (input) {
        case 'i': return context.semaI64;
        case 'n': return context.handleType(HandleKind::Array, context.intType("i32"));
        case 't': return context.handleType(HandleKind::Array, context.semaI64);
        case 'l': return context.handleType(HandleKind::Array, textType());
        case 'e': return nullptr;
        default: return textType();
    }
}

// checks syscall("write", file, bytes), which asks the system for something and gives back its answer, below 0 when it couldn't, or gives null outside the standard modules, where the name means nothing
inline SemaType* Sema::checkSyscall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span) {
    if (callee.kind != ExprKind::Identifier || static_cast<IdentifierExpr&>(callee).name != "syscall" || scope->lookup("syscall")) return nullptr;
    auto& files = engine.getManager().allFiles();
    bool isStandard = currentModule < files.size() && files[currentModule].module.compare(0, 4, "std.") == 0;
    if (!isStandard && !madeSyscalls.count(&call)) return nullptr;
    bool isNamed = !args.empty() && args[0].value->kind == ExprKind::StringLiteral;
    const SystemCall* asked = isNamed ? systemCall(stringLiteralValue(static_cast<StringLiteralExpr&>(*args[0].value).literal)) : nullptr;
    std::string inputs = asked ? asked->inputs : "";
    inputs.erase(std::remove(inputs.begin(), inputs.end(), 'e'), inputs.end());
    if (!asked || args.size() != inputs.size() + 1) {
        engine.printError(codes::undeclaredName, "cherimoya requires a system call it knows with each of its inputs, please add it to 'systemCall' in the compiler", span);
        return context.semaError;
    }
    for (size_t i = 1; i < args.size(); i++) {
        Expr& arg = *args[i].value;
        SemaType* wanted = systemInputType(inputs[i - 1]);
        SemaType* given = checkExpr(arg, wanted);
        if (isPoisoned(given)) return context.semaError;
        // what's only an address and a count can be a fixed array too, whose elements are where it is
        ArraySemaType* fixed = std::string_view("mnt").find(inputs[i - 1]) != std::string_view::npos ? asArray(unview(given)) : nullptr;
        bool isFixed = fixed && !fixed->sizeParam && fixed->element == elementOf(wanted);
        if (!isFixed && !isCompatible(wanted, given, &arg)) {
            mismatch(wanted, given, arg.span);
            return context.semaError;
        }
        // what the system writes has to be writable where it comes from
        bool isWritten = inputs[i - 1] == 'm' || inputs[i - 1] == 'n';
        auto place = placeLevels(arg);
        if (isWritten && pathsOf(arg) && (place.size() < 2 || !place[1])) {
            engine.printError(codes::passImmutable, "cherimoya requires the elements of '" + textOf(arg.span) + "' to be mutable to pass it to 'syscall', please declare it as '" + writableAt(arg.type, 0) + "'", arg.span);
            return context.semaError;
        }
    }
    systemCalls[&call] = asked;
    useEffect(effectIo);
    if (asked->isNever) return context.semaNever;
    return context.semaI64;
}

// the standard module that has a name, for a program that uses it without importing it, or nothing when none does
inline std::string_view Sema::standardModuleOf(std::string_view name) const {
    static const std::set<std::string_view> io{"print", "printl", "fprint", "fprintl", "scan", "scanl", "fscan", "fscanl", "open", "stdin", "stdout", "stderr"};
    if (io.count(name)) return "std.io";
    static const std::set<std::string_view> floats{"isNan", "ieeeEq", "ieeeNe", "ieeeLt", "ieeeLe", "ieeeGt", "ieeeGe"};
    return floats.count(name) ? "std.float" : "";
}
