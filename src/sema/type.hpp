#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

class Expr;
class TypeDecl;
struct Symbol;

enum class SemaTypeKind {
    Primitive,
    Int,
    Float,
    Array,
    Handle,
    View,
    Address,
    Range,
    Tuple,
    Sum,
    Function,
    Named,
    Param,
    Error
};

// a sema type is what a value is known to be after checking, interned in the TypeContext so equal types are the same pointer
class SemaType {
public:
    SemaTypeKind kind;
    SemaType(SemaTypeKind k) : kind(k) {}
    virtual ~SemaType() = default;
    virtual std::string toString() const = 0;
};

// what a type definition makes: a newtype is a distinct type with its base's values and operators, a product is a newtype over a record, a refinement is its base with a predicate every value of it holds, so it's a subtype that flows back into its base freely, and a sum is one of its variants, where Some[T] is the built-in T known to be there, which converts both ways with T
enum class NamedForm { Newtype, Product, Refinement, Sum, Some, Protocol };

class ParamSemaType;

// what a generic type is given for one of its parameters: a type, or for a comptime integer, its value, or inside another generic, the parameter standing for it
struct TypeArg {
    SemaType* type = nullptr;
    uint64_t value = 0;
    ParamSemaType* size = nullptr;
    bool operator<(const TypeArg& other) const { return std::tie(type, value, size) < std::tie(other.type, other.value, other.size); }
    bool operator==(const TypeArg& other) const { return type == other.type && value == other.value && size == other.size; }
};

// a type a definition names, type NodeId <- i64u;, which is its own type, so two definitions of the same base are never the same type, where its values are its base's, laid out the same way
class NamedSemaType : public SemaType {
public:
    std::string name;
    NamedForm form;
    // the type underneath, which is null until the definition is resolved, so definitions can name each other
    SemaType* base = nullptr;
    const TypeDecl* decl;
    // a refinement's name for its value and the predicate it has to hold, {p : 0 <= p <= 100}
    Symbol* binder = nullptr;
    Expr* predicate = nullptr;
    // the symbol its definition declares, which every use of its name refers to
    Symbol* symbol = nullptr;
    // a generic type, Box[T], has its own parameters as its arguments, and a copy of it, Box[i64], has the generic it's a copy of and what it was given
    NamedSemaType* origin = nullptr;
    std::vector<TypeArg> args;
    // whether a drop is written for it, which runs before what it holds is freed, and that function once it's declared
    bool hasDrop = false;
    Symbol* dropper = nullptr;
    NamedSemaType(std::string n, NamedForm f, const TypeDecl* d) : SemaType(SemaTypeKind::Named), name(std::move(n)), form(f), decl(d) {}
    bool isGeneric() const { return origin == nullptr && !args.empty(); }
    std::string toString() const override;
};

// a generic's type parameter, T in let [T] ..., which the generic's body knows nothing about, so it might own memory, where each copy of the generic has the type it was given in its place
class ParamSemaType : public SemaType {
public:
    std::string name;
    // whether it's bounded by a number protocol, so it's a number or a character, which never owns anything and copies
    bool isNumber = false;
    ParamSemaType(std::string n) : SemaType(SemaTypeKind::Param), name(std::move(n)) {}
    std::string toString() const override {
        return name;
    }
};

// the type parameter a sema type is, or null if it isn't one
inline ParamSemaType* asParam(SemaType* type) {
    return type != nullptr && type->kind == SemaTypeKind::Param ? static_cast<ParamSemaType*>(type) : nullptr;
}

// a generic type reads with its parameters, Box[T], where a copy's name already has what it was given, Box[i64]
inline std::string NamedSemaType::toString() const {
    if (!isGeneric()) return name;
    std::string text = name + "[";
    for (size_t i = 0; i < args.size(); i++) text += (i ? ", " : "") + (args[i].type ? args[i].type->toString() : args[i].size->toString());
    return text + "]";
}

// the named type a sema type is, or null if it isn't one
inline NamedSemaType* asNamed(SemaType* type) {
    return type != nullptr && type->kind == SemaTypeKind::Named ? static_cast<NamedSemaType*>(type) : nullptr;
}

