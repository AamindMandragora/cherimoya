#pragma once

#include "core.hpp"

// the value of one digit in any base up to 16
inline unsigned Sema::digitValue(char c) {
    char lower = c | 0x20;
    return ('a' <= lower && lower <= 'f') ? 10 + (lower - 'a') : (c - '0');
}

// reads an integer literal's value from its raw text, or nothing if it's wider than 128 bits, which no type holds
inline std::optional<unsigned __int128> Sema::intLiteralValue(std::string_view text) {
    auto [radix, digits] = literalDigits(text);
    unsigned __int128 value = 0;
    for (char c : digits) {
        unsigned digit = digitValue(c);
        if (value > (~(unsigned __int128)0 - digit) / radix) return std::nullopt;
        value = value * radix + digit;
    }
    return value;
}

// reads a float literal's value from its raw text as precisely as a long double can, which is plenty for checking it against a type's range, in any base, since 0x1.8 is 1.5
inline long double Sema::floatLiteralValue(std::string_view text) {
    auto [radix, digits] = literalDigits(text);
    long double value = 0;
    // the place value of the next digit after the point, which starts at 1 / radix and shrinks by radix each digit, and is 0 before the point
    long double place = 0;
    for (char c : digits) {
        if (c == '.') {
            place = 1.0L / radix;
            continue;
        }
        unsigned digit = digitValue(c);
        if (place == 0) {
            value = value * radix + digit;
        } else {
            value += digit * place;
            place /= radix;
        }
    }
    return value;
}

// checks whether a whole number is exact in a float type, so an integer literal can stand for it: its odd part has to fit in the significand, and the whole number in the range
inline bool Sema::isExactIn(unsigned __int128 value, const FloatSemaType& type) {
    if ((long double)value > type.max) return false;
    unsigned __int128 odd = value;
    while (odd != 0 && (odd & 1) == 0) odd >>= 1;
    return odd < ((unsigned __int128)1 << type.precision);
}

// checks whether a literal's value, negated or not, fits in an integer type
inline bool Sema::isInRange(unsigned __int128 value, bool negated, const IntSemaType& type) {
    // the largest magnitude the type holds in each direction: an unsigned type holds nothing below zero but zero itself
    unsigned __int128 one = 1;
    unsigned __int128 maxPositive = (type.isSigned) ? (one << (type.bits - 1)) - 1 : (type.bits == 128) ? ~(unsigned __int128)0 : (one << type.bits) - 1;
    unsigned __int128 maxNegative = (type.isSigned) ? (one << (type.bits - 1)) : 0;
    return negated ? value <= maxNegative : value <= maxPositive;
}

// types an integer literal, adapting to the expected type when that's an integer and defaulting to i64 otherwise, and checks that its value fits there
inline SemaType* Sema::intLiteral(IntLiteralExpr& literal, SemaType* expected, bool negated, Span span) {
    auto value = intLiteralValue(literal.literal);
    std::string text = (negated ? "-" : "") + std::string(literal.literal);
    // a type parameter that's a number takes any literal one of its types holds
    if (value) {
        if (SemaType* type = paramLiteral({LiteralNeed::Integer, *value, 0, negated, text, span}, expected)) return literal.type = type;
    }
    // a fool literal is a truth value, so the only whole numbers it takes are 0 and 1
    if (expected == context.semaFool) {
        if (!value || *value > 1 || (negated && *value != 0)) {
            engine.printError(codes::foolLiteralRange, "cherimoya requires " + text + " to be from 0 to 1 to be a 'fool', please use a value in that range", span);
            literal.type = context.semaError;
            return context.semaError;
        }
        literal.type = context.semaFool;
        return context.semaFool;
    }
    // a whole number can stand for a float when the float holds it exactly, so x * 2 works on a float x
    if (FloatSemaType* floating = asFloat(expected)) {
        if (!value || !isExactIn(*value, *floating)) {
            engine.printError(codes::floatLiteralExact, "cherimoya requires " + text + " to be exact in '" + floating->toString() + "', please write it as a float literal or use a wider type", span);
            literal.type = context.semaError;
            return context.semaError;
        }
        literal.type = floating;
        return floating;
    }
    IntSemaType* integer = asInt(expected) ? asInt(expected) : context.semaI64;
    if (!value || !isInRange(*value, negated, *integer)) {
        engine.printError(codes::intLiteralRange, "cherimoya requires " + text + " to fit in '" + integer->toString() + "', please use a wider type or convert it explicitly", span);
        literal.type = context.semaError;
        return context.semaError;
    }
    literal.type = integer;
    return integer;
}

