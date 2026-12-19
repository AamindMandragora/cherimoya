#pragma once

#include "core.hpp"

// whether an expression is a variant named alone that more than one sum in scope has, which only something else can choose between
inline bool Sema::isSharedVariant(const Expr& e) {
    if (e.kind != ExprKind::Identifier) return false;
    auto& name = static_cast<const IdentifierExpr&>(e).name;
    return scope->lookupVariants(name).size() > 1;
}

// reports discarding a Maybe[T, E], with a match in its place that handles both ways it can go
inline void Sema::refuseDiscard(const Expr& value, SemaType* type, Span statement) {
    std::string matched = "match (" + textOf(value.span) + ") { Some[_] -> { } None[e] -> { } }";
    engine.printError(codes::errorDiscarded, "cherimoya requires a '" + type->toString() + "' to be matched instead of discarded, please match its 'None[e]', since it holds why there's no value", value.span, {},
        {{"Match it", {{statement, matched}}}});
}

// whether an expression names a variant, alone or constructed, which takes its sum from where it goes
inline bool Sema::isVariantName(const Expr& e) {
    const Expr* named = e.kind == ExprKind::Construct ? static_cast<const ConstructExpr&>(e).target.get() : &e;
    if (named->kind != ExprKind::Identifier) return false;
    std::string_view name = static_cast<const IdentifierExpr&>(*named).name;
    if (scope->lookup(name) != nullptr) return false;
    return name == "Some" || name == "None" || !scope->lookupVariants(name).empty();
}

// whether a name is a variant of the sum a value is expected to be
inline bool Sema::isVariantOf(std::string_view name, SemaType* expected) {
    if (expected == nullptr) return false;
    if (asMaybe(expected) && !asNamed(expected)) return name == "Some" || name == "None";
    SumSemaType* sum = asSum(expected);
    return sum && asNamed(expected) && asNamed(expected)->form == NamedForm::Sum && sum->variant(name).has_value();
}

// the variant a name is: the one of the sum expected, or the only sum's in scope with the name, or a Maybe's Some or None, where a name two sums share needs its sum's name when nothing expected says which, and None needs a Maybe expected
inline std::optional<Sema::VariantChoice> Sema::chooseVariant(std::string_view name, SemaType* expected, Span span) {
    std::vector<VariantChoice> choices;
    for (Symbol* symbol : scope->lookupVariants(name)) {
        SumSemaType* sum = asSum(symbol->type);
        if (sum == nullptr || isPoisoned(structural(symbol->type))) continue;
        if (auto index = sum->variant(name)) choices.push_back({symbol->type, sum, *index, symbol});
    }
    auto chosen = [&](const VariantChoice& choice) {
        uses.push_back({span, choice.symbol, false});
        return choice;
    };
    for (auto& choice : choices) {
        if (choice.type == expected) return chosen(choice);
    }
    // the sum expected has it, though it isn't in scope, like a module's Mode where its function takes one
    if (choices.empty() && isVariantOf(name, expected)) {
        SumSemaType* sum = asSum(expected);
        size_t index = *sum->variant(name);
        if (Symbol* symbol = sum->variants[index].symbol) uses.push_back({span, symbol, false});
        return VariantChoice{expected, sum, index, sum->variants[index].symbol};
    }
    // a generic sum's variant is of the copy expected, Nil where a List[i64] goes
    if (NamedSemaType* wanted = asNamed(expected); wanted && wanted->origin) {
        for (auto& choice : choices) {
            if (choice.type == wanted->origin) return chosen({expected, asSum(expected), choice.index, choice.symbol});
        }
    }
    bool isBuiltin = name == "Some" || name == "None";
    if (isBuiltin && asMaybe(expected) && !asNamed(expected)) return VariantChoice{expected, asMaybe(expected), name == "Some" ? SumSemaType::someIndex : SumSemaType::noneIndex};
    if (choices.size() == 1) return chosen(choices[0]);
    if (choices.size() > 1) {
        std::string named(name);
        std::string options;
        std::vector<Fix> fixes;
        for (size_t i = 0; i < choices.size(); i++) {
            std::string qualified = choices[i].type->toString() + "." + named;
            options += (i == 0 ? "'" : i + 1 == choices.size() ? "' or '" : "', '") + qualified;
            fixes.push_back({"Write '" + qualified + "'", {{span, qualified}}});
        }
        engine.printError(codes::variantAmbiguous, "cherimoya requires '" + named + "' to say which sum it's a variant of, please write " + options + "'", span, {}, fixes);
        return std::nullopt;
    }
    // a Some with nothing expected is a Some[T] of whatever it holds, which is decided once it's checked
    if (name == "Some") return VariantChoice{nullptr, nullptr, SumSemaType::someIndex};
    engine.printError(codes::noneType, "cherimoya requires a type for 'None', please say which Maybe it is, like '(None :: Maybe[i64])'", span);
    return std::nullopt;
}

