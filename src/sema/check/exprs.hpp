#pragma once

#include "core.hpp"

// turns a fool into a bool with the usual cutoff, where anything but a name, a call, or a literal goes in parentheses, since > binds tighter than && and ||
inline Fix Sema::cutoff(const Expr& e, Span replaced) {
    bool isAtom = e.kind == ExprKind::Identifier || e.kind == ExprKind::Call || isLiteral(e);
    std::string value = isAtom ? textOf(e.span) : "(" + textOf(e.span) + ")";
    return {"Compare it with a cutoff, '> 0.5'", {{replaced, value + " > 0.5"}}};
}

// checks a predicate and requires it to be a bool
inline void Sema::expectBool(Expr& e, std::string_view what) {
    auto type = checkExpr(e);
    if (type == context.semaBool || type == context.semaError) return;
    // a fool is never a condition, since a match or a loop has to go one way, so it gets its own fix, the cutoff
    if (type == context.semaFool) {
        engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please compare the fool with a cutoff, like 'x > 0.5'", e.span, {}, {cutoff(e, e.span)});
        return;
    }
    // a tool has to say what indet does, which a match makes it
    if (type == context.semaTool) {
        engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please match the tool to decide what 'indet' does", e.span);
        return;
    }
    engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please compare it to something", e.span);
}

// gives an identifier its symbol, and stops nested functions from reaching the locals of the function around them
inline SemaType* Sema::checkIdentifier(IdentifierExpr& id, bool callee) {
    auto symbol = scope->lookup(id.name);
    if (symbol == nullptr) {
        std::string name(id.name);
        // another language's word for no value is None
        if (name == "null" || name == "nil" || name == "NULL" || name == "nullptr" || name == "undefined" || name == "Nothing") {
            engine.printError(codes::maybeHabit, "cherimoya uses 'None' for a missing value instead of '" + name + "' as follows: None", id.span, {}, {{"Write 'None'", {{id.span, "None"}}}});
            return context.semaError;
        }
        // other languages' names for printing, and one a standard module has, which only has to be imported
        std::string meant = name == "println" || name == "puts" || name == "echo" ? "printl" : name == "printf" ? "print" : name == "scanf" ? "scan" : name == "fopen" ? "open" : name;
        if (auto from = standardModuleOf(meant); !from.empty() && callee) {
            std::string import = "import [" + meant + "] <- " + std::string(from) + ";";
            size_t top = engine.getManager().allFiles()[currentModule].start;
            std::vector<Edit> edits{{Span{top, top}, import + "\n"}};
            if (meant != name) edits.push_back({id.span, meant});
            std::string why = meant != name ? "cherimoya uses '" + meant + "' for " + (meant == "scan" ? "reading" : meant == "open" ? "opening a file" : "printing") + " instead of '" + name + "' as follows: " + import : "cherimoya requires '" + name + "' to be imported before it's used, please write '" + import + "'";
            engine.printError(codes::undeclaredName, why, id.span, {}, {{"Import '" + meant + "'", edits}});
            return context.semaError;
        }
        engine.printError(codes::undeclaredName, "cherimoya requires names to be declared before they're used, please declare '" + name + "' with 'let " + name + " <- ...;'", id.span);
        return context.semaError;
    }
    if (symbol->kind != SymbolKind::Function && symbol->owner != 0 && symbol->owner != owner) {
        std::string name(id.name);
        if (isCheckingDefinition) {
            engine.printError(codes::definitionLocal, "cherimoya requires a type's predicate and defaults to read only what's outside every function, please move '" + name + "' out of the function, since they run wherever the type is made", id.span, {{"'" + name + "' is declared here", symbol->span}});
            return context.semaError;
        }
        engine.printError(codes::nestedCapture, "cherimoya uses closures to capture '" + name + "' instead of nested functions as follows: let f <- [" + name + "] (...) -> { ... };",
            id.span, {{"'" + name + "' is declared here, in the function around this one", symbol->span}});
        return context.semaError;
    }
    id.decl = symbol;
    uses.push_back({id.span, symbol, false});
    if (symbol->kind == SymbolKind::Function && !callee) return unsupported(codes::functionValues, "functions as values", id.span);
    return symbol->type;
}

// reports an operand of the wrong type for an operator
inline void Sema::badOperand(std::string_view wanted, std::string_view side, const OpInfo& op, SemaType* actual, Span span) {
    engine.printError(codes::operandType, "cherimoya expected " + std::string(wanted) + " " + std::string(side) + " '" + op.spelling + "', got '" + actual->toString() + "' instead", span);
}

