#pragma once

#include <algorithm>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>
#include "printers.hpp"
#include "sema.hpp"

// how much debug info a build carries: none, the source line each instruction came from, or everything a debugger shows, which adds functions' types, variables, and scopes
enum class DebugLevel { None, Lines, Full };

// what debug info needs to know about a build: how much to write, the source file it describes, whether it's optimized, and its format, CodeView for Windows' debuggers or DWARF everywhere else, where only ELF carries the embedded gdb printers
struct DebugOptions {
    DebugLevel level = DebugLevel::None;
    std::string path;
    bool isOptimized = false;
    bool isCodeView = false;
    bool isELF = false;
};

// writes a module's debug info as codegen emits it: a subprogram for every function, a location for every instruction, and, with everything, a type for every value, a variable for every binding and input, and a lexical block for every scope
class DebugInfo {
    llvm::Module& module;
    llvm::DIBuilder builder;
    DebugOptions options;
    llvm::DIFile* file;
    llvm::DICompileUnit* unit;
    // the offset every line starts at, so a span's line and column come from a binary search instead of a count from the top, and each of the program's files, with the number of its first line among them all
    const SourceManager& manager;
    std::vector<size_t> lineStarts;
    std::vector<llvm::DIFile*> files;
    std::vector<size_t> firstLines;
    // sema interns its types, so each one's debug type is made once and looked up by pointer after that
    std::unordered_map<SemaType*, llvm::DIType*> types;
    // the scope new locations and variables belong to: the function being emitted, then each scope inside it, innermost last
    std::vector<llvm::DIScope*> scopes;

    // the line and column of an offset, both counted from 1, where a column counts bytes
    std::pair<unsigned, unsigned> lineCol(size_t offset) const {
        size_t line = std::upper_bound(lineStarts.begin(), lineStarts.end(), offset) - lineStarts.begin() - 1;
        return {static_cast<unsigned>(line - firstLines[manager.fileAt(offset)] + 1), static_cast<unsigned>(offset - lineStarts[line] + 1)};
    }

    // the file an offset is in
    llvm::DIFile* fileOf(size_t offset) const {
        return files[manager.fileAt(offset)];
    }

    // what a debug type is underneath its typedefs and qualifiers, which carry no size of their own
    llvm::DIType* underlying(llvm::DIType* type) {
        while (auto* derived = llvm::dyn_cast_or_null<llvm::DIDerivedType>(type)) {
            auto tag = derived->getTag();
            if (tag != llvm::dwarf::DW_TAG_typedef && tag != llvm::dwarf::DW_TAG_const_type) break;
            type = derived->getBaseType();
        }
        return type;
    }

    // how many bits a debug type takes, looking through typedefs, which a defined type is
    uint64_t bitsOf(llvm::DIType* type) {
        return underlying(type)->getSizeInBits();
    }

    // how a debug type is aligned in bits: what it says, or for an array, its elements', and otherwise its size, the way x86-64 aligns a scalar
    uint64_t alignOf(llvm::DIType* type) {
        type = underlying(type);
        if (type->getAlignInBits()) return type->getAlignInBits();
        auto* composite = llvm::dyn_cast<llvm::DICompositeType>(type);
        if (composite && composite->getTag() == llvm::dwarf::DW_TAG_array_type) return alignOf(composite->getBaseType());
        return std::max<uint64_t>(8, type->getSizeInBits());
    }

    // a structure of values, each at the next offset its alignment allows, named by its names, or by its positions when it has none
    llvm::DICompositeType* structOf(const std::string& name, const std::vector<SemaType*>& elements, const std::vector<std::string>& names) {
        std::vector<llvm::Metadata*> members;
        uint64_t offset = 0;
        uint64_t widest = 8;
        for (size_t i = 0; i < elements.size(); i++) {
            llvm::DIType* element = typeOf(elements[i]);
            uint64_t align = alignOf(element);
            widest = std::max(widest, align);
            offset = (offset + align - 1) / align * align;
            std::string member = names.empty() ? std::to_string(i) : names[i];
            members.push_back(builder.createMemberType(file, member, file, 0, bitsOf(element), static_cast<uint32_t>(align), offset, llvm::DINode::FlagZero, element));
            offset += bitsOf(element);
        }
        uint64_t size = (offset + widest - 1) / widest * widest;
        return builder.createStructType(file, name, file, 0, size, static_cast<uint32_t>(widest), llvm::DINode::FlagZero, nullptr, builder.getOrCreateArray(members));
    }

