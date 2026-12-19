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
        // what it calls that has the effect, or itself, so the message says where it comes from
        std::string from;
        if (!(directEffects.count(fn) && (directEffects.at(fn) & missing))) {
            for (const FnDecl* callee : callees[fn]) {
                if (effects.count(callee) && (effects.at(callee) & missing)) {
                    from = std::string(callee->name.text);
                    break;
                }
            }
        }
        unsigned all = effects.at(fn);
        std::string needed = effectText(missing);
        std::string because = from.empty() ? ", since it does that itself" : ", since it calls '" + from + "', which does";
        Span span{fn->effects.front().loc, fn->effects.back().loc + fn->effects.back().text.size()};
        engine.printError(codes::effectMissing, "cherimoya requires '" + std::string(fn->name.text) + "' to say it uses " + needed + ", please write '" + effectText(all | *written) + "' after its name's '->'" + because, span, {}, {{"Write '" + effectText(all | *written) + "'", {{span, effectText(all | *written)}}}});
    }
}

// effects as they're written, io & alloc, or pure for none
inline std::string Sema::effectText(unsigned effect) {
    std::string text;
    if (effect & effectIo) text = "io";
    if (effect & effectAlloc) text += text.empty() ? "alloc" : " & alloc";
    return text.empty() ? "pure" : text;
}