// works out what a prefix operator gives: - on numbers, ! on bools, and ~ on ints
inline SemaType* Sema::unaryType(const OpInfo& op, SemaType* operand, Span span) {
    if (isPoisoned(operand)) return operand;
    // negating a trapping unsigned value overflows for everything but 0, so only signed and wrapping integers can be negated
    IntSemaType* integer = asInt(operand);
    if (op.spelling == "-" && integer) {
        if (!integer->isSigned && !integer->isWrapping) {
            std::string bits = std::to_string(integer->bits);
            engine.printError(codes::negateUnsigned, "cherimoya requires negation to be on a signed or wrapping integer, please use an 'i" + bits + "' or an 'i" + bits + "uw' instead of '" + integer->toString() + "'", span);
            return context.semaError;
        }
        return operand;
    }
    if (op.spelling == "-" && isNumeric(operand)) return operand;
    if (op.spelling == "!" && (operand == context.semaBool || operand == context.semaFool || operand == context.semaTool)) return operand;
    if (op.spelling == "~" && integer) return operand;
    if (requireOperatorBound(op, {operand}, span)) return context.semaError;
    auto wanted = op.spelling == "-" ? "an integer or a float" : op.spelling == "!" ? "a bool, a fool, or a tool" : "an integer";
    badOperand(wanted, "after", op, operand, span);
    return context.semaError;
}

// works out what a built-in binary operator gives, where both sides must have the same type
inline SemaType* Sema::binaryType(const OpInfo& op, SemaType* lhs, Span lhsSpan, SemaType* rhs, Span rhsSpan) {
    if (lhs == context.semaError || rhs == context.semaError) return context.semaError;
    if (lhs == context.semaNever || rhs == context.semaNever) return context.semaNever;
    // a refinement works as its base, since what an operator gives back doesn't have to hold the predicate, and a newtype as what it's made of, giving back itself
    lhs = unrefined(lhs);
    rhs = unrefined(rhs);
    if (lhs == rhs && (op.category == OpCategory::Comparison || op.category == OpCategory::Equality)) findComparisons(lhs);
    // two values of one type compare by its order: the cmp written for it, or for anything that isn't a number, a character, a fool, a tool, or an address, the one derived from what it's made of
    bool isScalar = isNumeric(structural(lhs)) || isCharacter(structural(lhs)) || structural(lhs) == context.semaFool || structural(lhs) == context.semaTool || asAddress(structural(lhs));
    // a type parameter is ordered by what it's bounded by
    bool isParam = structural(lhs)->kind == SemaTypeKind::Param;
    if (op.category == OpCategory::Comparison && lhs == rhs && (isParam || cmpOf(lhs) || partialCmpOf(lhs) || !isScalar)) {
        if (!requireOrdered(lhs, "'" + op.spelling + "'", Span{lhsSpan.start, rhsSpan.end}, true)) return context.semaError;
        return context.semaBool;
    }
    // a type parameter has the operators its bounds give it, which are defined ones, so one used here isn't
    if (isParam && op.category != OpCategory::Equality && requireOperatorBound(op, {lhs, rhs}, Span{lhsSpan.start, rhsSpan.end})) return context.semaError;
    // whether a side is a type the operator takes, what it takes, and what it gives back
    auto takes = [&](SemaType* named) {
        SemaType* side = structural(named);
        switch (op.category) {
            case OpCategory::Arithmetic:
                // a fool only takes *, the product, since + and - can leave 0 to 1
                return isNumeric(side) || (op.spelling == "*" && side == context.semaFool);
            case OpCategory::Comparison:
                // a comparison is how a cutoff turns a fool into a bool
                return isNumeric(side) || isCharacter(side) || side == context.semaFool || side == context.semaTool || asAddress(side) != nullptr;
            case OpCategory::Bitwise:
                return asInt(side) != nullptr;
            case OpCategory::Logical:
                // both sides having the same type is checked below, so a bool never mixes with a fool or a tool
                return side == context.semaBool || side == context.semaFool || side == context.semaTool;
            default:
                return side != context.semaVoid && side->kind != SemaTypeKind::Function;
        }
    };
    std::string_view wanted;
    switch (op.category) {
        case OpCategory::Arithmetic:
            wanted = op.spelling == "*" ? "an integer, a float, or a fool" : "an integer or a float";
            break;
        case OpCategory::Comparison:
            wanted = "an integer, a float, a character, a fool, a tool, or an address";
            break;
        case OpCategory::Bitwise:
            wanted = "an integer";
            break;
        case OpCategory::Logical:
            wanted = "a bool, a fool, or a tool";
            break;
        case OpCategory::Equality:
            wanted = "a value";
            break;
        default:
            return context.semaError;
    }
    // comparisons always give a bool, and logic gives whichever of bool and fool its operands are
    bool givesBool = op.category == OpCategory::Comparison || op.category == OpCategory::Equality;
    SemaType* result = givesBool ? context.semaBool : lhs;
    if (!takes(lhs) || !takes(rhs)) {
        bool left = !takes(lhs);
        badOperand(wanted, left ? "on the left of" : "on the right of", op, left ? lhs : rhs, left ? lhsSpan : rhsSpan);
        return context.semaError;
    }
    // an array on the heap compares with a fixed one by length and then each element, so cmd = "go" works
    if (op.category == OpCategory::Equality && isComparableArrays(lhs, rhs)) return result;
    if (lhs != rhs) {
        engine.printError(codes::operandsSameType, "cherimoya requires both sides of '" + op.spelling + "' to have the same type, please convert one of them", Span{lhsSpan.start, rhsSpan.end},
            {{"this side is '" + lhs->toString() + "'", lhsSpan}, {"this side is '" + rhs->toString() + "'", rhsSpan}});
        return context.semaError;
    }
    return result;
}

