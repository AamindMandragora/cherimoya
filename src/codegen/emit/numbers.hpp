#pragma once

#include "core.hpp"

// emits + - or * on a trapping integer through an overflow intrinsic, which gives the result and whether it overflowed, and traps when it did
inline llvm::Value* Codegen::checked(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
    llvm::Intrinsic::ID id;
    switch (op) {
        case TokenKind::Plus: id = type.isSigned ? llvm::Intrinsic::sadd_with_overflow : llvm::Intrinsic::uadd_with_overflow; break;
        case TokenKind::Minus: id = type.isSigned ? llvm::Intrinsic::ssub_with_overflow : llvm::Intrinsic::usub_with_overflow; break;
        case TokenKind::Star: id = type.isSigned ? llvm::Intrinsic::smul_with_overflow : llvm::Intrinsic::umul_with_overflow; break;
        default: llvm_unreachable("not a checked operator");
    }
    llvm::Function* intrinsic = llvm::Intrinsic::getOrInsertDeclaration(module.get(), id, {lhs->getType()});
    llvm::Value* pair = irbuilder.CreateCall(intrinsic, {lhs, rhs});
    trapIf(irbuilder.CreateExtractValue(pair, 1), quoted(span) + " overflowed " + type.toString(), span);
    return irbuilder.CreateExtractValue(pair, 0);
}

// emits / or % on integers: a zero divisor always traps, and the one signed case that overflows, the minimum divided by -1, traps or wraps with the type
inline llvm::Value* Codegen::divide(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
    llvm::Type* llvmType = lhs->getType();
    trapIf(irbuilder.CreateICmpEQ(rhs, llvm::ConstantInt::get(llvmType, 0)), quoted(span) + " divided by zero", span);
    if (type.isSigned) {
        llvm::Value* minimum = llvm::ConstantInt::get(llvmType, llvm::APInt::getSignedMinValue(type.bits));
        llvm::Value* overflows = irbuilder.CreateAnd(irbuilder.CreateICmpEQ(lhs, minimum), irbuilder.CreateICmpEQ(rhs, llvm::ConstantInt::getSigned(llvmType, -1)));
        // a wrapping type divides by 1 instead, which gives exactly the wrapped answers: the minimum for / and 0 for %
        if (type.isWrapping) {
            rhs = irbuilder.CreateSelect(overflows, llvm::ConstantInt::get(llvmType, 1), rhs);
        } else {
            trapIf(overflows, quoted(span) + " overflowed " + type.toString(), span);
        }
    }
    if (op == TokenKind::Slash) return type.isSigned ? irbuilder.CreateSDiv(lhs, rhs) : irbuilder.CreateUDiv(lhs, rhs);
    return type.isSigned ? irbuilder.CreateSRem(lhs, rhs) : irbuilder.CreateURem(lhs, rhs);
}

// emits << or >>, where a trapping type traps on an amount outside 0 to bits - 1, a wrapping type takes the amount modulo the width, and >> keeps the sign only for signed types
inline llvm::Value* Codegen::shift(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
    llvm::Type* llvmType = lhs->getType();
    if (type.isWrapping) {
        rhs = irbuilder.CreateAnd(rhs, llvm::ConstantInt::get(llvmType, type.bits - 1));
    } else {
        // comparing as unsigned catches a negative amount too, since it reads as enormous
        llvm::Value* outOfRange = irbuilder.CreateICmpUGE(rhs, llvm::ConstantInt::get(llvmType, type.bits));
        trapIf(outOfRange, quoted(span) + " shifted by an amount outside 0 to " + std::to_string(type.bits - 1), span);
    }
    if (op == TokenKind::Shl) return irbuilder.CreateShl(lhs, rhs);
    return type.isSigned ? irbuilder.CreateAShr(lhs, rhs) : irbuilder.CreateLShr(lhs, rhs);
}

