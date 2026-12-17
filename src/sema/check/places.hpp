#pragma once

#include "core.hpp"

// finds what an assignment writes whose type has a predicate, innermost first, which has to hold again once the write is done: what the place is inside of, p in p.x <- 1, and the place itself when an operator works out its new value, p +<- 1 for a refinement
inline void Sema::invariantsWritten(AssignStmt& assign) {
    std::vector<std::pair<const Expr*, NamedSemaType*>> written;
    const Expr* place = assign.place.get();
    while (place->kind == ExprKind::Ann) place = static_cast<const AnnExpr*>(place)->expr.get();
    NamedSemaType* own = asNamed(place->type);
    if (assign.op && own && own->predicate) written.push_back({place, own});
    for (auto& object : invariantObjects(*place)) written.push_back(object);
    if (!written.empty()) invariantWrites[&assign] = written;
}

// what a place is inside of whose type has a predicate, innermost first, p in p.x for a product with an invariant, which writing to the place can break
inline std::vector<std::pair<const Expr*, NamedSemaType*>> Sema::invariantObjects(const Expr& place) const {
    std::vector<std::pair<const Expr*, NamedSemaType*>> objects;
    const Expr* e = &place;
    while (e->kind == ExprKind::Ann) e = static_cast<const AnnExpr*>(e)->expr.get();
    while (e->kind == ExprKind::Index) {
        const Expr* object = static_cast<const IndexExpr*>(e)->object.get();
        while (object->kind == ExprKind::Ann) object = static_cast<const AnnExpr*>(object)->expr.get();
        NamedSemaType* named = asNamed(object->type);
        if (named && named->predicate) objects.push_back({object, named});
        e = object;
    }
    return objects;
}

// checks taking an address, which has to be of a place
inline SemaType* Sema::checkAddress(AddrExpr& a) {
    SemaType* type = checkExpr(*a.operand);
    if (isPoisoned(type)) return context.semaError;
    if (!pathsOf(*a.operand)) {
        engine.printError(codes::addressOfPlace, "cherimoya requires an address to be of a place, please bind the value first and take the binding's address", a.operand->span);
        return context.semaError;
    }
    // a pointer's address is what it points at, through every pointer to a pointer
    while (HandleSemaType* pointer = asPointer(type)) type = pointer->element;
    return context.addressType(type);
}

// the type a level of what a type holds has to be written as so it can be written: arr[2, arr[3, i64]] at level 1 is arr[2, arr[3, mut i64]], and ptr[i64] at level 0 is ptr[mut i64]
inline std::string Sema::writableAt(SemaType* type, size_t level) {
    // a tuple's parts are as writable as the tuple, so it's the tuple that's mut
    if (asTuple(type)) return "mut " + type->toString();
    SemaType* element = elementOf(type);
    if (!element) return type->toString();
    std::string head = asArray(type) ? "arr[" + std::to_string(asArray(type)->size) + ", " : asPointer(type) ? "ptr[" : "arr[";
    return head + (level == 0 ? "mut " + element->toString() : writableAt(element, level - 1)) + "]";
}

