#pragma once

#include "core.hpp"

// checks a slice, xs[a, ..., <b], a view of the elements of an array from a up to b, whose open ends are the array's own, and gives it as an arr[T] however the array holds them, where one that skips elements or counts down waits for strided slices
inline SemaType* Sema::checkSlice(IndexExpr& index) {
    auto object = checkExpr(*index.object);
    auto& range = static_cast<RangeExpr&>(*index.args[0]);
    isSliceEnds = true;
    auto bounds = checkExpr(range, context.rangeType(context.intType("i64u")));
    isSliceEnds = false;
    if (isPoisoned(object) || isPoisoned(bounds)) return context.semaError;
    auto integer = asInt(asRange(bounds)->element);
    if (!integer || integer->isSigned) {
        std::string what = integer ? "unsigned, please convert them, like 'i64u(i)'" : "unsigned integers, please use 'i64u' ends";
        engine.printError(codes::indexUnsigned, "cherimoya requires a slice's ends to be " + what, range.span);
        return context.semaError;
    }
    if (asRange(object)) {
        engine.printError(codes::rangeSlice, "cherimoya doesn't support slicing a range yet, please make a range with the ends you want", index.span);
        return context.semaError;
    }
    if (!asArray(object) && !asHeapArray(object)) {
        engine.printError(codes::indexArray, "cherimoya expected an array or a range before '[...]', got '" + object->toString() + "' instead", index.object->span);
        return context.semaError;
    }
    // a second element before the ... is a stride, which a slice can only have when it's 1
    std::vector<RangeElem*> values;
    size_t before = 0;
    for (auto& elem : range.elems) {
        if (!elem.value) {
            before = values.size();
            continue;
        }
        values.push_back(&elem);
    }
    bool isStrided = before == 2 && !(fold(*values[0]->value) && fold(*values[1]->value) && *fold(*values[1]->value) == *fold(*values[0]->value) + 1);
    // a marker that counts down, or two ends known when compiling that do, make it reversed, which is strided too
    bool isDown = std::any_of(values.begin(), values.end(), [&](RangeElem* e) {
        bool isFirst = e == values.front() && before > 0;
        return e->marker && e->marker->kind == (isFirst ? TokenKind::Lt : TokenKind::Gt);
    });
    if (before == 1 && values.size() == 2 && !values[0]->marker && !values[1]->marker) {
        auto first = fold(*values[0]->value);
        auto last = fold(*values[1]->value);
        isDown = isDown || (first && last && *first > *last);
    }
    if (isStrided || isDown) {
        engine.printError(codes::stridedSlice, "cherimoya doesn't support strided slices yet, please loop over a strided range and index the array, like 'repeat (i) <- [0, 2, ..., <" + textOf(index.object->span) + ".len()] { ... }'", index.span);
        return context.semaError;
    }
    return context.handleType(HandleKind::Array, elementOf(object));
}

// checks a field, p.x, which picks a record's part by its name, where a method's name written without its call is reported as that
inline SemaType* Sema::checkField(IndexExpr& index) {
    if (auto qualified = qualifiedVariant(index)) return bareVariant(index, *qualified);
    auto object = checkExpr(*index.object);
    if (isPoisoned(object)) return object;
    std::string_view name = index.field->text;
    Span named = tokSpan(*index.field);
    TupleSemaType* record = asTuple(object);
    if (record && record->isRecord()) {
        if (auto at = record->field(name)) {
            if (refuseHidden(object, std::string(name), named)) return context.semaError;
            tupleIndices[&index] = *at;
            return record->elements[*at];
        }
        std::string fields;
        for (size_t i = 0; i < record->names.size(); i++) fields += (i ? ", '" : "'") + record->names[i] + "'";
        engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + object->toString() + "', which has " + fields + ", got '" + std::string(name) + "' instead", named);
        return context.semaError;
    }
    if (hasMethod(object, name)) {
        engine.printError(codes::methodUncalled, "cherimoya requires a method to be called, please write '" + textOf(index.span) + "()'", index.span, {}, {{"Call it with '()'", {insertion(index.span.end, "()")}}});
        return context.semaError;
    }
    // an array's length by the name another language gives it is len, called
    if (isLengthName(name) && hasMethod(object, "len")) return unknownMethod(object, name, index.span, named, false);
    engine.printError(codes::fieldUnknown, "cherimoya expected a record before '." + std::string(name) + "', got '" + object->toString() + "' instead", index.object->span);
    return context.semaError;
}

