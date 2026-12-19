#pragma once

#include "core.hpp"

// a text while it's made: its bytes on the heap, how many there are, and how many there's room for
inline llvm::StructType* Codegen::bufferType() {
    return llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty(), irbuilder.getInt64Ty()});
}

// makes cheri.text.append, which adds bytes to the end of a buffer, moving it to twice the room or more when they don't fit, where a text that doesn't fit in memory traps at the line it's made on
inline llvm::Function* Codegen::appendFunction() {
    if (llvm::Function* made = module->getFunction("cheri.text.append")) return made;
    llvm::Type* i64 = irbuilder.getInt64Ty();
    llvm::Type* ptr = irbuilder.getPtrTy();
    llvm::Function* f = llvm::Function::Create(llvm::FunctionType::get(irbuilder.getVoidTy(), {ptr, ptr, i64, i64}, false), llvm::Function::InternalLinkage, "cheri.text.append", *module);
    llvm::IRBuilderBase::InsertPointGuard guard(irbuilder);
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    llvm::BasicBlock* grow = llvm::BasicBlock::Create(context, "grow", f);
    llvm::BasicBlock* copy = llvm::BasicBlock::Create(context, "copy", f);
    llvm::Value* buffer = f->getArg(0);
    llvm::Value* count = f->getArg(2);
    llvm::Value* lengthAt = irbuilder.CreateStructGEP(bufferType(), buffer, 1);
    llvm::Value* roomAt = irbuilder.CreateStructGEP(bufferType(), buffer, 2);
    llvm::Value* bytes = irbuilder.CreateLoad(ptr, buffer);
    llvm::Value* length = irbuilder.CreateLoad(i64, lengthAt);
    llvm::Value* room = irbuilder.CreateLoad(i64, roomAt);
    llvm::Value* needed = irbuilder.CreateAdd(length, count);
    irbuilder.CreateCondBr(irbuilder.CreateICmpUGT(needed, room), grow, copy);
    irbuilder.SetInsertPoint(grow);
    llvm::Value* doubled = irbuilder.CreateMul(room, irbuilder.getInt64(2));
    llvm::Value* wider = irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, doubled, needed), irbuilder.getInt64(16));
    auto alloc = module->getOrInsertFunction("cheri_alloc", llvm::FunctionType::get(ptr, {i64, i64, irbuilder.getInt32Ty(), ptr, i64}, false));
    llvm::Value* moved = irbuilder.CreateCall(alloc, {wider, irbuilder.getInt64(1), irbuilder.getInt32(0), irbuilder.CreateGlobalString("out of memory making a string"), f->getArg(3)});
    irbuilder.CreateMemCpy(moved, llvm::MaybeAlign(), bytes, llvm::MaybeAlign(), length);
    freeMemory(bytes);
    irbuilder.CreateStore(moved, buffer);
    irbuilder.CreateStore(wider, roomAt);
    irbuilder.CreateBr(copy);
    irbuilder.SetInsertPoint(copy);
    llvm::Value* end = irbuilder.CreateGEP(irbuilder.getInt8Ty(), irbuilder.CreateLoad(ptr, buffer), length);
    irbuilder.CreateMemCpy(end, llvm::MaybeAlign(), f->getArg(1), llvm::MaybeAlign(), count);
    irbuilder.CreateStore(needed, lengthAt);
    irbuilder.CreateRetVoid();
    return f;
}

// adds bytes to a text being made
inline void Codegen::append(const Making& text, llvm::Value* bytes, llvm::Value* count) {
    irbuilder.CreateCall(appendFunction(), {text.buffer, bytes, count, text.line});
}

// adds what's written to a text being made
inline void Codegen::append(const Making& text, const std::string& written) {
    if (!written.empty()) append(text, irbuilder.CreateGlobalString(written, "text"), irbuilder.getInt64(written.size()));
}

// adds what one of std.text's functions, or a show a program wrote, yields to a text being made, then frees it
inline void Codegen::appendMade(const Making& text, Symbol* function, const std::vector<llvm::Value*>& values) {
    llvm::Value* made = callDefinition(function, values);
    llvm::Value* bytes = irbuilder.CreateExtractValue(made, {0});
    append(text, bytes, irbuilder.CreateExtractValue(made, {1}));
    freeMemory(bytes);
}

