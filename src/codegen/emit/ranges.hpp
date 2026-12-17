#pragma once

#include "core.hpp"

// whether a range's flags have one set
inline llvm::Value* Codegen::rangeFlag(llvm::Value* range, RangeFlag flag) {
    return irbuilder.CreateICmpNE(irbuilder.CreateAnd(irbuilder.CreateExtractValue(range, {4}), flag), irbuilder.getInt8(0));
}

// a flag's bit when a condition holds, and no bits otherwise
inline llvm::Value* Codegen::flagIf(llvm::Value* condition, RangeFlag flag) {
    return irbuilder.CreateSelect(condition, irbuilder.getInt8(flag), irbuilder.getInt8(0));
}

// the key an integer-like element is counted by, an unsigned number in the same order, which for a signed integer flips its sign bit, so a step between two elements never overflows
inline llvm::Value* Codegen::rangeKey(llvm::Value* value, SemaType* element) {
    IntSemaType* integer = asInt(element);
    if (!integer || !integer->isSigned) return value;
    return irbuilder.CreateXor(value, llvm::ConstantInt::get(value->getType(), llvm::APInt::getSignedMinValue(integer->bits)));
}

// the largest key an integer-like element has: a char's is 7F, a rune's 10FFFF, and every other type's every bit set
inline llvm::Value* Codegen::rangeMaxKey(SemaType* element) {
    llvm::Type* type = lower(element);
    if (element == sema.charType()) return llvm::ConstantInt::get(type, 0x7F);
    if (element == sema.runeType()) return llvm::ConstantInt::get(type, 0x10FFFF);
    // an enum's keys are its variants' tags, so its last is its last variant's
    if (SumSemaType* sum = asSum(element)) return llvm::ConstantInt::get(type, sum->variants.size() - 1);
    return llvm::ConstantInt::getAllOnesValue(type);
}

// the type a float range is computed in, f32 for FP8, which holds every FP8 value exactly, and its own type otherwise
inline llvm::Type* Codegen::rangeWork(FloatSemaType& element) {
    return isFp8(element) ? irbuilder.getFloatTy() : lower(&element);
}

inline llvm::Value* Codegen::toWork(llvm::Value* value, FloatSemaType& element) {
    return isFp8(element) ? widen(value, element) : value;
}

inline llvm::Value* Codegen::fromWork(llvm::Value* value, FloatSemaType& element, Span span) {
    return isFp8(element) ? narrow(value, element, span) : value;
}

// how far past every float a range of them reaches with no end, infinity, or the largest finite value for E4M3, which has no infinity
inline llvm::Value* Codegen::farthest(FloatSemaType& element, bool isNegative) {
    if (element.format == FloatFormat::E4M3) return llvm::ConstantFP::get(irbuilder.getFloatTy(), isNegative ? -448.0 : 448.0);
    return llvm::ConstantFP::getInfinity(rangeWork(element), isNegative);
}

// the way a range counts when the program knows it, which sema checked agrees with its stride: by its start's marker, > counting up, then its end's, < counting up, and up when one end is left out, or nothing when only its ends can say
inline std::optional<bool> Codegen::countsUp(RangeExpr& range) {
    auto& start = range.elems.front();
    auto& end = range.elems.back();
    if (start.value && start.marker) return start.marker->kind == TokenKind::Gt;
    if (end.value && end.marker) return end.marker->kind == TokenKind::Lt;
    if (!start.value || !end.value) return true;
    return std::nullopt;
}

