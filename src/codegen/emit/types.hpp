#pragma once

#include "core.hpp"

// the APFloat semantics of a float encoding, which its LLVM type and every one of its constants are built from, where FP8 has no LLVM type, but its constants are still built in its semantics
inline const llvm::fltSemantics& Codegen::semantics(FloatFormat format) {
    switch (format) {
        case FloatFormat::E4M3: return llvm::APFloat::Float8E4M3FN();
        case FloatFormat::E5M2: return llvm::APFloat::Float8E5M2();
        case FloatFormat::Half: return llvm::APFloat::IEEEhalf();
        case FloatFormat::BFloat: return llvm::APFloat::BFloat();
        case FloatFormat::Single: return llvm::APFloat::IEEEsingle();
        case FloatFormat::Double: return llvm::APFloat::IEEEdouble();
        case FloatFormat::Quad: return llvm::APFloat::IEEEquad();
    }
    llvm_unreachable("unknown float format");
}

// checks whether a float type is one of the FP8 encodings, which no hardware computes in, so they're stored as bytes and computed in f32
inline bool Codegen::isFp8(const FloatSemaType& type) {
    return type.format == FloatFormat::E4M3 || type.format == FloatFormat::E5M2;
}

// turns a sema type into an LLVM type: an integer is as wide as its type, bool is i1, fool, tool, and ascii are bytes, rune is 32 bits, a float is LLVM's type for its encoding, FP8 is a byte, an array on the heap is its elements' address and how many there are, a pointer is an address, and void and never are void
inline llvm::Type* Codegen::lower(SemaType* type) {
    auto found = lowered.find(type);
    if (found != lowered.end()) return found->second;
    switch (type->kind) {
        case SemaTypeKind::Primitive:
            switch (static_cast<PrimitiveSemaType*>(type)->primitive) {
                case PrimitiveKind::Bool:
                    return lowered[type] = irbuilder.getInt1Ty();
                case PrimitiveKind::Fool:
                case PrimitiveKind::Tool:
                case PrimitiveKind::Ascii:
                    return lowered[type] = irbuilder.getInt8Ty();
                case PrimitiveKind::Rune:
                    return lowered[type] = irbuilder.getInt32Ty();
                case PrimitiveKind::Void:
                case PrimitiveKind::Never:
                    return lowered[type] = irbuilder.getVoidTy();
            }
            llvm_unreachable("unknown primitive");
        case SemaTypeKind::Int:
            return lowered[type] = irbuilder.getIntNTy(asInt(type)->bits);
        case SemaTypeKind::Float:
            if (isFp8(*asFloat(type))) return lowered[type] = irbuilder.getInt8Ty();
            return lowered[type] = llvm::Type::getFloatingPointTy(context, semantics(asFloat(type)->format));
        case SemaTypeKind::Array: {
            auto& array = static_cast<ArraySemaType&>(*type);
            return lowered[type] = llvm::ArrayType::get(lower(array.element), array.size);
        }
        // a tuple is a struct of its elements, in order, where a record whose fields share a type is an array of them, laid out like the tuple of its types, which is one
        case SemaTypeKind::Tuple: {
            auto& parts = asTuple(type)->elements;
            bool isUniform = !parts.empty() && std::all_of(parts.begin(), parts.end(), [&](SemaType* part) { return part == parts[0]; });
            if (isUniform) return lowered[type] = llvm::ArrayType::get(lower(parts[0]), parts.size());
            std::vector<llvm::Type*> elements;
            for (SemaType* element : parts) elements.push_back(lower(element));
            return lowered[type] = llvm::StructType::get(context, elements);
        }
        // a view in a signature is the address of what it views
        case SemaTypeKind::View:
            return lowered[type] = irbuilder.getPtrTy();
        case SemaTypeKind::Handle:
            if (asPointer(type)) return lowered[type] = irbuilder.getPtrTy();
            return lowered[type] = llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()});
        // an address is the place's, paired with how many elements there are when it names an array on the heap
        case SemaTypeKind::Address:
            if (asHeapArray(asAddress(type)->named)) return lowered[type] = llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()});
            return lowered[type] = irbuilder.getPtrTy();
        // a range is its first element, its stride, its end, which only an interval of floats reads, the index of its last element, and a byte of flags, where an integer, a character, or a fool has a stride of the unsigned type as wide as it is, and a float a stride of its own type
        case SemaTypeKind::Range: {
            llvm::Type* element = lower(asRange(type)->element);
            llvm::Type* index = irbuilder.getIntNTy(element->getPrimitiveSizeInBits());
            llvm::Type* stride = asFloat(asRange(type)->element) ? element : index;
            return lowered[type] = llvm::StructType::get(context, {element, stride, element, index, irbuilder.getInt8Ty()});
        }
        case SemaTypeKind::Function: {
            auto& function = static_cast<FunctionSemaType&>(*type);
            std::vector<llvm::Type*> params;
            for (SemaType* param : function.params) params.push_back(lower(param));
            return lowered[type] = llvm::FunctionType::get(lower(function.returns), params, false);
        }
        // a sum is its tag, which variant it holds, then room for its largest payload, aligned for its most aligned one, where an enum is its tag alone, and a Maybe[ptr[T]] is the pointer, null for None
        case SemaTypeKind::Sum: {
            auto& sum = static_cast<SumSemaType&>(*type);
            if (isNullable(sum)) return lowered[type] = irbuilder.getPtrTy();
            llvm::Type* tag = tagType(sum);
            if (sum.isEnum()) return lowered[type] = tag;
            const llvm::DataLayout& layout = module->getDataLayout();
            uint64_t size = 0;
            uint64_t align = 1;
            for (size_t i = 0; i < sum.variants.size(); i++) {
                llvm::StructType* payload = payloadType(sum, i);
                size = std::max<uint64_t>(size, layout.getTypeAllocSize(payload));
                align = std::max<uint64_t>(align, layout.getABITypeAlign(payload).value());
            }
            llvm::Type* unit = irbuilder.getIntNTy(static_cast<unsigned>(align * 8));
            return lowered[type] = llvm::StructType::get(context, {tag, llvm::ArrayType::get(unit, (size + align - 1) / align)});
        }
        // a named type is laid out like what it's made of
        case SemaTypeKind::Named:
            return lowered[type] = lower(structural(type));
        case SemaTypeKind::Param:
            llvm_unreachable("a generic is never emitted, only its copies");
        case SemaTypeKind::Error:
            llvm_unreachable("error type reached codegen");
    }
    llvm_unreachable("unknown type");
}

