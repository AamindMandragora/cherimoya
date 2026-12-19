#pragma once

#include "core.hpp"

// the system calls a standard module can make, where each input is 'i' for an integer, 'b' for bytes, which go as their address and then how many there are, or 'p' for a path, bytes ending in a 0, which go as their address, and the numbers are Linux's
inline const Sema::SystemCall* Sema::systemCall(std::string_view name) {
    static const SystemCall calls[] = {{"read", "ib", 0, 63}, {"write", "ib", 1, 64}, {"openat", "ipii", 257, 56}, {"close", "i", 3, 57}};
    for (auto& call : calls) if (name == call.name) return &call;
    return nullptr;
}

// checks syscall("write", file, bytes), which asks the system for something and gives back its answer, below 0 when it couldn't, or gives null outside the standard modules, where the name means nothing
inline SemaType* Sema::checkSyscall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span) {
    if (callee.kind != ExprKind::Identifier || static_cast<IdentifierExpr&>(callee).name != "syscall" || scope->lookup("syscall")) return nullptr;
    auto& files = engine.getManager().allFiles();
    if (currentModule >= files.size() || files[currentModule].module.compare(0, 4, "std.") != 0) return nullptr;
    bool isNamed = !args.empty() && args[0].value->kind == ExprKind::StringLiteral;
    const SystemCall* asked = isNamed ? systemCall(stringLiteralValue(static_cast<StringLiteralExpr&>(*args[0].value).literal)) : nullptr;
    if (!asked || args.size() != std::string_view(asked->inputs).size() + 1) {
        engine.printError(codes::undeclaredName, "cherimoya requires a system call it knows with each of its inputs, please add it to 'systemCall' in the compiler", span);
        return context.semaError;
    }
    for (size_t i = 1; i < args.size(); i++) {
        SemaType* wanted = asked->inputs[i - 1] == 'i' ? context.semaI64 : textType();
        SemaType* given = checkExpr(*args[i].value, wanted);
        if (isPoisoned(given)) return context.semaError;
        if (!isCompatible(wanted, given, args[i].value)) {
            mismatch(wanted, given, args[i].value->span);
            return context.semaError;
        }
    }
    systemCalls[&call] = asked;
    useEffect(effectIo);
    return context.semaI64;
}

// the standard module that has a name, for a program that uses it without importing it, or nothing when none does
inline std::string_view Sema::standardModuleOf(std::string_view name) const {
    static const std::set<std::string_view> io{"print", "printl", "fprint", "fprintl", "scan", "scanl", "fscan", "fscanl", "open", "stdin", "stdout", "stderr"};
    if (io.count(name)) return "std.io";
    static const std::set<std::string_view> floats{"isNan", "ieeeEq", "ieeeNe", "ieeeLt", "ieeeLe", "ieeeGt", "ieeeGe"};
    return floats.count(name) ? "std.float" : "";
}
