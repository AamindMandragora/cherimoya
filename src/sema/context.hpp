#pragma once

#include <limits>
#include <map>
#include <memory>
#include <unordered_map>
#include "type.hpp"

// the type context owns every sema type, and everything else refers to them by raw pointer
class TypeContext {
    std::vector<std::unique_ptr<SemaType>> types;
    std::map<std::vector<SemaType*>, FunctionSemaType*> functionTypes;
    std::map<std::pair<SemaType*, uint64_t>, ArraySemaType*> arrayTypes;
    std::map<std::pair<SemaType*, ParamSemaType*>, ArraySemaType*> sizedArrayTypes;
    std::map<std::pair<HandleKind, SemaType*>, HandleSemaType*> handleTypes;
    std::map<SemaType*, ViewSemaType*> viewTypes;
    std::map<SemaType*, AddressSemaType*> addressTypes;
    std::map<SemaType*, RangeSemaType*> rangeTypes;
    std::map<std::vector<SemaType*>, TupleSemaType*> tupleTypes;
    std::map<std::pair<std::vector<SemaType*>, std::vector<std::string>>, TupleSemaType*> recordTypes;
    std::map<std::pair<SemaType*, SemaType*>, SumSemaType*> maybeTypes;
    std::map<SemaType*, NamedSemaType*> someTypes;

    // takes ownership of a new type and returns a pointer to it that stays valid as long as the context does
    template <typename T, typename... Args>
    T* make(Args&&... args) {
        auto type = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = type.get();
        types.push_back(std::move(type));
        return raw;
    }

    // makes all twenty integer types: every width, signed or unsigned (u), and trapping or wrapping (w), so i8, i8u, i8w, and i8uw up through i128uw
    std::unordered_map<std::string, IntSemaType*> makeInts() {
        std::unordered_map<std::string, IntSemaType*> made;
        for (unsigned bits : {8u, 16u, 32u, 64u, 128u}) {
            for (bool isSigned : {true, false}) {
                for (bool isWrapping : {false, true}) {
                    std::string name = "i" + std::to_string(bits) + (isSigned ? "" : "u") + (isWrapping ? "w" : "");
                    made[name] = make<IntSemaType>(bits, isSigned, isWrapping, name);
                }
            }
        }
        return made;
    }

    // makes all fourteen float types, each encoding NaN-free and NaN-carrying (n), so f8e4m3, f8e4m3n, f8e5m2, and f8e5m2n up through f128n
    std::unordered_map<std::string, FloatSemaType*> makeFloats() {
        // each encoding's name, the alias its NaN-free type prints as, if it has one, its precision, and its largest finite value, where f128's is long double's, which shares its range but holds a hair less
        struct Row { const char* name; const char* alias; FloatFormat format; unsigned precision; long double max; };
        const Row rows[] = {
            {"f8e4m3", "f8", FloatFormat::E4M3, 4, 448.0L},
            {"f8e5m2", nullptr, FloatFormat::E5M2, 3, 57344.0L},
            {"f16", nullptr, FloatFormat::Half, 11, 65504.0L},
            {"f16e8m7", nullptr, FloatFormat::BFloat, 8, 3.38953138925153547590e38L},
            {"f32", nullptr, FloatFormat::Single, 24, 3.40282346638528859812e38L},
            {"f64", nullptr, FloatFormat::Double, 53, 1.79769313486231570815e308L},
            {"f128", nullptr, FloatFormat::Quad, 113, std::numeric_limits<long double>::max()},
        };
        std::unordered_map<std::string, FloatSemaType*> made;
        for (const Row& row : rows) {
            std::string name = row.name;
            // an alias names only the NaN-free type, so f8 is f8e4m3 and the NaN-carrying one is only ever f8e4m3n
            made[name] = make<FloatSemaType>(row.format, true, row.precision, row.max, row.alias ? row.alias : name);
            if (row.alias) made[row.alias] = made.at(name);
            made[name + "n"] = make<FloatSemaType>(row.format, false, row.precision, row.max, name + "n");
        }
        return made;
    }
public:
    // every integer type by the name it's written with, made before semaI64 reads it, since members are made in the order they're declared, where i64 is what an integer literal nothing decides is
    std::unordered_map<std::string, IntSemaType*> ints = makeInts();
    IntSemaType* semaI64 = ints.at("i64");
    PrimitiveSemaType* semaBool = make<PrimitiveSemaType>(PrimitiveKind::Bool);
    PrimitiveSemaType* semaFool = make<PrimitiveSemaType>(PrimitiveKind::Fool);
    PrimitiveSemaType* semaTool = make<PrimitiveSemaType>(PrimitiveKind::Tool);
    PrimitiveSemaType* semaAscii = make<PrimitiveSemaType>(PrimitiveKind::Ascii);
    PrimitiveSemaType* semaRune = make<PrimitiveSemaType>(PrimitiveKind::Rune);
    // every float type by the name it's written with, where f64 is what a float literal nothing decides is
    std::unordered_map<std::string, FloatSemaType*> floats = makeFloats();
    FloatSemaType* semaF64 = floats.at("f64");
    PrimitiveSemaType* semaVoid = make<PrimitiveSemaType>(PrimitiveKind::Void);
    PrimitiveSemaType* semaNever = make<PrimitiveSemaType>(PrimitiveKind::Never);
    ErrorSemaType* semaError = make<ErrorSemaType>();

    // finds the integer type written with this name, or null if it isn't one
    IntSemaType* intType(std::string_view name) const {
        auto it = ints.find(std::string(name));
        return it == ints.end() ? nullptr : it->second;
    }

