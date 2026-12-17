#pragma once

#include "core.hpp"

// checks whether a type has a method by a protocol it implements, where until protocols can be written the built-in ones are Sized, whose len every array and range has, and a range's has, which asks whether a value is one of its elements
inline bool Sema::hasMethod(SemaType* type, std::string_view name) {
    if (asRange(type)) return name == "len" || name == "has";
    return (asArray(type) != nullptr || asHeapArray(type) != nullptr) && name == "len";
}

// the span of the name a member ends with, xs.size or .size, which a fix renames
inline Span Sema::memberName(const MemberExpr& member) {
    return {member.span.end - member.field.size(), member.span.end};
}

// reports a method a type doesn't have, where an array's length by the name another language gives it, length, size, or count, gets a fix that calls len, written as the member it renames, with the call's parentheses when it had none
inline SemaType* Sema::unknownMethod(SemaType* type, std::string_view name, Span span, Span named, bool isCalled) {
    std::vector<Fix> fixes;
    if (isLengthName(name) && hasMethod(type, "len")) fixes.push_back({"Call 'len' instead", {{named, isCalled ? "len" : "len()"}}});
    engine.printError(codes::methodUnknown, "cherimoya expected a method that '" + type->toString() + "' has, got '" + std::string(name) + "' instead", span, {}, fixes);
    return context.semaError;
}

// reports a method with no object, .len, anywhere but a pipe, which is what gives it one
inline SemaType* Sema::unpipedMethod(MemberExpr& member) {
    engine.printError(codes::methodUnpiped, "cherimoya requires a method without its object, '." + std::string(member.field) + "', to be piped into, please write 'x |> ." + std::string(member.field) + "'", member.span);
    return context.semaError;
}

// checks a method a pipe gives its object, .len in xs |> .len, where an object's method is always called, since an uncalled name after a dot is a field
inline SemaType* Sema::checkMember(MemberExpr& member) {
    if (!member.object) return unpipedMethod(member);
    checkExpr(*member.object);
    engine.printError(codes::methodUncalled, "cherimoya requires a method to be called, please write '" + textOf(member.span) + "()'", member.span, {}, {{"Call it with '()'", {insertion(member.span.end, "()")}}});
    return context.semaError;
}

// checks a method call on an object, the rest of its arguments given, which calls the method a protocol the object's type implements gives it, where Sized's len takes nothing more and gives how many elements an array holds, as an i64u, the type that indexes it
inline SemaType* Sema::checkMethod(Expr& object, const MemberExpr& method, const std::vector<Argument>& args, Span span) {
    std::string_view name = method.field;
    auto type = object.type ? object.type : checkExpr(object);
    // has takes one of the range's elements, which a literal adapts to
    bool isHas = asRange(type) && name == "has";
    for (auto& arg : args) checkExpr(*arg.value, isHas ? asRange(type)->element : nullptr);
    if (isPoisoned(type)) return type;
    if (!hasMethod(type, name)) {
        // a function by that name taking the type is called as one, since only a protocol gives a type methods
        auto functions = scope->lookupFunctions(name);
        bool isFunction = std::any_of(functions.begin(), functions.end(), [&](Symbol* f) {
            auto& params = static_cast<FunctionSemaType*>(f->type)->params;
            return !params.empty() && isCompatible(unview(params[0]), type);
        });
        if (!isFunction) return unknownMethod(type, name, span, memberName(method), true);
        std::string called = std::string(name) + "(" + textOf(object.span) + (args.empty() ? "" : ", " + textOf(Span{args.front().span.start, args.back().span.end})) + ")";
        std::vector<Fix> fixes;
        if (method.object) fixes.push_back({"Call '" + std::string(name) + "' as a function", {{span, called}}});
        engine.printError(codes::methodUnknown, "cherimoya requires a method to come from a protocol its type follows, please call '" + std::string(name) + "' as a function, like '" + called + "', since '" + type->toString() + "' follows none with it", span, {}, fixes);
        return context.semaError;
    }
    size_t wanted = isHas ? 1 : 0;
    if (args.size() != wanted) {
        engine.printError(codes::argumentCount, "cherimoya expected " + std::to_string(wanted) + " argument" + (wanted == 1 ? "" : "s") + " in the call to '" + std::string(name) + "', got " + std::to_string(args.size()) + " instead", span);
        return context.semaError;
    }
    RangeSemaType* range = asRange(type);
    if (!range) return context.intType("i64u");
    if (isHas) {
        auto value = args[0].value->type;
        if (!isCompatible(range->element, value)) {
            mismatch(range->element, value, args[0].value->span);
            return context.semaError;
        }
        return context.semaBool;
    }
    if (isUnstrided(object)) {
        requireStride(object, "to count it");
        return context.semaError;
    }
    return asParam(range->element) ? lengthParam(range->element) : lengthType(range->element);
}
