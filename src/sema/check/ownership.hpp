#pragma once

#include "core.hpp"

// hands an owning value on to whatever takes it: a binding, a yield, a pack, a handle being made, or an unscoped input, where the call moves it once every argument is evaluated, so a binding holds nothing after it moves, which the control-flow graph tracks, and a value just made is no longer the statement's to free, where a top-level binding, a borrowed input, binder, or view, and an element can't be moved
inline void Sema::consume(Expr& e, bool isAtCall) {
    if (e.type == nullptr || !owns(e.type)) return;
    if (e.kind == ExprKind::Ann) return consume(*static_cast<AnnExpr&>(e).expr);
    if (isSlice(e)) {
        engine.printError(codes::sliceMoved, "cherimoya requires an array of its own to move, please pass the slice where a view is taken instead, since a slice views elements another array owns", e.span);
        return;
    }
    if (e.kind == ExprKind::Index) {
        auto& index = static_cast<IndexExpr&>(e);
        std::string what = index.field ? "a field" : index.args.empty() ? "a pointer" : "an element";
        engine.printError(codes::moveOutOfElement, "cherimoya doesn't support moving out of " + what + " yet, which take will do", e.span);
        return;
    }
    if (e.kind != ExprKind::Identifier) {
        fresh.erase(std::remove(fresh.begin(), fresh.end(), &e), fresh.end());
        return;
    }
    Symbol* symbol = static_cast<IdentifierExpr&>(e).decl;
    if (symbol == nullptr) return;
    std::string name(symbol->name);
    if (symbol->owner == 0) {
        engine.printError(codes::moveGlobal, "cherimoya requires '" + name + "' to be owned by a function to move it, please use it in place, since every function can use it", e.span, {{"'" + name + "' is declared here", symbol->span}});
    } else if (!symbol->isOwned && takeSubject(*symbol)) {
        facts.moves.insert(&e);
        escaped.insert(symbol);
    } else if (!symbol->isOwned) {
        std::string fix = symbol->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : symbol->isView ? "please move what it views instead" : "please move what it matched instead";
        engine.printError(codes::moveBorrowed, "cherimoya requires '" + name + "' to be owned to move it, " + fix, e.span, {{"'" + name + "' is declared here", symbol->span}});
    } else {
        (isAtCall ? facts.callMoves : facts.moves).insert(&e);
        escaped.insert(symbol);
    }
}

// moves the subject of the match an arm's name is bound in into that arm's names, which then own their parts the way a let's do, so the name can move out, where the subject has to be something a let could move,
// which is a move on that arm's path alone, and returns whether the name is one an arm bound
inline bool Sema::takeSubject(Symbol& name) {
    auto found = armBinders.find(&name);
    if (found == armBinders.end()) return false;
    auto [match, arm] = found->second;
    auto& names = armNames[arm];
    for (Symbol* named : names) {
        if (!named->isView) continue;
        engine.printError(codes::takeViews, "cherimoya doesn't support moving out of a match whose arm views what it matches yet, since the arm's names own their parts once one moves out", named->span);
        return true;
    }
    Expr& subject = *match->subject;
    std::string what = "'" + std::string(name.name) + "'";
    if (subject.kind == ExprKind::Identifier) {
        Symbol* owner = static_cast<IdentifierExpr&>(subject).decl;
        if (owner == nullptr) return true;
        std::string held(owner->name);
        if (owner->owner == 0) {
            engine.printError(codes::moveGlobal, "cherimoya requires '" + held + "' to be owned by a function to move " + what + " out of it, please use it in place, since every function can use it", name.span, {{"'" + held + "' is declared here", owner->span}});
            return true;
        }
        if (!owner->isOwned) {
            std::string fix = owner->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : "please move what it matched instead";
            engine.printError(codes::moveBorrowed, "cherimoya requires '" + held + "' to be owned to move " + what + " out of it, " + fix, name.span, {{"'" + held + "' is declared here", owner->span}});
            return true;
        }
        escaped.insert(owner);
    } else if (subject.kind == ExprKind::Index || isSlice(subject)) {
        engine.printError(codes::moveOutOfElement, "cherimoya doesn't support moving " + what + " out of an element yet, which take will do", name.span);
        return true;
    } else {
        // a value made for the match isn't freed with its statement once an arm takes it, so the arms that don't free it themselves
        fresh.erase(std::remove(fresh.begin(), fresh.end(), &subject), fresh.end());
        facts.takenTemporaries.insert(match);
    }
    facts.takingArms.insert(arm);
    for (Symbol* named : names) {
        named->isOwned = true;
        facts.views.erase(named);
    }
    return true;
}