// checks an annotation, (value :: T), which checks the value against T and never converts it, so a literal takes T's type
inline SemaType* Sema::checkAnnotation(AnnExpr& annotation) {
    auto target = resolveType(*annotation.annotation);
    auto actual = checkExpr(*annotation.expr, target);
    if (target == nullptr) return actual;
    if (!isCompatible(target, actual, annotation.expr.get())) mismatch(target, actual, annotation.expr->span);
    return target;
}

// gives an expression its type and returns it, where expected is the type the context wants, if it knows, which literals adapt to
inline SemaType* Sema::checkExpr(Expr& e, SemaType* expected) {
    if (expected) expectations.push_back({e.span, expected});
    // a literal or a pack where a Maybe or a Some is wanted is what it holds, which then flows into it
    SemaType* wanted = expected;
    bool isWritten = isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::StringLiteral || e.kind == ExprKind::Range;
    while (isWritten && wanted && !isPoisoned(wanted)) {
        if (SumSemaType* maybe = asMaybe(wanted); maybe && !asNamed(wanted)) wanted = maybe->some;
        else if (NamedSemaType* some = asNamed(wanted); some && some->form == NamedForm::Some) wanted = some->base;
        else break;
    }
    SemaType* made = wanted ? checkMadeLiteral(e, wanted) : nullptr;
    e.type = made ? made : adopted(e, typeOf(e, wanted), wanted);
    // an owning value made here, by a call, a pack, or a scope's yield, is the statement's to free unless something takes it
    bool isMade = e.kind == ExprKind::Call || e.kind == ExprKind::Text || e.kind == ExprKind::Pipe || e.kind == ExprKind::Pack || e.kind == ExprKind::Construct || e.kind == ExprKind::Block || e.kind == ExprKind::Match || e.kind == ExprKind::Repeat || e.kind == ExprKind::Chunk || madeVariants.count(&e) || operatorCalls.count(&e) || madeBy.count(&e);
    if (isMade && owns(e.type) && !isPoisoned(e.type) && !viewCalls.count(&e)) fresh.push_back(&e);
    return e.type;
}

// the type a value written right there, a literal or a pack, takes from a newtype or a product it's checked against, which it couldn't flow into otherwise, where a refinement keeps the base, since what flows into it is checked
inline SemaType* Sema::adopted(const Expr& e, SemaType* type, SemaType* expected) {
    NamedSemaType* named = asNamed(expected);
    if (named == nullptr || named->form == NamedForm::Refinement || type == nullptr || isPoisoned(type)) return type;
    bool isWritten = isLiteral(e) || e.kind == ExprKind::Pack || (e.kind == ExprKind::FloatLiteral && static_cast<const FloatLiteralExpr&>(e).isNan);
    if (!isWritten || !named->base || !isWidening(named->base, type)) return type;
    if (named->predicate) checkInvariant(e, named);
    return expected;
}