// types a float literal, adapting to the expected type when that's a float and defaulting to f64 otherwise, and checks that it's at most the type's largest value, so a literal never quietly rounds to the largest value or to infinity, where nan is only ever a NaN-carrying float, f64n unless another is expected
inline SemaType* Sema::floatLiteral(FloatLiteralExpr& literal, SemaType* expected, bool negated, Span span) {
    std::string written = (negated ? "-" : "") + std::string(literal.isNan ? "nan" : literal.literal);
    if (SemaType* type = paramLiteral({literal.isNan ? LiteralNeed::Nan : LiteralNeed::Float, 0, literal.isNan ? 0 : floatLiteralValue(literal.literal), negated, written, span}, expected)) return literal.type = type;
    if (literal.isNan) {
        FloatSemaType* floating = asFloat(expected);
        if (floating && floating->isNanFree) {
            std::string carrying = floating->toString() + "n";
            engine.printError(codes::nanFree, "cherimoya requires 'nan' to be a NaN-carrying float, please use '" + carrying + "' instead of '" + floating->toString() + "', since '" + floating->toString() + "' never holds NaN", span);
            literal.type = context.semaError;
            return context.semaError;
        }
        literal.type = floating ? floating : context.floatType("f64n");
        return literal.type;
    }
    // a fool literal is a truth value from 0 to 1, which rounds to the nearest of its 256 steps
    if (expected == context.semaFool) {
        long double value = floatLiteralValue(literal.literal);
        if (value > 1 || (negated && value != 0)) {
            std::string text = (negated ? "-" : "") + std::string(literal.literal);
            engine.printError(codes::foolLiteralRange, "cherimoya requires " + text + " to be from 0 to 1 to be a 'fool', please use a value in that range", span);
            literal.type = context.semaError;
            return context.semaError;
        }
        literal.type = context.semaFool;
        return context.semaFool;
    }
    FloatSemaType* floating = asFloat(expected) ? asFloat(expected) : context.semaF64;
    if (floatLiteralValue(literal.literal) > floating->max) {
        std::string text = (negated ? "-" : "") + std::string(literal.literal);
        engine.printError(codes::floatLiteralRange, "cherimoya requires " + text + " to fit in '" + floating->toString() + "', please use a wider type", span);
        literal.type = context.semaError;
        return context.semaError;
    }
    literal.type = floating;
    return floating;
}

// types a char literal, adapting to the expected type when that's a char or a rune and otherwise being a char, or a rune when it isn't ASCII, and checks that a char's value is ASCII
inline SemaType* Sema::charLiteral(CharLiteralExpr& literal, SemaType* expected) {
    uint32_t value = charLiteralValue(literal.literal);
    if (SemaType* type = paramLiteral({LiteralNeed::Character, value, 0, false, std::string(literal.literal), literal.span}, expected)) return type;
    if (expected == context.semaRune) return context.semaRune;
    if (expected == context.semaAscii && value > 0x7F) {
        engine.printError(codes::charLiteralAscii, "cherimoya requires " + std::string(literal.literal) + " to fit in 'ascii', which is ASCII, please use a 'rune'", literal.span);
        return context.semaError;
    }
    return value > 0x7F ? context.semaRune : context.semaAscii;
}