// makes a range from its ends, its stride, and its markers, which works out the way it counts, its first element, and the index of its last, trapping on a stride of nothing
inline llvm::Value* Codegen::emitRange(RangeExpr& range) {
    auto& type = *asRange(range.type);
    std::vector<Expr*> values;
    size_t before = 0;
    for (auto& elem : range.elems) {
        if (!elem.value) before = values.size();
        else values.push_back(elem.value.get());
    }
    bool hasStart = before >= 1;
    bool hasStride = before == 2;
    bool hasEnd = range.elems.back().value != nullptr;
    bool isStartOpen = hasStart && range.elems.front().marker.has_value();
    bool isEndOpen = hasEnd && range.elems.back().marker.has_value();
    std::vector<llvm::Value*> emitted;
    for (Expr* value : values) emitted.push_back(emitExpr(*value));
    llvm::Value* start = hasStart ? emitted[0] : nullptr;
    llvm::Value* second = hasStride ? emitted[1] : nullptr;
    llvm::Value* end = hasEnd ? emitted.back() : nullptr;
    if (FloatSemaType* floating = asFloat(type.element)) return emitFloatRange(range, *floating, start, second, end, isStartOpen, isEndOpen);
    SemaType* element = type.element;
    llvm::Type* key = lower(element);
    llvm::Value* zero = llvm::ConstantInt::get(key, 0);
    llvm::Value* one = llvm::ConstantInt::get(key, 1);
    llvm::Value* maxKey = rangeMaxKey(element);
    llvm::Value* a = hasStart ? rangeKey(start, element) : zero;
    llvm::Value* b = hasEnd ? rangeKey(end, element) : maxKey;
    llvm::Value* up;
    llvm::Value* stride = one;
    if (hasStride) {
        llvm::Value* next = rangeKey(second, element);
        trapIf(irbuilder.CreateICmpEQ(a, next), "the range's first two elements are equal, so it has no stride", range.span);
        up = irbuilder.CreateICmpUGT(next, a);
        stride = irbuilder.CreateSelect(up, irbuilder.CreateSub(next, a), irbuilder.CreateSub(a, next));
    } else if (auto known = countsUp(range)) {
        up = irbuilder.getInt1(*known);
    } else {
        up = irbuilder.CreateICmpUGE(b, a);
    }
    // leaving out an end steps past it, which leaves nothing when there's nowhere to step
    llvm::Value* isEmpty = irbuilder.getFalse();
    if (isStartOpen) {
        isEmpty = irbuilder.CreateSelect(up, irbuilder.CreateICmpUGT(a, irbuilder.CreateSub(maxKey, stride)), irbuilder.CreateICmpULT(a, stride));
        a = irbuilder.CreateSelect(up, irbuilder.CreateAdd(a, stride), irbuilder.CreateSub(a, stride));
    }
    if (isEndOpen) {
        isEmpty = irbuilder.CreateOr(isEmpty, irbuilder.CreateSelect(up, irbuilder.CreateICmpEQ(b, zero), irbuilder.CreateICmpEQ(b, maxKey)));
        b = irbuilder.CreateSelect(up, irbuilder.CreateSub(b, one), irbuilder.CreateAdd(b, one));
    }
    isEmpty = irbuilder.CreateOr(isEmpty, irbuilder.CreateSelect(up, irbuilder.CreateICmpUGT(a, b), irbuilder.CreateICmpULT(a, b)));
    llvm::Value* span = irbuilder.CreateSelect(up, irbuilder.CreateSub(b, a), irbuilder.CreateSub(a, b));
    // a range that's empty has a stride of one, so the division never divides by what a stride of nothing would be
    llvm::Value* last = irbuilder.CreateSelect(isEmpty, zero, irbuilder.CreateUDiv(span, irbuilder.CreateSelect(isEmpty, one, stride)));
    llvm::Value* flags = irbuilder.CreateOr(flagIf(irbuilder.CreateNot(up), CountsDown), flagIf(isEmpty, IsEmpty));
    llvm::Value* made = llvm::PoisonValue::get(lower(&type));
    made = irbuilder.CreateInsertValue(made, rangeKey(a, element), {0});
    made = irbuilder.CreateInsertValue(made, stride, {1});
    made = irbuilder.CreateInsertValue(made, rangeKey(b, element), {2});
    made = irbuilder.CreateInsertValue(made, last, {3});
    return irbuilder.CreateInsertValue(made, flags, {4});
}