// one of std.text's functions, which every program that shows something is built with
inline Symbol* Codegen::textFunction(const std::string& name) {
    auto found = textFunctions.find(name);
    if (found == textFunctions.end()) llvm_unreachable("std.text is loaded by every program that shows something");
    return found->second;
}

// adds a string's text: its bytes as they are, or a rune array's encoded, and in quotes with its escapes when it's inside something else
inline void Codegen::appendString(const Making& text, llvm::Value* bytes, llvm::Value* count, bool isRunes, bool isNested) {
    llvm::Value* held = heapArray(llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}), bytes, count);
    if (isRunes) appendMade(text, textFunction(isNested ? "quotedRunes" : "encoded"), {held});
    else if (isNested) appendMade(text, textFunction("quoted"), {held});
    else append(text, bytes, count);
}

// adds a float's text, the fewest digits that read back as the same float, which std.text finds from what its bits hold: the number it's a multiple of two to the power of its exponent of, and whether the float below it is half as far as the one above
inline void Codegen::appendFloat(const Making& text, llvm::Value* value, FloatFormat format) {
    const llvm::fltSemantics& meaning = semantics(format);
    unsigned width = llvm::APFloat::semanticsSizeInBits(meaning);
    unsigned fraction = llvm::APFloat::semanticsPrecision(meaning) - 1;
    int64_t smallest = llvm::APFloat::semanticsMinExponent(meaning) - static_cast<int64_t>(fraction);
    llvm::Type* integer = irbuilder.getIntNTy(width);
    llvm::Type* wide = irbuilder.getInt128Ty();
    llvm::Value* bits = value->getType() == integer ? value : irbuilder.CreateBitCast(value, integer);
    llvm::Value* isNegative = irbuilder.CreateICmpSLT(bits, llvm::ConstantInt::get(integer, 0));
    llvm::Value* held = irbuilder.CreateAnd(bits, llvm::ConstantInt::get(context, llvm::APInt::getLowBitsSet(width, fraction)));
    unsigned exponentBits = width - 1 - fraction;
    llvm::Value* field = irbuilder.CreateAnd(irbuilder.CreateLShr(bits, fraction), llvm::ConstantInt::get(context, llvm::APInt::getLowBitsSet(width, exponentBits)));
    llvm::Value* isHeldZero = irbuilder.CreateICmpEQ(held, llvm::ConstantInt::get(integer, 0));
    llvm::Value* isSmall = irbuilder.CreateICmpEQ(field, llvm::ConstantInt::get(integer, 0));
    llvm::Value* isLast = irbuilder.CreateICmpEQ(field, llvm::ConstantInt::get(context, llvm::APInt::getLowBitsSet(width, exponentBits)));
    // an E4M3 has no infinity, and only its very last value is NaN
    bool hasInfinity = format != FloatFormat::E4M3;
    llvm::Value* isNan = irbuilder.CreateAnd(isLast, hasInfinity ? irbuilder.CreateNot(isHeldZero) : irbuilder.CreateICmpEQ(held, llvm::ConstantInt::get(context, llvm::APInt::getLowBitsSet(width, fraction))));
    llvm::Value* isInfinite = hasInfinity ? irbuilder.CreateAnd(isLast, isHeldZero) : irbuilder.getFalse();
    llvm::Value* isZero = irbuilder.CreateAnd(isSmall, isHeldZero);
    llvm::Value* kind = irbuilder.CreateSelect(isNan, irbuilder.getInt64(3), irbuilder.CreateSelect(isInfinite, irbuilder.getInt64(2), irbuilder.CreateSelect(isZero, irbuilder.getInt64(1), irbuilder.getInt64(0))));
    llvm::Value* leading = irbuilder.CreateShl(llvm::ConstantInt::get(wide, 1), fraction);
    llvm::Value* multiple = irbuilder.CreateZExtOrTrunc(held, wide);
    multiple = irbuilder.CreateSelect(isSmall, multiple, irbuilder.CreateOr(multiple, leading));
    llvm::Value* above = irbuilder.CreateAdd(irbuilder.CreateZExtOrTrunc(field, irbuilder.getInt64Ty()), irbuilder.getInt64(smallest - 1));
    llvm::Value* exponent = irbuilder.CreateSelect(isSmall, irbuilder.getInt64(smallest), above);
    llvm::Value* isPower = irbuilder.CreateAnd(isHeldZero, irbuilder.CreateICmpUGT(field, llvm::ConstantInt::get(integer, 1)));
    appendMade(text, textFunction("floating"), {multiple, exponent, isPower, isNegative, kind});
}