// the characters a string literal holds, each one's code point, once its escapes are read
inline std::vector<uint32_t> Sema::codePoints(std::string_view literal) {
    std::string_view contents = literal.substr(1, literal.size() - 2);
    std::vector<uint32_t> points;
    while (!contents.empty()) {
        Decoded character = decodeCharacter(contents);
        points.push_back(character.value);
        contents.remove_prefix(character.length);
    }
    return points;
}

// what kind of string a type holds, by its elements, a fixed array's or an array on the heap's: chars, UTF-8 bytes, or runes, or null for anything else
inline SemaType* Sema::stringElement(SemaType* type) {
    SemaType* element = asArray(type) ? asArray(type)->element : asHeapArray(type) ? asHeapArray(type)->element : nullptr;
    if (element == context.semaAscii || element == context.semaRune || element == context.intType("i8u")) return element;
    return nullptr;
}

// types a string literal as the kind of string the context wants, a fixed array of its chars, its UTF-8 bytes, or its runes, as many as that takes, and otherwise as chars when every character is ASCII and as bytes when one isn't, where chars can only hold ASCII
inline SemaType* Sema::stringLiteral(StringLiteralExpr& literal, SemaType* expected) {
    auto points = codePoints(literal.literal);
    bool isAscii = std::all_of(points.begin(), points.end(), [](uint32_t c) { return c <= 0x7F; });
    SemaType* element = stringElement(expected);
    // an arr[C] with a C that's a Char takes any string C can be every character of
    SemaType* wanted = asArray(expected) ? asArray(expected)->element : asHeapArray(expected) ? asHeapArray(expected)->element : nullptr;
    if (!assumedTypes(wanted).empty()) {
        uint32_t last = points.empty() ? 0 : *std::max_element(points.begin(), points.end());
        SemaType* type = paramLiteral({LiteralNeed::Character, last, 0, false, std::string(literal.literal), literal.span}, wanted);
        if (type) return isPoisoned(type) ? type : context.arrayType(wanted, points.size());
    }
    if (!element) element = isAscii ? static_cast<SemaType*>(context.semaAscii) : context.intType("i8u");
    if (element == context.semaAscii && !isAscii) {
        engine.printError(codes::stringLiteralAscii, "cherimoya requires " + std::string(literal.literal) + " to be ASCII to be a string of chars, please make it 'arr[i8u]' or 'arr[rune]'", literal.span);
        return context.semaError;
    }
    if (element == context.semaRune) return context.arrayType(element, points.size());
    if (element == context.semaAscii) return context.arrayType(element, points.size());
    return context.arrayType(element, stringLiteralValue(literal.literal).size());
}

// the literal an expression is, looking through a minus, or null if it isn't a number literal: -128 is the literal 128, negated
inline const Expr* Sema::literalOf(const Expr& e) {
    const Expr* inner = &e;
    if (e.kind == ExprKind::Unary && static_cast<const UnaryExpr&>(e).op.kind == TokenKind::Minus) inner = static_cast<const UnaryExpr&>(e).operand.get();
    return inner->kind == ExprKind::IntLiteral || inner->kind == ExprKind::FloatLiteral ? inner : nullptr;
}

// checks whether an expression is a number literal, possibly negated, a char literal, or a bool literal, which takes its type from around it instead of deciding one
inline bool Sema::isLiteral(const Expr& e) {
    // indet is only ever a tool, so it decides the type the way a binding would
    if (e.kind == ExprKind::BoolLiteral && static_cast<const BoolLiteralExpr&>(e).isIndet) return false;
    return literalOf(e) != nullptr || e.kind == ExprKind::CharLiteral || e.kind == ExprKind::BoolLiteral;
}

// checks whether an expression is a float literal, possibly negated, which decides the type of the whole numbers around it, since they can be exact in a float and never the other way round
inline bool Sema::isFloatLiteral(const Expr& e) {
    const Expr* literal = literalOf(e);
    return literal != nullptr && literal->kind == ExprKind::FloatLiteral;
}