// the type a value is made of, looking through every definition to what's underneath, which is how a named type has its base's representation and operators
inline SemaType* structural(SemaType* type) {
    while (NamedSemaType* named = asNamed(type)) {
        if (named->base == nullptr) return type;
        type = named->base;
    }
    return type;
}

// a type with its refinements taken off, which is what it flows into freely, Some[T]'s T included, where a newtype stays itself
inline SemaType* unrefined(SemaType* type) {
    while (NamedSemaType* named = asNamed(type)) {
        if ((named->form != NamedForm::Refinement && named->form != NamedForm::Some) || named->base == nullptr) return type;
        type = named->base;
    }
    return type;
}

// a fool is a fuzzy boolean, a truth value from 0 to 1, a tool is true, false, or indet, an ascii is one ASCII character, a rune is one Unicode scalar value, and never is the type of a yield, since control doesn't continue past one
enum class PrimitiveKind {
    Bool,
    Fool,
    Tool,
    Ascii,
    Rune,
    Void,
    Never
};

class PrimitiveSemaType : public SemaType {
public:
    PrimitiveKind primitive;
    PrimitiveSemaType(PrimitiveKind p) : SemaType(SemaTypeKind::Primitive), primitive(p) {}
    std::string toString() const override {
        switch (primitive) {
        case PrimitiveKind::Bool:
            return "bool";
        case PrimitiveKind::Fool:
            return "fool";
        case PrimitiveKind::Tool:
            return "tool";
        case PrimitiveKind::Ascii:
            return "ascii";
        case PrimitiveKind::Rune:
            return "rune";
        // nothing is written as the empty pack
        case PrimitiveKind::Void:
            return "[]";
        case PrimitiveKind::Never:
            return "never";
        }
        return "unknown";
    }
};

// an integer type is its width, whether it's signed, and whether it wraps on overflow instead of trapping: i32 is 32 bits, signed, and trapping, and i8uw is 8 bits, unsigned, and wrapping
class IntSemaType : public SemaType {
public:
    unsigned bits;
    bool isSigned;
    bool isWrapping;
    // the name the type is written with, where i64 prints as i64, the alias it's usually written as
    std::string name;
    IntSemaType(unsigned b, bool s, bool w, std::string n) : SemaType(SemaTypeKind::Int), bits(b), isSigned(s), isWrapping(w), name(std::move(n)) {}
    std::string toString() const override {
        return name;
    }
};

// the encoding a float type uses, which decides how codegen stores and computes with it: the two FP8 encodings, IEEE half, bfloat16, and IEEE single, double, and quad
enum class FloatFormat { E4M3, E5M2, Half, BFloat, Single, Double, Quad };

// a float type is its encoding and whether it's NaN-free: a NaN-free float traps on any operation that would make a NaN, and a NaN-carrying one, written with an n, follows IEEE and orders NaN below everything
class FloatSemaType : public SemaType {
public:
    FloatFormat format;
    bool isNanFree;
    // the significand's bits including the implicit leading one, and the largest finite value, which literals are checked against
    unsigned precision;
    long double max;
    // the name the type is written with, like f64 or f32n
    std::string name;
    FloatSemaType(FloatFormat f, bool nf, unsigned p, long double m, std::string n) : SemaType(SemaTypeKind::Float), format(f), isNanFree(nf), precision(p), max(m), name(std::move(n)) {}
    std::string toString() const override {
        return name;
    }
};

// the integer type a sema type is, or null if it isn't one, which is also how a missing type, like a subjectless match's, answers
inline IntSemaType* asInt(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Int ? static_cast<IntSemaType*>(type) : nullptr;
}

// the float type a sema type is, or null if it isn't one
inline FloatSemaType* asFloat(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Float ? static_cast<FloatSemaType*>(type) : nullptr;
}

// checks whether a sema type is one of the character types, ascii or rune
inline bool isCharacter(SemaType* type) {
    type = structural(type);
    if (type == nullptr || type->kind != SemaTypeKind::Primitive) return false;
    auto primitive = static_cast<PrimitiveSemaType*>(type)->primitive;
    return primitive == PrimitiveKind::Ascii || primitive == PrimitiveKind::Rune;
}