// adds a value's text to a text being made: what the show written for its type yields, what's built in for a number, a character, or a string, and what's made from its parts for anything else, by a function for each type, since a type can hold itself
inline void Codegen::appendShown(const Making& text, llvm::Value* value, SemaType* type, bool isNested) {
    if (Symbol* written = sema.showOf(type)) return appendMade(text, written, {value});
    // a newtype and a refinement are shown as what they hold, and Some[T], known to be there, as a Some
    if (NamedSemaType* named = asNamed(type)) {
        bool isSome = named->form == NamedForm::Some;
        if (isSome) append(text, "Some[");
        appendShown(text, value, named->base, isNested || isSome);
        if (isSome) append(text, "]");
        return;
    }
    if (IntSemaType* integer = asInt(type)) {
        bool isWide = integer->bits > 64;
        llvm::Value* isNegative = integer->isSigned ? irbuilder.CreateICmpSLT(value, llvm::ConstantInt::get(value->getType(), 0)) : irbuilder.getFalse();
        // the magnitude is unsigned, so the least of a signed type has one
        llvm::Value* magnitude = irbuilder.CreateSelect(isNegative, irbuilder.CreateNeg(value), value);
        return appendMade(text, textFunction(isWide ? "wideDigits" : "digits"), {irbuilder.CreateZExt(magnitude, isWide ? irbuilder.getInt128Ty() : irbuilder.getInt64Ty()), isNegative});
    }
    if (FloatSemaType* floating = asFloat(type)) return appendFloat(text, value, floating->format);
    // a fool is shown as the f32 it converts to
    if (isFool(type)) return appendFloat(text, irbuilder.CreateFDiv(irbuilder.CreateUIToFP(value, irbuilder.getFloatTy()), llvm::ConstantFP::get(irbuilder.getFloatTy(), 255)), FloatFormat::Single);
    if (isCharacter(type)) {
        bool isRune = type == sema.runeType();
        llvm::AllocaInst* slot = makeAlloca(value->getType(), "character");
        irbuilder.CreateStore(value, slot);
        if (!isNested) return appendString(text, slot, irbuilder.getInt64(1), isRune, false);
        return appendMade(text, textFunction("quotedCharacter"), {irbuilder.CreateZExtOrTrunc(value, irbuilder.getInt32Ty())});
    }
    // a name for each value, where isWhich is the one it is
    auto oneOf = [&](const std::vector<std::pair<llvm::Value*, std::string>>& names, const std::string& last) {
        llvm::Value* bytes = irbuilder.CreateGlobalString(last, "text");
        llvm::Value* count = irbuilder.getInt64(last.size());
        for (auto& [isWhich, name] : names) {
            bytes = irbuilder.CreateSelect(isWhich, irbuilder.CreateGlobalString(name, "text"), bytes);
            count = irbuilder.CreateSelect(isWhich, irbuilder.getInt64(name.size()), count);
        }
        append(text, bytes, count);
    };
    if (isTool(type)) {
        return oneOf({{irbuilder.CreateICmpEQ(value, irbuilder.getInt8(toolTrue)), "true"}, {irbuilder.CreateICmpEQ(value, irbuilder.getInt8(toolIndet)), "indet"}}, "false");
    }
    if (type->kind == SemaTypeKind::Primitive) return oneOf({{value, "true"}}, "false");
    // an address is shown as a number, 0x7ffe12345678
    if (asAddress(type)) return appendMade(text, textFunction("address"), {irbuilder.CreatePtrToInt(value, irbuilder.getInt64Ty())});
    // a pointer is shown as what it points at
    if (HandleSemaType* pointer = asPointer(type)) return appendShown(text, irbuilder.CreateLoad(lower(pointer->element), value), pointer->element, isNested);
    SemaType* element = sema.elementOfString(type);
    if (element && asHeapArray(type)) return appendString(text, irbuilder.CreateExtractValue(value, {0}), irbuilder.CreateExtractValue(value, {1}), element == sema.runeType(), isNested);
    if (element) {
        llvm::AllocaInst* slot = makeAlloca(value->getType(), "string");
        irbuilder.CreateStore(value, slot);
        return appendString(text, slot, irbuilder.getInt64(asArray(type)->size), element == sema.runeType(), isNested);
    }
    irbuilder.CreateCall(showFunction(type), {value, text.buffer, text.line});
}