// checks an element as the left side of an assignment, xs[i] or m[i][j], where the array has to be a binding whose elements at that depth can be written
inline SemaType* Sema::checkElementPlace(IndexExpr& place) {
    auto type = checkExpr(place);
    // a range works its elements out instead of storing them, so there's nothing to write
    if (asRange(place.object->type)) {
        engine.printError(codes::rangeAssign, "cherimoya requires an array to assign to an element, since an array is a collection that stores its elements while a range is one that lazily calculates them from how it was made, please make an array from the range", place.span);
        return type;
    }
    // a slice's elements are its array's, at the same depth, and a slice itself is never replaced
    if (isSlice(place)) {
        if (!isPoisoned(type)) engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding or its elements, please assign to the slice's elements one at a time", place.span);
        return type;
    }
    size_t depth = 0;
    Expr* root = &place;
    while (root->kind == ExprKind::Index) {
        if (!isSlice(*root)) depth++;
        root = static_cast<IndexExpr&>(*root).object.get();
    }
    auto symbol = root->kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(*root).decl : nullptr;
    if (symbol == nullptr || symbol->kind == SymbolKind::Function) {
        if (!isPoisoned(type)) engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding or its elements, please store the value in a 'let' first", place.span);
        return type;
    }
    checkLooped(place);
    // what the place lets be written, which goes through a tuple's parts at the tuple's own level
    auto levels = placeLevels(place);
    if (isPoisoned(type) || (!levels.empty() && levels[0])) return type;
    std::string name(symbol->name);
    // what holds the place, depth - 1 levels in, says whether it's elements or a pointer's value
    SemaType* holder = symbol->type;
    for (size_t i = 1; i < depth && holder; i++) holder = elementOf(holder);
    // a slice's elements are its array's, which is where they'd be made writable
    if (sliceViews.count(symbol) && !facts.views[symbol].empty()) {
        const Path& viewed = facts.views[symbol].front();
        size_t level = depth - 1 + viewed.steps.size() - 1;
        std::string array(viewed.root->name);
        engine.printError(codes::elementsImmutable, "cherimoya requires the elements of '" + array + "' to be mutable to write them through '" + name + "', please declare it as '" + writableAt(viewed.root->type, level) + "'",
            place.span, {{"'" + array + "' is declared here", viewed.root->span}}, mutability(*viewed.root, true));
        return type;
    }
    // a record's parts are its fields
    TupleSemaType* record = asTuple(holder);
    std::string parts = record && record->isRecord() ? "the fields of '" : "the elements of '";
    std::string what = asPointer(holder) ? "the value of '" + name + "' to be mutable to assign to it" : parts + name + "' to be mutable to assign to them";
    engine.printError(codes::elementsImmutable, "cherimoya requires " + what + ", please declare it as '" + writableAt(symbol->type, depth - 1) + "'",
        place.span, {{"'" + name + "' is declared here", symbol->span}}, mutability(*symbol, true));
    return type;
}

// checks the left side of an assignment: it has to be a binding declared mut, or an element it can write, and gives the type it holds
inline SemaType* Sema::checkPlace(Expr& place) {
    if (place.kind == ExprKind::Index) return checkElementPlace(static_cast<IndexExpr&>(place));
    if (place.kind != ExprKind::Identifier) return checkExpr(place);
    auto& identifier = static_cast<IdentifierExpr&>(place);
    auto type = checkIdentifier(identifier, true);
    place.type = type;
    auto symbol = identifier.decl;
    if (symbol && !symbol->isView) checkLooped(place);
    if (symbol == nullptr || symbol->isMutable()) return type;
    std::string name(identifier.name);
    if (symbol->kind == SymbolKind::Function) {
        engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding, please assign to a 'let' instead of the function '" + name + "'", place.span);
        return context.semaError;
    }
    // a loop's binder over an array writes the element through (x :: mut), and one over a range is a value of that pass, which a new binding holds
    if (rangeBinders.count(symbol)) {
        engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please bind its value to a new name with 'let', since a range's elements are values", place.span, {{"'" + name + "' is declared here", symbol->span}});
        return type;
    }
    if (elementBinders.count(symbol) && !destructured.count(symbol)) {
        engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please declare it as '(" + name + " :: mut)'", place.span, {{"'" + name + "' is declared here", symbol->span}},
            {{"Make '" + name + "' mutable", {insertion(symbol->span.end, " :: mut")}}});
        return type;
    }
    // a name in a pattern says it's mut where it's named, in front of the type it already says, or after peek
    if (destructured.count(symbol)) {
        std::string declared = name + " :: mut";
        std::vector<Edit> edits{insertion(symbol->span.end, " :: mut")};
        auto said = patternTypes.find(symbol);
        if (said != patternTypes.end()) {
            Span span = said->second->span;
            std::string text(engine.getManager().text().substr(span.start, span.length()));
            bool isPeek = text.rfind("peek", 0) == 0;
            text = isPeek ? "peek mut" + text.substr(4) : "mut " + text;
            declared = name + " :: " + text;
            edits = {{span, text}};
        }
        engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please declare it as '" + declared + "' in its pattern", place.span, {{"'" + name + "' is declared here", symbol->span}},
            {{"Make '" + name + "' mutable", edits}});
        return type;
    }
    auto fix = symbol->kind == SymbolKind::Param && !isPoisoned(type) ? "declare it as '" + name + " :: mut " + type->toString() + "'" : "declare it with 'let " + name + " :: mut <- ...;'";
    engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please " + fix, place.span, {{"'" + name + "' is declared here", symbol->span}}, mutability(*symbol));
    return type;
}