// emits one arithmetic or bitwise operator on integers, where a trapping type's + - and * are checked and a wrapping type's are plain two's complement
inline llvm::Value* Codegen::intArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
    bool isChecked = op == TokenKind::Plus || op == TokenKind::Minus || op == TokenKind::Star;
    if (isChecked && !type.isWrapping) return checked(op, lhs, rhs, type, span);
    switch (op) {
        case TokenKind::Plus:
            return irbuilder.CreateAdd(lhs, rhs);
        case TokenKind::Minus:
            return irbuilder.CreateSub(lhs, rhs);
        case TokenKind::Star:
            return irbuilder.CreateMul(lhs, rhs);
        case TokenKind::Slash:
        case TokenKind::Percent:
            return divide(op, lhs, rhs, type, span);
        case TokenKind::Amp:
            return irbuilder.CreateAnd(lhs, rhs);
        case TokenKind::Bar:
            return irbuilder.CreateOr(lhs, rhs);
        case TokenKind::Caret:
            return irbuilder.CreateXor(lhs, rhs);
        case TokenKind::Shl:
        case TokenKind::Shr:
            return shift(op, lhs, rhs, type, span);
        default:
            llvm_unreachable("not an integer operator");
    }
}

// emits a comparison on integers, signed or unsigned by the type, where = and == are the same, since an integer's bits are its value
inline llvm::Value* Codegen::intCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type) {
    switch (op) {
        case TokenKind::Lt:
            return irbuilder.CreateICmp(type.isSigned ? llvm::CmpInst::ICMP_SLT : llvm::CmpInst::ICMP_ULT, lhs, rhs);
        case TokenKind::Le:
            return irbuilder.CreateICmp(type.isSigned ? llvm::CmpInst::ICMP_SLE : llvm::CmpInst::ICMP_ULE, lhs, rhs);
        case TokenKind::Gt:
            return irbuilder.CreateICmp(type.isSigned ? llvm::CmpInst::ICMP_SGT : llvm::CmpInst::ICMP_UGT, lhs, rhs);
        case TokenKind::Ge:
            return irbuilder.CreateICmp(type.isSigned ? llvm::CmpInst::ICMP_SGE : llvm::CmpInst::ICMP_UGE, lhs, rhs);
        case TokenKind::Eq:
        case TokenKind::EqEq:
            return irbuilder.CreateICmpEQ(lhs, rhs);
        case TokenKind::Ne:
        case TokenKind::NeEq:
            return irbuilder.CreateICmpNE(lhs, rhs);
        default:
            llvm_unreachable("not a comparison");
    }
}

// converts an integer to another integer type: a wrapping target keeps the low bits, and a trapping one checks the value survived and traps if it didn't
inline llvm::Value* Codegen::intToInt(llvm::Value* value, IntSemaType& from, IntSemaType& to, Span span) {
    // extends with copies of the sign bit or with zeros, by whether the value being resized is signed, or truncates
    auto resize = [&](llvm::Value* bits, IntSemaType& type, llvm::Type* llvmType) {
        return type.isSigned ? irbuilder.CreateSExtOrTrunc(bits, llvmType) : irbuilder.CreateZExtOrTrunc(bits, llvmType);
    };
    llvm::Value* converted = resize(value, from, lower(&to));
    if (to.isWrapping) return converted;
    // converting back has to give the original value, which catches narrowing that lost bits
    llvm::Value* fits = irbuilder.CreateICmpEQ(resize(converted, to, value->getType()), value);
    // and the sign has to survive: -1 as an i8 and 255 as an i8u have the same bits, so a value that changes signedness also has to be at least zero on the signed side
    if (from.isSigned != to.isSigned) {
        llvm::Value* signedSide = from.isSigned ? value : converted;
        fits = irbuilder.CreateAnd(fits, irbuilder.CreateICmpSGE(signedSide, llvm::ConstantInt::get(signedSide->getType(), 0)));
    }
    trapIf(irbuilder.CreateNot(fits), quoted(span) + " doesn't fit in " + to.toString(), span);
    return converted;
}

inline IntSemaType& Codegen::codePointOf(SemaType* type) {
    if (IntSemaType* integer = asInt(type)) return *integer;
    return static_cast<PrimitiveSemaType*>(type)->primitive == PrimitiveKind::Ascii ? charBits : runeBits;
}