// the function that adds the text of a type made from its parts: a tuple's or an array's elements, [1, 2], a record's fields, [x <- 1, y <- 2], and a sum's variant, with what it holds after it, Circle[1.5]
inline llvm::Function* Codegen::showFunction(SemaType* type) {
    auto found = showFunctions.find(type);
    if (found != showFunctions.end()) return found->second;
    llvm::Type* lowered = lower(type);
    auto* signature = llvm::FunctionType::get(irbuilder.getVoidTy(), {lowered, irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
    llvm::Function* f = llvm::Function::Create(signature, llvm::Function::InternalLinkage, symbolPrefix + "." + type->toString() + ".show", *module);
    showFunctions[type] = f;
    // its body is made right away, away from wherever it was first needed, with no lines of its own
    llvm::IRBuilderBase::InsertPointGuard guard(irbuilder);
    irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
    llvm::Value* value = f->getArg(0);
    Making text{f->getArg(1), f->getArg(2)};
    // parts with names or without, between brackets
    auto parts = [&](llvm::Value* held, const std::vector<SemaType*>& types, const std::vector<std::string>& names) {
        for (unsigned i = 0; i < types.size(); i++) {
            std::string name = i < names.size() && !names[i].empty() ? names[i] + " <- " : "";
            append(text, (i ? ", " : "[") + name);
            appendShown(text, irbuilder.CreateExtractValue(held, {i}), types[i], true);
        }
        append(text, types.empty() ? "[]" : "]");
    };
    // each of a run of elements, with a comma between them
    auto elements = [&](SemaType* element, llvm::Value* bytes, llvm::Value* count) {
        llvm::Type* i64 = irbuilder.getInt64Ty();
        llvm::AllocaInst* at = makeAlloca(i64, "i");
        irbuilder.CreateStore(irbuilder.getInt64(0), at);
        llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "header", f);
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "body", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", f);
        append(text, "[");
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(header);
        llvm::Value* i = irbuilder.CreateLoad(i64, at);
        irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, count), body, done);
        irbuilder.SetInsertPoint(body);
        // the comma's length is 0 before the first one
        append(text, irbuilder.CreateGlobalString(", ", "text"), irbuilder.CreateSelect(irbuilder.CreateICmpEQ(i, irbuilder.getInt64(0)), irbuilder.getInt64(0), irbuilder.getInt64(2)));
        appendShown(text, irbuilder.CreateLoad(lower(element), irbuilder.CreateGEP(lower(element), bytes, i)), element, true);
        irbuilder.CreateStore(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), at);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(done);
        append(text, "]");
    };
    // adds something only when a condition holds
    auto when = [&](llvm::Value* condition, const std::function<void()>& add) {
        llvm::BasicBlock* then = llvm::BasicBlock::Create(context, "then", f);
        llvm::BasicBlock* after = llvm::BasicBlock::Create(context, "after", f);
        irbuilder.CreateCondBr(condition, then, after);
        irbuilder.SetInsertPoint(then);
        add();
        irbuilder.CreateBr(after);
        irbuilder.SetInsertPoint(after);
    };
    // a range is shown by the elements it has, so [0, ..., <5] is [0, ..., 4], an empty one is [], and floats with no stride keep their markers
    auto ends = [&](RangeSemaType& range) {
        bool isFloat = asFloat(range.element);
        auto [last, isEmpty] = rangeLast(value, range);
        auto end = [&](llvm::Value* at) { appendShown(text, at, range.element, true); };
        auto element = [&](llvm::Value* i) { return rangeElement(value, range, i, Span{}); };
        llvm::Value* zero = llvm::ConstantInt::get(last->getType(), 0);
        llvm::Value* one = llvm::ConstantInt::get(last->getType(), 1);
        llvm::Value* down = rangeFlag(value, CountsDown);
        append(text, "[");
        when(irbuilder.CreateNot(isEmpty), [&] {
            if (isFloat) {
                when(irbuilder.CreateAnd(rangeFlag(value, StartOpen), down), [&] { append(text, "<"); });
                when(irbuilder.CreateAnd(rangeFlag(value, StartOpen), irbuilder.CreateNot(down)), [&] { append(text, ">"); });
            }
            end(element(zero));
            llvm::Value* isStepping = isFloat ? irbuilder.CreateNot(rangeFlag(value, IsUnstrided)) : irbuilder.CreateICmpNE(irbuilder.CreateExtractValue(value, {1}), llvm::ConstantInt::get(irbuilder.CreateExtractValue(value, {1})->getType(), 1));
            when(irbuilder.CreateAnd(isStepping, irbuilder.CreateICmpNE(last, zero)), [&] {
                append(text, ", ");
                end(element(one));
            });
            append(text, ", ..., ");
            if (!isFloat) return end(element(last));
            when(irbuilder.CreateAnd(rangeFlag(value, EndOpen), down), [&] { append(text, "> "); });
            when(irbuilder.CreateAnd(rangeFlag(value, EndOpen), irbuilder.CreateNot(down)), [&] { append(text, "< "); });
            // an interval, or a range with more elements than can be counted, ends where it was told to
            end(irbuilder.CreateSelect(irbuilder.CreateOr(rangeFlag(value, IsUnstrided), rangeFlag(value, IsSaturated)), irbuilder.CreateExtractValue(value, {2}), element(last)));
        });
        append(text, "]");
    };
    if (RangeSemaType* range = asRange(type)) {
        ends(*range);
    } else if (TupleSemaType* tuple = asTuple(type)) {
        parts(value, tuple->elements, tuple->names);
    } else if (ArraySemaType* array = asArray(type)) {
        llvm::AllocaInst* slot = makeAlloca(lowered, "elements");
        irbuilder.CreateStore(value, slot);
        elements(array->element, slot, irbuilder.getInt64(array->size));
    } else if (HandleSemaType* heap = asHeapArray(type)) {
        elements(heap->element, irbuilder.CreateExtractValue(value, {0}), irbuilder.CreateExtractValue(value, {1}));
    } else if (SumSemaType* sum = asSum(type)) {
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", f);
        llvm::SwitchInst* which = irbuilder.CreateSwitch(tagOf(*sum, value), done, sum->variants.size());
        for (size_t v = 0; v < sum->variants.size(); v++) {
            auto& variant = sum->variants[v];
            llvm::BasicBlock* block = llvm::BasicBlock::Create(context, variant.name, f, done);
            which->addCase(llvm::ConstantInt::get(tagType(*sum), v), block);
            irbuilder.SetInsertPoint(block);
            append(text, variant.name);
            if (!variant.elements.empty()) parts(payloadOf(*sum, value, v), variant.elements, variant.names);
            irbuilder.CreateBr(done);
        }
        irbuilder.SetInsertPoint(done);
    }
    irbuilder.CreateRetVoid();
    return f;
}