    // a sum's debug type, laid out the way codegen lays it out: an enum is an enumeration of its variants' names, a Maybe[ptr[T]] the pointer, and any other sum a structure of its tag, an enumeration, and a union of each variant's payload, named by the variant, which the embedded printers show as the variant it holds
    llvm::DIType* sumOf(const SumSemaType& sum, const std::string& name) {
        if (sum.isMaybe() && sum.variants[SumSemaType::noneIndex].elements.empty() && asPointer(sum.some)) {
            return builder.createTypedef(builder.createPointerType(typeOf(asPointer(sum.some)->element), 64), name, file, 0, nullptr);
        }
        uint64_t tagBits = sum.variants.size() <= 256 ? 8 : sum.variants.size() <= 65536 ? 16 : 32;
        std::vector<llvm::Metadata*> enumerators;
        for (size_t i = 0; i < sum.variants.size(); i++) enumerators.push_back(builder.createEnumerator(sum.variants[i].name, static_cast<uint64_t>(i), true));
        llvm::DIType* number = builder.createBasicType("i" + std::to_string(tagBits) + "u", tagBits, llvm::dwarf::DW_ATE_unsigned);
        bool isEnum = std::all_of(sum.variants.begin(), sum.variants.end(), [](const SumVariant& v) { return v.elements.empty(); });
        auto* tag = builder.createEnumerationType(file, isEnum ? name : "tag", file, 0, tagBits, static_cast<uint32_t>(tagBits), builder.getOrCreateArray(enumerators), number);
        if (isEnum) return tag;
        // the payload is as big as the biggest variant's, aligned for the most aligned one, right after the tag
        std::vector<llvm::DICompositeType*> payloads;
        uint64_t size = 0;
        uint64_t align = 8;
        for (auto& variant : sum.variants) {
            payloads.push_back(structOf(variant.name, variant.elements, variant.names));
            size = std::max<uint64_t>(size, payloads.back()->getSizeInBits());
            align = std::max<uint64_t>(align, variant.elements.empty() ? 8 : payloads.back()->getAlignInBits());
        }
        size = (size + align - 1) / align * align;
        std::vector<llvm::Metadata*> cases;
        for (size_t i = 0; i < payloads.size(); i++) cases.push_back(builder.createMemberType(file, sum.variants[i].name, file, 0, payloads[i]->getSizeInBits(), static_cast<uint32_t>(align), 0, llvm::DINode::FlagZero, payloads[i]));
        auto* payload = builder.createUnionType(file, "payload", file, 0, size, static_cast<uint32_t>(align), llvm::DINode::FlagZero, builder.getOrCreateArray(cases));
        uint64_t offset = (tagBits + align - 1) / align * align;
        auto members = builder.getOrCreateArray({
            builder.createMemberType(file, "tag", file, 0, tagBits, static_cast<uint32_t>(tagBits), 0, llvm::DINode::FlagZero, tag),
            builder.createMemberType(file, "payload", file, 0, size, static_cast<uint32_t>(align), offset, llvm::DINode::FlagZero, payload),
        });
        return builder.createStructType(file, name, file, 0, offset + size, static_cast<uint32_t>(align), llvm::DINode::FlagZero, nullptr, members);
    }