// records that a value made into a type with a predicate has to hold it, which codegen checks once the value is made
inline void Sema::checkInvariant(const Expr& e, NamedSemaType* named) {
    auto& checks = refinementChecks[&e];
    if (std::find(checks.begin(), checks.end(), named) == checks.end()) checks.push_back(named);
}

// checks both operands of a binary operator, where a literal on one side takes the other side's type, so in 1 + x the 1 is x's type whichever side x is on
inline std::pair<SemaType*, SemaType*> Sema::checkOperands(Expr& lhs, Expr& rhs, SemaType* expected) {
    // a variant takes its sum from the other side, so None = m works like m = None
    if (isVariantName(lhs) && !isVariantName(rhs)) {
        auto right = checkExpr(rhs, expected);
        return {checkExpr(lhs, right), right};
    }
    // two literals of different kinds, like 1 + 2.5, are typed from the float side
    if (isLiteral(lhs) && (!isLiteral(rhs) || isFloatLiteral(rhs))) {
        auto right = checkExpr(rhs, expected);
        return {checkExpr(lhs, right), right};
    }
    auto left = checkExpr(lhs, expected);
    return {left, checkExpr(rhs, left)};
}

// works out an expression's type, checking its parts along the way
inline SemaType* Sema::typeOf(Expr& e, SemaType* expected) {
    switch (e.kind) {
        case ExprKind::IntLiteral:
            return intLiteral(static_cast<IntLiteralExpr&>(e), expected, false, e.span);
        case ExprKind::FloatLiteral:
            return floatLiteral(static_cast<FloatLiteralExpr&>(e), expected, false, e.span);
        // true and false are 1 and 0 where a fool is expected, and a tool's ends where a tool is, and indet is only ever a tool
        case ExprKind::BoolLiteral:
            if (static_cast<BoolLiteralExpr&>(e).isIndet) return context.semaTool;
            return expected == context.semaFool || expected == context.semaTool ? expected : context.semaBool;
        case ExprKind::CharLiteral:
            return charLiteral(static_cast<CharLiteralExpr&>(e), expected);
        case ExprKind::StringLiteral:
            return stringLiteral(static_cast<StringLiteralExpr&>(e), expected);
        case ExprKind::Text:
            return checkText(static_cast<TextExpr&>(e));
        case ExprKind::Ann:
            return checkAnnotation(static_cast<AnnExpr&>(e));
        case ExprKind::Identifier: {
            // a name a variant has, where no binding is nearer, is that variant
            auto& id = static_cast<IdentifierExpr&>(e);
            bool isBuiltin = (id.name == "Some" || id.name == "None") && scope->lookup(id.name) == nullptr;
            bool isExpected = scope->lookup(id.name) == nullptr && isVariantOf(id.name, expected);
            if (!scope->lookupVariants(id.name).empty() || isBuiltin || isExpected) {
                auto choice = chooseVariant(id.name, expected, id.span);
                return choice ? bareVariant(e, *choice) : context.semaError;
            }
            return checkIdentifier(id, false);
        }
        case ExprKind::Wildcard:
            engine.printError(codes::wildcardValue, "cherimoya requires '_' to be a place or an initializer, please use a value here", e.span);
            return context.semaError;
        case ExprKind::Addr:
            return checkAddress(static_cast<AddrExpr&>(e));
        // a negated literal is checked as a whole, since -128 fits in an i8 when 128 doesn't
        case ExprKind::Unary: {
            auto& unary = static_cast<UnaryExpr&>(e);
            if (const Expr* literal = literalOf(e)) {
                auto type = literal->kind == ExprKind::FloatLiteral ? floatLiteral(static_cast<FloatLiteralExpr&>(*unary.operand), expected, true, e.span)
                    : intLiteral(static_cast<IntLiteralExpr&>(*unary.operand), expected, true, e.span);
                // a type parameter's was already checked with its minus, so it's one of the values its types hold
                if (asParam(unrefined(type))) return type;
                return unaryType(*unary.op.op, type, unary.operand->span);
            }
            SemaType* operand = checkExpr(*unary.operand, expected);
            // an operator defined for what it's used on is a call of that definition
            if (Symbol* definition = findOperator(*unary.op.op, {unary.operand.get()})) return callOperator(&e, e, tokSpan(unary.op), *definition, {unary.operand.get()});
            return unaryType(*unary.op.op, operand, unary.operand->span);
        }
        // arithmetic, bitwise, and logical operators give their operands' type, so what the context wants flows into them, which is how 0.5 && x makes the 0.5 a fool, while comparisons give a bool
        case ExprKind::Binary: {
            auto& binary = static_cast<BinaryExpr&>(e);
            auto category = binary.op.op->category;
            bool passes = category == OpCategory::Arithmetic || category == OpCategory::Bitwise || category == OpCategory::Logical;
            auto [lhs, rhs] = checkOperands(*binary.lhs, *binary.rhs, passes ? expected : nullptr);
            // a value compares with a Maybe of what it is as that Maybe's Some, so m = 5 works
            if (category == OpCategory::Equality && lhs != rhs && !isPoisoned(lhs) && !isPoisoned(rhs)) {
                if (asMaybe(lhs) && isCompatible(lhs, rhs, binary.rhs.get())) rhs = lhs;
                else if (asMaybe(rhs) && isCompatible(rhs, lhs, binary.lhs.get())) lhs = rhs;
            }
            if (Symbol* definition = findOperator(*binary.op.op, {binary.lhs.get(), binary.rhs.get()})) return callOperator(&e, e, tokSpan(binary.op), *definition, {binary.lhs.get(), binary.rhs.get()});
            // an operator taking the number itself, Money * i64, is what a literal is for when none takes two of the type
            Expr* literal = madeBy.count(binary.lhs.get()) ? binary.lhs.get() : madeBy.count(binary.rhs.get()) ? binary.rhs.get() : nullptr;
            if (literal) {
                Symbol* maker = madeBy[literal];
                madeBy.erase(literal);
                checkExpr(*literal);
                if (Symbol* definition = findOperator(*binary.op.op, {binary.lhs.get(), binary.rhs.get()})) return callOperator(&e, e, tokSpan(binary.op), *definition, {binary.lhs.get(), binary.rhs.get()});
                checkExpr(*literal, static_cast<FunctionSemaType*>(maker->type)->returns);
            }
            // a literal is only a type parameter when a number protocol says what it can be
            if (requireNumber(*binary.lhs, lhs, *binary.rhs, rhs)) return context.semaError;
            return binaryType(*binary.op.op, lhs, binary.lhs->span, rhs, binary.rhs->span);
        }
        // a chain is each neighboring pair compared, all joined with &&
        case ExprKind::Chain: {
            auto& chain = static_cast<ChainExpr&>(e);
            // the first operand that isn't a literal decides the type every literal in the chain takes
            SemaType* common = nullptr;
            for (auto& operand : chain.operands) {
                if (!isLiteral(*operand)) {
                    common = checkExpr(*operand);
                    break;
                }
            }
            // a chain of nothing but literals takes a float literal's type if it has one
            if (common == nullptr) {
                for (auto& operand : chain.operands) {
                    if (isFloatLiteral(*operand)) {
                        common = checkExpr(*operand);
                        break;
                    }
                }
            }
            std::vector<SemaType*> types;
            for (auto& operand : chain.operands) types.push_back(operand->type ? operand->type : checkExpr(*operand, common));
            SemaType* result = context.semaBool;
            for (size_t i = 0; i < chain.ops.size(); i++) {
                if (requireNumber(*chain.operands[i], types[i], *chain.operands[i + 1], types[i + 1])) return context.semaError;
                auto pair = binaryType(*chain.ops[i].op, types[i], chain.operands[i]->span, types[i + 1], chain.operands[i + 1]->span);
                if (isPoisoned(pair) && result != context.semaError) result = pair;
            }
            return result;
        }
        // an extra operator only means what a definition says
        case ExprKind::ExtraBinary: {
            auto& extra = static_cast<ExtraBinaryExpr&>(e);
            auto [lhs, rhs] = checkOperands(*extra.lhs, *extra.rhs, nullptr);
            if (isPoisoned(lhs) || isPoisoned(rhs)) return context.semaError;
            if (Symbol* definition = findOperator(*extra.op.op, {extra.lhs.get(), extra.rhs.get()})) return callOperator(&e, e, tokSpan(extra.op), *definition, {extra.lhs.get(), extra.rhs.get()});
            return undefinedOperator(*extra.op.op, lhs, rhs, tokSpan(extra.op));
        }
        case ExprKind::Pack:
            return checkPack(static_cast<PackExpr&>(e), expected);
        case ExprKind::Member:
            return checkMember(static_cast<MemberExpr&>(e));
        case ExprKind::Index:
            return checkIndex(static_cast<IndexExpr&>(e));
        case ExprKind::Call: {
            auto& call = static_cast<CallExpr&>(e);
            return checkCall(e, *call.callee, argumentsOf(call.args), e.span, call.inputs, e.span.end - 1, false, expected);
        }
        // x |> f and f <| x are both f(x), and x |> f(b <- 2) is f(x, b <- 2)
        case ExprKind::Pipe: {
            auto& pipe = static_cast<PipeExpr&>(e);
            bool forward = pipe.op.kind == TokenKind::PipeFwd;
            auto& fn = forward ? *pipe.rhs : *pipe.lhs;
            auto& arg = forward ? *pipe.lhs : *pipe.rhs;
            // a call in the function's place gives the rest of the arguments, after the piped value, and a method with no object, x |> .len, is the piped value's
            std::vector<Argument> args{{std::nullopt, &arg, arg.span}};
            Expr* callee = &fn;
            std::optional<size_t> close = std::nullopt;
            if (fn.kind == ExprKind::Call) {
                auto& call = static_cast<CallExpr&>(fn);
                for (auto& a : argumentsOf(call.args)) args.push_back(a);
                callee = call.callee.get();
                close = call.span.end - 1;
            }
            bool isMethod = callee->kind == ExprKind::Member && !static_cast<MemberExpr&>(*callee).object;
            // x |> .cmp(y) is cmp(x, y), like x.cmp(y), and so is x |> .partialCmp(y)
            std::string_view field = isMethod ? static_cast<MemberExpr&>(*callee).field : std::string_view();
            bool isCmp = field == "cmp" || field == "partialCmp";
            bool isShow = isMethod && isShowCall(field, args, 1);
            SemaType* shown = isMethod && args.size() == 1 ? checkShowArr(e, arg, field) : nullptr;
            SemaType* given = isMethod && !isCmp && !isShow && !shown ? checkProtocolMethod(e, arg, static_cast<MemberExpr&>(*callee), {args.begin() + 1, args.end()}, e.span, pipe.inputs, expected) : nullptr;
            auto type = isCmp ? checkCmp(e, *callee, args, e.span, field == "partialCmp")
                : isShow ? checkShow(e, arg)
                : shown ? shown
                : given ? given
                : isMethod ? checkMethod(arg, static_cast<MemberExpr&>(*callee), {args.begin() + 1, args.end()}, e.span)
                : checkCall(e, *callee, args, e.span, pipe.inputs, close, true, expected);
            if (fn.kind == ExprKind::Call) fn.type = type;
            // a forward pipe reads top to bottom, so each one is a step, and so is the value it starts from, when that isn't a forward pipe itself, where a step with a poisoned type has nothing to show
            if (forward) {
                bool continues = arg.kind == ExprKind::Pipe && static_cast<PipeExpr&>(arg).op.kind == TokenKind::PipeFwd;
                if (!continues && !isPoisoned(arg.type)) steps.push_back({arg.span, arg.type});
                if (!isPoisoned(type)) steps.push_back({e.span, type});
            }
            return type;
        }
        case ExprKind::Block:
            return checkBlock(static_cast<BlockExpr&>(e), TargetKind::Block, expected ? unview(expected) : nullptr);
        case ExprKind::Match:
            return checkMatch(static_cast<MatchExpr&>(e), expected ? unview(expected) : nullptr);
        case ExprKind::Repeat:
            return checkRepeat(static_cast<RepeatExpr&>(e), expected);
        case ExprKind::Chunk:
            return checkChunk(static_cast<ChunkExpr&>(e));
        case ExprKind::Error:
            return context.semaError;
        // the kinds of expression sema doesn't check yet, where an operator alone is only ever a fold's reducer
        case ExprKind::OpRef:
            return unsupported(codes::folds, "operators as values", e.span);
        case ExprKind::Old:
            return unsupported(codes::oldValues, "'old'", e.span);
        case ExprKind::Construct:
            return checkConstruct(static_cast<ConstructExpr&>(e), expected);
        case ExprKind::Range:
            return checkRange(static_cast<RangeExpr&>(e), expected);
        case ExprKind::Compr:
            return unsupported(codes::comprehensions, "comprehensions", e.span);
        case ExprKind::Fold:
            return unsupported(codes::folds, "folds", e.span);
        case ExprKind::TypeExpr:
            return unsupported(codes::typeValues, "types as values", e.span);
        case ExprKind::Closure:
            return unsupported(codes::closures, "closures", e.span);
        default:
            return context.semaError;
    }
}