// makes a range of floats: with a stride, it counts its elements by working out how many strides fit between its ends, checking the guess both ways, since the division rounds, and saturating when they'd be more than its index can count, and with no stride, it's an interval of its ends and markers
inline llvm::Value* Codegen::emitFloatRange(RangeExpr& range, FloatSemaType& element, llvm::Value* start, llvm::Value* second, llvm::Value* end, bool isStartOpen, bool isEndOpen) {
    auto& type = *asRange(range.type);
    llvm::Type* work = rangeWork(element);
    llvm::Type* index = lower(&type)->getStructElementType(3);
    llvm::Value* a = start ? toWork(start, element) : farthest(element, true);
    llvm::Value* b = end ? toWork(end, element) : farthest(element, false);
    llvm::Value* next = second ? toWork(second, element) : nullptr;
    if (!element.isNanFree) {
        llvm::Value* isNan = irbuilder.CreateOr(isNaN(a), isNaN(b));
        if (next) isNan = irbuilder.CreateOr(isNan, isNaN(next));
        trapIf(isNan, "the range's end is a NaN", range.span);
    }
    llvm::Value* made = llvm::PoisonValue::get(lower(&type));
    llvm::Value* zero = llvm::ConstantFP::get(work, 0.0);
    if (!next) {
        auto known = countsUp(range);
        llvm::Value* up = known ? irbuilder.getInt1(*known) : irbuilder.CreateFCmpOGE(b, a);
        llvm::Value* touches = irbuilder.CreateAnd(irbuilder.CreateFCmpOEQ(a, b), irbuilder.getInt1(isStartOpen || isEndOpen));
        llvm::Value* isEmpty = irbuilder.CreateOr(irbuilder.CreateSelect(up, irbuilder.CreateFCmpOGT(a, b), irbuilder.CreateFCmpOLT(a, b)), touches);
        llvm::Value* flags = irbuilder.getInt8(IsUnstrided | (isStartOpen ? StartOpen : 0) | (isEndOpen ? EndOpen : 0));
        flags = irbuilder.CreateOr(flags, irbuilder.CreateOr(flagIf(irbuilder.CreateNot(up), CountsDown), flagIf(isEmpty, IsEmpty)));
        made = irbuilder.CreateInsertValue(made, fromWork(a, element, range.span), {0});
        made = irbuilder.CreateInsertValue(made, fromWork(zero, element, range.span), {1});
        made = irbuilder.CreateInsertValue(made, fromWork(b, element, range.span), {2});
        made = irbuilder.CreateInsertValue(made, llvm::ConstantInt::get(index, 0), {3});
        return irbuilder.CreateInsertValue(made, flags, {4});
    }
    llvm::Value* step = irbuilder.CreateFSub(next, a);
    trapIf(irbuilder.CreateFCmpOEQ(step, zero), "the range's first two elements are equal, so it has no stride", range.span);
    llvm::Value* up = irbuilder.CreateFCmpOGT(step, zero);
    llvm::Value* stride = irbuilder.CreateSelect(up, step, irbuilder.CreateFNeg(step));
    if (isStartOpen) a = irbuilder.CreateSelect(up, irbuilder.CreateFAdd(a, stride), irbuilder.CreateFSub(a, stride));
    // the ith element is worked out from the first, not by adding the stride over and over, so it never drifts
    auto at = [&](llvm::Value* i) {
        llvm::Value* offset = irbuilder.CreateFMul(i, stride);
        return irbuilder.CreateSelect(up, irbuilder.CreateFAdd(a, offset), irbuilder.CreateFSub(a, offset));
    };
    auto isBeyond = [&](llvm::Value* x) {
        llvm::Value* past = irbuilder.CreateSelect(up, irbuilder.CreateFCmpOGT(x, b), irbuilder.CreateFCmpOLT(x, b));
        return isEndOpen ? irbuilder.CreateOr(past, irbuilder.CreateFCmpOEQ(x, b)) : past;
    };
    llvm::Value* distance = irbuilder.CreateSelect(up, irbuilder.CreateFSub(b, a), irbuilder.CreateFSub(a, b));
    llvm::Function* floor = llvm::Intrinsic::getOrInsertDeclaration(module.get(), llvm::Intrinsic::floor, {work});
    llvm::Value* n = irbuilder.CreateCall(floor, {irbuilder.CreateFDiv(distance, stride)});
    llvm::Value* one = llvm::ConstantFP::get(work, 1.0);
    n = irbuilder.CreateSelect(isBeyond(at(n)), irbuilder.CreateFSub(n, one), n);
    llvm::Value* after = irbuilder.CreateFAdd(n, one);
    n = irbuilder.CreateSelect(isBeyond(at(after)), n, after);
    // a count past what the index holds, like an endless range's, saturates, and only counting it traps
    llvm::APFloat limit = llvm::scalbn(llvm::APFloat::getOne(work->getFltSemantics()), index->getIntegerBitWidth(), llvm::APFloat::rmNearestTiesToEven);
    llvm::Value* isSaturated = irbuilder.CreateNot(irbuilder.CreateFCmpOLT(n, llvm::ConstantFP::get(context, limit)));
    llvm::Value* isEmpty = irbuilder.CreateFCmpOLT(n, zero);
    llvm::Value* whole = irbuilder.CreateFPToUI(irbuilder.CreateSelect(irbuilder.CreateOr(isEmpty, isSaturated), zero, n), index);
    llvm::Value* last = irbuilder.CreateSelect(isSaturated, llvm::ConstantInt::getAllOnesValue(index), whole);
    llvm::Value* flags = irbuilder.CreateOr(flagIf(irbuilder.CreateNot(up), CountsDown), irbuilder.CreateOr(flagIf(isEmpty, IsEmpty), flagIf(isSaturated, IsSaturated)));
    made = irbuilder.CreateInsertValue(made, fromWork(a, element, range.span), {0});
    made = irbuilder.CreateInsertValue(made, fromWork(stride, element, range.span), {1});
    made = irbuilder.CreateInsertValue(made, fromWork(b, element, range.span), {2});
    made = irbuilder.CreateInsertValue(made, last, {3});
    return irbuilder.CreateInsertValue(made, flags, {4});
}