    // finds the float type written with this name, or null if it isn't one
    FloatSemaType* floatType(std::string_view name) {
        auto it = floats.find(std::string(name));
        return it == floats.end() ? nullptr : it->second;
    }

    // interns a tuple type keyed by its elements' types, where elements of one type make a fixed array instead, since [i64, i64] and arr[2, i64] are one type
    SemaType* tupleType(const std::vector<SemaType*>& elements) {
        if (!elements.empty() && std::all_of(elements.begin(), elements.end(), [&](SemaType* element) { return element == elements[0]; })) return arrayType(elements[0], elements.size());
        auto it = tupleTypes.find(elements);
        if (it != tupleTypes.end()) return it->second;
        auto tuple = make<TupleSemaType>(elements, std::vector<std::string>{});
        tupleTypes.emplace(elements, tuple);
        return tuple;
    }

    // interns a record type keyed by its fields' names and types, in order, where the order is part of the type, and one field is still a record
    TupleSemaType* recordType(const std::vector<SemaType*>& elements, const std::vector<std::string>& names) {
        auto key = std::make_pair(elements, names);
        auto it = recordTypes.find(key);
        if (it != recordTypes.end()) return it->second;
        auto record = make<TupleSemaType>(elements, names);
        recordTypes.emplace(key, record);
        return record;
    }

    // a generic's type parameter, which is never interned, since two generics' Ts are different types
    ParamSemaType* paramType(std::string_view name) {
        return make<ParamSemaType>(std::string(name));
    }

    // interns Maybe[T, E], Some[T] | None[E], where None holds nothing when E is void, which is what Maybe[T] is, and Some holds nothing when T is
    SumSemaType* maybeType(SemaType* some, SemaType* none) {
        auto it = maybeTypes.find({some, none});
        if (it != maybeTypes.end()) return it->second;
        std::vector<SemaType*> reason;
        if (none != semaVoid) reason.push_back(none);
        std::vector<SemaType*> value;
        if (some != semaVoid) value.push_back(some);
        auto made = make<SumSemaType>(std::vector<SumVariant>{{"None", reason, {}, nullptr, none == semaVoid}, {"Some", value, {}, nullptr, some == semaVoid}});
        made->some = some;
        made->none = none;
        maybeTypes.emplace(std::make_pair(some, none), made);
        return made;
    }

    // interns Some[T], a T known to be there, laid out as the T it is
    NamedSemaType* someType(SemaType* value) {
        auto it = someTypes.find(value);
        if (it != someTypes.end()) return it->second;
        auto made = make<NamedSemaType>("Some[" + value->toString() + "]", NamedForm::Some, nullptr);
        made->base = value;
        someTypes.emplace(value, made);
        return made;
    }

    // makes a sum a definition names, which is never interned, since every definition is its own type
    SumSemaType* sumType(std::vector<SumVariant> variants) {
        return make<SumSemaType>(std::move(variants));
    }

    // makes the type a definition names, which is never interned, since every definition is its own type
    NamedSemaType* namedType(std::string name, NamedForm form, const TypeDecl* decl) {
        return make<NamedSemaType>(std::move(name), form, decl);
    }

    // interns a fixed array type keyed by its element type and size
    ArraySemaType* arrayType(SemaType* element, uint64_t size) {
        auto it = arrayTypes.find({element, size});
        if (it != arrayTypes.end()) return it->second;
        auto array = make<ArraySemaType>(element, size);
        arrayTypes.emplace(std::make_pair(element, size), array);
        return array;
    }

    // interns an array whose size is a generic's comptime integer parameter, arr[N, T], keyed by what it holds and the parameter
    ArraySemaType* sizedArrayType(SemaType* element, ParamSemaType* size) {
        auto it = sizedArrayTypes.find({element, size});
        if (it != sizedArrayTypes.end()) return it->second;
        auto array = make<ArraySemaType>(element, 0, size);
        sizedArrayTypes.emplace(std::make_pair(element, size), array);
        return array;
    }

    // interns a handle type keyed by its kind and what it holds
    HandleSemaType* handleType(HandleKind handle, SemaType* element) {
        auto it = handleTypes.find({handle, element});
        if (it != handleTypes.end()) return it->second;
        auto made = make<HandleSemaType>(handle, element);
        handleTypes.emplace(std::make_pair(handle, element), made);
        return made;
    }

    // interns a view type keyed by what it views
    ViewSemaType* viewType(SemaType* viewed) {
        auto it = viewTypes.find(viewed);
        if (it != viewTypes.end()) return it->second;
        auto made = make<ViewSemaType>(viewed);
        viewTypes.emplace(viewed, made);
        return made;
    }

    // interns an address type keyed by what it names
    AddressSemaType* addressType(SemaType* named) {
        auto it = addressTypes.find(named);
        if (it != addressTypes.end()) return it->second;
        auto made = make<AddressSemaType>(named);
        addressTypes.emplace(named, made);
        return made;
    }

    // interns a range type keyed by its elements' type
    RangeSemaType* rangeType(SemaType* element) {
        auto it = rangeTypes.find(element);
        if (it != rangeTypes.end()) return it->second;
        auto made = make<RangeSemaType>(element);
        rangeTypes.emplace(element, made);
        return made;
    }

    // interns a function type keyed by its parameter types followed by its return type
    FunctionSemaType* functionType(std::vector<SemaType*> signature) {
        auto it = functionTypes.find(signature);
        if (it != functionTypes.end()) return it->second;
        auto fn = make<FunctionSemaType>(std::vector<SemaType*>(signature.begin(), signature.end() - 1), signature.back());
        functionTypes.emplace(std::move(signature), fn);
        return fn;
    }
};