// converts to or from a character as the integer holding its code point, where a value becoming a character also has to be one it can hold: a char is at most 7F, and a rune at most 10FFFF and not a surrogate, D800 to DFFF
inline llvm::Value* Codegen::convertCharacter(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
    IntSemaType& target = codePointOf(to);
    // converts as integers first, which already traps when the value doesn't fit in the target's bits, and an integer target is done there, since every code point fits wherever intToInt let it through
    llvm::Value* converted = intToInt(value, codePointOf(from), target, span);
    if (asInt(to)) return converted;
    auto constant = [&](uint32_t c) { return llvm::ConstantInt::get(converted->getType(), c); };
    llvm::Value* fails;
    if (&target == &charBits) {
        fails = irbuilder.CreateICmpUGT(converted, constant(0x7F));
    } else {
        // subtracting D800 puts the surrogates at 0 to 7FF, so one unsigned comparison finds them, since anything below D800 wraps around to a huge value
        llvm::Value* isSurrogate = irbuilder.CreateICmpULE(irbuilder.CreateSub(converted, constant(0xD800)), constant(0x7FF));
        fails = irbuilder.CreateOr(isSurrogate, irbuilder.CreateICmpUGT(converted, constant(0x10FFFF)));
    }
    trapIf(fails, quoted(span) + " doesn't fit in " + target.toString(), span);
    return converted;
}

// a fool's product, the byte nearest a * b / 255, worked out in 16 bits, where adding 127 before dividing rounds to the nearest step, and 255 being odd means there's never a tie
inline llvm::Value* Codegen::foolProduct(llvm::Value* lhs, llvm::Value* rhs) {
    llvm::Value* product = irbuilder.CreateMul(irbuilder.CreateZExt(lhs, irbuilder.getInt16Ty()), irbuilder.CreateZExt(rhs, irbuilder.getInt16Ty()));
    llvm::Value* rounded = irbuilder.CreateUDiv(irbuilder.CreateAdd(product, irbuilder.getInt16(127)), irbuilder.getInt16(255));
    return irbuilder.CreateTrunc(rounded, irbuilder.getInt8Ty());
}

// a fool's or a tool's xor, max(min(a, !b), min(!a, b)), how much exactly one side holds, where a fool's ! is 255 - x, which is every bit flipped, and a tool's is 2 - x, so a tool's is indet when either side is
inline llvm::Value* Codegen::foolXor(llvm::Value* lhs, llvm::Value* rhs, bool isTool) {
    auto min = [&](llvm::Value* a, llvm::Value* b) { return irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umin, a, b); };
    auto flip = [&](llvm::Value* a) { return isTool ? irbuilder.CreateSub(irbuilder.getInt8(toolTrue), a) : irbuilder.CreateNot(a); };
    llvm::Value* onlyLeft = min(lhs, flip(rhs));
    llvm::Value* onlyRight = min(flip(lhs), rhs);
    return irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, onlyLeft, onlyRight);
}

// converts to or from a fool: its raw byte is itself, a bool is 0 or 255, and a float is the byte over 255, where a float becoming a fool traps outside 0 to 1, NaN included, and otherwise rounds to the nearest step, halves going up
inline llvm::Value* Codegen::convertFool(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
    if (asInt(from) || asInt(to) || from == to) return value;
    if (!isFool(from) && !asFloat(from)) return irbuilder.CreateSelect(value, irbuilder.getInt8(255), irbuilder.getInt8(0));
    if (isFool(from)) {
        llvm::Value* fraction = irbuilder.CreateFDiv(irbuilder.CreateUIToFP(value, irbuilder.getDoubleTy()), llvm::ConstantFP::get(irbuilder.getDoubleTy(), 255.0));
        return convert(fraction, &semaDouble, to, span);
    }
    FloatSemaType& source = *asFloat(from);
    llvm::Value* wide = irbuilder.CreateFPCast(isFp8(source) ? widen(value, source) : value, irbuilder.getDoubleTy());
    // the unordered comparisons are true for a NaN too, so one or covers every value that isn't from 0 to 1
    llvm::Value* fails = irbuilder.CreateOr(irbuilder.CreateFCmpULT(wide, llvm::ConstantFP::get(wide->getType(), 0.0)), irbuilder.CreateFCmpUGT(wide, llvm::ConstantFP::get(wide->getType(), 1.0)));
    trapIf(fails, quoted(span) + " doesn't fit in fool", span);
    llvm::Value* scaled = irbuilder.CreateFMul(wide, llvm::ConstantFP::get(wide->getType(), 255.0));
    return irbuilder.CreateFPToUI(irbuilder.CreateUnaryIntrinsic(llvm::Intrinsic::round, scaled), irbuilder.getInt8Ty());
}