// the variant a qualified name is, Shape.Circle, where the sum's name isn't a value, or nothing when it isn't one
inline std::optional<Sema::VariantChoice> Sema::qualifiedVariant(Expr& e) {
    if (e.kind != ExprKind::Index) return std::nullopt;
    auto& index = static_cast<IndexExpr&>(e);
    if (!index.field || index.object->kind != ExprKind::Identifier) return std::nullopt;
    auto& id = static_cast<IdentifierExpr&>(*index.object);
    if (scope->lookup(id.name) != nullptr || !scope->lookupVariants(id.name).empty()) return std::nullopt;
    SemaType* defined = definedType(id.name);
    SumSemaType* sum = defined ? asSum(defined) : nullptr;
    if (sum == nullptr || asNamed(defined)->form != NamedForm::Sum) return std::nullopt;
    uses.push_back({id.span, asNamed(defined)->symbol, false});
    id.type = defined;
    auto at = sum->variant(index.field->text);
    if (!at) {
        std::string variants;
        for (size_t i = 0; i < sum->variants.size(); i++) variants += (i ? ", '" : "'") + sum->variants[i].name + "'";
        engine.printError(codes::fieldUnknown, "cherimoya expected a variant of '" + defined->toString() + "', which has " + variants + ", got '" + std::string(index.field->text) + "' instead", tokSpan(*index.field));
        return VariantChoice{context.semaError, nullptr, 0};
    }
    if (Symbol* symbol = sum->variants[*at].symbol) uses.push_back({tokSpan(*index.field), symbol, false});
    return VariantChoice{defined, sum, *at};
}

// a variant named alone, which has to be one that holds nothing
inline SemaType* Sema::bareVariant(Expr& e, const VariantChoice& choice) {
    if (choice.sum == nullptr) {
        if (choice.type == context.semaError) return context.semaError;
        engine.printError(codes::variantPayload, "cherimoya requires 'Some' to have what it holds, please write 'Some <- [...]'", e.span);
        return context.semaError;
    }
    auto& variant = choice.sum->variants[choice.index];
    if (!variant.elements.empty()) {
        std::string what = variant.elements.size() == 1 ? "a '" + variant.elements[0]->toString() + "'" : "its payload";
        engine.printError(codes::variantPayload, "cherimoya requires '" + variant.name + "' to have what it holds, please write '" + variant.name + " <- [...]' with " + what, e.span);
        return context.semaError;
    }
    // a generic sum's variant that holds nothing says nothing of its parameters, so the copy has to be expected
    if (NamedSemaType* generic = asNamed(choice.type); generic && generic->isGeneric()) {
        SemaType* copy = copyFrom(generic, Given{}, variant.name, e.span);
        if (isPoisoned(copy)) return copy;
        madeVariants[&e] = {asSum(copy), choice.index};
        return copy;
    }
    madeVariants[&e] = {choice.sum, choice.index};
    return choice.type;
}

// a variant made from a pack of what it holds, Circle <- [1.0] or Rect <- [w <- 2.0, h <- 3.0], where Some <- [x] is the x it holds, a Some[T]
inline SemaType* Sema::constructVariant(ConstructExpr& construct, const VariantChoice& choice) {
    Expr& pack = *construct.pack;
    if (choice.type == context.semaError) {
        checkExpr(pack);
        return context.semaError;
    }
    std::string name = choice.sum ? choice.sum->variants[choice.index].name : "Some";
    auto& elems = static_cast<PackExpr&>(pack).elems;
    if (choice.sum && choice.sum->variants[choice.index].elements.empty()) {
        checkExpr(pack);
        engine.printError(codes::variantEmpty, "cherimoya requires a variant that holds nothing to be written alone, please write '" + name + "'", construct.span, {}, {{"Write '" + name + "'", {{construct.span, name}}}});
        return context.semaError;
    }
    // a Some holds one value, which it is
    if (name == "Some" && (choice.sum == nullptr || choice.sum->isMaybe())) {
        if (pack.kind != ExprKind::Pack || elems.size() != 1 || elems[0].name) {
            checkExpr(pack);
            engine.printError(codes::variantPayload, "cherimoya requires 'Some' to hold one value, please write 'Some <- [x]'", pack.span);
            return context.semaError;
        }
        SemaType* held = checkExpr(*elems[0].value, choice.sum ? choice.sum->some : nullptr);
        if (isPoisoned(held)) return held;
        if (choice.sum && !isCompatible(choice.sum->some, held, elems[0].value.get())) {
            mismatch(choice.sum->some, held, elems[0].value->span);
            return context.semaError;
        }
        pack.type = held;
        consume(*elems[0].value);
        // a Some is the value it holds, which becomes a Maybe where it flows into one
        madeVariants[&construct] = {nullptr, 0};
        return context.someType(choice.sum ? choice.sum->some : held);
    }
    auto& variant = choice.sum->variants[choice.index];
    SemaType* payload = variant.names.empty() ? context.tupleType(variant.elements) : context.recordType(variant.elements, variant.names);
    // a generic sum's variant learns its parameters from what it holds
    NamedSemaType* generic = asNamed(choice.type);
    if (generic && generic->isGeneric()) {
        Inferring infer{{}, paramsOf(generic)};
        if (pack.kind == ExprKind::Pack) inferring = &infer;
        SemaType* made = checkExpr(pack, payload);
        inferring = nullptr;
        if (isPoisoned(made)) return context.semaError;
        unify(payload, made, infer.bound);
        SemaType* copy = copyFrom(generic, infer.bound, variant.name + " <- " + textOf(pack.span), construct.span);
        if (isPoisoned(copy)) return copy;
        SemaType* filled = substitute(payload, infer.bound);
        if (!isCompatible(filled, made, &pack)) {
            mismatch(filled, made, pack.span);
            return context.semaError;
        }
        consume(pack);
        madeVariants[&construct] = {asSum(copy), choice.index};
        return copy;
    }
    SemaType* made = checkExpr(pack, payload);
    if (isPoisoned(made)) return context.semaError;
    if (!isCompatible(payload, made, &pack)) {
        mismatch(payload, made, pack.span);
        return context.semaError;
    }
    consume(pack);
    madeVariants[&construct] = {choice.sum, choice.index};
    return choice.type;
}