// the paths a place is, which is what a view of it views: a binding, or what a view views, and every index and pointer after it, or the inputs a call that yields a view could view, or nothing for a value that isn't a place, or a call whose view would be of one
inline std::optional<std::vector<Path>> Sema::pathsOf(const Expr& e) {
    switch (e.kind) {
        case ExprKind::Ann:
            return pathsOf(*static_cast<const AnnExpr&>(e).expr);
        case ExprKind::Identifier: {
            const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
            if (symbol == nullptr || symbol->kind == SymbolKind::Function) return std::nullopt;
            if (symbol->isView) return facts.views.at(symbol);
            return std::vector<Path>{Path{symbol, {}}};
        }
        case ExprKind::Index: {
            auto& index = static_cast<const IndexExpr&>(e);
            auto base = pathsOf(*index.object);
            if (!base) return std::nullopt;
            PathStep step{index.args.empty() && !index.field, index.field ? std::optional<uint64_t>(tupleIndices[&index]) : index.args.empty() ? std::nullopt : fold(*index.args[0])};
            for (auto& path : *base) path.steps.push_back(step);
            return base;
        }
        case ExprKind::Call:
        case ExprKind::Pipe: {
            auto viewed = viewCalls.find(&e);
            if (viewed == viewCalls.end()) return std::nullopt;
            return viewed->second;
        }
        default:
            return std::nullopt;
    }
}

// the places a value holding addresses names, which stay where they are while it's used, or nothing when they can't be traced
inline std::optional<std::vector<Path>> Sema::addressesOf(const Expr& e) {
    switch (e.kind) {
        case ExprKind::Ann:
            return addressesOf(*static_cast<const AnnExpr&>(e).expr);
        // a handle's address names a place inside it, which replacing the handle frees
        case ExprKind::Addr: {
            auto& operand = *static_cast<const AddrExpr&>(e).operand;
            auto paths = pathsOf(operand);
            if (!paths) return std::nullopt;
            std::vector<PathStep> inside;
            SemaType* type = operand.type;
            for (HandleSemaType* pointer = asPointer(type); pointer; pointer = asPointer(type)) {
                inside.push_back(PathStep{true, std::nullopt});
                type = pointer->element;
            }
            if (asHeapArray(type)) inside.push_back(PathStep{false, std::nullopt});
            for (auto& path : *paths) path.steps.insert(path.steps.end(), inside.begin(), inside.end());
            return paths;
        }
        // a binding or an input of addresses names what it was given
        case ExprKind::Identifier: {
            const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
            auto named = symbol ? facts.views.find(symbol) : facts.views.end();
            if (named == facts.views.end()) return std::nullopt;
            if (!symbol->isView || symbol->kind == SymbolKind::Param) return named->second;
            // a view of bindings of addresses names what they name
            std::vector<Path> through;
            for (auto& path : named->second) {
                auto held = facts.views.find(path.root);
                if (held == facts.views.end()) return std::nullopt;
                through.insert(through.end(), held->second.begin(), held->second.end());
            }
            return through;
        }
        // an element of an array of addresses could be any of them, and a pointer's holds what it was made with
        case ExprKind::Index:
            return addressesOf(*static_cast<const IndexExpr&>(e).object);
        // a construction names what its pack does
        case ExprKind::Construct:
            return addressesOf(*static_cast<const ConstructExpr&>(e).pack);
        // a pack of addresses names what each of its elements does
        case ExprKind::Pack: {
            std::vector<Path> named;
            for (auto& element : static_cast<const PackExpr&>(e).elems) {
                auto paths = addressesOf(*element.value);
                if (!paths) return std::nullopt;
                named.insert(named.end(), paths->begin(), paths->end());
            }
            return named;
        }
        // a handle made from addresses names what they do
        case ExprKind::Call:
        case ExprKind::Pipe: {
            if (auto made = madeFrom(e)) return made;
            // and a call yielding addresses names what its arguments do
            auto named = addressCalls.find(&e);
            if (named == addressCalls.end()) return std::nullopt;
            return named->second;
        }
        default:
            return std::nullopt;
    }
}