// converts to or from a tool: a bool is false or true, a fool is false at 0, true at 1, and indet anywhere between, and back, indet is 128, the nearer of the two steps beside a half when it rounds to even, and becoming a bool traps on indet
inline llvm::Value* Codegen::convertTool(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
    if (from == to) return value;
    if (isTool(to) && isFool(from)) {
        llvm::Value* ends = irbuilder.CreateSelect(irbuilder.CreateICmpEQ(value, irbuilder.getInt8(0)), irbuilder.getInt8(0), irbuilder.getInt8(toolTrue));
        llvm::Value* isEnd = irbuilder.CreateOr(irbuilder.CreateICmpEQ(value, irbuilder.getInt8(0)), irbuilder.CreateICmpEQ(value, irbuilder.getInt8(255)));
        return irbuilder.CreateSelect(isEnd, ends, irbuilder.getInt8(toolIndet));
    }
    if (isTool(to)) return irbuilder.CreateSelect(value, irbuilder.getInt8(toolTrue), irbuilder.getInt8(0));
    if (isFool(to)) {
        llvm::Value* ends = irbuilder.CreateSelect(irbuilder.CreateICmpEQ(value, irbuilder.getInt8(0)), irbuilder.getInt8(0), irbuilder.getInt8(255));
        return irbuilder.CreateSelect(irbuilder.CreateICmpEQ(value, irbuilder.getInt8(toolIndet)), irbuilder.getInt8(128), ends);
    }
    trapIf(irbuilder.CreateICmpEQ(value, irbuilder.getInt8(toolIndet)), quoted(span) + " is indet, which a bool can't hold", span);
    return irbuilder.CreateICmpEQ(value, irbuilder.getInt8(toolTrue));
}

// checks whether a float is a NaN, which is the one value that isn't ordered with itself
inline llvm::Value* Codegen::isNaN(llvm::Value* value) {
    return irbuilder.CreateFCmpUNO(value, value);
}

// emits + - * / or % on floats, where a NaN-free type checks every result for a NaN, which traps
inline llvm::Value* Codegen::floatArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type, Span span) {
    llvm::Value* result;
    switch (op) {
        case TokenKind::Plus: result = irbuilder.CreateFAdd(lhs, rhs); break;
        case TokenKind::Minus: result = irbuilder.CreateFSub(lhs, rhs); break;
        case TokenKind::Star: result = irbuilder.CreateFMul(lhs, rhs); break;
        case TokenKind::Slash: result = irbuilder.CreateFDiv(lhs, rhs); break;
        case TokenKind::Percent: result = irbuilder.CreateFRem(lhs, rhs); break;
        default: llvm_unreachable("not a float operator");
    }
    if (type.isNanFree) trapIf(isNaN(result), quoted(span) + " made a NaN, which " + type.toString() + " can't hold", span);
    return result;
}