// checks whether a sema type is fool, the fuzzy boolean
inline bool isFool(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Primitive && static_cast<PrimitiveSemaType*>(type)->primitive == PrimitiveKind::Fool;
}

// checks whether a sema type is tool, the three-valued boolean
inline bool isTool(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Primitive && static_cast<PrimitiveSemaType*>(type)->primitive == PrimitiveKind::Tool;
}

// a fixed array type is its element type and how many it holds, held inline like any value, so arr[3, i64] is three ints side by side, where whether its elements can be written is the binding's business, not the type's
class ArraySemaType : public SemaType {
public:
    SemaType* element;
    uint64_t size;
    // the comptime integer parameter its size is, arr[N, T], inside a generic, where size means nothing, since each copy has its own
    ParamSemaType* sizeParam = nullptr;
    ArraySemaType(SemaType* e, uint64_t n, ParamSemaType* p = nullptr) : SemaType(SemaTypeKind::Array), element(e), size(n), sizeParam(p) {}
    std::string toString() const override {
        return "arr[" + (sizeParam ? sizeParam->toString() : std::to_string(size)) + ", " + element->toString() + "]";
    }
};

// the array type a sema type is, or null if it isn't one
inline ArraySemaType* asArray(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Array ? static_cast<ArraySemaType*>(type) : nullptr;
}

// a tuple holds values of different types side by side, [i64, f64], where one whose values all have one type is a fixed array instead, so [i64, i64] is arr[2, i64], and a record is a tuple whose values have names, [x :: f64, y :: f64], laid out the same way, in the order they're written
class TupleSemaType : public SemaType {
public:
    std::vector<SemaType*> elements;
    // each field's name, or nothing for a tuple
    std::vector<std::string> names;
    TupleSemaType(std::vector<SemaType*> e, std::vector<std::string> n) : SemaType(SemaTypeKind::Tuple), elements(std::move(e)), names(std::move(n)) {}
    bool isRecord() const { return !names.empty(); }
    // the position of the field with a name, or nothing when there's none
    std::optional<size_t> field(std::string_view name) const {
        for (size_t i = 0; i < names.size(); i++) {
            if (names[i] == name) return i;
        }
        return std::nullopt;
    }
    std::string toString() const override {
        std::string text = "[";
        for (size_t i = 0; i < elements.size(); i++) text += (i ? ", " : "") + (isRecord() ? names[i] + " :: " : "") + elements[i]->toString();
        return text + "]";
    }
};

// the tuple type a sema type is, or null if it isn't one
inline TupleSemaType* asTuple(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Tuple ? static_cast<TupleSemaType*>(type) : nullptr;
}

// one alternative of a sum: its name, and its payload's values in order, with their names when it's a record, where a variant that holds nothing has none, like an enum's
struct SumVariant {
    std::string name;
    std::vector<SemaType*> elements;
    std::vector<std::string> names;
    // the symbol its name is declared as, which a bare variant or a construction refers to
    Symbol* symbol = nullptr;
    // whether it holds nothing because a type parameter it held was given [], so '_' still fits it, as it does where the parameter holds something
    bool isEmptied = false;
};

// a sum is one of its variants, tagged with which, Circle[f64] | Rect[f64, f64], where an enum is a sum whose variants hold nothing, and Maybe[T, E] is the built-in one, Some[T] | None[E], with None holding nothing when E is void, which Maybe[T] is
class SumSemaType : public SemaType {
public:
    std::vector<SumVariant> variants;
    // a Maybe's T and E, which are null for a sum a definition makes
    SemaType* some = nullptr;
    SemaType* none = nullptr;
    // where a Maybe's variants are, in the order the prelude writes them, None first, so nothing comes before everything
    static constexpr size_t noneIndex = 0;
    static constexpr size_t someIndex = 1;
    explicit SumSemaType(std::vector<SumVariant> v) : SemaType(SemaTypeKind::Sum), variants(std::move(v)) {}
    bool isMaybe() const { return some != nullptr; }
    // whether no variant holds anything, which makes it an enum, a tag alone
    bool isEnum() const {
        return std::all_of(variants.begin(), variants.end(), [](const SumVariant& v) { return v.elements.empty(); });
    }
    // the position of the variant with a name, or nothing when there's none
    std::optional<size_t> variant(std::string_view name) const {
        for (size_t i = 0; i < variants.size(); i++) {
            if (variants[i].name == name) return i;
        }
        return std::nullopt;
    }
    std::string toString() const override {
        if (isMaybe()) return "Maybe[" + some->toString() + (variants[noneIndex].elements.empty() ? "" : ", " + none->toString()) + "]";
        std::string text;
        for (size_t i = 0; i < variants.size(); i++) {
            auto& v = variants[i];
            text += (i ? " | " : "") + v.name;
            if (v.elements.empty()) continue;
            text += "[";
            for (size_t j = 0; j < v.elements.size(); j++) text += (j ? ", " : "") + (v.names.empty() ? "" : v.names[j] + " :: ") + v.elements[j]->toString();
            text += "]";
        }
        return text;
    }
};

