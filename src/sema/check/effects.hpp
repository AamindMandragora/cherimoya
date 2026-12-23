#pragma once

#include "core.hpp"

// records what the function being checked does itself, io or alloc
inline void Sema::useEffect(unsigned effect) {
    if (!effectOwners.empty()) directEffects[effectOwners.back()] |= effect;
}

// records that the function being checked calls another, whose effects are then its too
inline void Sema::callsFunction(const Symbol* function) {
    if (!effectOwners.empty() && function && function->function && function->function != effectOwners.back()) callees[effectOwners.back()].insert(function->function);
}

// records the drops and outputs written for a type and everything it holds, which a value of it calls where it's freed or shown, where each type is looked at once, so one that holds itself ends
inline void Sema::callsWritten(SemaType* type, bool isShown) {
    std::unordered_set<SemaType*> seen;
    std::vector<SemaType*> waiting{type};
    while (!waiting.empty()) {
        SemaType* at = waiting.back();
        waiting.pop_back();
        if (!at || isPoisoned(at) || !seen.insert(at).second) continue;
        if (isShown) {
            if (auto found = shows.find(at); found != shows.end()) callsFunction(found->second);
        }
        if (NamedSemaType* named = asNamed(at)) {
            if (!isShown && named->dropper) callsFunction(named->dropper);
            if (named->base) waiting.push_back(named->base);
            if (SumSemaType* sum = named->base ? asSum(named->base) : nullptr) {
                for (auto& variant : sum->variants) waiting.insert(waiting.end(), variant.elements.begin(), variant.elements.end());
            }
            continue;
        }
        if (HandleSemaType* handle = asHandle(at)) waiting.push_back(handle->element);
        else if (ArraySemaType* array = asArray(at)) waiting.push_back(array->element);
        else if (TupleSemaType* tuple = asTuple(at)) waiting.insert(waiting.end(), tuple->elements.begin(), tuple->elements.end());
        else if (SumSemaType* sum = asSum(at)) {
            for (auto& variant : sum->variants) waiting.insert(waiting.end(), variant.elements.begin(), variant.elements.end());
        }
    }
}

// the effects written for a function, from its tokens, or nothing when none are written, reporting any that aren't effects
inline std::optional<unsigned> Sema::writtenEffects(const FnDecl& fn) {
    if (fn.effects.empty()) return std::nullopt;
    unsigned written = 0;
    for (const Token& effect : fn.effects) {
        if (effect.text == "io") written |= effectIo;
        else if (effect.text == "alloc") written |= effectAlloc;
        else if (effect.text == "pure" && fn.effects.size() == 1) continue;
        else if (effect.text == "pure") engine.printError(codes::effectUnknown, "cherimoya requires 'pure' to be written alone, please remove it or the other effects, since it says there are none", tokSpan(effect));
        else engine.printError(codes::effectUnknown, "cherimoya expected an effect, 'io', 'alloc', or 'pure', got '" + std::string(effect.text) + "' instead", tokSpan(effect));
    }
    return written;
}

// works out every function's effects from what it does and what it calls, which goes round until nothing changes, so a function calling itself has its own, then checks each one whose effects are written has every one it uses
inline void Sema::inferEffects() {
    for (auto& [fn, effect] : directEffects) effects[fn] |= effect;
    for (bool isChanged = true; isChanged;) {
        isChanged = false;
        for (auto& [fn, called] : callees) {
            unsigned all = effects[fn];
            for (const FnDecl* callee : called) all |= effects.count(callee) ? effects.at(callee) : 0;
            if (all != effects[fn]) {
                effects[fn] = all;
                isChanged = true;
            }
        }
    }
    for (const FnDecl* fn : effectChecked) {
        auto written = writtenEffects(*fn);
        if (!written) continue;
        unsigned missing = (effects.count(fn) ? effects.at(fn) : 0) & ~*written;
        if (!missing) continue;
        // where each missing effect comes from, itself or the first function it calls that has it, said once per source, like ", since it uses alloc itself, and freeing an 'Order' calls its 'drop', which uses io"
        std::string because;
        unsigned left = missing;
        if (auto those = directEffects.count(fn) ? directEffects.at(fn) & left : 0) {
            because += ", since it uses " + effectText(those) + " itself";
            left ^= those;
        }
        for (auto callee : callees[fn]) {
            if (left == 0) break;
            if (!effects.count(callee)) continue;
            if (auto those = effects.at(callee) & left) {
                because += because.empty() ? ", since " : ", and ";
                because += calledText(callee) + ", which uses " + effectText(those);
                left ^= those;
            }
        }
        unsigned all = effects.at(fn);
        std::string needed = effectText(missing);
        Span span{fn->effects.front().loc, fn->effects.back().loc + fn->effects.back().text.size()};
        engine.printError(codes::effectMissing, "cherimoya requires '" + std::string(fn->name.text) + "' to say it uses " + needed + ", please write '" + effectText(all | *written) + "' after its name's '->'" + because, span, {}, {{"Write '" + effectText(all | *written) + "'", {{span, effectText(all | *written)}}}});
    }
}

// what calling a function looks like to the function that calls it, where a type's drop or output is called by freeing or showing one of it
inline std::string Sema::calledText(const FnDecl* callee) {
    // a or an, by how the type's name starts
    auto article = [](const std::string& name) { return std::string(name.find_first_of("AEIOUaeiou") == 0 ? "an '" : "a '") + name + "'"; };
    auto* type = callee->decl ? static_cast<FunctionSemaType*>(callee->decl->type) : nullptr;
    SemaType* of = type && type->params.size() == 1 ? unview(type->params[0]) : nullptr;
    NamedSemaType* named = of ? asNamed(of) : nullptr;
    if (named && named->dropper == callee->decl) return "freeing " + article(of->toString()) + " calls its 'drop'";
    if (auto shown = of ? shows.find(of) : shows.end(); shown != shows.end() && shown->second == callee->decl) return "showing " + article(of->toString()) + " calls its 'output'";
    return "it calls '" + std::string(callee->name.text) + "'";
}

// effects as they're written, io & alloc, or pure for none
inline std::string Sema::effectText(unsigned effect) {
    std::string text;
    if (effect & effectIo) text = "io";
    if (effect & effectAlloc) text += text.empty() ? "alloc" : " & alloc";
    return text.empty() ? "pure" : text;
}