// whether a sum is a Maybe[ptr[T]], which is the pointer, with None as null, since a pointer is never null otherwise
inline bool Codegen::isNullable(const SumSemaType& sum) {
    return sum.isMaybe() && sum.variants[SumSemaType::noneIndex].elements.empty() && asPointer(sum.some);
}

// the integer a sum's tag is, wide enough to number its variants
inline llvm::IntegerType* Codegen::tagType(const SumSemaType& sum) {
    if (sum.variants.size() <= 256) return irbuilder.getInt8Ty();
    return sum.variants.size() <= 65536 ? irbuilder.getInt16Ty() : irbuilder.getInt32Ty();
}

// a variant's payload as a struct of its values, in order, which an empty payload has none of
inline llvm::StructType* Codegen::payloadType(const SumSemaType& sum, size_t variant) {
    std::vector<llvm::Type*> elements;
    for (SemaType* element : sum.variants[variant].elements) elements.push_back(lower(element));
    return llvm::StructType::get(context, elements);
}

// how many bytes a value of an LLVM type takes in an array of them, which the data layout only decides once the module is built for a machine, so it's the address of the second one past null
inline llvm::Value* Codegen::sizeOf(llvm::Type* type) {
    llvm::Value* past = irbuilder.CreateGEP(type, llvm::ConstantPointerNull::get(irbuilder.getPtrTy()), irbuilder.getInt64(1));
    return irbuilder.CreatePtrToInt(past, irbuilder.getInt64Ty());
}

// the type a value has once it's flowed where it goes, which is the Maybe it's wrapped in, if it is
inline SemaType* Codegen::flowedType(const Expr& e) {
    if (auto wraps = sema.wrapsOf(&e)) return wraps->back();
    if (SemaType* wide = sema.widenedTo(&e)) return wide;
    return e.type;
}