// how many elements of a range of runes are surrogates, D800 to DFFF, which it skips, and the index of the first of them, worked out from its first element, its stride, and the way it counts
inline std::pair<llvm::Value*, llvm::Value*> Codegen::surrogates(llvm::Value* range) {
    llvm::Value* a = irbuilder.CreateExtractValue(range, {0});
    llvm::Value* stride = irbuilder.CreateExtractValue(range, {1});
    llvm::Value* last = irbuilder.CreateExtractValue(range, {3});
    llvm::Value* down = rangeFlag(range, CountsDown);
    llvm::Value* low = irbuilder.getInt32(0xD800);
    llvm::Value* high = irbuilder.getInt32(0xDFFF);
    llvm::Value* zero = irbuilder.getInt32(0);
    llvm::Value* below = irbuilder.CreateSub(stride, irbuilder.getInt32(1));
    // counting up, the surrogates start ceil((D800 - a) / stride) steps in and end floor((DFFF - a) / stride) steps in, and counting down, the same from the other side
    llvm::Value* upFirst = irbuilder.CreateSelect(irbuilder.CreateICmpUGE(a, low), zero, irbuilder.CreateUDiv(irbuilder.CreateAdd(irbuilder.CreateSub(low, a), below), stride));
    llvm::Value* upLast = irbuilder.CreateUDiv(irbuilder.CreateSub(high, a), stride);
    llvm::Value* downFirst = irbuilder.CreateSelect(irbuilder.CreateICmpULE(a, high), zero, irbuilder.CreateUDiv(irbuilder.CreateAdd(irbuilder.CreateSub(a, high), below), stride));
    llvm::Value* downLast = irbuilder.CreateUDiv(irbuilder.CreateSub(a, low), stride);
    llvm::Value* reaches = irbuilder.CreateSelect(down, irbuilder.CreateICmpUGE(a, low), irbuilder.CreateICmpULE(a, high));
    llvm::Value* first = irbuilder.CreateSelect(down, downFirst, upFirst);
    llvm::Value* lastHit = irbuilder.CreateSelect(down, downLast, upLast);
    lastHit = irbuilder.CreateSelect(irbuilder.CreateICmpULT(last, lastHit), last, lastHit);
    llvm::Value* hits = irbuilder.CreateAnd(irbuilder.CreateAnd(reaches, irbuilder.CreateNot(rangeFlag(range, IsEmpty))), irbuilder.CreateICmpUGE(lastHit, first));
    llvm::Value* skipped = irbuilder.CreateSelect(hits, irbuilder.CreateAdd(irbuilder.CreateSub(lastHit, first), irbuilder.getInt32(1)), zero);
    return {first, skipped};
}

// the index of a range's last element as the program sees it, past the surrogates a range of runes skips, and whether it has none
inline std::pair<llvm::Value*, llvm::Value*> Codegen::rangeLast(llvm::Value* range, RangeSemaType& type) {
    llvm::Value* last = irbuilder.CreateExtractValue(range, {3});
    llvm::Value* isEmpty = rangeFlag(range, IsEmpty);
    if (type.element != sema.runeType()) return {last, isEmpty};
    auto [first, skipped] = surrogates(range);
    // a range of nothing but surrogates is empty
    isEmpty = irbuilder.CreateOr(isEmpty, irbuilder.CreateICmpUGT(skipped, last));
    return {irbuilder.CreateSub(last, skipped), isEmpty};
}