// emits a comparison on floats: = and != compare bits, so -0.0 and 0.0 differ and a NaN can equal itself, a NaN-free type uses IEEE's comparisons, since it never holds a NaN, and a NaN-carrying one uses the total order, where NaN is below everything and equal to itself
inline llvm::Value* Codegen::floatCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type) {
    if (op == TokenKind::Eq || op == TokenKind::Ne) {
        llvm::Type* bitsType = irbuilder.getIntNTy(lhs->getType()->getPrimitiveSizeInBits());
        llvm::Value* lhsBits = irbuilder.CreateBitCast(lhs, bitsType);
        llvm::Value* rhsBits = irbuilder.CreateBitCast(rhs, bitsType);
        return op == TokenKind::Eq ? irbuilder.CreateICmpEQ(lhsBits, rhsBits) : irbuilder.CreateICmpNE(lhsBits, rhsBits);
    }
    if (type.isNanFree) {
        switch (op) {
            case TokenKind::Lt: return irbuilder.CreateFCmpOLT(lhs, rhs);
            case TokenKind::Le: return irbuilder.CreateFCmpOLE(lhs, rhs);
            case TokenKind::Gt: return irbuilder.CreateFCmpOGT(lhs, rhs);
            case TokenKind::Ge: return irbuilder.CreateFCmpOGE(lhs, rhs);
            case TokenKind::EqEq: return irbuilder.CreateFCmpOEQ(lhs, rhs);
            case TokenKind::NeEq: return irbuilder.CreateFCmpONE(lhs, rhs);
            default: llvm_unreachable("not a comparison");
        }
    }
    // the total order: a < b when a is NaN and b isn't, or both are numbers and a is less, a <= b when a is NaN, or b isn't and a is at most b, and a == b when both are NaN or both are the same number
    auto less = [&](llvm::Value* a, llvm::Value* b) {
        return irbuilder.CreateOr(irbuilder.CreateAnd(isNaN(a), irbuilder.CreateNot(isNaN(b))), irbuilder.CreateFCmpOLT(a, b));
    };
    auto atMost = [&](llvm::Value* a, llvm::Value* b) {
        return irbuilder.CreateOr(isNaN(a), irbuilder.CreateAnd(irbuilder.CreateNot(isNaN(b)), irbuilder.CreateFCmpOLE(a, b)));
    };
    auto equal = [&](llvm::Value* a, llvm::Value* b) {
        return irbuilder.CreateOr(irbuilder.CreateAnd(isNaN(a), isNaN(b)), irbuilder.CreateFCmpOEQ(a, b));
    };
    switch (op) {
        case TokenKind::Lt: return less(lhs, rhs);
        case TokenKind::Le: return atMost(lhs, rhs);
        case TokenKind::Gt: return less(rhs, lhs);
        case TokenKind::Ge: return atMost(rhs, lhs);
        case TokenKind::EqEq: return equal(lhs, rhs);
        case TokenKind::NeEq: return irbuilder.CreateNot(equal(lhs, rhs));
        default: llvm_unreachable("not a comparison");
    }
}

// converts an integer to a float type, rounding to nearest even, which can't fail, since a value past the float's range rounds to infinity, where FP8 isn't converted here but narrowed from a double
inline llvm::Value* Codegen::intToFloat(llvm::Value* value, IntSemaType& from, llvm::Type* to) {
    return from.isSigned ? irbuilder.CreateSIToFP(value, to) : irbuilder.CreateUIToFP(value, to);
}

// traps when a NaN-carrying float that's becoming a NaN-free one holds a NaN, which is the one float conversion that can fail, since the NaN has nowhere to go
inline void Codegen::trapIfNaNInto(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span) {
    if (!from.isNanFree && to.isNanFree) trapIf(isNaN(value), quoted(span) + " is a NaN, which " + to.toString() + " can't hold", span);
}