// checks indexing an array, xs[i], by one unsigned integer, where a literal index is an i64u, and one into a fixed array known when the program compiles has to be below its length, and gives the element's type, or dereferencing a pointer, p[], which gives its value
inline SemaType* Sema::checkIndex(IndexExpr& index) {
    // a name matched with -> only takes a variant's payload apart in a pattern
    for (size_t i = 0; i < index.names.size(); i++) {
        if (!index.names[i]) continue;
        auto& name = *index.names[i];
        engine.printError(codes::indexUnnamed, "cherimoya requires index arguments to be unnamed, please remove '" + std::string(name.text) + " ->'", tokSpan(name), {}, {{"Remove '" + std::string(name.text) + " ->'", {{Span{name.loc, index.args[i]->span.start}, ""}}}});
    }
    if (index.field) return checkField(index);
    if (isSlice(index)) return checkSlice(index);
    // other languages count from the end with a negative index
    if (index.args.size() == 1 && index.args[0]->kind == ExprKind::Unary) {
        auto& unary = static_cast<UnaryExpr&>(*index.args[0]);
        if (unary.op.kind == TokenKind::Minus && unary.operand->kind == ExprKind::IntLiteral) {
            checkExpr(*index.object);
            std::string object = textOf(index.object->span);
            std::string written = object + ".len() - " + textOf(unary.operand->span);
            engine.printError(codes::negativeIndex, "cherimoya uses 'xs[xs.len() - 1]' for the last element instead of 'xs[-1]' as follows: " + object + "[" + written + "]", unary.span, {},
                {{"Write '" + written + "'", {{unary.span, written}}}});
            return context.semaError;
        }
    }
    auto object = checkExpr(*index.object);
    if (index.args.empty()) {
        if (isPoisoned(object)) return object;
        if (!asPointer(object)) {
            engine.printError(codes::derefPointer, "cherimoya expected a pointer before '[]', got '" + object->toString() + "' instead", index.object->span);
            return context.semaError;
        }
        return asPointer(object)->element;
    }
    std::vector<SemaType*> positions;
    for (auto& arg : index.args) positions.push_back(checkExpr(*arg, context.intType("i64u")));
    if (isPoisoned(object)) return object;
    auto array = asArray(object);
    auto heap = asHeapArray(object);
    auto range = asRange(object);
    // a tuple's index picks the element, whose type is known only when the index is
    if (TupleSemaType* tuple = asTuple(object)) {
        if (index.args.size() != 1 || isPoisoned(positions[0])) return index.args.size() == 1 ? positions[0] : context.semaError;
        auto value = fold(*index.args[0]);
        if (!value) {
            engine.printError(codes::tupleIndex, "cherimoya requires a tuple's index to be known when the program compiles, please write a number, like '" + textOf(index.object->span) + "[0]', since its elements have different types", index.args[0]->span);
            return context.semaError;
        }
        if (*value >= tuple->elements.size()) {
            engine.printError(codes::indexBounds, "cherimoya expected an index below " + std::to_string(tuple->elements.size()) + " into '" + textOf(index.object->span) + "', got " + std::to_string(*value) + " instead", index.args[0]->span);
            return context.semaError;
        }
        tupleIndices[&index] = *value;
        return tuple->elements[*value];
    }
    if (!array && !heap && !range) {
        engine.printError(codes::indexArray, "cherimoya expected an array or a range before '[...]', got '" + object->toString() + "' instead", index.object->span);
        return context.semaError;
    }
    if (index.args.size() != 1) {
        engine.printError(codes::indexCount, "cherimoya expected 1 index into an array, got " + std::to_string(index.args.size()) + " instead", index.span);
        return context.semaError;
    }
    auto position = positions[0];
    auto& at = *index.args[0];
    if (isPoisoned(position)) return position;
    auto integer = asInt(position);
    if (!integer) {
        engine.printError(codes::indexInteger, "cherimoya expected an unsigned integer as an index, got '" + position->toString() + "' instead", at.span);
        return context.semaError;
    }
    if (integer->isSigned) {
        engine.printError(codes::indexUnsigned, "cherimoya requires an index to be unsigned, please convert it, like 'i64u(" + textOf(at.span) + ")'", at.span, {},
            {{"Convert it with 'i64u(...)'", {insertion(at.span.start, "i64u("), insertion(at.span.end, ")")}}});
        return context.semaError;
    }
    if (range) {
        if (!isUnstrided(*index.object)) return range->element;
        requireStride(*index.object, "to index it");
        return context.semaError;
    }
    if (!array) return heap->element;
    // a constant index past the end is caught here, but an array sized by a comptime integer only has a size in each copy, where it's checked when the program runs, like any other index
    if (auto value = fold(at); value && !array->sizeParam && copying == 0 && *value >= array->size) {
        engine.printError(codes::indexBounds, "cherimoya expected an index below " + std::to_string(array->size) + " into '" + textOf(index.object->span) + "', got " + std::to_string(*value) + " instead", at.span);
        return context.semaError;
    }
    return array->element;
}