// traps when a range of floats has no stride, which an interval sema couldn't see, like one passed in, has to have to be counted, indexed, or looped over
inline void Codegen::trapIfUnstrided(llvm::Value* range, RangeSemaType& type, Span span) {
    if (asFloat(type.element)) trapIf(rangeFlag(range, IsUnstrided), "the range has no stride to count by", span);
}

// the trap message for a range with more elements than its unsigned index type, as wide as last, can count
inline std::string Codegen::uncountable(llvm::Value* last) {
    return "the range holds more elements than 'i" + std::to_string(last->getType()->getIntegerBitWidth()) + "u' can count";
}

// a range's length, as wide as its elements, which traps when it's one more than that type holds, as the one range of every value of its type is, or when its floats saturated
inline llvm::Value* Codegen::rangeLength(llvm::Value* range, RangeSemaType& type, Span span) {
    trapIfUnstrided(range, type, span);
    auto [last, isEmpty] = rangeLast(range, type);
    llvm::Value* isTooLong = irbuilder.CreateAnd(irbuilder.CreateNot(isEmpty), irbuilder.CreateICmpEQ(last, llvm::ConstantInt::getAllOnesValue(last->getType())));
    if (asFloat(type.element)) isTooLong = irbuilder.CreateOr(isTooLong, rangeFlag(range, IsSaturated));
    trapIf(isTooLong, uncountable(last), span);
    return irbuilder.CreateSelect(isEmpty, llvm::ConstantInt::get(last->getType(), 0), irbuilder.CreateAdd(last, llvm::ConstantInt::get(last->getType(), 1)));
}

// a range's ith element, where i is below its length, worked out from its first and its stride, and for a range of runes past the surrogates it skips
inline llvm::Value* Codegen::rangeElement(llvm::Value* range, RangeSemaType& type, llvm::Value* i, Span span) {
    llvm::Value* first = irbuilder.CreateExtractValue(range, {0});
    llvm::Value* stride = irbuilder.CreateExtractValue(range, {1});
    llvm::Value* down = rangeFlag(range, CountsDown);
    if (FloatSemaType* floating = asFloat(type.element)) {
        llvm::Value* a = toWork(first, *floating);
        llvm::Value* offset = irbuilder.CreateFMul(irbuilder.CreateUIToFP(i, rangeWork(*floating)), toWork(stride, *floating));
        return fromWork(irbuilder.CreateSelect(down, irbuilder.CreateFSub(a, offset), irbuilder.CreateFAdd(a, offset)), *floating, span);
    }
    if (type.element == sema.runeType()) {
        auto [at, skipped] = surrogates(range);
        i = irbuilder.CreateSelect(irbuilder.CreateICmpUGE(i, at), irbuilder.CreateAdd(i, skipped), i);
    }
    llvm::Value* a = rangeKey(first, type.element);
    llvm::Value* offset = irbuilder.CreateMul(i, stride);
    return rangeKey(irbuilder.CreateSelect(down, irbuilder.CreateSub(a, offset), irbuilder.CreateAdd(a, offset)), type.element);
}

// a range's element at an index of any unsigned type, r[i], which traps past its end the way an array's index does
inline llvm::Value* Codegen::emitRangeIndex(IndexExpr& index) {
    auto& type = *asRange(index.object->type);
    llvm::Value* range = emitExpr(*index.object);
    llvm::Value* position = emitExpr(*index.args[0]);
    trapIfUnstrided(range, type, index.span);
    auto [last, isEmpty] = rangeLast(range, type);
    // the index and the last index are compared at the wider of their widths, so neither loses bits
    unsigned bits = std::max(position->getType()->getIntegerBitWidth(), last->getType()->getIntegerBitWidth());
    llvm::Value* wide = irbuilder.CreateZExt(position, irbuilder.getIntNTy(bits));
    llvm::Value* isPast = irbuilder.CreateOr(isEmpty, irbuilder.CreateICmpUGT(wide, irbuilder.CreateZExt(last, irbuilder.getIntNTy(bits))));
    uint64_t line = manager.getLineCol(index.span.start).line;
    llvm::Value* length = irbuilder.CreateSelect(isEmpty, llvm::ConstantInt::get(last->getType(), 0), irbuilder.CreateAdd(last, llvm::ConstantInt::get(last->getType(), 1)));
    trapIf(isPast, [&] {
        irbuilder.CreateCall(indexTrap(), {irbuilder.CreateZExtOrTrunc(position, irbuilder.getInt64Ty()), irbuilder.CreateZExtOrTrunc(length, irbuilder.getInt64Ty()), irbuilder.CreateGlobalString(sourceText(index.object->span)), irbuilder.getInt64(line)});
    });
    return rangeElement(range, type, irbuilder.CreateTrunc(wide, last->getType()), index.span);
}