    // a value's debug type: integers by their sign, fixed arrays as their elements, a tuple as its elements, a range as its fields, handles as pointers, an array on the heap as its address and length, bool and characters as themselves, a fool as fixed-point with a scale of 1/255, so gdb prints 179 as 0.702, the floats a debugger decodes as floats, and FP8, bfloat16, and f128, which gdb would decode wrong, as their raw bits, which the embedded printers decode, where void and never have none
    llvm::DIType* typeOf(SemaType* type) {
        auto found = types.find(type);
        if (found != types.end()) return found->second;
        std::string name = type->toString();
        // a defined type is a typedef of what it's made of, declared first, so a type that holds itself, through a handle, can name itself inside
        if (NamedSemaType* named = asNamed(type)) {
            auto* declared = builder.createReplaceableCompositeType(llvm::dwarf::DW_TAG_structure_type, name, nullptr, file, 0);
            types[type] = declared;
            llvm::DIType* made = builder.createTypedef(typeOf(structural(named)), name, file, 0, nullptr);
            made = builder.replaceTemporary(llvm::TempDIType(declared), made);
            return types[type] = made;
        }
        llvm::DIType* made = nullptr;
        if (auto integer = asInt(type)) {
            made = builder.createBasicType(name, integer->bits, integer->isSigned ? llvm::dwarf::DW_ATE_signed : llvm::dwarf::DW_ATE_unsigned);
        } else if (auto floating = asFloat(type)) {
            bool isDecoded = floating->format == FloatFormat::Half || floating->format == FloatFormat::Single || floating->format == FloatFormat::Double;
            unsigned bits = floating->format == FloatFormat::E4M3 || floating->format == FloatFormat::E5M2 ? 8
                : floating->format == FloatFormat::Half || floating->format == FloatFormat::BFloat ? 16
                : floating->format == FloatFormat::Single ? 32
                : floating->format == FloatFormat::Double ? 64 : 128;
            made = builder.createBasicType(name, bits, isDecoded ? llvm::dwarf::DW_ATE_float : llvm::dwarf::DW_ATE_unsigned);
        } else if (auto array = asArray(type)) {
            // a fixed array is its elements one after another, counted from 0
            llvm::DIType* element = typeOf(array->element);
            auto subscripts = builder.getOrCreateArray({builder.getOrCreateSubrange(0, static_cast<int64_t>(array->size))});
            made = builder.createArrayType(array->size * bitsOf(element), 0, element, subscripts);
        } else if (auto tuple = asTuple(type)) {
            // a tuple is a structure of its elements, which the embedded printers show the way it's written
            made = structOf(name, tuple->elements, tuple->names);
        } else if (auto sum = asSum(type)) {
            made = sumOf(*sum, name);
        } else if (auto view = asView(type)) {
            // a view in a signature is the address of what it views
            made = builder.createReferenceType(llvm::dwarf::DW_TAG_reference_type, typeOf(view->viewed), 64);
        } else if (auto address = asAddress(type)) {
            // an address is a number, named the way the source names it, which the embedded printers show in hex
            llvm::DIType* number = builder.createBasicType(name, 64, llvm::dwarf::DW_ATE_unsigned);
            if (!asHeapArray(address->named)) {
                made = number;
            } else {
                // an array on the heap's address is paired with how many elements there are
                llvm::DIType* length = builder.createBasicType("i64u", 64, llvm::dwarf::DW_ATE_unsigned);
                auto members = builder.getOrCreateArray({
                    builder.createMemberType(file, "address", file, 0, 64, 64, 0, llvm::DINode::FlagZero, number),
                    builder.createMemberType(file, "len", file, 0, 64, 64, 64, llvm::DINode::FlagZero, length),
                });
                made = builder.createStructType(file, name, file, 0, 128, 64, llvm::DINode::FlagZero, nullptr, members);
            }
        } else if (auto handle = asHandle(type)) {
            // a pointer is a pointer to its value, named the way the source names it, and an array on the heap is a structure of its elements' address and how many there are, which the embedded printers show as its elements
            llvm::DIType* element = typeOf(handle->element);
            llvm::DIType* pointer = builder.createPointerType(element, 64, 0, std::nullopt, handle->handle == HandleKind::Pointer ? name : "");
            if (handle->handle == HandleKind::Pointer) {
                made = pointer;
            } else {
                llvm::DIType* length = builder.createBasicType("i64u", 64, llvm::dwarf::DW_ATE_unsigned);
                auto members = builder.getOrCreateArray({
                    builder.createMemberType(file, "data", file, 0, 64, 64, 0, llvm::DINode::FlagZero, pointer),
                    builder.createMemberType(file, "len", file, 0, 64, 64, 64, llvm::DINode::FlagZero, length),
                });
                made = builder.createStructType(file, name, file, 0, 128, 64, llvm::DINode::FlagZero, nullptr, members);
            }
        } else if (auto range = asRange(type)) {
            // a range is its first element, its stride, its end, its last index, and its flags, each as wide as its elements but the flags, which the embedded printers show the way the range is written
            llvm::DIType* element = typeOf(range->element);
            uint64_t bits = bitsOf(element);
            llvm::DIType* count = builder.createBasicType("i" + std::to_string(bits) + "u", bits, llvm::dwarf::DW_ATE_unsigned);
            llvm::DIType* stride = asFloat(range->element) ? element : count;
            llvm::DIType* flags = builder.createBasicType("i8u", 8, llvm::dwarf::DW_ATE_unsigned);
            std::pair<const char*, llvm::DIType*> fields[] = {{"first", element}, {"stride", stride}, {"end", element}, {"last", count}, {"flags", flags}};
            std::vector<llvm::Metadata*> members;
            for (size_t i = 0; i < 5; i++) {
                members.push_back(builder.createMemberType(file, fields[i].first, file, 0, bitsOf(fields[i].second), bits, i * bits, llvm::DINode::FlagZero, fields[i].second));
            }
            // every field but the flags is as wide as an element, which sets the alignment, so the size rounds up to a multiple of it
            uint64_t size = (4 * bits + 8 + bits - 1) / bits * bits;
            made = builder.createStructType(file, name, file, 0, size, bits, llvm::DINode::FlagZero, nullptr, builder.getOrCreateArray(members));
        } else if (type->kind == SemaTypeKind::Primitive) {
            switch (static_cast<PrimitiveSemaType*>(type)->primitive) {
                case PrimitiveKind::Bool:
                    made = builder.createBasicType(name, 8, llvm::dwarf::DW_ATE_boolean);
                    break;
                case PrimitiveKind::Ascii:
                    made = builder.createBasicType(name, 8, llvm::dwarf::DW_ATE_unsigned_char);
                    break;
                case PrimitiveKind::Rune:
                    made = builder.createBasicType(name, 32, llvm::dwarf::DW_ATE_UTF);
                    break;
                // CodeView has no fixed-point types, so there a fool is its byte
                // a tool is its byte, which the embedded printers show as false, indet, or true
                case PrimitiveKind::Tool:
                    made = builder.createBasicType(name, 8, llvm::dwarf::DW_ATE_unsigned);
                    break;
                case PrimitiveKind::Fool:
                    if (options.isCodeView) {
                        made = builder.createBasicType(name, 8, llvm::dwarf::DW_ATE_unsigned);
                    } else {
                        made = builder.createRationalFixedPointType(name, 8, 0, llvm::dwarf::DW_ATE_unsigned_fixed, llvm::DINode::FlagZero, llvm::APInt(32, 1), llvm::APInt(32, 255));
                    }
                    break;
                case PrimitiveKind::Void:
                case PrimitiveKind::Never:
                    break;
            }
        }
        return types[type] = made;
    }