// the places a handle made by calling its type names, through what it's made from that holds addresses, or nothing for any other call
inline std::optional<std::vector<Path>> Sema::madeFrom(const Expr& e) {
    std::vector<const Expr*> sources;
    if (e.kind == ExprKind::Call) {
        auto& call = static_cast<const CallExpr&>(e);
        if (call.callee->kind != ExprKind::TypeExpr) return std::nullopt;
        for (auto& arg : call.args) sources.push_back(arg.value.get());
    } else {
        auto& pipe = static_cast<const PipeExpr&>(e);
        if (pipe.rhs->kind != ExprKind::TypeExpr) return std::nullopt;
        sources.push_back(pipe.lhs.get());
    }
    // a length isn't a place, so only what holds addresses is traced
    std::vector<Path> named;
    for (const Expr* source : sources) {
        if (!holdsAddress(source->type)) continue;
        auto paths = addressesOf(*source);
        if (!paths) return std::nullopt;
        named.insert(named.end(), paths->begin(), paths->end());
    }
    return named;
}

// what of a place can be written, itself first and then each level in, the way a binding's mutability says, or everything for a value that isn't a place, which is a copy nothing else sees
// how writable a tuple's part is: a tuple has one level of its own, so its parts are as writable as it is all the way in
inline std::vector<bool> Sema::tuplePart(const std::vector<bool>& levels, SemaType* part) {
    return std::vector<bool>(mutabilityOf(nullptr, part).size(), !levels.empty() && levels[0]);
}

inline std::vector<bool> Sema::placeLevels(const Expr& e) {
    if (e.kind == ExprKind::Ann) return placeLevels(*static_cast<const AnnExpr&>(e).expr);
    if (e.kind == ExprKind::Identifier && static_cast<const IdentifierExpr&>(e).decl) return static_cast<const IdentifierExpr&>(e).decl->mutability;
    // a slice writes the elements its array lets be written, but never replaces itself, since its array owns them
    if (isSlice(e)) {
        auto levels = placeLevels(*static_cast<const IndexExpr&>(e).object);
        if (!levels.empty()) levels[0] = false;
        return levels;
    }
    if (e.kind == ExprKind::Index) {
        auto& index = static_cast<const IndexExpr&>(e);
        auto levels = placeLevels(*index.object);
        if (index.object->type && asTuple(index.object->type)) return tuplePart(levels, e.type);
        if (!levels.empty()) levels.erase(levels.begin());
        return levels;
    }
    auto levels = viewLevels.find(&e);
    if (levels != viewLevels.end()) return levels->second;
    return std::vector<bool>(16, true);
}

// what a type holds depth levels in, itself at depth 0, the elements of an array or a pointer's value at 1, and so on
inline SemaType* Sema::typeAt(SemaType* type, size_t depth) {
    for (size_t i = 0; i < depth && type; i++) type = elementOf(type);
    return type;
}