// the sum type a sema type is, or null if it isn't one
inline SumSemaType* asSum(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Sum ? static_cast<SumSemaType*>(type) : nullptr;
}

// the Maybe a sema type is, or null if it isn't one
inline SumSemaType* asMaybe(SemaType* type) {
    SumSemaType* sum = asSum(type);
    return sum && sum->isMaybe() ? sum : nullptr;
}

// a handle owns memory on the heap: an array's elements, as many as it was made with, or a pointer's one value, so arr[i64] is the elements' address and how many there are, and ptr[i64] is one i64's address, where like a fixed array's, whether what it holds can be written is the binding's business
enum class HandleKind { Array, Pointer };
class HandleSemaType : public SemaType {
public:
    HandleKind handle;
    SemaType* element;
    HandleSemaType(HandleKind h, SemaType* e) : SemaType(SemaTypeKind::Handle), handle(h), element(e) {}
    std::string toString() const override {
        return (handle == HandleKind::Array ? "arr[" : "ptr[") + element->toString() + "]";
    }
};

// the handle type a sema type is, or null if it isn't one, and the same for each kind of handle
inline HandleSemaType* asHandle(SemaType* type) {
    type = structural(type);
    return type != nullptr && type->kind == SemaTypeKind::Handle ? static_cast<HandleSemaType*>(type) : nullptr;
}
inline HandleSemaType* asHeapArray(SemaType* type) {
    HandleSemaType* handle = asHandle(type);
    return handle && handle->handle == HandleKind::Array ? handle : nullptr;
}
inline HandleSemaType* asPointer(SemaType* type) {
    HandleSemaType* handle = asHandle(type);
    return handle && handle->handle == HandleKind::Pointer ? handle : nullptr;
}

// what a type holds one level in, which mut can make writable: a fixed or heap array's elements, or a pointer's value, or null for a type that holds nothing
inline SemaType* elementOf(SemaType* type) {
    if (ArraySemaType* array = asArray(type)) return array->element;
    if (HandleSemaType* handle = asHandle(type)) return handle->element;
    return nullptr;
}

// checks whether a value of a type owns memory, which has to be freed exactly once, so it moves instead of copying: a handle, or a fixed array or a tuple of anything that owns
inline bool owns(SemaType* type) {
    // a type with a drop has one owner, so the drop runs once
    for (NamedSemaType* named = asNamed(type); named; named = asNamed(named->base)) {
        if (named->hasDrop) return true;
    }
    if (asHandle(type)) return true;
    if (ParamSemaType* param = asParam(type)) return !param->isNumber;
    // what's defined over a type parameter owns what it does
    if (type != nullptr && structural(type) != type && asParam(structural(type))) return owns(structural(type));
    if (ArraySemaType* array = asArray(type)) return owns(array->element);
    if (TupleSemaType* tuple = asTuple(type)) return std::any_of(tuple->elements.begin(), tuple->elements.end(), [](SemaType* element) { return owns(element); });
    if (SumSemaType* sum = asSum(type)) {
        for (auto& v : sum->variants) {
            if (std::any_of(v.elements.begin(), v.elements.end(), [](SemaType* element) { return owns(element); })) return true;
        }
    }
    return false;
}