// whether a value is one of a range's elements: for integers, between its ends and a whole number of strides from its first, for strided floats, the element nearest it being it, and for an interval, between its ends, past an end it leaves out
inline llvm::Value* Codegen::rangeHas(llvm::Value* range, RangeSemaType& type, llvm::Value* x) {
    llvm::Value* first = irbuilder.CreateExtractValue(range, {0});
    llvm::Value* stride = irbuilder.CreateExtractValue(range, {1});
    llvm::Value* down = rangeFlag(range, CountsDown);
    llvm::Value* isFull = irbuilder.CreateNot(rangeFlag(range, IsEmpty));
    if (FloatSemaType* floating = asFloat(type.element)) {
        llvm::Value* a = toWork(first, *floating);
        llvm::Value* b = toWork(irbuilder.CreateExtractValue(range, {2}), *floating);
        llvm::Value* value = toWork(x, *floating);
        // an interval of one that counts down has its ends the other way round
        llvm::Value* low = irbuilder.CreateSelect(down, b, a);
        llvm::Value* high = irbuilder.CreateSelect(down, a, b);
        llvm::Value* isLowOpen = irbuilder.CreateSelect(down, rangeFlag(range, EndOpen), rangeFlag(range, StartOpen));
        llvm::Value* isHighOpen = irbuilder.CreateSelect(down, rangeFlag(range, StartOpen), rangeFlag(range, EndOpen));
        llvm::Value* aboveLow = irbuilder.CreateSelect(isLowOpen, irbuilder.CreateFCmpOGT(value, low), irbuilder.CreateFCmpOGE(value, low));
        llvm::Value* belowHigh = irbuilder.CreateSelect(isHighOpen, irbuilder.CreateFCmpOLT(value, high), irbuilder.CreateFCmpOLE(value, high));
        llvm::Value* inInterval = irbuilder.CreateAnd(aboveLow, belowHigh);
        // a strided range has it when its nearest element is it
        llvm::Type* work = rangeWork(*floating);
        llvm::Value* step = toWork(stride, *floating);
        llvm::Value* distance = irbuilder.CreateSelect(down, irbuilder.CreateFSub(a, value), irbuilder.CreateFSub(value, a));
        llvm::Function* round = llvm::Intrinsic::getOrInsertDeclaration(module.get(), llvm::Intrinsic::rint, {work});
        llvm::Value* n = irbuilder.CreateCall(round, {irbuilder.CreateFDiv(distance, step)});
        llvm::Type* index = lower(&type)->getStructElementType(3);
        llvm::APFloat limit = llvm::scalbn(llvm::APFloat::getOne(work->getFltSemantics()), index->getIntegerBitWidth(), llvm::APFloat::rmNearestTiesToEven);
        llvm::Value* isCounted = irbuilder.CreateAnd(irbuilder.CreateFCmpOGE(n, llvm::ConstantFP::get(work, 0.0)), irbuilder.CreateFCmpOLT(n, llvm::ConstantFP::get(context, limit)));
        llvm::Value* whole = irbuilder.CreateFPToUI(irbuilder.CreateSelect(isCounted, n, llvm::ConstantFP::get(work, 0.0)), index);
        llvm::Value* inReach = irbuilder.CreateOr(rangeFlag(range, IsSaturated), irbuilder.CreateICmpULE(whole, irbuilder.CreateExtractValue(range, {3})));
        llvm::Value* nearest = irbuilder.CreateSelect(down, irbuilder.CreateFSub(a, irbuilder.CreateFMul(n, step)), irbuilder.CreateFAdd(a, irbuilder.CreateFMul(n, step)));
        llvm::Value* onStride = irbuilder.CreateAnd(irbuilder.CreateAnd(isCounted, inReach), irbuilder.CreateFCmpOEQ(nearest, value));
        return irbuilder.CreateAnd(isFull, irbuilder.CreateSelect(rangeFlag(range, IsUnstrided), inInterval, onStride));
    }
    llvm::Value* a = rangeKey(first, type.element);
    llvm::Value* key = rangeKey(x, type.element);
    llvm::Value* reach = irbuilder.CreateMul(irbuilder.CreateExtractValue(range, {3}), stride);
    llvm::Value* distance = irbuilder.CreateSelect(down, irbuilder.CreateSub(a, key), irbuilder.CreateSub(key, a));
    llvm::Value* isAfterFirst = irbuilder.CreateSelect(down, irbuilder.CreateICmpULE(key, a), irbuilder.CreateICmpUGE(key, a));
    llvm::Value* isInReach = irbuilder.CreateAnd(isAfterFirst, irbuilder.CreateICmpULE(distance, reach));
    llvm::Value* isOnStride = irbuilder.CreateICmpEQ(irbuilder.CreateURem(distance, stride), llvm::ConstantInt::get(stride->getType(), 0));
    return irbuilder.CreateAnd(isFull, irbuilder.CreateAnd(isInReach, isOnStride));
}