    // a symbol's debug type, const unless it's mut, the way the language treats it
    llvm::DIType* typeOf(const Symbol& symbol) {
        llvm::DIType* type = typeOf(symbol.type);
        // a view's slot holds the address of what it views, which gdb follows as a reference, so it prints what the view views
        if (symbol.isView) return builder.createReferenceType(llvm::dwarf::DW_TAG_reference_type, type, 64);
        return symbol.isMutable() ? type : builder.createQualifiedType(llvm::dwarf::DW_TAG_const_type, type);
    }

    // a function's debug type, its result then its inputs, where a null result is void, and only everything has types, so a line table's functions all share the empty one
    llvm::DISubroutineType* typeOf(SemaType* returns, const std::vector<SemaType*>& params) {
        std::vector<llvm::Metadata*> elements;
        if (options.level == DebugLevel::Full) {
            elements.push_back(returns ? typeOf(returns) : nullptr);
            for (SemaType* param : params) elements.push_back(typeOf(param));
        }
        return builder.createSubroutineType(builder.getOrCreateTypeArray(elements));
    }

    // puts the gdb printers' source in the binary's .debug_gdb_scripts section, as an inline Python script, which gdb runs when it loads the binary from a path its auto-load safe-path allows, and llvm.used keeps the section from being dropped
    void embedPrinters() {
        std::string entry = "\x04" + std::string("cherimoya-printers\n") + gdbPrinters + '\0';
        auto* contents = llvm::ConstantDataArray::getString(module.getContext(), entry, false);
        auto* section = new llvm::GlobalVariable(module, contents->getType(), true, llvm::GlobalValue::InternalLinkage, contents, "cheri.gdb.printers");
        section->setSection(".debug_gdb_scripts");
        section->setAlignment(llvm::Align(1));
        llvm::appendToUsed(module, {section});
    }
public:
    DebugInfo(llvm::Module& m, const SourceManager& source, DebugOptions o) : module(m), builder(m), options(std::move(o)), manager(source) {
        std::string_view text = manager.text();
        lineStarts.push_back(0);
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '\n') lineStarts.push_back(i + 1);
        }
        // the file is named as it was given, in the directory the build ran in, so a debugger finds the source either way
        for (auto& each : manager.allFiles()) {
            files.push_back(builder.createFile(files.empty() ? options.path : each.path, std::filesystem::current_path().string()));
            firstLines.push_back(std::lower_bound(lineStarts.begin(), lineStarts.end(), each.start) - lineStarts.begin());
        }
        file = files[0];
        // C is the language whose expressions gdb parses best, and cherimoya's simple ones read the same, and both levels are LLVM's full debug info, since its line tables alone leave out functions, which a C program's symbols name anyway but cherimoya's don't, so a line table here still names every function, and leaves out only types, variables, and scopes
        unit = builder.createCompileUnit(llvm::dwarf::DW_LANG_C11, file, "cheri", options.isOptimized, "", 0, "", llvm::DICompileUnit::FullDebug);
        module.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
        if (options.isCodeView) {
            module.addModuleFlag(llvm::Module::Warning, "CodeView", 1);
        } else {
            module.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
        }
    }

    // a span's start as a location in the current scope
    llvm::DILocation* location(Span span) {
        auto [line, col] = lineCol(span.start);
        return llvm::DILocation::get(module.getContext(), line, col, scopes.back());
    }

    // starts a function's debug info: its subprogram, named as the source names it, outer.inner for a nested function, with the symbol as its linkage name, where an artificial one, like the function that runs the top level, is one nobody wrote
    void beginFunction(llvm::Function* f, const std::string& name, SemaType* returns, const std::vector<SemaType*>& params, Span span, bool isArtificial) {
        unsigned line = lineCol(span.start).first;
        auto flags = isArtificial ? llvm::DINode::FlagArtificial : llvm::DINode::FlagPrototyped;
        auto spFlags = llvm::DISubprogram::SPFlagDefinition | (options.isOptimized ? llvm::DISubprogram::SPFlagOptimized : llvm::DISubprogram::SPFlagZero);
        auto* subprogram = builder.createFunction(fileOf(span.start), name, "", fileOf(span.start), line, typeOf(returns, params), line, flags, spFlags);
        f->setSubprogram(subprogram);
        scopes = {subprogram};
    }

    // finishes a function's debug info, so nothing after it lands in its scope
    void endFunction() {
        builder.finalizeSubprogram(llvm::cast<llvm::DISubprogram>(scopes.front()));
        scopes.clear();
    }

    // opens a lexical block for a scope, which only everything has, so a debugger shows each scope's variables only inside it
    void enterScope(Span span) {
        if (options.level != DebugLevel::Full) return;
        auto [line, col] = lineCol(span.start);
        scopes.push_back(builder.createLexicalBlock(scopes.back(), fileOf(span.start), line, col));
    }
    void leaveScope() {
        if (options.level == DebugLevel::Full) scopes.pop_back();
    }

    // describes a binding's or an input's stack slot, where input is the input's number from 1, or 0 for a binding, which goes in the current scope while an input goes in its function's
    void declareVariable(llvm::AllocaInst* slot, const Symbol& symbol, unsigned input, llvm::BasicBlock* block) {
        if (options.level != DebugLevel::Full) return;
        unsigned line = lineCol(symbol.span.start).first;
        llvm::DILocalVariable* variable = input
            ? builder.createParameterVariable(scopes.front(), symbol.name, input, fileOf(symbol.span.start), line, typeOf(symbol), true)
            : builder.createAutoVariable(scopes.back(), symbol.name, fileOf(symbol.span.start), line, typeOf(symbol), true);
        builder.insertDeclare(slot, variable, builder.createExpression(), location(symbol.span), block);
    }

    // describes a top-level binding's global, named as the source names it, with the symbol as its linkage name
    void declareGlobal(llvm::GlobalVariable* global, const Symbol& symbol) {
        if (options.level != DebugLevel::Full) return;
        unsigned line = lineCol(symbol.span.start).first;
        global->addDebugInfo(builder.createGlobalVariableExpression(unit, symbol.name, "", fileOf(symbol.span.start), line, typeOf(symbol), true));
    }

    // resolves everything the builder left open, once every function is emitted, and embeds the printers where gdb can find them
    void finish() {
        if (options.level == DebugLevel::Full && options.isELF) embedPrinters();
        builder.finalize();
    }
};