// a view of a place, which is how a function's signature says an input or its output is one, so it's passed as the place's address, where everywhere else a view has the type of what it views, since it reads and writes as that
class ViewSemaType : public SemaType {
public:
    SemaType* viewed;
    ViewSemaType(SemaType* v) : SemaType(SemaTypeKind::View), viewed(v) {}
    std::string toString() const override {
        return "peek " + viewed->toString();
    }
};

// the view type a sema type is, or null if it isn't one, and the type of what a signature's input or output holds, looking through a view
inline ViewSemaType* asView(SemaType* type) {
    return type != nullptr && type->kind == SemaTypeKind::View ? static_cast<ViewSemaType*>(type) : nullptr;
}
inline SemaType* unview(SemaType* type) {
    return asView(type) ? asView(type)->viewed : type;
}

// an address names a place without reaching it, so it can only say whether two places are the same one
class AddressSemaType : public SemaType {
public:
    SemaType* named;
    AddressSemaType(SemaType* n) : SemaType(SemaTypeKind::Address), named(n) {}
    std::string toString() const override {
        return "addr[" + named->toString() + "]";
    }
};

// the address type a sema type is, or null if it isn't one
inline AddressSemaType* asAddress(SemaType* type) {
    return type != nullptr && type->kind == SemaTypeKind::Address ? static_cast<AddressSemaType*>(type) : nullptr;
}

// a range is a sequence worked out from its ends and its stride rather than stored, so it owns nothing and copies like an integer, and like an array on the heap, its length is decided at run time, where its elements are integers, characters, floats, or fools
class RangeSemaType : public SemaType {
public:
    SemaType* element;
    RangeSemaType(SemaType* e) : SemaType(SemaTypeKind::Range), element(e) {}
    std::string toString() const override {
        return "range[" + element->toString() + "]";
    }
};

// the range type a sema type is, or null if it isn't one
inline RangeSemaType* asRange(SemaType* type) {
    return type != nullptr && type->kind == SemaTypeKind::Range ? static_cast<RangeSemaType*>(type) : nullptr;
}

// whether a value holds addresses, an address or an array or a pointer holding them, which keeps the places they name where they are while it's used
inline bool holdsAddress(SemaType* type, std::vector<SemaType*>& seen) {
    // a defined type that holds itself, through a handle, adds nothing the second time it's reached
    if (asNamed(type)) {
        if (std::find(seen.begin(), seen.end(), type) != seen.end()) return false;
        seen.push_back(type);
    }
    if (asAddress(type)) return true;
    if (ArraySemaType* array = asArray(type)) return holdsAddress(array->element, seen);
    if (HandleSemaType* handle = asHandle(type)) return holdsAddress(handle->element, seen);
    if (TupleSemaType* tuple = asTuple(type)) return std::any_of(tuple->elements.begin(), tuple->elements.end(), [&](SemaType* element) { return holdsAddress(element, seen); });
    if (SumSemaType* sum = asSum(type)) {
        for (auto& v : sum->variants) {
            if (std::any_of(v.elements.begin(), v.elements.end(), [&](SemaType* element) { return holdsAddress(element, seen); })) return true;
        }
    }
    return false;
}
inline bool holdsAddress(SemaType* type) {
    std::vector<SemaType*> seen;
    return holdsAddress(type, seen);
}

// a function type is its parameters' types and the type it yields
class FunctionSemaType : public SemaType {
public:
    std::vector<SemaType*> params;
    SemaType* returns;
    FunctionSemaType(std::vector<SemaType*> p, SemaType* r) : SemaType(SemaTypeKind::Function), params(p), returns(r) {}
    std::string toString() const override {
        std::string out = "(";
        for (auto it = params.begin(); it != params.end(); it++) {
            out += (*it)->toString();
            if (it + 1 != params.end()) out += ", ";
        }
        out += ") : " + returns->toString();
        return out;
    }
};

// the error type poisons silently: anything built from it is also an error, and nothing reports twice
class ErrorSemaType : public SemaType {
public:
    ErrorSemaType() : SemaType(SemaTypeKind::Error) {}
    std::string toString() const override {
        return "error";
    }
};