// compares two ranges, where every empty range equals every other, and two that aren't are the same when they start at the same element, end at the same index, and step the same way, which a range of one element doesn't, where = compares floats by their bits and == by their values, and == takes an interval as the set it is, whichever way it was written
inline llvm::Value* Codegen::compareRanges(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, RangeSemaType& type) {
    bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
    TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
    llvm::Value* leftEmpty = rangeFlag(lhs, IsEmpty);
    llvm::Value* rightEmpty = rangeFlag(rhs, IsEmpty);
    auto field = [&](unsigned i, SemaType* fieldType) {
        llvm::Value* a = irbuilder.CreateExtractValue(lhs, {i});
        llvm::Value* b = irbuilder.CreateExtractValue(rhs, {i});
        return fieldType ? compare(same, a, b, fieldType) : irbuilder.CreateICmpEQ(a, b);
    };
    bool isFloat = asFloat(type.element) != nullptr;
    llvm::Value* lastSame = field(3, nullptr);
    llvm::Value* single = irbuilder.CreateICmpEQ(irbuilder.CreateExtractValue(lhs, {3}), llvm::ConstantInt::get(irbuilder.CreateExtractValue(lhs, {3})->getType(), 0));
    llvm::Value* downSame = irbuilder.CreateICmpEQ(rangeFlag(lhs, CountsDown), rangeFlag(rhs, CountsDown));
    llvm::Value* steps = irbuilder.CreateOr(single, irbuilder.CreateAnd(field(1, isFloat ? type.element : nullptr), downSame));
    llvm::Value* strided = irbuilder.CreateAnd(irbuilder.CreateAnd(field(0, type.element), lastSame), steps);
    if (isFloat) {
        strided = irbuilder.CreateAnd(strided, irbuilder.CreateICmpEQ(rangeFlag(lhs, IsSaturated), rangeFlag(rhs, IsSaturated)));
        // an interval is its two ends and whether each is left out, which == reads lowest first
        auto ends = [&](llvm::Value* range, bool isLow) {
            llvm::Value* down = rangeFlag(range, CountsDown);
            bool isNormal = same == TokenKind::EqEq;
            llvm::Value* first = irbuilder.CreateExtractValue(range, {0});
            llvm::Value* last = irbuilder.CreateExtractValue(range, {2});
            llvm::Value* startOpen = rangeFlag(range, StartOpen);
            llvm::Value* endOpen = rangeFlag(range, EndOpen);
            llvm::Value* swap = isNormal ? down : irbuilder.getFalse();
            llvm::Value* value = isLow ? irbuilder.CreateSelect(swap, last, first) : irbuilder.CreateSelect(swap, first, last);
            llvm::Value* open = isLow ? irbuilder.CreateSelect(swap, endOpen, startOpen) : irbuilder.CreateSelect(swap, startOpen, endOpen);
            return std::make_pair(value, open);
        };
        auto [leftLow, leftLowOpen] = ends(lhs, true);
        auto [rightLow, rightLowOpen] = ends(rhs, true);
        auto [leftHigh, leftHighOpen] = ends(lhs, false);
        auto [rightHigh, rightHighOpen] = ends(rhs, false);
        llvm::Value* interval = irbuilder.CreateAnd(compare(same, leftLow, rightLow, type.element), compare(same, leftHigh, rightHigh, type.element));
        interval = irbuilder.CreateAnd(interval, irbuilder.CreateAnd(irbuilder.CreateICmpEQ(leftLowOpen, rightLowOpen), irbuilder.CreateICmpEQ(leftHighOpen, rightHighOpen)));
        if (same == TokenKind::Eq) interval = irbuilder.CreateAnd(interval, downSame);
        llvm::Value* leftUnstrided = rangeFlag(lhs, IsUnstrided);
        llvm::Value* kindSame = irbuilder.CreateICmpEQ(leftUnstrided, rangeFlag(rhs, IsUnstrided));
        strided = irbuilder.CreateAnd(kindSame, irbuilder.CreateSelect(leftUnstrided, interval, strided));
    }
    llvm::Value* bothEmpty = irbuilder.CreateAnd(leftEmpty, rightEmpty);
    llvm::Value* neitherEmpty = irbuilder.CreateNot(irbuilder.CreateOr(leftEmpty, rightEmpty));
    llvm::Value* result = irbuilder.CreateOr(bothEmpty, irbuilder.CreateAnd(neitherEmpty, strided));
    return isNegated ? irbuilder.CreateNot(result) : result;
}