// converts a float to an integer, rounding toward zero: a wrapping target saturates, so a value past either end becomes that end and a NaN becomes 0, and a trapping one traps on a NaN or a value past either end
inline llvm::Value* Codegen::floatToInt(llvm::Value* value, IntSemaType& to, Span span) {
    llvm::Type* llvmType = lower(&to);
    if (to.isWrapping) {
        llvm::Intrinsic::ID id = to.isSigned ? llvm::Intrinsic::fptosi_sat : llvm::Intrinsic::fptoui_sat;
        llvm::Function* intrinsic = llvm::Intrinsic::getOrInsertDeclaration(module.get(), id, {llvmType, value->getType()});
        return irbuilder.CreateCall(intrinsic, {value});
    }
    // the range a value has to be in to truncate into the target: at least the minimum and below 2 to the bits, or to bits - 1 when signed, where an unsigned target takes anything above -1, since -0.5 truncates to 0, and every bound is a power of two, which a float holds exactly unless it's past the float's range, like -2 to the 31 in f16, where it becomes infinity
    const llvm::fltSemantics& floatSemantics = value->getType()->getFltSemantics();
    llvm::APFloat low = llvm::APFloat::getOne(floatSemantics, true);
    if (to.isSigned) low.convertFromAPInt(llvm::APInt::getSignedMinValue(to.bits), true, llvm::APFloat::rmNearestTiesToEven);
    llvm::APFloat high = llvm::scalbn(llvm::APFloat::getOne(floatSemantics), to.isSigned ? to.bits - 1 : to.bits, llvm::APFloat::rmNearestTiesToEven);
    // a NaN fails both ordered comparisons, so it's out of range too
    llvm::Value* lowValue = llvm::ConstantFP::get(context, low);
    // above the minimum is strict when the minimum is -1 or when it became -infinity, so -infinity itself is out of range
    llvm::Value* aboveLow = to.isSigned && low.isFinite() ? irbuilder.CreateFCmpOGE(value, lowValue) : irbuilder.CreateFCmpOGT(value, lowValue);
    llvm::Value* inRange = irbuilder.CreateAnd(aboveLow, irbuilder.CreateFCmpOLT(value, llvm::ConstantFP::get(context, high)));
    trapIf(irbuilder.CreateNot(inRange), quoted(span) + " doesn't fit in " + to.toString(), span);
    return to.isSigned ? irbuilder.CreateFPToSI(value, llvmType) : irbuilder.CreateFPToUI(value, llvmType);
}

// converts a float to another float type, rounding to nearest even
inline llvm::Value* Codegen::floatToFloat(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span) {
    trapIfNaNInto(value, from, to, span);
    llvm::Type* llvmType = lower(&to);
    if (value->getType() == llvmType) return value;
    unsigned fromBits = value->getType()->getPrimitiveSizeInBits();
    unsigned toBits = llvmType->getPrimitiveSizeInBits();
    // half and bfloat16 are both 16 bits with different layouts, so one becomes the other through f32, which holds either exactly
    if (fromBits == toBits) return irbuilder.CreateFPTrunc(irbuilder.CreateFPExt(value, irbuilder.getFloatTy()), llvmType);
    return fromBits < toBits ? irbuilder.CreateFPExt(value, llvmType) : irbuilder.CreateFPTrunc(value, llvmType);
}

// finds or declares one of the runtime's FP8 conversions, cheri_e4m3_widen and its kin, which take a param to a result
inline llvm::Function* Codegen::fp8Conversion(const FloatSemaType& type, std::string_view direction, llvm::Type* result, llvm::Type* param) {
    std::string name = std::string("cheri_") + (type.format == FloatFormat::E4M3 ? "e4m3_" : "e5m2_") + std::string(direction);
    return llvm::cast<llvm::Function>(module->getOrInsertFunction(name, llvm::FunctionType::get(result, {param}, false)).getCallee());
}

// turns an FP8 byte into the f32 it stands for, which holds every FP8 value exactly
inline llvm::Value* Codegen::widen(llvm::Value* byte, FloatSemaType& type) {
    return irbuilder.CreateCall(fp8Conversion(type, "widen", irbuilder.getFloatTy(), irbuilder.getInt8Ty()), {byte});
}

// turns any float into the nearest FP8 byte through a double, which holds every f32 and f64 exactly so they round only once, where a NaN-free f8 traps when the value was past its range, since E4M3 has no infinity to overflow into and makes a NaN instead
inline llvm::Value* Codegen::narrow(llvm::Value* value, FloatSemaType& type, Span span) {
    llvm::Type* doubleType = irbuilder.getDoubleTy();
    unsigned bits = value->getType()->getPrimitiveSizeInBits();
    llvm::Value* wide = bits < 64 ? irbuilder.CreateFPExt(value, doubleType) : bits > 64 ? irbuilder.CreateFPTrunc(value, doubleType) : value;
    llvm::Value* byte = irbuilder.CreateCall(fp8Conversion(type, "narrow", irbuilder.getInt8Ty(), doubleType), {wide});
    if (type.format == FloatFormat::E4M3 && type.isNanFree) {
        // the NaNs are the bytes whose low seven bits are all ones, and a NaN-free value's NaN can only come from overflowing, since every NaN it could make is checked before it's narrowed
        llvm::Value* overflowed = irbuilder.CreateICmpEQ(irbuilder.CreateAnd(byte, 0x7F), irbuilder.getInt8(0x7F));
        trapIf(overflowed, quoted(span) + " overflowed " + type.toString(), span);
    }
    return byte;
}