// what passing each argument does: an unscoped input takes over what it's given, which moves once every argument is evaluated, so another argument can still read it first, and an input that's a view, written or, for an owning type, not, borrows it, where what it can write has to be writable where it comes from, and what it could free or move, by writing over what owns memory, is recorded for the views that point into it, and a call that yields a view views every argument it borrows
inline void Sema::passArguments(Expr& call, const Symbol& function, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots) {
    std::vector<Path> viewed;
    std::vector<Path> named;
    bool isViewOfPlaces = true;
    // a function gets a value once if it takes it over, or as many times as it likes if it only borrows it, so what it frees is never what it also holds
    auto twice = refuseTakenTwice(function, signature, args, slots);
    for (size_t i = 0; i < args.size(); i++) {
        if (!slots[i] || twice == i) continue;
        Expr& arg = *args[i].value;
        auto& input = function.function->inputs[*slots[i]];
        SemaType* type = unview(signature.params[*slots[i]]);
        if (isPoisoned(type) || !arg.type || isPoisoned(arg.type)) continue;
        auto paths = pathsOf(arg);
        if (isTaking(input)) {
            consume(arg, true);
            if (paths) {
                for (auto& path : *paths) facts.callHarms[&call].push_back({path, true});
            }
            continue;
        }
        bool isView = asView(signature.params[*slots[i]]) != nullptr;
        // an input holding addresses keeps what they name where it is for the call, and so does what a call yields from it
        if (holdsAddress(type)) {
            if (auto held = addressesOf(arg)) named.insert(named.end(), held->begin(), held->end());
        }
        if (!isView && !owns(type)) continue;
        if (paths) {
            viewed.insert(viewed.end(), paths->begin(), paths->end());
        } else {
            isViewOfPlaces = false;
        }
        // a borrowed handle can't be rebound, so only a written view can write the place itself
        auto levels = mutabilityOf(input.type.get(), type);
        auto place = placeLevels(arg);
        bool isHarmful = false;
        for (size_t level = isView ? 0 : 1; level < levels.size(); level++) {
            if (!levels[level]) continue;
            if (owns(typeAt(type, level))) isHarmful = true;
            if (!paths || (level < place.size() && place[level])) continue;
            std::string name = textOf(arg.span);
            std::string fn(function.name);
            if (level == 0) {
                engine.printError(codes::passImmutable, "cherimoya requires '" + name + "' to be mutable to pass it to '" + fn + "', please declare it with 'let " + name + " :: mut <- ...;'", arg.span);
            } else {
                engine.printError(codes::passImmutable, "cherimoya requires the elements of '" + name + "' to be mutable to pass it to '" + fn + "', please declare it as '" + writableAt(arg.type, level - 1) + "'", arg.span);
            }
            break;
        }
        if (isHarmful && paths) {
            for (auto& path : *paths) facts.callHarms[&call].push_back({path, false});
        }
        // a view that can replace what it views whole could free what's there, so that can't live on the stack
        if (isView && !levels.empty() && levels[0] && owns(type) && paths) {
            for (auto& path : *paths) escaped.insert(path.root);
        }
    }
    // a call yielding addresses names any place it was given a view of or an address of
    if (holdsAddress(signature.returns)) {
        named.insert(named.end(), viewed.begin(), viewed.end());
        addressCalls[&call] = isViewOfPlaces ? std::optional<std::vector<Path>>(named) : std::nullopt;
    }
    if (!asView(signature.returns)) return;
    viewCalls[&call] = isViewOfPlaces ? std::optional<std::vector<Path>>(viewed) : std::nullopt;
    auto& output = function.function->outputs;
    if (output.size() == 1 && output[0].type) viewLevels[&call] = mutabilityOf(output[0].type.get(), unview(signature.returns));
}

// reports an argument that an input takes over which another argument of the same call also gives, whole or in part, since the function could free it while it still holds or views it, and gives the one reported, which isn't passed
inline std::optional<size_t> Sema::refuseTakenTwice(const Symbol& function, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots) {
    std::vector<std::optional<std::vector<Path>>> paths;
    for (auto& arg : args) paths.push_back(arg.value->type && !isPoisoned(arg.value->type) ? pathsOf(*arg.value) : std::nullopt);
    for (size_t i = 0; i < args.size(); i++) {
        if (!slots[i] || !paths[i] || !isTaking(function.function->inputs[*slots[i]]) || !owns(unview(signature.params[*slots[i]]))) continue;
        for (size_t j = 0; j < args.size(); j++) {
            if (j == i || !paths[j]) continue;
            bool isShared = false;
            for (auto& taken : *paths[i]) {
                for (auto& other : *paths[j]) isShared = isShared || reaches(taken, other, true) || reaches(other, taken, true);
            }
            if (!isShared) continue;
            std::string name = textOf(args[i].value->span);
            std::string fn(function.name);
            engine.printError(codes::passTakenOnce, "cherimoya requires a value '" + fn + "' takes over to be given to it once, please give it something else here, since '" + fn + "' could free '" + name + "' while it still has it", args[j].value->span,
                {{"'" + fn + "' takes over '" + name + "' here", args[i].value->span}});
            return j;
        }
    }
    return std::nullopt;
}