// makes a text by adding each of its parts to an empty buffer, whose bytes are then the array's
inline llvm::Value* Codegen::makeText(Span span, const std::function<void(const Making&)>& fill) {
    llvm::AllocaInst* buffer = makeAlloca(bufferType(), "text");
    irbuilder.CreateStore(llvm::Constant::getNullValue(bufferType()), buffer);
    fill(Making{buffer, irbuilder.getInt64(lineOf(span))});
    llvm::Value* bytes = irbuilder.CreateLoad(irbuilder.getPtrTy(), buffer);
    llvm::Value* count = irbuilder.CreateLoad(irbuilder.getInt64Ty(), irbuilder.CreateStructGEP(bufferType(), buffer, 1));
    return heapArray(llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}), bytes, count);
}

// a string with values in it, whose values are all worked out first, in order, so one that traps or yields leaves nothing half made
inline llvm::Value* Codegen::emitText(TextExpr& e) {
    std::vector<llvm::Value*> values;
    for (auto& value : e.values) values.push_back(emitExpr(*value));
    if (!irbuilder.GetInsertBlock() || irbuilder.GetInsertBlock()->getTerminator()) return nullptr;
    return makeText(e.span, [&](const Making& text) {
        for (size_t i = 0; i < e.pieces.size(); i++) {
            append(text, textOfContents(e.pieces[i]));
            if (i < values.size()) appendShown(text, values[i], unview(e.values[i]->type), false);
        }
    });
}

// a call of show, which is the text a string holding only its value would be, or of showArr, which is the text of an array's elements
inline llvm::Value* Codegen::emitShow(Expr& value, bool isByElement, Span span) {
    llvm::Value* shown = emitExpr(value);
    SemaType* type = unview(value.type);
    return makeText(span, [&](const Making& text) {
        if (isByElement) irbuilder.CreateCall(showFunction(type), {shown, text.buffer, text.line});
        else appendShown(text, shown, type, false);
    });
}