// emits one built-in arithmetic or bitwise operator on two values of the same type, which compound assignment shares through the base of X<-, where FP8 is computed in f32 and narrowed back, which rounds exactly as if it were computed in FP8, since f32 has at least twice FP8's precision plus two bits
inline llvm::Value* Codegen::arithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type, Span span) {
    if (isFool(type)) return foolProduct(lhs, rhs);
    if (FloatSemaType* floating = asFloat(type)) {
        if (!isFp8(*floating)) return floatArithmetic(op, lhs, rhs, *floating, span);
        return narrow(floatArithmetic(op, widen(lhs, *floating), widen(rhs, *floating), *floating, span), *floating, span);
    }
    return intArithmetic(op, lhs, rhs, *asInt(type), span);
}

// negates a number: a float flips its sign bit, which for FP8 is the byte's top bit, and never makes a NaN, a wrapping integer wraps, and a trapping one is 0 - x through the checked subtraction, since only the minimum overflows
inline llvm::Value* Codegen::negate(llvm::Value* value, SemaType* type, Span span) {
    if (FloatSemaType* floating = asFloat(type)) return isFp8(*floating) ? irbuilder.CreateXor(value, 0x80) : irbuilder.CreateFNeg(value);
    IntSemaType& integer = *asInt(type);
    if (integer.isWrapping) return irbuilder.CreateNeg(value);
    return checked(TokenKind::Minus, llvm::ConstantInt::get(value->getType(), 0), value, integer, span);
}

// converts between any two numbers, a character and an integer, or a fool and a float, a byte, or a bool, by whether each side is an integer or a float, where a character converts as the integer holding its code point, FP8 is widened to f32 before it converts to anything, and anything converting to FP8 becomes a double first and is narrowed from there
inline llvm::Value* Codegen::convert(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
    if (isCharacter(from) || isCharacter(to)) return convertCharacter(value, from, to, span);
    if (isTool(from) || isTool(to)) return convertTool(value, from, to, span);
    if (isFool(from) || isFool(to)) return convertFool(value, from, to, span);
    IntSemaType* fromInt = asInt(from);
    IntSemaType* toInt = asInt(to);
    if (fromInt && toInt) return intToInt(value, *fromInt, *toInt, span);
    FloatSemaType* fromFloat = asFloat(from);
    FloatSemaType* toFloat = asFloat(to);
    if (fromFloat && isFp8(*fromFloat)) value = widen(value, *fromFloat);
    if (toFloat && isFp8(*toFloat)) {
        // a double holds every integer FP8 can hold, so an integer rounds only once, when it's narrowed
        if (fromInt) return narrow(intToFloat(value, *fromInt, irbuilder.getDoubleTy()), *toFloat, span);
        trapIfNaNInto(value, *fromFloat, *toFloat, span);
        return narrow(value, *toFloat, span);
    }
    if (fromInt) return intToFloat(value, *fromInt, lower(toFloat));
    if (toInt) return floatToInt(value, *toInt, span);
    return floatToFloat(value, *fromFloat, *toFloat, span);
}

// a float constant in its type's encoding, where an FP8 constant is the byte holding its bits
inline llvm::Value* Codegen::floatConstant(const llvm::APFloat& value, FloatSemaType& type) {
    if (isFp8(type)) return irbuilder.getInt(value.bitcastToAPInt());
    return llvm::ConstantFP::get(context, value);
}

// a ^^ b, which always evaluates both sides: a bool's is xor, and a fool's and a tool's are their own
inline llvm::Value* Codegen::exclusiveOr(llvm::Value* lhs, llvm::Value* rhs, SemaType* type) {
    if (isTool(type)) return foolXor(lhs, rhs, true);
    return isFool(type) ? foolXor(lhs, rhs) : irbuilder.CreateXor(lhs, rhs);
}