// a range's lowest and highest elements, and whether each is left out, which only an interval of floats leaves out: for a range with a stride, its first element and the one at its last index, whichever way it counts, and for an interval, its ends, where one that saturated counting reaches its written end
inline Codegen::RangeBounds Codegen::rangeBounds(llvm::Value* range, RangeSemaType& type) {
    llvm::Value* down = rangeFlag(range, CountsDown);
    llvm::Value* first = irbuilder.CreateExtractValue(range, {0});
    llvm::Value* last = rangeElement(range, type, rangeLast(range, type).first, Span{});
    llvm::Value* noFlag = irbuilder.getFalse();
    llvm::Value* lowOpen = noFlag;
    llvm::Value* highOpen = noFlag;
    if (asFloat(type.element)) {
        llvm::Value* end = irbuilder.CreateExtractValue(range, {2});
        llvm::Value* isInterval = rangeFlag(range, IsUnstrided);
        last = irbuilder.CreateSelect(irbuilder.CreateOr(isInterval, rangeFlag(range, IsSaturated)), end, last);
        lowOpen = irbuilder.CreateAnd(isInterval, irbuilder.CreateSelect(down, rangeFlag(range, EndOpen), rangeFlag(range, StartOpen)));
        highOpen = irbuilder.CreateAnd(isInterval, irbuilder.CreateSelect(down, rangeFlag(range, StartOpen), rangeFlag(range, EndOpen)));
    }
    return {irbuilder.CreateSelect(down, last, first), lowOpen, irbuilder.CreateSelect(down, first, last), highOpen};
}

// how two ranges compare, as Order's tag, by their elements: an empty range before every other, the same as another empty one, the same as one with the same elements, before one whose elements all come after its own, and 3 for two whose elements overlap or interleave, which don't compare
inline llvm::Value* Codegen::orderRanges(llvm::Value* a, llvm::Value* b, RangeSemaType& type) {
    llvm::Value* leftEmpty = rangeLast(a, type).second;
    llvm::Value* rightEmpty = rangeLast(b, type).second;
    RangeBounds left = rangeBounds(a, type);
    RangeBounds right = rangeBounds(b, type);
    // one comes before another when its highest element is below the other's lowest, or the same element where either leaves it out
    auto before = [&](const RangeBounds& x, const RangeBounds& y) {
        llvm::Value* touching = irbuilder.CreateAnd(compare(TokenKind::EqEq, x.high, y.low, type.element), irbuilder.CreateOr(x.highOpen, y.lowOpen));
        return irbuilder.CreateOr(compare(TokenKind::Lt, x.high, y.low, type.element), touching);
    };
    llvm::Value* order = irbuilder.CreateSelect(before(left, right), irbuilder.getInt8(0), irbuilder.CreateSelect(before(right, left), irbuilder.getInt8(2), irbuilder.getInt8(3)));
    order = irbuilder.CreateSelect(compareRanges(TokenKind::EqEq, a, b, type), irbuilder.getInt8(1), order);
    llvm::Value* emptiness = irbuilder.CreateSelect(leftEmpty, irbuilder.CreateSelect(rightEmpty, irbuilder.getInt8(1), irbuilder.getInt8(0)), irbuilder.getInt8(2));
    return irbuilder.CreateSelect(irbuilder.CreateOr(leftEmpty, rightEmpty), emptiness, order);
}
