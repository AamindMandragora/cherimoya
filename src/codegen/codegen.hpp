#pragma once

#include <cmath>
#include "debug.hpp"
#include "expr.hpp"
#include "sema.hpp"
#include "type.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/ADT/APFloat.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/Error.h>

// codegen lowers a checked program to an LLVM module, reading the types and symbols sema wrote into the AST
class Codegen {
    // the context owns every LLVM type and constant, so it's declared first and outlives the module and builder that point into it
    llvm::LLVMContext context;
    std::unique_ptr<llvm::Module> module;
    llvm::IRBuilder<> irbuilder;
    // what every symbol the module defines starts with, cheri. and the module's name, so start in prog.moya is cheri.prog.start, which nothing the runtime or LLVM defines can collide with
    std::string symbolPrefix;
    // the source, so a runtime trap can say which line it came from
    SourceManager& manager;
    // the debug info being written alongside the code, or null for a build without it
    std::unique_ptr<DebugInfo> debug;
    // what sema worked out about ownership: which bindings each way out of a scope frees, which values are temporaries, and which assignments free what they replace
    const Sema& sema;

    // while one lives, every instruction codegen emits points at a span, for the debugger, and the location before it comes back once it goes, so an operator's own instructions point at the operator once its operands are done
    class Located {
        llvm::IRBuilder<>& builder;
        llvm::DebugLoc saved;
    public:
        Located(llvm::IRBuilder<>& b, DebugInfo* debug, Span span) : builder(b), saved(b.getCurrentDebugLocation()) {
            if (debug) builder.SetCurrentDebugLocation(debug->location(span));
        }
        ~Located() { builder.SetCurrentDebugLocation(saved); }
    };

    // starts a function's debug info, where the debugger names it by its symbol without the module's prefix, so a nested function is outer.inner and a default is clamp.lo<-, and what's emitted before its first statement, like storing its inputs, has no line, so a breakpoint on the function lands after its inputs are stored, the way clang does it
    void beginFunction(llvm::Function* f, SemaType* returns, const std::vector<SemaType*>& params, Span span, bool isArtificial = false) {
        if (!debug) return;
        debug->beginFunction(f, f->getName().substr(symbolPrefix.size() + 1).str(), returns, params, span, isArtificial);
        irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    }
    void endFunction() {
        if (!debug) return;
        debug->endFunction();
        irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
    }

    // the APFloat semantics of a float encoding, which its LLVM type and every one of its constants are built from, where FP8 has no LLVM type, but its constants are still built in its semantics
    const llvm::fltSemantics& semantics(FloatFormat format) {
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
    bool isFp8(const FloatSemaType& type) {
        return type.format == FloatFormat::E4M3 || type.format == FloatFormat::E5M2;
    }

    // sema interns its types, so each one is lowered once and looked up by pointer after that
    std::unordered_map<SemaType*, llvm::Type*> lowered;

    // turns a sema type into an LLVM type: an integer is as wide as its type, bool is i1, fool, tool, and ascii are bytes, rune is 32 bits, a float is LLVM's type for its encoding, FP8 is a byte, an array on the heap is its elements' address and how many there are, a pointer is an address, and void and never are void
    llvm::Type* lower(SemaType* type) {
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
    bool isNullable(const SumSemaType& sum) {
        return sum.isMaybe() && sum.variants[1].elements.empty() && asPointer(sum.some);
    }

    // the integer a sum's tag is, wide enough to number its variants
    llvm::IntegerType* tagType(const SumSemaType& sum) {
        if (sum.variants.size() <= 256) return irbuilder.getInt8Ty();
        return sum.variants.size() <= 65536 ? irbuilder.getInt16Ty() : irbuilder.getInt32Ty();
    }

    // a variant's payload as a struct of its values, in order, which an empty payload has none of
    llvm::StructType* payloadType(const SumSemaType& sum, size_t variant) {
        std::vector<llvm::Type*> elements;
        for (SemaType* element : sum.variants[variant].elements) elements.push_back(lower(element));
        return llvm::StructType::get(context, elements);
    }

    // which variant a sum's value holds, as its tag
    llvm::Value* tagOf(SumSemaType& sum, llvm::Value* value) {
        if (isNullable(sum)) return irbuilder.CreateZExt(irbuilder.CreateIsNull(value), tagType(sum));
        if (sum.isEnum()) return value;
        return irbuilder.CreateExtractValue(value, {0});
    }

    // makes a sum's value holding a variant with its payload's values, where the bytes past a smaller payload are left as they are
    llvm::Value* makeVariant(SumSemaType& sum, size_t variant, const std::vector<llvm::Value*>& elements) {
        if (isNullable(sum)) return variant == 0 ? elements[0] : llvm::ConstantPointerNull::get(irbuilder.getPtrTy());
        llvm::Constant* tag = llvm::ConstantInt::get(tagType(sum), variant);
        if (sum.isEnum()) return tag;
        llvm::Type* layout = lower(&sum);
        llvm::AllocaInst* slot = makeAlloca(layout, "variant");
        irbuilder.CreateStore(tag, irbuilder.CreateStructGEP(layout, slot, 0));
        llvm::StructType* payload = payloadType(sum, variant);
        llvm::Value* at = irbuilder.CreateStructGEP(layout, slot, 1);
        for (size_t i = 0; i < elements.size(); i++) storeWhole(elements[i], irbuilder.CreateStructGEP(payload, at, i));
        return irbuilder.CreateLoad(layout, slot);
    }

    // stores a value with each bool in it as its whole byte, part by part, so a copy of the bytes later on reads what was stored,
    // where a bool stored as one bit leaves the rest of its byte unknown to the optimizer, which then shows it to gdb as optimized out
    void storeWhole(llvm::Value* value, llvm::Value* address) {
        llvm::Type* type = value->getType();
        if (type->isIntegerTy(1)) {
            irbuilder.CreateStore(irbuilder.CreateZExt(value, irbuilder.getInt8Ty()), address);
        } else if (auto* parts = llvm::dyn_cast<llvm::StructType>(type)) {
            for (unsigned i = 0; i < parts->getNumElements(); i++) storeWhole(irbuilder.CreateExtractValue(value, {i}), irbuilder.CreateStructGEP(parts, address, i));
        } else {
            irbuilder.CreateStore(value, address);
        }
    }

    // the address of a variant's payload inside a sum at an address, which a Maybe[ptr[T]]'s pointer is itself
    llvm::Value* payloadAddress(SumSemaType& sum, llvm::Value* address) {
        if (isNullable(sum)) return address;
        return irbuilder.CreateStructGEP(lower(&sum), address, 1);
    }

    // a variant's payload out of a sum's value, as a struct of its values, which only means anything when the value holds that variant
    llvm::Value* payloadOf(SumSemaType& sum, llvm::Value* value, size_t variant) {
        llvm::StructType* payload = payloadType(sum, variant);
        if (isNullable(sum)) return irbuilder.CreateInsertValue(llvm::PoisonValue::get(payload), value, {0});
        llvm::AllocaInst* slot = makeAlloca(lower(&sum), "payload");
        irbuilder.CreateStore(value, slot);
        return irbuilder.CreateLoad(payload, payloadAddress(sum, slot));
    }

    // runs code for each variant of a sum's value whose payload owns something, given that payload, which is how a sum is freed or copied
    void forOwningVariants(SumSemaType& sum, llvm::Value* value, const std::function<void(size_t, llvm::Value*)>& each) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "variant.done", f);
        llvm::SwitchInst* which = irbuilder.CreateSwitch(tagOf(sum, value), done, sum.variants.size());
        for (size_t i = 0; i < sum.variants.size(); i++) {
            auto& elements = sum.variants[i].elements;
            if (!std::any_of(elements.begin(), elements.end(), [](SemaType* element) { return owns(element); })) continue;
            llvm::BasicBlock* block = llvm::BasicBlock::Create(context, "variant." + sum.variants[i].name, f, done);
            which->addCase(llvm::ConstantInt::get(tagType(sum), i), block);
            irbuilder.SetInsertPoint(block);
            each(i, payloadOf(sum, value, i));
            irbuilder.CreateBr(done);
        }
        irbuilder.SetInsertPoint(done);
    }

    // the LLVM function for every function symbol, filled in before any body is emitted so calls can reach functions defined later
    std::unordered_map<Symbol*, llvm::Function*> declared;
    // every function in the order it was declared, nested ones included, so they can all be defined once every signature exists
    std::vector<FnDecl*> functions;

    // the LLVM function a call reaches, which is always declared by the time any body is emitted
    llvm::Function* functionOf(Symbol* symbol) {
        auto found = declared.find(symbol);
        if (found == declared.end()) llvm_unreachable("every function is declared before any body");
        return found->second;
    }

    // the LLVM function for every input's default, which takes the inputs before it and gives the default's value
    std::unordered_map<const Param*, llvm::Function*> defaults;

    // creates the LLVM function for a declaration, named prefix.name, and one for each of its defaults, named prefix.name.input<-, which reads as the input's default and can't collide with a nested function, since no name holds <-, then declares the functions nested in its defaults and its body under its own name
    void declare(FnDecl& fn, std::string prefix) {
        auto type = withGuards(fn, llvm::cast<llvm::FunctionType>(lower(fn.decl->type)));
        std::string name = prefix + "." + std::string(fn.decl->name);
        llvm::Function* f = llvm::Function::Create(type, llvm::Function::ExternalLinkage, name, *module);
        declared[fn.decl] = f;
        functions.push_back(&fn);
        for (size_t i = 0; i < fn.inputs.size(); i++) {
            auto& input = fn.inputs[i];
            if (!input.fallback) continue;
            std::vector<llvm::Type*> before(type->param_begin(), type->param_begin() + i);
            auto defaultType = llvm::FunctionType::get(type->getParamType(i), before, false);
            defaults[&input] = llvm::Function::Create(defaultType, llvm::Function::InternalLinkage, name + "." + std::string(input.name.text) + "<-", *module);
            collectExpr(*input.fallback, name);
        }
        if (fn.body) collectStmts(fn.body->stmts, name);
    }

    // a function's type with a hidden input after the rest for each view input, the guards on what its argument is inside of, which an extern doesn't get, since its caller checks them once it returns
    llvm::FunctionType* withGuards(FnDecl& fn, llvm::FunctionType* type) {
        if (!fn.body) return type;
        std::vector<llvm::Type*> params(type->param_begin(), type->param_end());
        for (SemaType* param : static_cast<FunctionSemaType*>(fn.decl->type)->params) {
            if (asView(param)) params.push_back(irbuilder.getPtrTy());
        }
        return llvm::FunctionType::get(type->getReturnType(), params, false);
    }

    // finds the functions declared anywhere in a list of statements, including inside scopes nested in expressions, and declares them under prefix
    void collectStmts(std::vector<std::unique_ptr<Stmt>>& stmts, const std::string& prefix) {
        for (auto& stmt : stmts) collectStmt(*stmt, prefix);
    }

    // looks through one statement for nested functions, following any expression that can hold statements
    void collectStmt(Stmt& s, const std::string& prefix) {
        switch (s.kind) {
            case StmtKind::Decl: {
                auto& decl = *static_cast<DeclStmt&>(s).decl;
                if (decl.kind != DeclKind::Fn) break;
                // a generic is emitted as its copies, under the same prefix
                auto& fn = static_cast<FnDecl&>(decl);
                if (!sema.isGenericFn(fn)) {
                    declare(fn, prefix);
                    break;
                }
                for (FnDecl* copy : sema.copiesOf(fn)) declare(*copy, prefix);
                break;
            }
            case StmtKind::Attr: {
                auto& attr = static_cast<AttrStmt&>(s);
                if (attr.target) collectStmt(*attr.target, prefix);
                break;
            }
            case StmtKind::Let:
                collectExpr(*static_cast<LetStmt&>(s).init, prefix);
                break;
            case StmtKind::Assign:
                collectExpr(*static_cast<AssignStmt&>(s).value, prefix);
                break;
            case StmtKind::Expr:
                collectExpr(*static_cast<ExprStmt&>(s).expr, prefix);
                break;
            case StmtKind::Yield: {
                auto& yield = static_cast<YieldStmt&>(s);
                if (yield.value) collectExpr(*yield.value, prefix);
                break;
            }
            case StmtKind::Assert:
                collectExpr(*static_cast<AssertStmt&>(s).cond, prefix);
                break;
            default:
                break;
        }
    }

    // looks through one expression for scopes, since a block, match, loop, or chunk anywhere in it can declare functions
    void collectExpr(Expr& e, const std::string& prefix) {
        switch (e.kind) {
            case ExprKind::Block:
                collectStmts(static_cast<BlockExpr&>(e).stmts, prefix);
                break;
            case ExprKind::Match: {
                auto& match = static_cast<MatchExpr&>(e);
                if (match.subject) collectExpr(*match.subject, prefix);
                for (auto& arm : match.arms) {
                    if (arm.pattern->kind == PatternKind::Guard) collectExpr(*static_cast<GuardPattern&>(*arm.pattern).cond, prefix);
                    collectExpr(*arm.body, prefix);
                }
                break;
            }
            case ExprKind::Repeat: {
                auto& repeat = static_cast<RepeatExpr&>(e);
                if (repeat.source) collectExpr(*repeat.source, prefix);
                if (repeat.cond) collectExpr(*repeat.cond, prefix);
                collectStmts(repeat.body->stmts, prefix);
                break;
            }
            case ExprKind::Chunk:
                collectStmts(static_cast<ChunkExpr&>(e).body->stmts, prefix);
                break;
            case ExprKind::Unary:
                collectExpr(*static_cast<UnaryExpr&>(e).operand, prefix);
                break;
            case ExprKind::Addr:
                collectExpr(*static_cast<AddrExpr&>(e).operand, prefix);
                break;
            case ExprKind::Binary: {
                auto& binary = static_cast<BinaryExpr&>(e);
                collectExpr(*binary.lhs, prefix);
                collectExpr(*binary.rhs, prefix);
                break;
            }
            case ExprKind::Chain:
                for (auto& operand : static_cast<ChainExpr&>(e).operands) collectExpr(*operand, prefix);
                break;
            case ExprKind::Ann:
                collectExpr(*static_cast<AnnExpr&>(e).expr, prefix);
                break;
            case ExprKind::Call:
                for (auto& arg : static_cast<CallExpr&>(e).args) collectExpr(*arg.value, prefix);
                break;
            case ExprKind::Pipe: {
                auto& pipe = static_cast<PipeExpr&>(e);
                collectExpr(*pipe.lhs, prefix);
                collectExpr(*pipe.rhs, prefix);
                break;
            }
            default:
                break;
        }
    }

    // finds or declares the runtime's trap, which prints a message with its line and aborts, and never returns
    llvm::Function* trap() {
        llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
        llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction("cheri_trap", type).getCallee());
        // telling LLVM the call never returns lets it drop everything after a trap
        f->addFnAttr(llvm::Attribute::NoReturn);
        return f;
    }

    // stops the program when fails is true at run time, by the call report makes, and otherwise carries on in a fresh block, which every runtime check goes through
    template <typename Report>
    void trapIf(llvm::Value* fails, Report report) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* fail = llvm::BasicBlock::Create(context, "trap", f);
        llvm::BasicBlock* ok = llvm::BasicBlock::Create(context, "ok", f);
        irbuilder.CreateCondBr(fails, fail, ok);
        irbuilder.SetInsertPoint(fail);
        report();
        irbuilder.CreateUnreachable();
        irbuilder.SetInsertPoint(ok);
    }

    // stops the program with a message and the line it's on when fails is true at run time
    void trapIf(llvm::Value* fails, const std::string& message, Span span) {
        uint64_t line = manager.getLineCol(span.start).line;
        trapIf(fails, [&] { irbuilder.CreateCall(trap(), {irbuilder.CreateGlobalString(message), irbuilder.getInt64(line)}); });
    }

    // finds or declares the runtime's trap for an index past the end of an array, which prints the index and the length, since they're only known at run time
    llvm::Function* indexTrap() {
        llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getInt64Ty(), irbuilder.getInt64Ty(), irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
        llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction("cheri_trap_index", type).getCallee());
        f->addFnAttr(llvm::Attribute::NoReturn);
        return f;
    }

    // the runtime's traps for a slice past the end of its array and for one that counts down, which never return
    llvm::Function* sliceTrap(bool isDown) {
        std::vector<llvm::Type*> inputs{irbuilder.getInt64Ty(), irbuilder.getInt64Ty()};
        if (!isDown) inputs.insert(inputs.end(), {irbuilder.getInt64Ty(), irbuilder.getPtrTy()});
        inputs.push_back(irbuilder.getInt64Ty());
        llvm::FunctionType* type = llvm::FunctionType::get(irbuilder.getVoidTy(), inputs, false);
        llvm::Function* f = llvm::cast<llvm::Function>(module->getOrInsertFunction(isDown ? "cheri_trap_slice_down" : "cheri_trap_slice", type).getCallee());
        f->addFnAttr(llvm::Attribute::NoReturn);
        return f;
    }

    // how many bytes a value of an LLVM type takes in an array of them, which the data layout only decides once the module is built for a machine, so it's the address of the second one past null
    llvm::Value* sizeOf(llvm::Type* type) {
        llvm::Value* past = irbuilder.CreateGEP(type, llvm::ConstantPointerNull::get(irbuilder.getPtrTy()), irbuilder.getInt64(1));
        return irbuilder.CreatePtrToInt(past, irbuilder.getInt64Ty());
    }

    // allocates count values of an element type through the runtime, zeroed when asked, which traps when they don't fit, saying what was being made: out of memory making 'arr[i64](n)'
    llvm::Value* allocate(llvm::Value* count, llvm::Type* element, bool isZeroed, Span span) {
        auto* type = llvm::FunctionType::get(irbuilder.getPtrTy(), {irbuilder.getInt64Ty(), irbuilder.getInt64Ty(), irbuilder.getInt32Ty(), irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
        auto alloc = module->getOrInsertFunction("cheri_alloc", type);
        uint64_t line = manager.getLineCol(span.start).line;
        return irbuilder.CreateCall(alloc, {count, sizeOf(element), irbuilder.getInt32(isZeroed), irbuilder.CreateGlobalString("out of memory making " + quoted(span)), irbuilder.getInt64(line)});
    }

    // an array on the heap as one value, its elements' address and how many there are
    llvm::Value* heapArray(llvm::Type* type, llvm::Value* data, llvm::Value* length) {
        return irbuilder.CreateInsertValue(irbuilder.CreateInsertValue(llvm::PoisonValue::get(type), data, {0}), length, {1});
    }

    // runs body once for each i from 0 to below count, in a loop of its own
    template <typename Body>
    void forEach(llvm::Value* count, Body body) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* entry = irbuilder.GetInsertBlock();
        llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "each.header", f);
        llvm::BasicBlock* loop = llvm::BasicBlock::Create(context, "each.body", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "each.done", f);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(header);
        llvm::PHINode* i = irbuilder.CreatePHI(irbuilder.getInt64Ty(), 2, "i");
        i->addIncoming(irbuilder.getInt64(0), entry);
        irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, count), loop, done);
        irbuilder.SetInsertPoint(loop);
        body(i);
        i->addIncoming(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), irbuilder.GetInsertBlock());
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(done);
    }

    // frees what a value owns, all the way down: an array on the heap frees each element that owns something, then its memory, a pointer its value, then its memory, and a fixed array each element, where a pointer that's null, which only a top-level binding that hasn't been written yet holds, frees nothing
    void drop(llvm::Value* value, SemaType* type, bool isFreed = true) {
        if (!owns(type)) return;
        // Some[T] is the T it holds
        if (NamedSemaType* named = asNamed(type); named && named->form == NamedForm::Some) return drop(value, named->base, isFreed);
        // a defined type is freed by a function of its own, which a type holding itself calls from inside
        if (NamedSemaType* named = asNamed(type); named && isFreed) {
            irbuilder.CreateCall(ownedFunction(*named, false), {value});
            return;
        }
        llvm::FunctionCallee release = module->getOrInsertFunction("free", llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy()}, false));
        if (HandleSemaType* handle = asHandle(type)) {
            bool isArray = handle->handle == HandleKind::Array;
            llvm::Value* data = isArray ? irbuilder.CreateExtractValue(value, {0}) : value;
            if (owns(handle->element)) {
                llvm::Type* element = lower(handle->element);
                if (isArray) {
                    forEach(irbuilder.CreateExtractValue(value, {1}), [&](llvm::Value* i) { drop(irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, data, i)), handle->element); });
                } else {
                    llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
                    llvm::BasicBlock* held = llvm::BasicBlock::Create(context, "drop.held", f);
                    llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "drop.done", f);
                    irbuilder.CreateCondBr(irbuilder.CreateIsNull(data), done, held);
                    irbuilder.SetInsertPoint(held);
                    drop(irbuilder.CreateLoad(element, data), handle->element);
                    irbuilder.CreateBr(done);
                    irbuilder.SetInsertPoint(done);
                }
            }
            // a handle on the stack frees what its elements own, but its own memory goes with the function's frame
            if (isFreed) irbuilder.CreateCall(release, {data});
            return;
        }
        // a sum frees what its variant's payload owns, where a Maybe[ptr[T]] is the pointer, which frees nothing when it's null
        if (SumSemaType* sum = asSum(type)) {
            if (isNullable(*sum)) return drop(value, sum->some, isFreed);
            forOwningVariants(*sum, value, [&](size_t i, llvm::Value* payload) {
                auto& elements = sum->variants[i].elements;
                for (size_t j = 0; j < elements.size(); j++) {
                    if (owns(elements[j])) drop(irbuilder.CreateExtractValue(payload, {static_cast<unsigned>(j)}), elements[j]);
                }
            });
            return;
        }
        // a tuple frees each element that owns something
        if (TupleSemaType* tuple = asTuple(type)) {
            for (size_t i = 0; i < tuple->elements.size(); i++) {
                if (owns(tuple->elements[i])) drop(irbuilder.CreateExtractValue(value, {static_cast<unsigned>(i)}), tuple->elements[i]);
            }
            return;
        }
        auto& array = *asArray(type);
        llvm::AllocaInst* slot = makeAlloca(lower(&array), "dropped");
        irbuilder.CreateStore(value, slot);
        llvm::Type* element = lower(array.element);
        forEach(irbuilder.getInt64(array.size), [&](llvm::Value* i) { drop(irbuilder.CreateLoad(element, irbuilder.CreateGEP(lower(&array), slot, {irbuilder.getInt64(0), i})), array.element); });
    }

    // the function that frees or copies a defined type that owns something, cheri.module.Name.drop or .copy, made the first time it's needed, so a type that holds itself, through a handle, is a function that calls itself instead of code that never ends
    llvm::Function* ownedFunction(NamedSemaType& named, bool isCopy) {
        auto& functions = isCopy ? copyFunctions : dropFunctions;
        auto found = functions.find(&named);
        if (found != functions.end()) return found->second;
        llvm::Type* type = lower(&named);
        auto* signature = llvm::FunctionType::get(isCopy ? type : irbuilder.getVoidTy(), {type}, false);
        llvm::Function* f = llvm::Function::Create(signature, llvm::Function::InternalLinkage, symbolPrefix + "." + named.name + (isCopy ? ".copy" : ".drop"), *module);
        functions[&named] = f;
        // its body is made right away, away from wherever it was first needed, with no lines of its own
        llvm::IRBuilderBase::InsertPointGuard guard(irbuilder);
        irbuilder.SetCurrentDebugLocation(llvm::DebugLoc());
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
        SemaType* shape = structural(&named);
        if (isCopy) {
            irbuilder.CreateRet(copy(f->getArg(0), shape, named.decl->span));
        } else {
            drop(f->getArg(0), shape);
            irbuilder.CreateRetVoid();
        }
        return f;
    }
    std::unordered_map<NamedSemaType*, llvm::Function*> dropFunctions;
    std::unordered_map<NamedSemaType*, llvm::Function*> copyFunctions;

    // a deep copy of a value, which only differs from the value when it owns something: an array on the heap gets new memory holding a copy of each element, a pointer a new value, and a fixed array a copy of each element, where span is what's being made, for the trap when it doesn't fit
    llvm::Value* copy(llvm::Value* value, SemaType* type, Span span) {
        if (!owns(type)) return value;
        // Some[T] is the T it holds
        if (NamedSemaType* named = asNamed(type); named && named->form == NamedForm::Some) return copy(value, named->base, span);
        // a defined type is copied by a function of its own, which a type holding itself calls from inside
        if (NamedSemaType* named = asNamed(type)) return irbuilder.CreateCall(ownedFunction(*named, true), {value});
        // a sum copies what its variant's payload owns into a new value holding the same variant, where a Maybe[ptr[T]] copies the pointer's value unless it's null
        if (SumSemaType* sum = asSum(type)) {
            llvm::AllocaInst* slot = makeAlloca(lower(sum), "copied");
            irbuilder.CreateStore(value, slot);
            if (isNullable(*sum)) {
                llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
                llvm::BasicBlock* held = llvm::BasicBlock::Create(context, "copy.held", f);
                llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "copy.done", f);
                irbuilder.CreateCondBr(irbuilder.CreateIsNull(value), done, held);
                irbuilder.SetInsertPoint(held);
                irbuilder.CreateStore(copy(value, sum->some, span), slot);
                irbuilder.CreateBr(done);
                irbuilder.SetInsertPoint(done);
                return irbuilder.CreateLoad(lower(sum), slot);
            }
            forOwningVariants(*sum, value, [&](size_t i, llvm::Value* payload) {
                auto& elements = sum->variants[i].elements;
                for (size_t j = 0; j < elements.size(); j++) {
                    unsigned at = static_cast<unsigned>(j);
                    payload = irbuilder.CreateInsertValue(payload, copy(irbuilder.CreateExtractValue(payload, {at}), elements[j], span), {at});
                }
                irbuilder.CreateStore(payload, payloadAddress(*sum, slot));
            });
            return irbuilder.CreateLoad(lower(sum), slot);
        }
        if (HandleSemaType* handle = asHandle(type)) {
            llvm::Type* element = lower(handle->element);
            if (handle->handle == HandleKind::Pointer) {
                llvm::Value* memory = allocate(irbuilder.getInt64(1), element, false, span);
                irbuilder.CreateStore(copy(irbuilder.CreateLoad(element, value), handle->element, span), memory);
                return memory;
            }
            llvm::Value* data = irbuilder.CreateExtractValue(value, {0});
            llvm::Value* length = irbuilder.CreateExtractValue(value, {1});
            llvm::Value* memory = allocate(length, element, false, span);
            if (owns(handle->element)) {
                forEach(length, [&](llvm::Value* i) {
                    llvm::Value* original = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, data, i));
                    irbuilder.CreateStore(copy(original, handle->element, span), irbuilder.CreateGEP(element, memory, i));
                });
            } else {
                irbuilder.CreateMemCpy(memory, llvm::MaybeAlign(), data, llvm::MaybeAlign(), irbuilder.CreateMul(length, sizeOf(element)));
            }
            return heapArray(lower(type), memory, length);
        }
        if (TupleSemaType* tuple = asTuple(type)) {
            for (size_t i = 0; i < tuple->elements.size(); i++) {
                unsigned at = static_cast<unsigned>(i);
                value = irbuilder.CreateInsertValue(value, copy(irbuilder.CreateExtractValue(value, {at}), tuple->elements[i], span), {at});
            }
            return value;
        }
        auto& array = *asArray(type);
        llvm::Type* arrayType = lower(&array);
        llvm::Type* element = lower(array.element);
        llvm::AllocaInst* original = makeAlloca(arrayType, "original");
        llvm::AllocaInst* copied = makeAlloca(arrayType, "copied");
        irbuilder.CreateStore(value, original);
        forEach(irbuilder.getInt64(array.size), [&](llvm::Value* i) {
            llvm::Value* each = irbuilder.CreateLoad(element, irbuilder.CreateGEP(arrayType, original, {irbuilder.getInt64(0), i}));
            irbuilder.CreateStore(copy(each, array.element, span), irbuilder.CreateGEP(arrayType, copied, {irbuilder.getInt64(0), i}));
        });
        return irbuilder.CreateLoad(arrayType, copied);
    }

    // frees what each binding holds, in the order given, which is last declared first
    void dropAll(const std::vector<Symbol*>& symbols) {
        for (Symbol* symbol : symbols) drop(irbuilder.CreateLoad(lower(symbol->type), addressOf(symbol)), symbol->type, !sema.isOnStack(symbol));
    }

    // the owning values made in each statement being emitted, and in each condition inside one, innermost last, which are freed once it's done with them
    struct Temporary {
        llvm::Value* value;
        SemaType* type;
        bool isOnStack;
    };
    std::vector<std::vector<Temporary>> temporaries;

    // frees the temporaries of every frame from depth in, innermost first, which a yield leaving them does, where the frames stay, since the code after the yield is never emitted
    void dropTemporaries(size_t depth) {
        for (size_t i = temporaries.size(); i-- > depth;) {
            for (size_t j = temporaries[i].size(); j-- > 0;) drop(temporaries[i][j].value, temporaries[i][j].type, !temporaries[i][j].isOnStack);
        }
    }

    // emits body with a frame of temporaries of its own, freed once it's done, for a condition or anything else that runs apart from the rest of its statement
    template <typename Body>
    auto withTemporaries(Body body) {
        temporaries.emplace_back();
        auto value = body();
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
        temporaries.pop_back();
        return value;
    }

    // where a place's value lives: a binding's slot or global, or an element inside one, where a value that isn't a place, like a call's result, is put in a slot of its own first, so it can be indexed too
    llvm::Value* placeAddress(Expr& e) {
        llvm::Value* address = findPlace(e);
        // an object a write or a view is inside of keeps its address, so its predicate can be checked again
        if (auto watched = objectAddresses.find(&e); watched != objectAddresses.end()) watched->second = address;
        return address;
    }

    // works out a place's address, which placeAddress then keeps track of
    llvm::Value* findPlace(Expr& e) {
        // a variant named alone isn't a place, and a value wrapped in a Some is a new one, so either is put in a slot like a call's result
        bool isMade = sema.variantOf(&e) || sema.wrapsOf(&e);
        if (e.kind == ExprKind::Ann && !isMade) return placeAddress(*static_cast<AnnExpr&>(e).expr);
        if (e.kind == ExprKind::Identifier && !isMade) return addressOf(static_cast<IdentifierExpr&>(e).decl);
        if (e.kind == ExprKind::Index && !isSlice(e) && !isMade) return elementAddress(static_cast<IndexExpr&>(e));
        // a call that yields a view yields the address of what it views, which is the place
        if (Symbol* function = viewCallee(e)) return emitView(e, function);
        llvm::Value* value = emitExpr(e);
        // a value wrapped in a Some is the Maybe, so the slot is as big as what was made, not the type written
        llvm::AllocaInst* slot = makeAlloca(value->getType(), "temporary");
        irbuilder.CreateStore(value, slot);
        return slot;
    }

    // the guards on what each view is inside of, in a slot beside its own, for the views that have any
    std::unordered_map<Symbol*, llvm::Value*> guardSlots;

    // gives a view the chain of guards on what it's inside of, where a view with none never gets a slot, unless an earlier binding gave it one
    void setGuards(Symbol* symbol, llvm::Value* guards) {
        auto found = guardSlots.find(symbol);
        if (found == guardSlots.end()) {
            if (llvm::isa<llvm::ConstantPointerNull>(guards)) return;
            llvm::Value* slot;
            if (symbol->owner == 0) {
                slot = new llvm::GlobalVariable(*module, irbuilder.getPtrTy(), false, llvm::GlobalValue::InternalLinkage, noGuard(), symbolPrefix + "." + std::string(symbol->name) + ".guards");
            } else {
                slot = makeAlloca(irbuilder.getPtrTy(), std::string(symbol->name) + ".guards");
            }
            found = guardSlots.emplace(symbol, slot).first;
        }
        irbuilder.CreateStore(guards, found->second);
    }

    // the guards on what a place is inside of, past what the place itself names: a view's, or a view a call just yielded
    llvm::Value* rootGuards(Expr& place) {
        const Expr* e = stripped(&place);
        while (e->kind == ExprKind::Index) e = stripped(static_cast<const IndexExpr*>(e)->object.get());
        if (e->kind == ExprKind::Identifier) {
            auto found = guardSlots.find(static_cast<const IdentifierExpr*>(e)->decl);
            if (found != guardSlots.end()) return irbuilder.CreateLoad(irbuilder.getPtrTy(), found->second);
        }
        if ((e->kind == ExprKind::Call || e->kind == ExprKind::Pipe) && calledGuards.count(e)) return calledGuards[e];
        return noGuard();
    }

    // a guard on a whole part, in front of the ones outside it, when its type has a predicate, which writing through anything inside it can break
    llvm::Value* guardWhole(llvm::Value* address, SemaType* type, Span span, llvm::Value* outside) {
        return guardWhole(address, type, quoted(span), outside);
    }
    llvm::Value* guardWhole(llvm::Value* address, SemaType* type, const std::string& what, llvm::Value* outside) {
        NamedSemaType* named = asNamed(type);
        if (named == nullptr || named->predicate == nullptr || address == nullptr) return outside;
        return makeGuard(address, *named, brokenMessage(what, *named), outside);
    }

    // finds a place a view is made of, and the guards on everything with a predicate it's inside of, innermost first, where isWhole guards the place itself too, for a view whose type isn't the place's
    std::pair<llvm::Value*, llvm::Value*> guardedPlace(Expr& place, bool isWhole) {
        auto objects = sema.invariantObjects(place);
        for (auto& [object, named] : objects) objectAddresses[object] = nullptr;
        llvm::Value* address = placeAddress(place);
        llvm::Value* guards = rootGuards(place);
        // the chain runs inside out, so it's built from the outermost object in
        for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
            llvm::Value* at = objectAddresses[it->first];
            if (at) guards = makeGuard(at, *it->second, brokenMessage(it->first->span, *it->second), guards);
        }
        for (auto& [object, named] : objects) objectAddresses.erase(object);
        if (isWhole) guards = guardWhole(address, place.type, place.span, guards);
        return {address, guards};
    }

    // the guards each view argument of the call being made is given
    std::unordered_map<const Expr*, llvm::Value*> argumentGuards;
    // the guards a call that yields a view gave its inputs, which the view it yields could be inside of
    std::unordered_map<const Expr*, llvm::Value*> calledGuards;

    // the addresses of the objects an assignment writes inside of whose invariants it checks again, filled in as its place is found
    std::unordered_map<const Expr*, llvm::Value*> objectAddresses;

    // an expression without the annotations around it
    const Expr* stripped(const Expr* e) {
        while (e->kind == ExprKind::Ann) e = static_cast<const AnnExpr*>(e)->expr.get();
        return e;
    }

    // the address of an element, xs[i], which traps when the index is past the end, saying the index, the array, and how many it holds: index 7 is past the end of 'xs', which holds 5, where a fixed array's elements are inside it and an array on the heap's are where its handle points, and the address of a pointer's value, p[], which is the pointer itself
    llvm::Value* elementAddress(IndexExpr& index) {
        SemaType* objectType = index.object->type;
        llvm::Value* base = placeAddress(*index.object);
        if (index.field) return partAt(objectType, base, sema.tupleIndex(&index));
        if (index.args.empty()) return irbuilder.CreateLoad(irbuilder.getPtrTy(), base);
        // a tuple's index is known when the program compiles, so it never traps
        if (asTuple(objectType)) return partAt(objectType, base, sema.tupleIndex(&index));
        HandleSemaType* heap = asHeapArray(objectType);
        llvm::Value* handle = heap ? irbuilder.CreateLoad(lower(objectType), base) : nullptr;
        llvm::Value* position = irbuilder.CreateZExt(emitExpr(*index.args[0]), irbuilder.getInt64Ty());
        llvm::Value* length = heap ? irbuilder.CreateExtractValue(handle, {1}) : irbuilder.getInt64(asArray(objectType)->size);
        uint64_t line = manager.getLineCol(index.span.start).line;
        trapIf(irbuilder.CreateICmpUGE(position, length), [&] {
            irbuilder.CreateCall(indexTrap(), {position, length, irbuilder.CreateGlobalString(sourceText(index.object->span)), irbuilder.getInt64(line)});
        });
        if (heap) return irbuilder.CreateGEP(lower(heap->element), irbuilder.CreateExtractValue(handle, {0}), position);
        return irbuilder.CreateGEP(lower(objectType), base, {irbuilder.getInt64(0), position});
    }

    // a slice, xs[a, ..., <b], as an array handle pointing at its first element and holding how many it has, which traps once, when it's made, if it runs past the end of its array or its ends count down, where the ends are worked out wide enough that a marker's step past one never wraps
    llvm::Value* emitSlice(IndexExpr& index) {
        SemaType* objectType = index.object->type;
        HandleSemaType* heap = asHeapArray(objectType);
        llvm::Value* base = placeAddress(*index.object);
        llvm::Value* data;
        llvm::Value* length;
        llvm::Type* element;
        if (heap) {
            llvm::Value* handle = irbuilder.CreateLoad(lower(objectType), base);
            data = irbuilder.CreateExtractValue(handle, {0});
            length = irbuilder.CreateExtractValue(handle, {1});
            element = lower(heap->element);
        } else {
            data = base;
            length = irbuilder.getInt64(asArray(objectType)->size);
            element = lower(asArray(objectType)->element);
        }
        // the ends as they're written, the one before the ... and the one after it, either of which can be left open
        auto& range = static_cast<RangeExpr&>(*index.args[0]);
        const RangeElem* first = nullptr;
        const RangeElem* last = nullptr;
        bool isAfter = false;
        for (auto& elem : range.elems) {
            if (!elem.value) {
                isAfter = true;
            } else if (isAfter) {
                last = &elem;
            } else if (!first) {
                first = &elem;
            }
        }
        llvm::Type* wide = irbuilder.getInt128Ty();
        auto end = [&](const RangeElem& elem) { return irbuilder.CreateZExt(emitExpr(*elem.value), wide); };
        llvm::Value* one = llvm::ConstantInt::get(wide, 1);
        llvm::Value* a = first ? end(*first) : llvm::ConstantInt::get(wide, 0);
        llvm::Value* b = last ? end(*last) : nullptr;
        uint64_t line = manager.getLineCol(index.span.start).line;
        auto narrow = [&](llvm::Value* v) { return irbuilder.CreateTrunc(v, irbuilder.getInt64Ty()); };
        // two ends with no marker count whichever way they're apart, so ones that count down only show when it runs
        if (first && last && !first->marker && !last->marker) {
            trapIf(irbuilder.CreateICmpUGT(a, b), [&] { irbuilder.CreateCall(sliceTrap(true), {narrow(a), narrow(b), irbuilder.getInt64(line)}); });
        }
        llvm::Value* start = first && first->marker ? irbuilder.CreateAdd(a, one) : a;
        llvm::Value* stop = !last ? irbuilder.CreateZExt(length, wide) : last->marker ? b : irbuilder.CreateAdd(b, one);
        // an empty slice is one that stops where it starts, and any other has to fit inside its array
        llvm::Value* isEmpty = irbuilder.CreateICmpUGE(start, stop);
        stop = irbuilder.CreateSelect(isEmpty, start, stop);
        llvm::Value* size = irbuilder.CreateZExt(length, wide);
        llvm::Value* isPast = irbuilder.CreateOr(irbuilder.CreateICmpUGT(start, size), irbuilder.CreateICmpUGT(stop, size));
        trapIf(isPast, [&] {
            llvm::Value* shownLast = irbuilder.CreateSelect(isEmpty, start, irbuilder.CreateSub(stop, one));
            irbuilder.CreateCall(sliceTrap(false), {narrow(start), narrow(shownLast), length, irbuilder.CreateGlobalString(sourceText(index.object->span)), irbuilder.getInt64(line)});
        });
        llvm::Value* at = narrow(start);
        llvm::Value* pointer = heap ? irbuilder.CreateGEP(element, data, at) : irbuilder.CreateGEP(lower(objectType), data, {irbuilder.getInt64(0), at});
        llvm::Value* handle = llvm::UndefValue::get(lower(index.type));
        handle = irbuilder.CreateInsertValue(handle, pointer, {0});
        return irbuilder.CreateInsertValue(handle, narrow(irbuilder.CreateSub(stop, start)), {1});
    }

    // the address of a place, the way addr takes it
    llvm::Value* emitAddress(Expr& place) {
        llvm::Value* address = placeAddress(place);
        SemaType* type = place.type;
        // a pointer's address is what it points at, through every pointer to a pointer
        for (HandleSemaType* pointer = asPointer(type); pointer; pointer = asPointer(type)) {
            address = irbuilder.CreateLoad(irbuilder.getPtrTy(), address);
            type = pointer->element;
        }
        // an array on the heap's address is its elements' and how many there are, which its handle already is
        if (asHeapArray(type)) return irbuilder.CreateLoad(lower(type), address);
        return address;
    }

    // compares two addresses as unsigned numbers, by address and then length, where == is the same as =
    llvm::Value* compareAddresses(TokenKind op, llvm::Value* lhs, llvm::Value* rhs) {
        if (!lhs->getType()->isStructTy()) return intCompare(op, irbuilder.CreatePtrToInt(lhs, irbuilder.getInt64Ty()), irbuilder.CreatePtrToInt(rhs, irbuilder.getInt64Ty()), addressBits);
        llvm::Value* left = irbuilder.CreatePtrToInt(irbuilder.CreateExtractValue(lhs, {0}), irbuilder.getInt64Ty());
        llvm::Value* right = irbuilder.CreatePtrToInt(irbuilder.CreateExtractValue(rhs, {0}), irbuilder.getInt64Ty());
        // a pair compares the way its two halves would as one number, the address above the length
        llvm::Type* wide = irbuilder.getInt128Ty();
        auto pair = [&](llvm::Value* address, llvm::Value* handle) {
            return irbuilder.CreateOr(irbuilder.CreateShl(irbuilder.CreateZExt(address, wide), 64), irbuilder.CreateZExt(irbuilder.CreateExtractValue(handle, {1}), wide));
        };
        return intCompare(op, pair(left, lhs), pair(right, rhs), addressBits);
    }

    // compares two arrays on the heap element by element with = or ==, once their lengths agree, stopping at the first pair that differs
    llvm::Value* compareHeapArrays(TokenKind same, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& array) {
        llvm::Type* element = lower(array.element);
        llvm::Value* length = irbuilder.CreateExtractValue(lhs, {1});
        llvm::Value* left = irbuilder.CreateExtractValue(lhs, {0});
        llvm::Value* right = irbuilder.CreateExtractValue(rhs, {0});
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* entry = irbuilder.GetInsertBlock();
        llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "compare.header", f);
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "compare.body", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
        irbuilder.CreateCondBr(irbuilder.CreateICmpEQ(length, irbuilder.CreateExtractValue(rhs, {1})), header, done);
        irbuilder.SetInsertPoint(header);
        llvm::PHINode* i = irbuilder.CreatePHI(irbuilder.getInt64Ty(), 2, "i");
        i->addIncoming(irbuilder.getInt64(0), entry);
        irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, length), body, done);
        irbuilder.SetInsertPoint(body);
        llvm::Value* a = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, left, i));
        llvm::Value* b = irbuilder.CreateLoad(element, irbuilder.CreateGEP(element, right, i));
        llvm::Value* equal = compare(same, a, b, array.element);
        llvm::BasicBlock* decided = irbuilder.GetInsertBlock();
        llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
        irbuilder.CreateCondBr(equal, next, done);
        irbuilder.SetInsertPoint(next);
        i->addIncoming(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), next);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(done);
        llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), 3, "equal");
        result->addIncoming(irbuilder.getFalse(), entry);
        result->addIncoming(irbuilder.getTrue(), header);
        result->addIncoming(irbuilder.getFalse(), decided);
        return result;
    }

    // compares two values of the types sema let a comparison have: the same type, chars against bytes, or an array on the heap and a fixed one of the same elements, which compare by length and then each element with the same operator, where the fixed one is looked at in a slot of its own, and two fixed arrays of different lengths, which only a match's string pattern can compare, never match
    llvm::Value* compareAny(TokenKind op, llvm::Value* lhs, SemaType* lhsType, llvm::Value* rhs, SemaType* rhsType) {
        // a refinement compares as its base, which it's laid out as
        lhsType = unrefined(lhsType);
        rhsType = unrefined(rhsType);
        if (lhsType == rhsType) return compare(op, lhs, rhs, lhsType);
        bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
        // chars and bytes are the same bytes, so arrays of the same size compare as one of them, and arrays of different sizes never match
        if (asArray(lhsType) && asArray(rhsType)) {
            if (asArray(lhsType)->size == asArray(rhsType)->size) return compare(op, lhs, rhs, lhsType);
            return irbuilder.getInt1(isNegated);
        }
        HandleSemaType* heap = asHeapArray(lhsType) ? asHeapArray(lhsType) : asHeapArray(rhsType);
        bool isLeftHeap = asHeapArray(lhsType) != nullptr;
        llvm::Value* fixed = isLeftHeap ? rhs : lhs;
        auto& array = *asArray(isLeftHeap ? rhsType : lhsType);
        llvm::AllocaInst* slot = makeAlloca(lower(&array), "compared");
        irbuilder.CreateStore(fixed, slot);
        llvm::Value* view = heapArray(lower(heap), slot, irbuilder.getInt64(array.size));
        TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
        llvm::Value* onHeap = isLeftHeap ? lhs : rhs;
        llvm::Value* result = compareHeapArrays(same, isLeftHeap ? onHeap : view, isLeftHeap ? view : onHeap, *heap);
        return isNegated ? irbuilder.CreateNot(result) : result;
    }

    // lends a fixed array to an input that borrows an arr[T], as an array on the heap's handle to where its elements already are, a binding's or an element's, or a slot of their own for a value that isn't a place, where an input that can write the elements gets a copy unless the binding's elements can be written, so it never writes one that can't, like a string in read-only data
    llvm::Value* lend(Expr& e, bool isWritten) {
        auto& array = *asArray(e.type);
        bool isPlace = e.kind == ExprKind::Identifier || e.kind == ExprKind::Index;
        bool isWritable = e.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(e).decl->mutability.size() > 1 && static_cast<IdentifierExpr&>(e).decl->mutability[1];
        llvm::Value* address;
        if (isPlace && (!isWritten || isWritable)) {
            address = placeAddress(e);
        } else {
            llvm::Value* value = emitExpr(e);
            llvm::AllocaInst* slot = makeAlloca(lower(&array), "lent");
            irbuilder.CreateStore(value, slot);
            address = slot;
        }
        llvm::Type* handle = llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getInt64Ty()});
        return heapArray(handle, address, irbuilder.getInt64(array.size));
    }

    // compares two handles by what they hold, element by element or value against value, with = or == on each, the way the whole comparison asks
    llvm::Value* compareHandles(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& handle) {
        bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
        TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
        llvm::Value* result;
        if (handle.handle == HandleKind::Array) {
            result = compareHeapArrays(same, lhs, rhs, handle);
        } else {
            llvm::Type* element = lower(handle.element);
            result = compare(same, irbuilder.CreateLoad(element, lhs), irbuilder.CreateLoad(element, rhs), handle.element);
        }
        return isNegated ? irbuilder.CreateNot(result) : result;
    }

    // a range's flags: whether it counts down, whether it's empty, whether its floats are more than its index can count, whether it's an interval of floats with no stride, and whether an interval leaves out its start or its end
    enum RangeFlag : uint8_t { CountsDown = 1, IsEmpty = 2, IsSaturated = 4, IsUnstrided = 8, StartOpen = 16, EndOpen = 32 };

    // whether a range's flags have one set
    llvm::Value* rangeFlag(llvm::Value* range, RangeFlag flag) {
        return irbuilder.CreateICmpNE(irbuilder.CreateAnd(irbuilder.CreateExtractValue(range, {4}), flag), irbuilder.getInt8(0));
    }

    // a flag's bit when a condition holds, and no bits otherwise
    llvm::Value* flagIf(llvm::Value* condition, RangeFlag flag) {
        return irbuilder.CreateSelect(condition, irbuilder.getInt8(flag), irbuilder.getInt8(0));
    }

    // the key an integer-like element is counted by, an unsigned number in the same order, which for a signed integer flips its sign bit, so a step between two elements never overflows
    llvm::Value* rangeKey(llvm::Value* value, SemaType* element) {
        IntSemaType* integer = asInt(element);
        if (!integer || !integer->isSigned) return value;
        return irbuilder.CreateXor(value, llvm::ConstantInt::get(value->getType(), llvm::APInt::getSignedMinValue(integer->bits)));
    }

    // the largest key an integer-like element has: a char's is 7F, a rune's 10FFFF, and every other type's every bit set
    llvm::Value* rangeMaxKey(SemaType* element) {
        llvm::Type* type = lower(element);
        if (element == sema.charType()) return llvm::ConstantInt::get(type, 0x7F);
        if (element == sema.runeType()) return llvm::ConstantInt::get(type, 0x10FFFF);
        // an enum's keys are its variants' tags, so its last is its last variant's
        if (SumSemaType* sum = asSum(element)) return llvm::ConstantInt::get(type, sum->variants.size() - 1);
        return llvm::ConstantInt::getAllOnesValue(type);
    }

    // the type a float range is computed in, f32 for FP8, which holds every FP8 value exactly, and its own type otherwise
    llvm::Type* rangeWork(FloatSemaType& element) {
        return isFp8(element) ? irbuilder.getFloatTy() : lower(&element);
    }
    llvm::Value* toWork(llvm::Value* value, FloatSemaType& element) {
        return isFp8(element) ? widen(value, element) : value;
    }
    llvm::Value* fromWork(llvm::Value* value, FloatSemaType& element, Span span) {
        return isFp8(element) ? narrow(value, element, span) : value;
    }

    // how far past every float a range of them reaches with no end, infinity, or the largest finite value for E4M3, which has no infinity
    llvm::Value* farthest(FloatSemaType& element, bool isNegative) {
        if (element.format == FloatFormat::E4M3) return llvm::ConstantFP::get(irbuilder.getFloatTy(), isNegative ? -448.0 : 448.0);
        return llvm::ConstantFP::getInfinity(rangeWork(element), isNegative);
    }

    // the way a range counts when the program knows it, which sema checked agrees with its stride: by its start's marker, > counting up, then its end's, < counting up, and up when one end is left out, or nothing when only its ends can say
    std::optional<bool> countsUp(RangeExpr& range) {
        auto& start = range.elems.front();
        auto& end = range.elems.back();
        if (start.value && start.marker) return start.marker->kind == TokenKind::Gt;
        if (end.value && end.marker) return end.marker->kind == TokenKind::Lt;
        if (!start.value || !end.value) return true;
        return std::nullopt;
    }

    // makes a range from its ends, its stride, and its markers, which works out the way it counts, its first element, and the index of its last, trapping on a stride of nothing
    llvm::Value* emitRange(RangeExpr& range) {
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
    llvm::Value* emitFloatRange(RangeExpr& range, FloatSemaType& element, llvm::Value* start, llvm::Value* second, llvm::Value* end, bool isStartOpen, bool isEndOpen) {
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
    std::pair<llvm::Value*, llvm::Value*> surrogates(llvm::Value* range) {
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
    std::pair<llvm::Value*, llvm::Value*> rangeLast(llvm::Value* range, RangeSemaType& type) {
        llvm::Value* last = irbuilder.CreateExtractValue(range, {3});
        llvm::Value* isEmpty = rangeFlag(range, IsEmpty);
        if (type.element != sema.runeType()) return {last, isEmpty};
        auto [first, skipped] = surrogates(range);
        // a range of nothing but surrogates is empty
        isEmpty = irbuilder.CreateOr(isEmpty, irbuilder.CreateICmpUGT(skipped, last));
        return {irbuilder.CreateSub(last, skipped), isEmpty};
    }

    // traps when a range of floats has no stride, which an interval sema couldn't see, like one passed in, has to have to be counted, indexed, or looped over
    void trapIfUnstrided(llvm::Value* range, RangeSemaType& type, Span span) {
        if (asFloat(type.element)) trapIf(rangeFlag(range, IsUnstrided), "the range has no stride to count by", span);
    }

    // the trap message for a range with more elements than its unsigned index type, as wide as last, can count
    std::string uncountable(llvm::Value* last) {
        return "the range holds more elements than 'i" + std::to_string(last->getType()->getIntegerBitWidth()) + "u' can count";
    }

    // a range's length, as wide as its elements, which traps when it's one more than that type holds, as the one range of every value of its type is, or when its floats saturated
    llvm::Value* rangeLength(llvm::Value* range, RangeSemaType& type, Span span) {
        trapIfUnstrided(range, type, span);
        auto [last, isEmpty] = rangeLast(range, type);
        llvm::Value* isTooLong = irbuilder.CreateAnd(irbuilder.CreateNot(isEmpty), irbuilder.CreateICmpEQ(last, llvm::ConstantInt::getAllOnesValue(last->getType())));
        if (asFloat(type.element)) isTooLong = irbuilder.CreateOr(isTooLong, rangeFlag(range, IsSaturated));
        trapIf(isTooLong, uncountable(last), span);
        return irbuilder.CreateSelect(isEmpty, llvm::ConstantInt::get(last->getType(), 0), irbuilder.CreateAdd(last, llvm::ConstantInt::get(last->getType(), 1)));
    }

    // a range's ith element, where i is below its length, worked out from its first and its stride, and for a range of runes past the surrogates it skips
    llvm::Value* rangeElement(llvm::Value* range, RangeSemaType& type, llvm::Value* i, Span span) {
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
    llvm::Value* emitRangeIndex(IndexExpr& index) {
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
    llvm::Value* rangeHas(llvm::Value* range, RangeSemaType& type, llvm::Value* x) {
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
    llvm::Value* compareRanges(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, RangeSemaType& type) {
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

    // builds an array literal's value, a constant when every element is one, which a global can start out holding, and otherwise one element at a time
    llvm::Value* emitPack(PackExpr& pack) {
        llvm::Type* type = lower(pack.type);
        std::vector<llvm::Value*> elements;
        bool isConstant = true;
        // a named pack's values run in the order they're written, and go in the fields they name, with defaults in the rest
        const PackLayout* layout = sema.layoutOf(&pack);
        if (layout) elements.resize(layout->positions.size() + layout->defaults.size());
        for (size_t i = 0; i < pack.elems.size(); i++) {
            llvm::Value* element = emitExpr(*pack.elems[i].value);
            if (layout) elements[layout->positions[i]] = element;
            else elements.push_back(element);
            isConstant = isConstant && llvm::isa<llvm::Constant>(element);
        }
        if (layout) {
            for (auto& [at, fallback] : layout->defaults) {
                elements[at] = emitExpr(*fallback);
                isConstant = isConstant && llvm::isa<llvm::Constant>(elements[at]);
            }
        }
        if (isConstant) {
            std::vector<llvm::Constant*> constants;
            for (auto* element : elements) constants.push_back(llvm::cast<llvm::Constant>(element));
            if (auto* tuple = llvm::dyn_cast<llvm::StructType>(type)) return llvm::ConstantStruct::get(tuple, constants);
            return llvm::ConstantArray::get(llvm::cast<llvm::ArrayType>(type), constants);
        }
        llvm::Value* value = llvm::PoisonValue::get(type);
        for (size_t i = 0; i < elements.size(); i++) value = irbuilder.CreateInsertValue(value, elements[i], {static_cast<unsigned>(i)});
        return value;
    }

    // compares two tuples element by element, with = or == on each, the way the whole comparison asks, stopping at the first pair that differs, where != and !== are the opposite of = and ==
    llvm::Value* compareTuples(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, TupleSemaType& tuple) {
        bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
        TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
        std::vector<std::pair<llvm::BasicBlock*, llvm::Value*>> decided;
        for (size_t i = 0; i < tuple.elements.size(); i++) {
            unsigned at = static_cast<unsigned>(i);
            llvm::Value* equal = compare(same, irbuilder.CreateExtractValue(lhs, {at}), irbuilder.CreateExtractValue(rhs, {at}), tuple.elements[i]);
            // comparing an element can take blocks of its own, so the pair is decided wherever that left off
            decided.push_back({irbuilder.GetInsertBlock(), equal});
            if (i + 1 == tuple.elements.size()) {
                irbuilder.CreateBr(done);
                break;
            }
            llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
            irbuilder.CreateCondBr(equal, next, done);
            irbuilder.SetInsertPoint(next);
        }
        irbuilder.SetInsertPoint(done);
        llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), decided.size(), "same");
        for (auto& [block, equal] : decided) result->addIncoming(equal, block);
        return isNegated ? irbuilder.CreateNot(result) : result;
    }

    // compares two arrays element by element, with = or == on each, the way the whole comparison asks, stopping at the first pair that differs, where != and !== are the opposite of = and ==
    llvm::Value* compareArrays(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, ArraySemaType& array) {
        bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
        TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
        llvm::Type* type = lower(&array);
        llvm::Type* elementType = lower(array.element);
        llvm::AllocaInst* left = makeAlloca(type, "left");
        llvm::AllocaInst* right = makeAlloca(type, "right");
        irbuilder.CreateStore(lhs, left);
        irbuilder.CreateStore(rhs, right);
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* entry = irbuilder.GetInsertBlock();
        llvm::BasicBlock* header = llvm::BasicBlock::Create(context, "compare.header", f);
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "compare.body", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(header);
        llvm::PHINode* i = irbuilder.CreatePHI(irbuilder.getInt64Ty(), 2, "i");
        i->addIncoming(irbuilder.getInt64(0), entry);
        irbuilder.CreateCondBr(irbuilder.CreateICmpULT(i, irbuilder.getInt64(array.size)), body, done);
        irbuilder.SetInsertPoint(body);
        llvm::Value* a = irbuilder.CreateLoad(elementType, irbuilder.CreateGEP(type, left, {irbuilder.getInt64(0), i}));
        llvm::Value* b = irbuilder.CreateLoad(elementType, irbuilder.CreateGEP(type, right, {irbuilder.getInt64(0), i}));
        llvm::Value* equal = compare(same, a, b, array.element);
        // comparing the elements can take blocks of its own, like a nested array's loop, so the pair is decided wherever that left off
        llvm::BasicBlock* decided = irbuilder.GetInsertBlock();
        llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "compare.next", f);
        irbuilder.CreateCondBr(equal, next, done);
        irbuilder.SetInsertPoint(next);
        i->addIncoming(irbuilder.CreateAdd(i, irbuilder.getInt64(1)), next);
        irbuilder.CreateBr(header);
        irbuilder.SetInsertPoint(done);
        llvm::PHINode* result = irbuilder.CreatePHI(irbuilder.getInt1Ty(), 2, "equal");
        result->addIncoming(irbuilder.getTrue(), header);
        result->addIncoming(irbuilder.getFalse(), decided);
        return isNegated ? irbuilder.CreateNot(result) : result;
    }

    // the source text of a span, which an assertion's trap message is
    std::string sourceText(Span span) {
        return std::string(manager.text().substr(span.start, span.length()));
    }

    // the source text of a span, quoted, for trap messages like 'x * y' overflowed i8
    std::string quoted(Span span) {
        return "'" + sourceText(span) + "'";
    }

    // emits + - or * on a trapping integer through an overflow intrinsic, which gives the result and whether it overflowed, and traps when it did
    llvm::Value* checked(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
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
    llvm::Value* divide(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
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
    llvm::Value* shift(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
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
    llvm::Value* intArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span) {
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
    llvm::Value* intCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type) {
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
    llvm::Value* intToInt(llvm::Value* value, IntSemaType& from, IntSemaType& to, Span span) {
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

    // the unsigned integer type a character is converted and compared as, which holds its code point: a char is 8 bits and a rune 32, named after the character, so a trap says which one a value didn't fit in
    IntSemaType charBits{8, false, false, "char"};
    IntSemaType runeBits{32, false, false, "rune"};
    IntSemaType& codePointOf(SemaType* type) {
        if (IntSemaType* integer = asInt(type)) return *integer;
        return static_cast<PrimitiveSemaType*>(type)->primitive == PrimitiveKind::Ascii ? charBits : runeBits;
    }

    // converts to or from a character as the integer holding its code point, where a value becoming a character also has to be one it can hold: a char is at most 7F, and a rune at most 10FFFF and not a surrogate, D800 to DFFF
    llvm::Value* convertCharacter(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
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

    // the unsigned byte a fool is compared as, where 0 stands for 0 and 255 for 1, so the steps compare in order
    IntSemaType foolBits{8, false, false, "fool"};
    // an address compares as an unsigned number
    IntSemaType addressBits{64, false, false, "addr"};

    // a fool's product, the byte nearest a * b / 255, worked out in 16 bits, where adding 127 before dividing rounds to the nearest step, and 255 being odd means there's never a tie
    llvm::Value* foolProduct(llvm::Value* lhs, llvm::Value* rhs) {
        llvm::Value* product = irbuilder.CreateMul(irbuilder.CreateZExt(lhs, irbuilder.getInt16Ty()), irbuilder.CreateZExt(rhs, irbuilder.getInt16Ty()));
        llvm::Value* rounded = irbuilder.CreateUDiv(irbuilder.CreateAdd(product, irbuilder.getInt16(127)), irbuilder.getInt16(255));
        return irbuilder.CreateTrunc(rounded, irbuilder.getInt8Ty());
    }

    // a tool's values as its byte, ordered the way && and || take them, false 0, indet 1, and true 2, so ! is 2 - x
    static constexpr uint8_t toolIndet = 1;
    static constexpr uint8_t toolTrue = 2;
    IntSemaType toolBits{8, false, false, "tool"};

    // a fool's or a tool's xor, max(min(a, !b), min(!a, b)), how much exactly one side holds, where a fool's ! is 255 - x, which is every bit flipped, and a tool's is 2 - x, so a tool's is indet when either side is
    llvm::Value* foolXor(llvm::Value* lhs, llvm::Value* rhs, bool isTool = false) {
        auto min = [&](llvm::Value* a, llvm::Value* b) { return irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umin, a, b); };
        auto flip = [&](llvm::Value* a) { return isTool ? irbuilder.CreateSub(irbuilder.getInt8(toolTrue), a) : irbuilder.CreateNot(a); };
        llvm::Value* onlyLeft = min(lhs, flip(rhs));
        llvm::Value* onlyRight = min(flip(lhs), rhs);
        return irbuilder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, onlyLeft, onlyRight);
    }

    // a double, NaN-free, which a fool becomes on its way to any float, since it holds every k / 255 closer than any narrower float can, so the value rounds only once, when it's narrowed
    FloatSemaType semaDouble{FloatFormat::Double, true, 53, 1.79769313486231570815e308L, "f64"};

    // converts to or from a fool: its raw byte is itself, a bool is 0 or 255, and a float is the byte over 255, where a float becoming a fool traps outside 0 to 1, NaN included, and otherwise rounds to the nearest step, halves going up
    llvm::Value* convertFool(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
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
    llvm::Value* convertTool(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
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
    llvm::Value* isNaN(llvm::Value* value) {
        return irbuilder.CreateFCmpUNO(value, value);
    }

    // emits + - * / or % on floats, where a NaN-free type checks every result for a NaN, which traps
    llvm::Value* floatArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type, Span span) {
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
    llvm::Value* floatCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type) {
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
    llvm::Value* intToFloat(llvm::Value* value, IntSemaType& from, llvm::Type* to) {
        return from.isSigned ? irbuilder.CreateSIToFP(value, to) : irbuilder.CreateUIToFP(value, to);
    }

    // traps when a NaN-carrying float that's becoming a NaN-free one holds a NaN, which is the one float conversion that can fail, since the NaN has nowhere to go
    void trapIfNaNInto(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span) {
        if (!from.isNanFree && to.isNanFree) trapIf(isNaN(value), quoted(span) + " is a NaN, which " + to.toString() + " can't hold", span);
    }

    // converts a float to an integer, rounding toward zero: a wrapping target saturates, so a value past either end becomes that end and a NaN becomes 0, and a trapping one traps on a NaN or a value past either end
    llvm::Value* floatToInt(llvm::Value* value, IntSemaType& to, Span span) {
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
    llvm::Value* floatToFloat(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span) {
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
    llvm::Function* fp8Conversion(const FloatSemaType& type, std::string_view direction, llvm::Type* result, llvm::Type* param) {
        std::string name = std::string("cheri_") + (type.format == FloatFormat::E4M3 ? "e4m3_" : "e5m2_") + std::string(direction);
        return llvm::cast<llvm::Function>(module->getOrInsertFunction(name, llvm::FunctionType::get(result, {param}, false)).getCallee());
    }

    // turns an FP8 byte into the f32 it stands for, which holds every FP8 value exactly
    llvm::Value* widen(llvm::Value* byte, FloatSemaType& type) {
        return irbuilder.CreateCall(fp8Conversion(type, "widen", irbuilder.getFloatTy(), irbuilder.getInt8Ty()), {byte});
    }

    // turns any float into the nearest FP8 byte through a double, which holds every f32 and f64 exactly so they round only once, where a NaN-free f8 traps when the value was past its range, since E4M3 has no infinity to overflow into and makes a NaN instead
    llvm::Value* narrow(llvm::Value* value, FloatSemaType& type, Span span) {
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
    llvm::Value* arithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type, Span span) {
        if (isFool(type)) return foolProduct(lhs, rhs);
        if (FloatSemaType* floating = asFloat(type)) {
            if (!isFp8(*floating)) return floatArithmetic(op, lhs, rhs, *floating, span);
            return narrow(floatArithmetic(op, widen(lhs, *floating), widen(rhs, *floating), *floating, span), *floating, span);
        }
        return intArithmetic(op, lhs, rhs, *asInt(type), span);
    }

    // emits one built-in comparison on two values of the same type, where FP8's = and != compare its bytes and everything else compares in f32, a character compares as its code point, a fool as its byte, and a bool, the one other type that's compared, only has equality, and its bits are its value
    llvm::Value* compare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type) {
        if (SumSemaType* sum = asSum(type); sum && !sum->isEnum()) return compareSums(op, lhs, rhs, *sum);
        if (ArraySemaType* array = asArray(type)) return compareArrays(op, lhs, rhs, *array);
        if (TupleSemaType* tuple = asTuple(type)) return compareTuples(op, lhs, rhs, *tuple);
        if (HandleSemaType* handle = asHandle(type)) return compareHandles(op, lhs, rhs, *handle);
        if (asAddress(type)) return compareAddresses(op, lhs, rhs);
        if (RangeSemaType* range = asRange(type)) return compareRanges(op, lhs, rhs, *range);
        if (FloatSemaType* floating = asFloat(type)) {
            if (!isFp8(*floating)) return floatCompare(op, lhs, rhs, *floating);
            if (op == TokenKind::Eq) return irbuilder.CreateICmpEQ(lhs, rhs);
            if (op == TokenKind::Ne) return irbuilder.CreateICmpNE(lhs, rhs);
            return floatCompare(op, widen(lhs, *floating), widen(rhs, *floating), *floating);
        }
        if (asInt(type) || isCharacter(type)) return intCompare(op, lhs, rhs, codePointOf(type));
        if (isFool(type)) return intCompare(op, lhs, rhs, foolBits);
        if (isTool(type)) return intCompare(op, lhs, rhs, toolBits);
        return op == TokenKind::Eq || op == TokenKind::EqEq ? irbuilder.CreateICmpEQ(lhs, rhs) : irbuilder.CreateICmpNE(lhs, rhs);
    }

    // compares two values of a sum: equal when they hold the same variant and its payloads are equal value by value, with the same operator, so = compares them bit for bit and == by value
    llvm::Value* compareSums(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SumSemaType& sum) {
        bool isNegated = op == TokenKind::Ne || op == TokenKind::NeEq;
        TokenKind same = op == TokenKind::Eq || op == TokenKind::Ne ? TokenKind::Eq : TokenKind::EqEq;
        llvm::Value* tag = tagOf(sum, lhs);
        llvm::AllocaInst* result = makeAlloca(irbuilder.getInt1Ty(), "equal");
        irbuilder.CreateStore(irbuilder.CreateICmpEQ(tag, tagOf(sum, rhs)), result);
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* payloads = llvm::BasicBlock::Create(context, "compare.payloads", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "compare.done", f);
        irbuilder.CreateCondBr(irbuilder.CreateLoad(irbuilder.getInt1Ty(), result), payloads, done);
        irbuilder.SetInsertPoint(payloads);
        // the variant both hold decides which payloads there are to compare
        llvm::SwitchInst* which = irbuilder.CreateSwitch(tag, done, sum.variants.size());
        for (size_t i = 0; i < sum.variants.size(); i++) {
            auto& elements = sum.variants[i].elements;
            if (elements.empty()) continue;
            llvm::BasicBlock* block = llvm::BasicBlock::Create(context, "compare." + sum.variants[i].name, f, done);
            which->addCase(llvm::ConstantInt::get(tagType(sum), i), block);
            irbuilder.SetInsertPoint(block);
            llvm::Value* left = payloadOf(sum, lhs, i);
            llvm::Value* right = payloadOf(sum, rhs, i);
            llvm::Value* equal = irbuilder.getTrue();
            for (size_t j = 0; j < elements.size(); j++) {
                unsigned at = static_cast<unsigned>(j);
                equal = irbuilder.CreateAnd(equal, compare(same, irbuilder.CreateExtractValue(left, {at}), irbuilder.CreateExtractValue(right, {at}), elements[j]));
            }
            irbuilder.CreateStore(equal, result);
            irbuilder.CreateBr(done);
        }
        irbuilder.SetInsertPoint(done);
        llvm::Value* equal = irbuilder.CreateLoad(irbuilder.getInt1Ty(), result);
        return isNegated ? irbuilder.CreateNot(equal) : equal;
    }

    // the type a value has once it's flowed where it goes, which is the Maybe it's wrapped in, if it is
    SemaType* flowedType(const Expr& e) {
        if (auto wraps = sema.wrapsOf(&e)) return wraps->back();
        return e.type;
    }

    // negates a number: a float flips its sign bit, which for FP8 is the byte's top bit, and never makes a NaN, a wrapping integer wraps, and a trapping one is 0 - x through the checked subtraction, since only the minimum overflows
    llvm::Value* negate(llvm::Value* value, SemaType* type, Span span) {
        if (FloatSemaType* floating = asFloat(type)) return isFp8(*floating) ? irbuilder.CreateXor(value, 0x80) : irbuilder.CreateFNeg(value);
        IntSemaType& integer = *asInt(type);
        if (integer.isWrapping) return irbuilder.CreateNeg(value);
        return checked(TokenKind::Minus, llvm::ConstantInt::get(value->getType(), 0), value, integer, span);
    }

    // converts between any two numbers, a character and an integer, or a fool and a float, a byte, or a bool, by whether each side is an integer or a float, where a character converts as the integer holding its code point, FP8 is widened to f32 before it converts to anything, and anything converting to FP8 becomes a double first and is narrowed from there
    llvm::Value* convert(llvm::Value* value, SemaType* from, SemaType* to, Span span) {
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
    llvm::Value* floatConstant(const llvm::APFloat& value, FloatSemaType& type) {
        if (isFp8(type)) return irbuilder.getInt(value.bitcastToAPInt());
        return llvm::ConstantFP::get(context, value);
    }

    // emits an integer literal as a constant of its type, which sema made sure it fits in, or as a float when it stands for one, which sema made sure it's exact in
    llvm::Value* emitIntLiteral(IntLiteralExpr& literal) {
        auto [radix, digits] = literalDigits(literal.literal);
        // a fool literal is 0 or 1, which are its bytes 0 and 255
        if (isFool(literal.type)) return irbuilder.getInt8(llvm::APInt(128, digits, radix).isZero() ? 0 : 255);
        if (FloatSemaType* floating = asFloat(literal.type)) {
            llvm::APFloat value(semantics(floating->format));
            // the value is exact, so converting it can't round
            (void)value.convertFromAPInt(llvm::APInt(128, digits, radix), false, llvm::APFloat::rmNearestTiesToEven);
            return floatConstant(value, *floating);
        }
        return irbuilder.getInt(llvm::APInt(asInt(literal.type)->bits, digits, radix));
    }

    // emits a float literal as a constant in its type's encoding, rounding to nearest even, where a hex, octal, or binary literal is first turned into a hex float with an exponent, which APFloat reads exactly: 0o7.4 is 0x3cp-3
    llvm::Value* emitFloatLiteral(FloatLiteralExpr& literal) {
        // nan is a quiet NaN, which is 0x7F in either FP8 encoding
        if (literal.isNan) {
            FloatSemaType& type = *asFloat(literal.type);
            if (isFp8(type)) return irbuilder.getInt8(0x7F);
            return llvm::ConstantFP::getNaN(lower(literal.type));
        }
        auto [radix, digits] = literalDigits(literal.literal);
        std::string text = digits;
        if (radix != 10) {
            // every digit is a whole number of bits, so the digits read as one integer and the point moves to an exponent: each digit after it is worth bitsPerDigit fewer bits
            unsigned bitsPerDigit = radix == 16 ? 4 : radix == 8 ? 3 : 1;
            size_t point = digits.find('.');
            std::string whole = digits.substr(0, point) + digits.substr(point + 1);
            int exponent = -static_cast<int>((digits.size() - point - 1) * bitsPerDigit);
            llvm::APInt mantissa(whole.size() * bitsPerDigit, whole, radix);
            text = "0x" + llvm::toString(mantissa, 16, false) + "p" + std::to_string(exponent);
        }
        // a fool literal is read as a double and rounds to the nearest of its steps, halves going up, the same as converting a float
        if (isFool(literal.type)) {
            llvm::APFloat value(llvm::APFloat::IEEEdouble());
            llvm::Expected<llvm::APFloat::opStatus> status = value.convertFromString(text, llvm::APFloat::rmNearestTiesToEven);
            if (!status) {
                llvm::consumeError(status.takeError());
                llvm_unreachable("sema accepted a float literal APFloat can't read");
            }
            return irbuilder.getInt8(static_cast<uint8_t>(std::lround(value.convertToDouble() * 255.0)));
        }
        FloatSemaType& type = *asFloat(literal.type);
        llvm::APFloat value(semantics(type.format));
        // sema made sure the text is a valid literal in range, so APFloat failing to read it is a codegen bug
        llvm::Expected<llvm::APFloat::opStatus> status = value.convertFromString(text, llvm::APFloat::rmNearestTiesToEven);
        if (!status) {
            llvm::consumeError(status.takeError());
            llvm_unreachable("sema accepted a float literal APFloat can't read");
        }
        return floatConstant(value, type);
    }

    // a && b only evaluates b when a doesn't already decide the answer, and neither does a || b, so the right side gets its own block and a phi picks the answer: a bool decides at false for && and true for ||, and a fool or a tool at its lowest for && and its highest for ||, the only values whose minimum or maximum doesn't depend on b, and either way the answer that's decided is a itself, where a is already emitted, so a compound assignment can pass in the place's value
    llvm::Value* shortCircuit(bool isAnd, llvm::Value* lhs, SemaType* type, Expr& rhsExpr) {
        bool isFuzzy = isFool(type) || isTool(type);
        uint8_t top = isTool(type) ? toolTrue : 255;
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* rhsBlock = llvm::BasicBlock::Create(context, isAnd ? "and.rhs" : "or.rhs", f);
        llvm::BasicBlock* end = llvm::BasicBlock::Create(context, isAnd ? "and.end" : "or.end", f);
        // the block the left side finished in, which isn't always where it started
        llvm::BasicBlock* lhsEnd = irbuilder.GetInsertBlock();
        llvm::Value* isDecided = isFuzzy ? irbuilder.CreateICmpEQ(lhs, irbuilder.getInt8(isAnd ? 0 : top)) : isAnd ? irbuilder.CreateNot(lhs) : lhs;
        irbuilder.CreateCondBr(isDecided, end, rhsBlock);
        irbuilder.SetInsertPoint(rhsBlock);
        llvm::Value* rhs = withTemporaries([&] { return emitExpr(rhsExpr); });
        // a fool's and a tool's && is the minimum and || the maximum, and a bool's answer is just b
        if (isFuzzy) rhs = irbuilder.CreateBinaryIntrinsic(isAnd ? llvm::Intrinsic::umin : llvm::Intrinsic::umax, lhs, rhs);
        llvm::BasicBlock* rhsEnd = irbuilder.GetInsertBlock();
        irbuilder.CreateBr(end);
        irbuilder.SetInsertPoint(end);
        llvm::PHINode* phi = irbuilder.CreatePHI(lhs->getType(), 2);
        phi->addIncoming(lhs, lhsEnd);
        phi->addIncoming(rhs, rhsEnd);
        return phi;
    }

    // a ^^ b, which always evaluates both sides: a bool's is xor, and a fool's and a tool's are their own
    llvm::Value* exclusiveOr(llvm::Value* lhs, llvm::Value* rhs, SemaType* type) {
        if (isTool(type)) return foolXor(lhs, rhs, true);
        return isFool(type) ? foolXor(lhs, rhs) : irbuilder.CreateXor(lhs, rhs);
    }

    // emits a conversion, a type called on one value: i8(x), and x |> i8
    llvm::Value* emitConversion(Expr& callee, Expr& arg, Span span) {
        return convert(emitExpr(arg), arg.type, callee.type, span);
    }

    // checks whether a callee is a method, a member with no object of its own or one called on it, xs.len() or xs |> .len, which sema made sure is one of the built-in protocols' methods
    bool isMethod(const Expr& callee) {
        return callee.kind == ExprKind::Member;
    }

    // calls a built-in method on its object with the rest of its arguments: len, an array's length, which a fixed array's type knows, where the array is still evaluated for whatever it does, and an array on the heap holds beside its elements' address, or a range's, and a range's has
    llvm::Value* emitMethod(const Expr& callee, Expr& object, const std::vector<Expr*>& args, Span span) {
        std::string_view name = static_cast<const MemberExpr&>(callee).field;
        llvm::Value* value = emitExpr(object);
        if (RangeSemaType* range = asRange(object.type)) {
            if (name == "has") return rangeHas(value, *range, emitExpr(*args[0]));
            return rangeLength(value, *range, span);
        }
        if (asHeapArray(object.type)) return irbuilder.CreateExtractValue(value, {1});
        return irbuilder.getInt64(asArray(object.type)->size);
    }

    // the elements an array holds, fixed or on the heap, or null for anything else
    SemaType* arrayElement(SemaType* type) {
        if (ArraySemaType* fixed = asArray(type)) return fixed->element;
        if (HandleSemaType* heap = asHeapArray(type)) return heap->element;
        return nullptr;
    }

    // converts one kind of string into another on the heap, arr[rune](s), arr[i8u](r), or arr[ascii](s), through the runtime, which traps on bytes that aren't valid UTF-8 or a character past ASCII, where chars become bytes by a copy, since they already are bytes, or returns null when the call isn't a conversion
    llvm::Value* convertString(const std::vector<Expr*>& args, HandleSemaType& handle, Span span) {
        if (args.size() != 1 || handle.handle != HandleKind::Array) return nullptr;
        SemaType* from = arrayElement(args[0]->type);
        auto isText = [&](SemaType* element) { return isCharacter(element) || element == sema.intType("i8u"); };
        if (!from || from == handle.element || !isText(from) || !isText(handle.element)) return nullptr;
        llvm::Value* value = emitExpr(*args[0]);
        llvm::Value* data;
        llvm::Value* length;
        if (ArraySemaType* fixed = asArray(args[0]->type)) {
            llvm::AllocaInst* slot = makeAlloca(lower(fixed), "converted");
            irbuilder.CreateStore(value, slot);
            data = slot;
            length = irbuilder.getInt64(fixed->size);
        } else {
            data = irbuilder.CreateExtractValue(value, {0});
            length = irbuilder.CreateExtractValue(value, {1});
        }
        llvm::Type* i64 = irbuilder.getInt64Ty();
        llvm::Type* ptr = irbuilder.getPtrTy();
        uint64_t line = manager.getLineCol(span.start).line;
        llvm::Value* full = irbuilder.CreateGlobalString("out of memory making " + quoted(span));
        bool isRunes = from == sema.runeType();
        bool toRunes = handle.element == sema.runeType();
        bool toChars = isCharacter(handle.element) && !toRunes;
        // chars are already bytes, so they're copied as they are
        if (!isRunes && !toRunes && !toChars) {
            llvm::Value* memory = allocate(length, irbuilder.getInt8Ty(), false, span);
            irbuilder.CreateMemCpy(memory, llvm::MaybeAlign(), data, llvm::MaybeAlign(), length);
            return heapArray(lower(&handle), memory, length);
        }
        if (toChars) {
            auto convert = module->getOrInsertFunction("cheri_to_ascii", llvm::FunctionType::get(ptr, {ptr, i64, i64, ptr, ptr, i64}, false));
            llvm::Value* bad = irbuilder.CreateGlobalString(quoted(span) + " isn't ASCII");
            llvm::Value* memory = irbuilder.CreateCall(convert, {data, length, irbuilder.getInt64(isRunes ? 4 : 1), full, bad, irbuilder.getInt64(line)});
            return heapArray(lower(&handle), memory, length);
        }
        llvm::AllocaInst* count = makeAlloca(i64, "count");
        llvm::Value* memory;
        if (toRunes) {
            auto decode = module->getOrInsertFunction("cheri_decode_utf8", llvm::FunctionType::get(ptr, {ptr, i64, ptr, ptr, ptr, i64}, false));
            llvm::Value* bad = irbuilder.CreateGlobalString(quoted(span) + " isn't valid UTF-8");
            memory = irbuilder.CreateCall(decode, {data, length, count, full, bad, irbuilder.getInt64(line)});
        } else {
            auto encode = module->getOrInsertFunction("cheri_encode_utf8", llvm::FunctionType::get(ptr, {ptr, i64, ptr, ptr, i64}, false));
            memory = irbuilder.CreateCall(encode, {data, length, count, full, irbuilder.getInt64(line)});
        }
        return heapArray(lower(&handle), memory, irbuilder.CreateLoad(i64, count));
    }

    // makes an array or a pointer by calling its type: ptr[T](v) puts v in memory of its own, arr[T](xs) puts a fixed array's elements there, and arr[n, T](...) makes n zeroed elements, which is every type's default, n uninitialized ones, or n deep copies of a fill, as a fixed array when sema folded n, and on the heap otherwise, where a handle sema found never outlives its function goes in the function's frame instead, as many elements as sema folded
    llvm::Value* emitMake(Expr& made, Expr& callee, const std::vector<Expr*>& args, Span span) {
        bool isOnStack = sema.isOnStack(&made);
        auto memoryFor = [&](llvm::Type* element, llvm::Value* count, bool isZeroed) -> llvm::Value* {
            if (!isOnStack) return allocate(count, element, isZeroed, span);
            llvm::AllocaInst* slot = makeAlloca(llvm::ArrayType::get(element, sema.stackCount(&made)), "stacked");
            if (isZeroed) irbuilder.CreateStore(llvm::Constant::getNullValue(slot->getAllocatedType()), slot);
            return slot;
        };
        // the length of an arr[n, T](...) on the heap, then its fill, in the order they're written, both before the memory they go in, the way a call's arguments are, where a fill that's a constant of all zero bits, like 0, 0.0, or false, is the same as the default, so the memory starts out zeroed and nothing has to fill it, and _ leaves it as it is
        llvm::Value* fill = nullptr;
        bool isZeroed = args.empty();
        auto& written = *static_cast<TypeExprExpr&>(callee).typeExpr;
        bool isSized = written.kind == TypeKind::Handle && static_cast<const HandleType&>(written).arg.has_value();
        llvm::Value* length = isSized && !asArray(callee.type) ? irbuilder.CreateZExt(emitExpr(*sema.lengthOf(&callee)), irbuilder.getInt64Ty()) : nullptr;
        if (isSized && !args.empty() && args[0]->kind != ExprKind::Wildcard) {
            fill = emitExpr(*args[0]);
            auto* constant = llvm::dyn_cast<llvm::Constant>(fill);
            isZeroed = constant && constant->isNullValue();
        }
        // a deep copy of the fill in each of count elements from the address memory on, unless the memory started out zeroed or there's no fill
        auto fillIn = [&](llvm::Value* memory, llvm::Value* count, SemaType* element) {
            if (!fill || isZeroed) return;
            llvm::Type* type = lower(element);
            forEach(count, [&](llvm::Value* i) { irbuilder.CreateStore(copy(fill, element, span), irbuilder.CreateGEP(type, memory, i)); });
        };
        if (ArraySemaType* fixed = asArray(callee.type)) {
            llvm::AllocaInst* slot = makeAlloca(lower(fixed), "made");
            if (isZeroed) irbuilder.CreateStore(llvm::Constant::getNullValue(lower(fixed)), slot);
            fillIn(irbuilder.CreateGEP(lower(fixed), slot, {irbuilder.getInt64(0), irbuilder.getInt64(0)}), irbuilder.getInt64(fixed->size), fixed->element);
            return irbuilder.CreateLoad(lower(fixed), slot);
        }
        auto& handle = *asHandle(callee.type);
        llvm::Type* element = lower(handle.element);
        if (llvm::Value* converted = isSized ? nullptr : convertString(args, handle, span)) return converted;
        if (handle.handle == HandleKind::Pointer) {
            llvm::Value* value = emitExpr(*args[0]);
            llvm::Value* memory = memoryFor(element, irbuilder.getInt64(1), false);
            irbuilder.CreateStore(value, memory);
            return memory;
        }
        if (!args.empty() && asArray(args[0]->type)) {
            llvm::Value* value = emitExpr(*args[0]);
            llvm::Value* size = irbuilder.getInt64(asArray(args[0]->type)->size);
            llvm::Value* memory = memoryFor(element, size, false);
            irbuilder.CreateStore(value, memory);
            return heapArray(lower(&handle), memory, size);
        }
        llvm::Value* memory = memoryFor(element, length, isZeroed);
        fillIn(memory, length, handle.element);
        return heapArray(lower(&handle), memory, length);
    }

    // the name a call calls, which is inside the brackets a generic's types are written in, f[i64](x)
    IdentifierExpr& calledName(Expr& callee) {
        if (callee.kind == ExprKind::Index) return static_cast<IdentifierExpr&>(*static_cast<IndexExpr&>(callee).object);
        return static_cast<IdentifierExpr&>(callee);
    }

    // the function a call or a pipe calls by name, when it yields a view, or null for anything else
    Symbol* viewCallee(Expr& e) {
        Expr* callee = nullptr;
        if (e.kind == ExprKind::Call) callee = static_cast<CallExpr&>(e).callee.get();
        if (e.kind == ExprKind::Pipe) {
            auto& pipe = static_cast<PipeExpr&>(e);
            callee = pipe.op.kind == TokenKind::PipeFwd ? pipe.rhs.get() : pipe.lhs.get();
            if (callee->kind == ExprKind::Call) callee = static_cast<CallExpr&>(*callee).callee.get();
        }
        if (callee != nullptr && callee->kind == ExprKind::Index) callee = static_cast<IndexExpr&>(*callee).object.get();
        if (callee == nullptr || callee->kind != ExprKind::Identifier) return nullptr;
        Symbol* function = static_cast<IdentifierExpr&>(*callee).decl;
        if (function == nullptr || function->kind != SymbolKind::Function) return nullptr;
        return asView(static_cast<FunctionSemaType*>(function->type)->returns) ? function : nullptr;
    }

    // a call's value when the function yields a view, which reads what it views, since a view reads as the thing it views, or the value it yields otherwise
    llvm::Value* readView(Expr& e, llvm::Value* result) {
        if (result == nullptr || !viewCallee(e)) return result;
        return irbuilder.CreateLoad(lower(e.type), result);
    }

    // the address a call that yields a view yields, which is the place it views
    llvm::Value* emitView(Expr& e, Symbol* function) {
        std::vector<Expr*> written;
        std::vector<Expr*>* inputs;
        if (e.kind == ExprKind::Call) {
            auto& call = static_cast<CallExpr&>(e);
            for (auto& arg : call.args) written.push_back(arg.value.get());
            inputs = &call.inputs;
        } else {
            auto& pipe = static_cast<PipeExpr&>(e);
            bool isForward = pipe.op.kind == TokenKind::PipeFwd;
            Expr* callee = isForward ? pipe.rhs.get() : pipe.lhs.get();
            written.push_back(isForward ? pipe.lhs.get() : pipe.rhs.get());
            if (callee->kind == ExprKind::Call) {
                for (auto& arg : static_cast<CallExpr&>(*callee).args) written.push_back(arg.value.get());
            }
            inputs = &pipe.inputs;
        }
        Located located(irbuilder, debug.get(), e.span);
        return emitArguments(function, written, *inputs, e);
    }

    // calls a function by name: the arguments are evaluated in the order they're written, then each input that didn't get one takes its default, which is a call of its own on the inputs before it, in order
    llvm::Value* emitArguments(Symbol* function, std::vector<Expr*> written, const std::vector<Expr*>& inputs, Expr& call) {
        Expr* callExpr = &call;
        Span callSpan = call.span;
        std::sort(written.begin(), written.end(), [](Expr* a, Expr* b) { return a->span.start < b->span.start; });
        std::unordered_map<Expr*, llvm::Value*> values;
        auto& params = static_cast<FunctionSemaType*>(function->type)->params;
        for (Expr* arg : written) {
            // an input that's a view gets the address of the place it's given, or of a slot holding a value that isn't one
            size_t slot = std::find(inputs.begin(), inputs.end(), arg) - inputs.begin();
            // a fixed array lent as an array on the heap is a handle made for the call, which a view input gets the address of
            if (sema.isLent(arg)) {
                auto& levels = function->function->inputs[slot].decl->mutability;
                llvm::Value* handle = lend(*arg, levels.size() > 1 && levels[1]);
                llvm::AllocaInst* held = makeAlloca(handle->getType(), "lent");
                irbuilder.CreateStore(handle, held);
                values[arg] = held;
                // only a name is lent to be written, so its guards are its own, and the array's, when its type has a predicate
                if (stripped(arg)->kind == ExprKind::Identifier) argumentGuards[arg] = guardWhole(placeAddress(*arg), arg->type, arg->span, rootGuards(*arg));
                continue;
            }
            if (slot < params.size() && asView(params[slot])) {
                // a view of something with a predicate that isn't the input's type, like a refinement lent as its base, guards it too
                auto [address, guards] = guardedPlace(*arg, unview(params[slot]) != arg->type);
                values[arg] = address;
                argumentGuards[arg] = guards;
                continue;
            }
            values[arg] = emitExpr(*arg);
        }
        std::vector<llvm::Value*> args;
        for (size_t i = 0; i < inputs.size(); i++) {
            if (inputs[i]) {
                args.push_back(values[inputs[i]]);
                continue;
            }
            // a default that owns something and goes to an input that borrows it is the call's temporary, freed with the rest of its statement's
            auto& input = function->function->inputs[i];
            args.push_back(emitCall(defaults[&input], args));
            SemaType* type = unview(params[i]);
            if (asView(params[i])) {
                llvm::AllocaInst* held = makeAlloca(lower(type), "default");
                irbuilder.CreateStore(args.back(), held);
                args.back() = held;
            }
            if (owns(type) && !input.decl->isOwned && !temporaries.empty()) temporaries.back().push_back({args.back(), type, false});
        }
        // each view input's guards follow the inputs, where a default's have none
        std::vector<llvm::Value*> guards;
        for (size_t i = 0; i < inputs.size(); i++) {
            if (!asView(params[i])) continue;
            auto found = inputs[i] ? argumentGuards.find(inputs[i]) : argumentGuards.end();
            guards.push_back(found != argumentGuards.end() ? found->second : noGuard());
        }
        // a view the call yields could be inside of any argument it views, and anything outside it
        llvm::Value* yielded = noGuard();
        if (asView(static_cast<FunctionSemaType*>(function->type)->returns)) {
            for (Expr* arg : written) {
                auto found = argumentGuards.find(arg);
                if (found == argumentGuards.end()) continue;
                // a lent array's value is the handle made for the call, whose guards already have the array's own
                yielded = joinGuards(yielded, sema.isLent(arg) ? found->second : guardWhole(values[arg], arg->type, arg->span, found->second));
            }
            calledGuards[callExpr] = yielded;
        }
        for (Expr* arg : written) argumentGuards.erase(arg);
        bool isExtern = function->function->body == nullptr;
        if (!isExtern) args.insert(args.end(), guards.begin(), guards.end());
        llvm::Value* result = emitCall(functionOf(function), args);
        // an extern can't check what its inputs are inside of, so its caller does once it returns
        if (isExtern) {
            for (llvm::Value* chain : guards) checkGuards(chain, callSpan);
        }
        return result;
    }

    // calls a function, where a void function's call has no value
    llvm::Value* emitCall(llvm::Function* f, std::vector<llvm::Value*> args) {
        llvm::Value* result = irbuilder.CreateCall(f, args);
        return f->getReturnType()->isVoidTy() ? nullptr : result;
    }

    // traps unless a value holds a type's predicate, a refinement's or a product's invariant, where span is what the message calls the value
    void checkRefinement(llvm::Value* value, NamedSemaType& refinement, Span span) {
        if (refinement.predicate == nullptr || refinement.binder == nullptr) return;
        llvm::AllocaInst* slot = makeAlloca(value->getType(), "checked");
        irbuilder.CreateStore(value, slot);
        llvm::Value* holds = irbuilder.CreateCall(holdsFunction(refinement), {slot});
        trapIf(irbuilder.CreateNot(holds), brokenMessage(span, refinement), span);
    }

    // what a trap says about a value that doesn't hold its type's predicate
    std::string brokenMessage(Span span, NamedSemaType& named) {
        return brokenMessage(quoted(span), named);
    }
    std::string brokenMessage(const std::string& what, NamedSemaType& named) {
        return what + " isn't a " + named.name + ", since it doesn't hold " + quoted(named.predicate->span);
    }

    // the function that tells whether the value at an address holds a type's predicate, which is defined once every function is, so the predicate runs in a function of its own wherever it's checked
    llvm::Function* holdsFunction(NamedSemaType& named) {
        auto found = holdsFunctions.find(&named);
        if (found != holdsFunctions.end()) return found->second;
        auto* type = llvm::FunctionType::get(irbuilder.getInt1Ty(), {irbuilder.getPtrTy()}, false);
        llvm::Function* f = llvm::Function::Create(type, llvm::Function::InternalLinkage, symbolPrefix + "." + named.name + ".holds", *module);
        holdsOrder.push_back(&named);
        return holdsFunctions[&named] = f;
    }
    std::unordered_map<NamedSemaType*, llvm::Function*> holdsFunctions;
    std::vector<NamedSemaType*> holdsOrder;

    // emits a predicate's function, with the predicate's name for the value holding the address it's given, where defining one can need another, for a product holding a refined field
    void defineHolds(NamedSemaType& named) {
        llvm::Function* f = holdsFunctions.at(&named);
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
        beginFunction(f, nullptr, {}, named.predicate->span, true);
        llvm::AllocaInst* slot = makeAlloca(lower(named.binder->type), named.binder->name);
        irbuilder.CreateStore(irbuilder.CreateLoad(lower(named.binder->type), f->getArg(0)), slot);
        locals[named.binder] = slot;
        llvm::Value* holds = withTemporaries([&] { return emitExpr(*named.predicate); });
        Located located(irbuilder, debug.get(), named.predicate->span);
        if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateRet(holds);
        endFunction();
    }

    // a guard says what a view is inside of that has a predicate, which writing through the view can break: the object's address, its predicate's function, the trap's message, and the guards outside it, where a guard with no object joins two chains, for a view a call yields from more than one input
    llvm::StructType* guardType() {
        return llvm::StructType::get(context, {irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy(), irbuilder.getPtrTy()});
    }

    // makes a guard for an object with a predicate, in front of the chain outside it
    llvm::Value* makeGuard(llvm::Value* object, NamedSemaType& named, const std::string& message, llvm::Value* outside) {
        llvm::StructType* type = guardType();
        llvm::AllocaInst* guard = makeAlloca(type, "guard");
        irbuilder.CreateStore(object, irbuilder.CreateStructGEP(type, guard, 0));
        irbuilder.CreateStore(holdsFunction(named), irbuilder.CreateStructGEP(type, guard, 1));
        irbuilder.CreateStore(irbuilder.CreateGlobalString(message), irbuilder.CreateStructGEP(type, guard, 2));
        irbuilder.CreateStore(outside, irbuilder.CreateStructGEP(type, guard, 3));
        irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 4));
        return guard;
    }

    // joins two chains of guards, so both are checked, where an empty one joins as the other
    llvm::Value* joinGuards(llvm::Value* a, llvm::Value* b) {
        if (llvm::isa<llvm::ConstantPointerNull>(a)) return b;
        if (llvm::isa<llvm::ConstantPointerNull>(b)) return a;
        llvm::StructType* type = guardType();
        llvm::AllocaInst* guard = makeAlloca(type, "guards");
        irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 0));
        irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 1));
        irbuilder.CreateStore(noGuard(), irbuilder.CreateStructGEP(type, guard, 2));
        irbuilder.CreateStore(a, irbuilder.CreateStructGEP(type, guard, 3));
        irbuilder.CreateStore(b, irbuilder.CreateStructGEP(type, guard, 4));
        return guard;
    }

    // the chain with no guards in it
    llvm::Constant* noGuard() {
        return llvm::ConstantPointerNull::get(irbuilder.getPtrTy());
    }

    // checks every guard in a chain after a write, trapping at the write's line with the first one that doesn't hold
    void checkGuards(llvm::Value* chain, Span span) {
        if (llvm::isa<llvm::ConstantPointerNull>(chain)) return;
        irbuilder.CreateCall(guardsFunction(), {chain, irbuilder.getInt64(manager.getLineCol(span.start).line)});
    }

    // the function that walks a chain of guards, cheri.guards, which checks each object, then the chains it joins, outside in
    llvm::Function* guardsFunction() {
        std::string name = symbolPrefix + ".guards";
        if (llvm::Function* existing = module->getFunction(name)) return existing;
        auto* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getPtrTy(), irbuilder.getInt64Ty()}, false);
        llvm::Function* f = llvm::Function::Create(type, llvm::Function::InternalLinkage, name, *module);
        llvm::IRBuilder<> b(context);
        llvm::BasicBlock* entry = llvm::BasicBlock::Create(context, "entry", f);
        llvm::BasicBlock* visit = llvm::BasicBlock::Create(context, "visit", f);
        llvm::BasicBlock* check = llvm::BasicBlock::Create(context, "check", f);
        llvm::BasicBlock* fail = llvm::BasicBlock::Create(context, "fail", f);
        llvm::BasicBlock* onward = llvm::BasicBlock::Create(context, "onward", f);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", f);
        llvm::StructType* guard = guardType();
        llvm::Value* line = f->getArg(1);
        b.SetInsertPoint(entry);
        b.CreateBr(visit);
        b.SetInsertPoint(visit);
        llvm::PHINode* at = b.CreatePHI(b.getPtrTy(), 2);
        at->addIncoming(f->getArg(0), entry);
        b.CreateCondBr(b.CreateIsNull(at), done, check);
        b.SetInsertPoint(check);
        llvm::Value* object = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 0));
        llvm::Value* holds = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 1));
        // a guard that joins two chains has no object of its own
        llvm::BasicBlock* test = llvm::BasicBlock::Create(context, "test", f, fail);
        b.CreateCondBr(b.CreateIsNull(object), onward, test);
        b.SetInsertPoint(test);
        llvm::Value* isHeld = b.CreateCall(llvm::FunctionType::get(b.getInt1Ty(), {b.getPtrTy()}, false), holds, {object});
        b.CreateCondBr(isHeld, onward, fail);
        b.SetInsertPoint(fail);
        b.CreateCall(trap(), {b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 2)), line});
        b.CreateUnreachable();
        b.SetInsertPoint(onward);
        b.CreateCall(f, {b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 4)), line});
        at->addIncoming(b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(guard, at, 3)), onward);
        b.CreateBr(visit);
        b.SetInsertPoint(done);
        b.CreateRetVoid();
        return f;
    }

    // the address of a tuple's, a record's, or a fixed array's part at a position known when the program compiles, which is a field of a struct or an element of an array, by how the type is laid out
    llvm::Value* partAt(SemaType* type, llvm::Value* address, size_t index) {
        llvm::Type* layout = lower(type);
        if (layout->isStructTy()) return irbuilder.CreateStructGEP(layout, address, static_cast<unsigned>(index));
        return irbuilder.CreateGEP(layout, address, {irbuilder.getInt64(0), irbuilder.getInt64(index)});
    }

    // emits an expression into the current block and returns its value, or null for void and never, which have none, where an owning value nothing moves is its statement's to free
    llvm::Value* emitExpr(Expr& e) {
        llvm::Value* value = emitValue(e);
        if (auto checks = sema.refinementsOf(&e); checks && value) {
            for (NamedSemaType* refinement : *checks) checkRefinement(value, *refinement, e.span);
        }
        if (value && sema.isTemporary(&e) && !temporaries.empty()) temporaries.back().push_back({value, e.type, sema.isOnStack(&e)});
        // a value flowing into a Maybe of what it is is its Some, once it's checked
        if (auto wraps = sema.wrapsOf(&e); wraps && value) {
            for (SumSemaType* maybe : *wraps) value = makeVariant(*maybe, 0, {value});
        }
        return value;
    }

    // works out an expression's value, which emitExpr then keeps track of
    llvm::Value* emitValue(Expr& e) {
        Located located(irbuilder, debug.get(), e.span);
        switch (e.kind) {
            case ExprKind::IntLiteral:
                return emitIntLiteral(static_cast<IntLiteralExpr&>(e));
            case ExprKind::FloatLiteral:
                return emitFloatLiteral(static_cast<FloatLiteralExpr&>(e));
            // true and false are a bool's 1 and 0, or a fool's 255 and 0
            case ExprKind::BoolLiteral:
                if (isFool(e.type)) return irbuilder.getInt8(static_cast<BoolLiteralExpr&>(e).literal ? 255 : 0);
                if (isTool(e.type)) return irbuilder.getInt8(static_cast<BoolLiteralExpr&>(e).isIndet ? toolIndet : static_cast<BoolLiteralExpr&>(e).literal ? toolTrue : 0);
                return irbuilder.getInt1(static_cast<BoolLiteralExpr&>(e).literal);
            case ExprKind::CharLiteral:
                return llvm::ConstantInt::get(lower(e.type), charLiteralValue(static_cast<CharLiteralExpr&>(e).literal));
            // a string is a constant array of its runes, when that's what sema made it, and otherwise of its UTF-8 bytes, which for an ASCII string of chars are its chars
            case ExprKind::StringLiteral: {
                auto& literal = static_cast<StringLiteralExpr&>(e);
                if (asArray(e.type)->element == sema.runeType()) {
                    std::vector<uint32_t> runes;
                    std::string_view contents = literal.literal.substr(1, literal.literal.size() - 2);
                    while (!contents.empty()) {
                        Decoded character = decodeCharacter(contents);
                        runes.push_back(character.value);
                        contents.remove_prefix(character.length);
                    }
                    return llvm::ConstantDataArray::get(context, runes);
                }
                std::string bytes = stringLiteralValue(literal.literal);
                return llvm::ConstantDataArray::get(context, llvm::ArrayRef<uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
            }
            // an annotation only told sema the value's type, so it's the value itself
            case ExprKind::Ann:
                return emitExpr(*static_cast<AnnExpr&>(e).expr);
            case ExprKind::Addr:
                return emitAddress(*static_cast<AddrExpr&>(e).operand);
            // prefix operators, where ! and ~ are both a bitwise not, which on an i1 is logical not, and on a fool's byte is 255 - x
            case ExprKind::Unary: {
                auto& unary = static_cast<UnaryExpr&>(e);
                llvm::Value* operand = emitExpr(*unary.operand);
                switch (unary.op.kind) {
                    case TokenKind::Minus:
                        // a negated integer literal is a constant sema already checked, like -128 as an i8, whose 128 would overflow if it were negated at run time, unless it stands for a float, which negates like any float
                        if (unary.operand->kind == ExprKind::IntLiteral && asInt(unary.operand->type)) return irbuilder.CreateNeg(operand);
                        return negate(operand, unary.operand->type, e.span);
                    case TokenKind::Tilde:
                    case TokenKind::Bang:
                        return isTool(unary.operand->type) ? irbuilder.CreateSub(irbuilder.getInt8(toolTrue), operand) : irbuilder.CreateNot(operand);
                    default:
                        llvm_unreachable("sema rejected every other unary operator");
                }
            }
            // binary operators, where both sides have the same type, so the left one decides which instructions to use
            case ExprKind::Binary: {
                auto& binary = static_cast<BinaryExpr&>(e);
                if (binary.op.kind == TokenKind::AmpAmp || binary.op.kind == TokenKind::BarBar) {
                    return shortCircuit(binary.op.kind == TokenKind::AmpAmp, emitExpr(*binary.lhs), binary.lhs->type, *binary.rhs);
                }
                llvm::Value* lhs = emitExpr(*binary.lhs);
                llvm::Value* rhs = emitExpr(*binary.rhs);
                switch (binary.op.kind) {
                    case TokenKind::Plus:
                    case TokenKind::Minus:
                    case TokenKind::Star:
                    case TokenKind::Slash:
                    case TokenKind::Percent:
                    case TokenKind::Amp:
                    case TokenKind::Bar:
                    case TokenKind::Caret:
                    case TokenKind::Shl:
                    case TokenKind::Shr:
                        return arithmetic(binary.op.kind, lhs, rhs, binary.lhs->type, e.span);
                    case TokenKind::CaretCaret:
                        return exclusiveOr(lhs, rhs, binary.lhs->type);
                    case TokenKind::Lt:
                    case TokenKind::Le:
                    case TokenKind::Gt:
                    case TokenKind::Ge:
                    case TokenKind::Eq:
                    case TokenKind::EqEq:
                    case TokenKind::Ne:
                    case TokenKind::NeEq:
                        return compareAny(binary.op.kind, lhs, flowedType(*binary.lhs), rhs, flowedType(*binary.rhs));
                    default:
                        llvm_unreachable("sema rejected every other binary operator");
                }
            }
            // a < b <= c is a < b and b <= c, where every operand is emitted once, so unlike &&, nothing is skipped
            case ExprKind::Chain: {
                auto& chain = static_cast<ChainExpr&>(e);
                std::vector<llvm::Value*> operands;
                for (auto& operand : chain.operands) operands.push_back(emitExpr(*operand));
                llvm::Value* result = nullptr;
                for (size_t i = 0; i < chain.ops.size(); i++) {
                    llvm::Value* pair = compare(chain.ops[i].kind, operands[i], operands[i + 1], chain.operands[0]->type);
                    result = result ? irbuilder.CreateAnd(result, pair) : pair;
                }
                return result;
            }
            // a name reads its stack slot or its global, where a variant's name is that variant
            case ExprKind::Identifier: {
                if (auto variant = sema.variantOf(&e)) return makeVariant(*variant->first, variant->second, {});
                Symbol* symbol = static_cast<IdentifierExpr&>(e).decl;
                // a copy's comptime integer is the constant it was given
                if (auto value = sema.copyValueOf(symbol)) return llvm::ConstantInt::get(lower(symbol->type), *value);
                return irbuilder.CreateLoad(lower(symbol->type), addressOf(symbol));
            }
            // a call's callee is always a function's name, so it's looked up instead of emitted, and a type called on a value converts it
            case ExprKind::Pack:
                return emitPack(static_cast<PackExpr&>(e));
            case ExprKind::Range:
                return emitRange(static_cast<RangeExpr&>(e));
            // a construction is its pack, laid out as the type it makes, where a variant holds the pack's values as its payload, and a Some is the value it holds
            case ExprKind::Construct: {
                auto& pack = *static_cast<ConstructExpr&>(e).pack;
                auto variant = sema.variantOf(&e);
                if (!variant) return emitExpr(pack);
                if (variant->first == nullptr) return emitExpr(*static_cast<PackExpr&>(pack).elems[0].value);
                llvm::Value* held = emitExpr(pack);
                std::vector<llvm::Value*> elements;
                for (size_t i = 0; i < variant->first->variants[variant->second].elements.size(); i++) elements.push_back(irbuilder.CreateExtractValue(held, {static_cast<unsigned>(i)}));
                return makeVariant(*variant->first, variant->second, elements);
            }
            case ExprKind::Index: {
                if (auto variant = sema.variantOf(&e)) return makeVariant(*variant->first, variant->second, {});
                if (isSlice(e)) return emitSlice(static_cast<IndexExpr&>(e));
                // a range's elements aren't in memory, so one is worked out instead of loaded
                if (asRange(static_cast<IndexExpr&>(e).object->type)) return emitRangeIndex(static_cast<IndexExpr&>(e));
                llvm::Value* address = elementAddress(static_cast<IndexExpr&>(e));
                return irbuilder.CreateLoad(lower(e.type), address);
            }
            case ExprKind::Call: {
                auto& call = static_cast<CallExpr&>(e);
                if (call.callee->kind == ExprKind::TypeExpr && static_cast<TypeExprExpr&>(*call.callee).typeExpr->kind == TypeKind::Handle) {
                    std::vector<Expr*> args;
                    for (auto& arg : call.args) args.push_back(arg.value.get());
                    return emitMake(e, *call.callee, args, e.span);
                }
                if (call.callee->kind == ExprKind::TypeExpr) return emitConversion(*call.callee, *call.args[0].value, e.span);
                // a defined type called on a value is that value, laid out the same way
                if (sema.isNamedConversion(&e)) return emitExpr(*call.args[0].value);
                std::vector<Expr*> written;
                for (auto& arg : call.args) written.push_back(arg.value.get());
                if (isMethod(*call.callee)) return emitMethod(*call.callee, *static_cast<MemberExpr&>(*call.callee).object, written, e.span);
                return readView(e, emitArguments(calledName(*call.callee).decl, written, call.inputs, e));
            }
            // x |> f and f <| x are both f(x), and x |> f(b <- 2) is f(x, b <- 2)
            case ExprKind::Pipe: {
                auto& pipe = static_cast<PipeExpr&>(e);
                bool isForward = pipe.op.kind == TokenKind::PipeFwd;
                Expr* callee = isForward ? pipe.rhs.get() : pipe.lhs.get();
                Expr& arg = isForward ? *pipe.lhs : *pipe.rhs;
                std::vector<Expr*> written{&arg};
                if (callee->kind == ExprKind::Call) {
                    auto& call = static_cast<CallExpr&>(*callee);
                    for (auto& a : call.args) written.push_back(a.value.get());
                    callee = call.callee.get();
                }
                if (callee->kind == ExprKind::TypeExpr && static_cast<TypeExprExpr&>(*callee).typeExpr->kind == TypeKind::Handle) return emitMake(e, *callee, written, e.span);
                if (callee->kind == ExprKind::TypeExpr) return emitConversion(*callee, arg, e.span);
                if (isMethod(*callee)) return emitMethod(*callee, arg, {written.begin() + 1, written.end()}, e.span);
                return readView(e, emitArguments(calledName(*callee).decl, written, pipe.inputs, e));
            }
            case ExprKind::Block: {
                auto& block = static_cast<BlockExpr&>(e);
                return emitScope(block.stmts, TargetKind::Block, block.name, block.type, block.span);
            }
            // a chunk runs as a block, since it only differs once it has an allocator
            case ExprKind::Chunk: {
                auto& chunk = static_cast<ChunkExpr&>(e);
                return emitScope(chunk.body->stmts, TargetKind::Chunk, chunk.name, chunk.type, chunk.body->span);
            }
            case ExprKind::Match:
                return emitMatch(static_cast<MatchExpr&>(e));
            case ExprKind::Repeat:
                return emitRepeat(static_cast<RepeatExpr&>(e));
            default:
                llvm_unreachable("sema rejected every other expression");
        }
    }

    // whether the function being defined yields a view, so its yields to it yield addresses
    bool returnsView = false;

    // one entry per scope a yield could target, mirroring sema's yield-target stack: where the scope continues, where its value goes, and how many frames of temporaries were open outside it, which a yield to it leaves
    struct Exit {
        TargetKind kind;
        std::optional<std::string_view> label;
        llvm::BasicBlock* end;
        llvm::AllocaInst* result;
        size_t frames;
        // a loop, and where its next pass starts, which a yield going on to it jumps to, or null for anything else
        const Expr* loop;
        llvm::BasicBlock* next;
    };
    std::vector<Exit> exits;

    // the label a scope can be yielded to by, which is its name if it has one
    std::optional<std::string_view> labelOf(const std::optional<Token>& name) {
        if (name) return name->text;
        return std::nullopt;
    }

    // finds a yield's target with sema's rules: bare goes to the innermost, -| match and -| repeat to the innermost of their kind, and a name to that label
    Exit& resolveExit(YieldStmt& yield) {
        for (size_t i = exits.size(); i-- > 0;) {
            Exit& exit = exits[i];
            if (!yield.target) return exit;
            auto kind = yield.target->kind;
            if (kind == TokenKind::KwMatch && exit.kind == TargetKind::Match) return exit;
            if (kind == TokenKind::KwRepeat && exit.kind == TargetKind::Loop) return exit;
            if (kind == TokenKind::Identifier && exit.label == yield.target->text) return exit;
        }
        llvm_unreachable("sema resolved every yield");
    }

    // checks whether a scope's type is a value that has to be carried out of it, which void and never aren't
    bool carriesValue(SemaType* type) {
        if (type->kind != SemaTypeKind::Primitive) return true;
        auto primitive = static_cast<PrimitiveSemaType*>(type)->primitive;
        return primitive != PrimitiveKind::Void && primitive != PrimitiveKind::Never;
    }

    // makes a stack slot at the top of the current function, so a slot made in a loop is one slot instead of one per iteration, and mem2reg, which only promotes those, can turn it into registers
    llvm::AllocaInst* makeAlloca(llvm::Type* type, std::string_view name) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::IRBuilder<> entry(&f->getEntryBlock(), f->getEntryBlock().begin());
        return entry.CreateAlloca(type, nullptr, name);
    }

    // the stack slot of every local and parameter
    std::unordered_map<Symbol*, llvm::AllocaInst*> locals;

    // makes a symbol's stack slot, named after it, and describes it to the debugger, where input is an input's number from 1, or 0 for a binding
    llvm::AllocaInst* makeSlot(Symbol* symbol, unsigned input = 0) {
        llvm::AllocaInst* slot = locals[symbol] = makeAlloca(slotType(symbol), symbol->name);
        if (debug) debug->declareVariable(slot, *symbol, input, irbuilder.GetInsertBlock());
        return slot;
    }

    // the global for every top-level binding, which the init function fills in before start runs, and the ones that own something, in the order they're made, which the fini function frees last made first
    std::unordered_map<Symbol*, llvm::GlobalVariable*> globals;
    std::vector<Symbol*> owningGlobals;

    // what a symbol's slot or global holds: its value, or for a view, the address of what it views
    llvm::Type* slotType(Symbol* symbol) {
        return symbol->isView ? irbuilder.getPtrTy() : lower(symbol->type);
    }

    // finds where a symbol's value lives: a stack slot for locals and parameters, or a global for top-level bindings, where a view's value lives wherever what it views does, whose address its slot holds
    llvm::Value* addressOf(Symbol* symbol) {
        llvm::Value* slot = nullptr;
        auto local = locals.find(symbol);
        if (local != locals.end()) slot = local->second;
        auto global = globals.find(symbol);
        if (global != globals.end()) slot = global->second;
        if (slot == nullptr) llvm_unreachable("every name has a slot or a global");
        return symbol->isView ? irbuilder.CreateLoad(irbuilder.getPtrTy(), slot) : slot;
    }

    // makes the global for a top-level binding, named like a function, cheri.module.name, and starting out as zero until the init function writes it
    llvm::GlobalVariable* makeGlobal(Symbol* symbol) {
        llvm::Type* type = slotType(symbol);
        auto* global = new llvm::GlobalVariable(*module, type, false, llvm::GlobalValue::InternalLinkage, llvm::Constant::getNullValue(type), symbolPrefix + "." + std::string(symbol->name));
        globals[symbol] = global;
        if (owns(symbol->type) && !symbol->isView && std::find(owningGlobals.begin(), owningGlobals.end(), symbol) == owningGlobals.end()) owningGlobals.insert(owningGlobals.begin(), symbol);
        if (debug) debug->declareGlobal(global, *symbol);
        return global;
    }

    // emits one statement into the current block, with a frame for the temporaries it makes, which are freed once it's done, unless it left by a yield, which freed them on its way out
    void emitStmt(Stmt& s) {
        temporaries.emplace_back();
        emitStatement(s);
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
        temporaries.pop_back();
    }

    // emits what one statement does
    void emitStatement(Stmt& s) {
        Located located(irbuilder, debug.get(), s.span);
        switch (s.kind) {
            // a yield to the function returns, and a yield to anything else stores its value in the target's result and jumps to its end
            case StmtKind::Yield: {
                auto& yield = static_cast<YieldStmt&>(s);
                // going on to a loop's next pass frees what the passes' scopes hold and jumps to where the next one starts
                if (yield.skipped) {
                    auto exit = std::find_if(exits.rbegin(), exits.rend(), [&](const Exit& e) { return e.loop == yield.skipped; });
                    dropTemporaries(exit->frames);
                    dropAll(sema.dropsAt(&yield));
                    irbuilder.CreateBr(exit->next);
                    break;
                }
                // a function that yields a view yields the address of what it views
                bool isView = resolveExit(yield).kind == TargetKind::Function && returnsView;
                llvm::Value* value = yield.value ? (isView ? placeAddress(*yield.value) : emitExpr(*yield.value)) : nullptr;
                // the value itself can end in a yield elsewhere, like a match whose arms all leave, and then there's nothing left to do
                if (irbuilder.GetInsertBlock()->getTerminator()) break;
                Exit& exit = resolveExit(yield);
                // leaving frees the temporaries of every statement it leaves, and every binding sema found holding a value in the scopes it leaves
                dropTemporaries(exit.frames);
                dropAll(sema.dropsAt(&yield));
                if (exit.kind == TargetKind::Function) {
                    if (value) {
                        irbuilder.CreateRet(value);
                    } else {
                        irbuilder.CreateRetVoid();
                    }
                    break;
                }
                if (value && exit.result) irbuilder.CreateStore(value, exit.result);
                irbuilder.CreateBr(exit.end);
                break;
            }
            // a binding gets a slot, which <- _ leaves unwritten
            case StmtKind::Let: {
                auto& let = static_cast<LetStmt&>(s);
                // a pack takes the value apart, and when any of its names views its part, it's taken apart where it is, so those names hold their parts' addresses and the rest copy theirs
                if (let.pattern->kind == PatternKind::Pack) {
                    bool isView = bindsView(*let.pattern);
                    if (!isView) {
                        bindParts(*let.pattern, emitExpr(*let.init), let.init->type, false);
                        break;
                    }
                    auto [address, guards] = guardedPlace(*let.init, false);
                    bindParts(*let.pattern, address, let.init->type, true, guards, quoted(let.init->span));
                    break;
                }
                // let _ <- init binds nothing, but init still has to run
                if (let.pattern->kind != PatternKind::Binder) {
                    emitExpr(*let.init);
                    break;
                }
                Symbol* symbol = static_cast<BinderPattern&>(*let.pattern).decl;
                // a binding outside every function is a global, and an immutable one whose initializer folds to a constant needs no code at all, while anything else is stored each time its let runs, which a top-level loop can make more than once
                // a view holds the address of the place it's made from
                if (symbol->isView) {
                    // a view of something with a predicate that isn't its type, like a refinement viewed as its base, guards it too
                    auto [address, guards] = guardedPlace(*let.init, symbol->type != let.init->type);
                    irbuilder.CreateStore(address, symbol->owner == 0 ? static_cast<llvm::Value*>(makeGlobal(symbol)) : makeSlot(symbol));
                    setGuards(symbol, guards);
                    break;
                }
                if (symbol->owner == 0) {
                    llvm::GlobalVariable* global = makeGlobal(symbol);
                    if (let.init->kind == ExprKind::Wildcard) break;
                    llvm::Value* value = emitExpr(*let.init);
                    // a top-level loop can run a let more than once, so a global frees what it held first, which starts out as zero, and zero frees nothing
                    if (owns(symbol->type)) drop(irbuilder.CreateLoad(lower(symbol->type), global), symbol->type);
                    auto* constant = llvm::dyn_cast<llvm::Constant>(value);
                    if (constant && !symbol->isMutable()) {
                        global->setInitializer(constant);
                        global->setConstant(true);
                    } else {
                        irbuilder.CreateStore(value, global);
                    }
                    break;
                }
                llvm::AllocaInst* slot = makeSlot(symbol);
                if (let.init->kind != ExprKind::Wildcard) irbuilder.CreateStore(emitExpr(*let.init), slot);
                break;
            }
            // _ <- value discards, place <- value stores, and place op<- value is place <- place op value, where &&<- and ||<- short-circuit like && and ||, so their value is only evaluated once the place's value doesn't decide the answer
            case StmtKind::Assign: {
                auto& assign = static_cast<AssignStmt&>(s);
                TokenKind op = assign.op ? assign.op->op->base->kind : TokenKind::Error;
                if (assign.place->kind == ExprKind::Wildcard) {
                    emitExpr(*assign.value);
                    break;
                }
                // the place is found first, so an element's index runs, and is checked, before the value, the order they're written in
                SemaType* type = assign.place->type;
                // what the place is inside of that has an invariant is found on the way to it, so it's checked again without running the place twice
                auto invariants = sema.invariantsOf(&assign);
                if (invariants) {
                    for (auto& [object, named] : *invariants) objectAddresses[object] = nullptr;
                }
                llvm::Value* address = placeAddress(*assign.place);
                // a write through a view checks what the view is inside of, whose guards it was given
                llvm::Value* guards = rootGuards(*assign.place);
                if (op == TokenKind::AmpAmp || op == TokenKind::BarBar) {
                    llvm::Value* current = irbuilder.CreateLoad(lower(type), address);
                    irbuilder.CreateStore(shortCircuit(op == TokenKind::AmpAmp, current, type, *assign.value), address);
                    break;
                }
                llvm::Value* value = emitExpr(*assign.value);
                if (assign.op) {
                    llvm::Value* current = irbuilder.CreateLoad(lower(type), address);
                    value = op == TokenKind::CaretCaret ? exclusiveOr(current, value, type)
                        : arithmetic(op, current, value, type, Span{assign.place->span.start, assign.value->span.end});
                }
                // what an owning place held is freed before the new value goes in: an element or a pointer's value always holds something, and a binding does unless it moved
                if (owns(type) && (assign.place->kind == ExprKind::Index || sema.isReplacing(&assign))) drop(irbuilder.CreateLoad(lower(type), address), type);
                irbuilder.CreateStore(value, address);
                if (invariants) {
                    for (auto& [object, named] : *invariants) {
                        llvm::Value* at = objectAddresses[object];
                        if (at) checkRefinement(irbuilder.CreateLoad(lower(named), at), *named, object->span);
                    }
                    for (auto& [object, named] : *invariants) objectAddresses.erase(object);
                }
                checkGuards(guards, assign.place->span);
                break;
            }
            // an expression statement is only there for what it does, since sema made every value be used or discarded
            case StmtKind::Expr:
                emitExpr(*static_cast<ExprStmt&>(s).expr);
                break;
            // nested functions are defined on their own once every signature exists, so there's nothing to emit where they're written
            case StmtKind::Decl:
                break;
            // an attribute's target is an ordinary statement
            case StmtKind::Attr: {
                auto& attr = static_cast<AttrStmt&>(s);
                if (attr.target) emitStatement(*attr.target);
                break;
            }
            // wit obligations are for the verifier, and never run
            case StmtKind::Wit:
                break;
            // assert (cond) checks cond at run time, and traps with the assertion's line and source text when it's false
            case StmtKind::Assert: {
                llvm::Value* cond = emitExpr(*static_cast<AssertStmt&>(s).cond);
                trapIf(irbuilder.CreateNot(cond), sourceText(s.span), s.span);
                break;
            }
            default:
                llvm_unreachable("sema rejected every other statement");
        }
    }

    // emits a list of statements, stopping once one of them leaves, since sema already warned that the rest can't run
    void emitStmts(std::vector<std::unique_ptr<Stmt>>& stmts) {
        for (auto& stmt : stmts) {
            if (irbuilder.GetInsertBlock()->getTerminator()) break;
            emitStmt(*stmt);
        }
    }

    // tests a value against a pattern, branching to fail when it doesn't match and going on in a new block when it does: a literal compares, nan asks whether it's a NaN, a guard and a set-builder's predicates are their own conditions, a range has the value or not, and a pack tests its length on the heap and then each part
    void testPattern(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, TokenKind equality, llvm::BasicBlock* fail) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        auto check = [&](llvm::Value* cond) {
            llvm::BasicBlock* pass = llvm::BasicBlock::Create(context, "match.pass", f);
            irbuilder.CreateCondBr(cond, pass, fail);
            irbuilder.SetInsertPoint(pass);
        };
        // a literal or a range on a Maybe tests that it's a Some, then compares what it holds, through every Maybe around it
        for (size_t layer = sema.someLayers(&pattern); layer > 0; layer--) {
            SumSemaType& maybe = *asSum(type);
            check(irbuilder.CreateICmpEQ(tagOf(maybe, value), llvm::ConstantInt::get(tagType(maybe), 0)));
            value = irbuilder.CreateExtractValue(payloadOf(maybe, value, 0), {0});
            address = nullptr;
            type = maybe.some;
        }
        // a variant tests its tag, and then its payload, like a pack of what it holds
        if (auto variant = sema.patternVariant(&pattern)) {
            SumSemaType& sum = *asSum(type);
            check(irbuilder.CreateICmpEQ(tagOf(sum, value), llvm::ConstantInt::get(tagType(sum), variant->first)));
            if (variant->second == nullptr) return;
            llvm::Value* payload = payloadOf(sum, value, variant->first);
            llvm::Value* payloadAt = address ? payloadAddress(sum, address) : nullptr;
            testPattern(*static_cast<VariantPattern&>(pattern).payload, payload, payloadAt, variant->second, equality, fail);
            return;
        }
        switch (pattern.kind) {
            case PatternKind::Literal: {
                Expr& literal = *static_cast<LiteralPattern&>(pattern).literal;
                if (literal.kind == ExprKind::FloatLiteral && static_cast<FloatLiteralExpr&>(literal).isNan) {
                    FloatSemaType& floating = *asFloat(type);
                    llvm::Value* wide = isFp8(floating) ? widen(value, floating) : value;
                    check(irbuilder.CreateFCmpUNO(wide, wide));
                    return;
                }
                check(compareAny(equality, value, type, emitExpr(literal), literal.type));
                return;
            }
            case PatternKind::Guard:
                check(withTemporaries([&] { return emitExpr(*static_cast<GuardPattern&>(pattern).cond); }));
                return;
            case PatternKind::Range: {
                auto& range = *static_cast<RangePattern&>(pattern).range;
                check(rangeHas(emitExpr(range), *asRange(range.type), value));
                return;
            }
            // the set-builder's name holds the value, or its address when it's a view, before its predicates read it
            case PatternKind::SetBuilder: {
                auto& builder = static_cast<SetBuilderPattern&>(pattern);
                bindArm(*builder.binder, value, address, type);
                for (auto& predicate : builder.predicates) check(withTemporaries([&] { return emitExpr(*predicate); }));
                return;
            }
            case PatternKind::Pack: {
                auto& elems = static_cast<PackPattern&>(pattern).elems;
                if (HandleSemaType* heap = asHeapArray(type)) {
                    check(irbuilder.CreateICmpEQ(irbuilder.CreateExtractValue(value, {1}), irbuilder.getInt64(elems.size())));
                    llvm::Value* data = irbuilder.CreateExtractValue(value, {0});
                    llvm::Type* element = lower(heap->element);
                    for (size_t i = 0; i < elems.size(); i++) {
                        llvm::Value* partAddress = irbuilder.CreateGEP(element, data, irbuilder.getInt64(i));
                        testPattern(*elems[i].pattern, irbuilder.CreateLoad(element, partAddress), partAddress, heap->element, equality, fail);
                    }
                    return;
                }
                TupleSemaType* tuple = asTuple(type);
                for (size_t i = 0; i < elems.size(); i++) {
                    size_t at = fieldAt(static_cast<PackPattern&>(pattern), i);
                    SemaType* part = tuple ? tuple->elements[at] : asArray(type)->element;
                    llvm::Value* partAddress = nullptr;
                    if (address) partAddress = partAt(type, address, at);
                    testPattern(*elems[i].pattern, irbuilder.CreateExtractValue(value, {static_cast<unsigned>(at)}), partAddress, part, equality, fail);
                }
                return;
            }
            default:
                return;
        }
    }

    // binds the names an arm's pattern binds: a name holds its part's value, or its part's address when it's a view, where an array on the heap's parts are where its handle points
    void bindArm(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, llvm::Value* guards = nullptr, const std::string& what = "") {
        if (guards == nullptr) guards = noGuard();
        // a trap calls the part by what it takes apart at the top, and by its pattern inside
        std::string called = what.empty() ? quoted(pattern.span) : what;
        if (pattern.kind == PatternKind::Binder) {
            Symbol* symbol = static_cast<BinderPattern&>(pattern).decl;
            if (symbol) irbuilder.CreateStore(symbol->isView ? address : value, makeSlot(symbol));
            if (symbol && symbol->isView) setGuards(symbol, guardWhole(address, type, called, guards));
            return;
        }
        // a set-builder's name was bound for its predicates, and gets its guards once its arm is the one that runs
        if (pattern.kind == PatternKind::SetBuilder) {
            bindArm(*static_cast<SetBuilderPattern&>(pattern).binder, value, address, type, guards, what);
            return;
        }
        // a variant's names are in its payload, which the arm only reaches once the tag says it holds it
        if (pattern.kind == PatternKind::Variant) {
            auto variant = sema.patternVariant(&pattern);
            if (!variant || variant->second == nullptr) return;
            SumSemaType& sum = *asSum(type);
            llvm::Value* payloadAt = address ? payloadAddress(sum, address) : nullptr;
            bindArm(*static_cast<VariantPattern&>(pattern).payload, payloadOf(sum, value, variant->first), payloadAt, variant->second, guards, what);
            return;
        }
        if (pattern.kind != PatternKind::Pack) return;
        // what's taken apart is inside of this part, which writing through its names can break
        if (address) guards = guardWhole(address, type, called, guards);
        auto& elems = static_cast<PackPattern&>(pattern).elems;
        HandleSemaType* heap = asHeapArray(type);
        TupleSemaType* tuple = asTuple(type);
        for (size_t i = 0; i < elems.size(); i++) {
            size_t field = heap ? i : fieldAt(static_cast<PackPattern&>(pattern), i);
            unsigned at = static_cast<unsigned>(field);
            SemaType* partType = heap ? heap->element : tuple ? tuple->elements[field] : asArray(type)->element;
            llvm::Value* partAddress = nullptr;
            llvm::Value* part = nullptr;
            if (heap) {
                partAddress = irbuilder.CreateGEP(lower(heap->element), irbuilder.CreateExtractValue(value, {0}), irbuilder.getInt64(i));
                part = irbuilder.CreateLoad(lower(heap->element), partAddress);
            } else {
                part = irbuilder.CreateExtractValue(value, {at});
                if (address) partAddress = partAt(type, address, field);
            }
            bindArm(*elems[i].pattern, part, partAddress, partType, guards);
        }
    }

    // emits a match as a chain of tests where each arm checks its pattern and either runs its body or falls to the next arm's test, and every arm shares the match's end and result so a bare yield and -| match land in the same spot
    llvm::Value* emitMatch(MatchExpr& match) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        // a subject whose arms view its parts is found where it is, so they can hold their addresses
        bool isViewed = match.subject && std::any_of(match.arms.begin(), match.arms.end(), [&](const MatchArm& arm) { return bindsView(*arm.pattern); });
        llvm::Value* address = nullptr;
        llvm::Value* guards = noGuard();
        if (isViewed) std::tie(address, guards) = guardedPlace(*match.subject, false);
        llvm::Value* subject = isViewed ? irbuilder.CreateLoad(lower(match.subject->type), address) : match.subject ? emitExpr(*match.subject) : nullptr;
        // a literal pattern compares deeply by default, so floats compare by value, or shallowly with match (=, x), so floats compare bit for bit
        TokenKind equality = match.equality && match.equality->kind == TokenKind::Eq ? TokenKind::Eq : TokenKind::EqEq;
        llvm::BasicBlock* end = llvm::BasicBlock::Create(context, "match.end", f);
        llvm::AllocaInst* result = carriesValue(match.type) ? makeAlloca(lower(match.type), "result") : nullptr;
        exits.push_back(Exit{TargetKind::Match, labelOf(match.name), end, result, temporaries.size(), nullptr, nullptr});
        SemaType* type = match.subject ? match.subject->type : nullptr;
        // a value made for the match that an arm takes isn't freed with its statement, so each arm that doesn't take it frees it as it ends or leaves
        bool isTaken = sema.isTakenTemporary(&match);
        for (auto& arm : match.arms) {
            llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "match.arm", f);
            llvm::BasicBlock* next = llvm::BasicBlock::Create(context, "match.next", f);
            // the test, which goes on to the next arm's the moment any part of the pattern fails
            testPattern(*arm.pattern, subject, address, type, equality, next);
            irbuilder.CreateBr(body);
            // the body: the names the pattern binds hold what they matched, or own their parts in an arm that takes the subject, then the statements run as their own scope
            irbuilder.SetInsertPoint(body);
            if (debug) debug->enterScope(arm.body->span);
            bool isTaking = sema.isTakingArm(&arm);
            if (type && isTaking) {
                bindParts(*arm.pattern, subject, type, false);
            } else if (type) {
                bindArm(*arm.pattern, subject, address, type, guards, quoted(match.subject->span));
            }
            exits.push_back(Exit{TargetKind::Arm, std::nullopt, end, result, temporaries.size(), nullptr, nullptr});
            bool isFreed = isTaken && !isTaking;
            if (isFreed) temporaries.push_back({{subject, type, false}});
            emitStmts(arm.body->stmts);
            if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&arm.body->stmts));
            if (isFreed) {
                if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
                temporaries.pop_back();
            }
            exits.pop_back();
            if (debug) debug->leaveScope();
            if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(end);
            // the next arm's test goes where a failed test lands
            irbuilder.SetInsertPoint(next);
        }
        exits.pop_back();
        // past the last arm, no arm matched: sema made every match with a value cover everything, so only a void match can get here
        if (carriesValue(match.type)) {
            irbuilder.CreateUnreachable();
        } else {
            if (isTaken) drop(subject, type);
            dropAll(sema.dropsAt(&match));
            irbuilder.CreateBr(end);
        }
        irbuilder.SetInsertPoint(end);
        return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
    }

    // emits a loop as a header that decides whether to run the body again, where a while loop's header tests its condition, a for-each's counts through its source's elements, and an infinite loop's header is its body
    llvm::Value* emitRepeat(RepeatExpr& repeat) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* body = llvm::BasicBlock::Create(context, "repeat.body", f);
        llvm::BasicBlock* end = llvm::BasicBlock::Create(context, "repeat.end", f);
        llvm::BasicBlock* header = repeat.cond ? llvm::BasicBlock::Create(context, "repeat.header", f) : body;
        bool hasHeader = repeat.cond || repeat.binder;
        llvm::BasicBlock* leave = hasHeader ? llvm::BasicBlock::Create(context, "repeat.leave", f) : nullptr;
        // a for-each's next pass starts by counting on, and every other loop's at its header
        llvm::BasicBlock* next = repeat.binder ? llvm::BasicBlock::Create(context, "repeat.next", f) : header;
        std::function<void()> bind;
        if (repeat.binder) {
            bind = beginForEach(repeat, body, leave, next);
        } else {
            irbuilder.CreateBr(header);
        }
        // a failed condition leaves the loop, and the condition's temporaries are freed before it decides
        if (repeat.cond) {
            irbuilder.SetInsertPoint(header);
            irbuilder.CreateCondBr(withTemporaries([&] { return emitExpr(*repeat.cond); }), body, leave);
        }
        // where a value the loop yields goes, which a loop with a header gives as a Some, and None when its header ends it
        llvm::AllocaInst* result = carriesValue(repeat.type) ? makeAlloca(lower(repeat.type), "result") : nullptr;
        // leaving when the header says to frees what sema found has to be freed there
        if (leave) {
            irbuilder.SetInsertPoint(leave);
            dropAll(sema.dropsAt(&repeat));
            if (result) irbuilder.CreateStore(makeVariant(*asSum(repeat.type), 1, {}), result);
            irbuilder.CreateBr(end);
        }
        exits.push_back(Exit{TargetKind::Loop, labelOf(repeat.name), end, result, temporaries.size(), &repeat, next});
        irbuilder.SetInsertPoint(body);
        if (debug) debug->enterScope(repeat.body->span);
        if (bind) bind();
        emitStmts(repeat.body->stmts);
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&repeat.body->stmts));
        if (debug) debug->leaveScope();
        exits.pop_back();
        if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(next);
        irbuilder.SetInsertPoint(end);
        return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
    }

    // finds a for-each's source once and starts counting through it: an empty one leaves at once, next counts on until the last index, and what it returns binds the element the pass is on at the top of the body, a range's as a value and an array's as its address
    std::function<void()> beginForEach(RepeatExpr& repeat, llvm::BasicBlock* body, llvm::BasicBlock* leave, llvm::BasicBlock* next) {
        SemaType* type = repeat.source->type;
        Span span = repeat.source->span;
        // an array's elements are views, which writing through can break what the array is inside of
        llvm::Value* guards = noGuard();
        llvm::Value* last = nullptr;
        llvm::Value* isEmpty = nullptr;
        std::function<llvm::Value*(llvm::Value*)> element;
        if (RangeSemaType* range = asRange(type)) {
            llvm::Value* value = emitExpr(*repeat.source);
            trapIfUnstrided(value, *range, span);
            std::tie(last, isEmpty) = rangeLast(value, *range);
            // a range of floats that saturated has more elements than its index can count, but every other range, even one of every value of its type, has a last index
            if (asFloat(range->element)) trapIf(rangeFlag(value, IsSaturated), uncountable(last), span);
            element = [this, value, range, span](llvm::Value* i) { return rangeElement(value, *range, i, span); };
        } else {
            // an array on the heap's elements are where its handle points, and a fixed array's are inside it
            HandleSemaType* heap = asHeapArray(type);
            llvm::Value* length;
            llvm::Value* data;
            auto [address, found] = guardedPlace(*repeat.source, true);
            guards = found;
            if (heap) {
                llvm::Value* handle = irbuilder.CreateLoad(lower(type), address);
                data = irbuilder.CreateExtractValue(handle, {0});
                length = irbuilder.CreateExtractValue(handle, {1});
            } else {
                data = address;
                length = irbuilder.getInt64(asArray(type)->size);
            }
            isEmpty = irbuilder.CreateICmpEQ(length, irbuilder.getInt64(0));
            last = irbuilder.CreateSub(length, irbuilder.getInt64(1));
            llvm::Type* stored = heap ? lower(heap->element) : lower(type);
            element = [this, data, stored, heap](llvm::Value* i) {
                if (heap) return irbuilder.CreateGEP(stored, data, i);
                return irbuilder.CreateGEP(stored, data, {irbuilder.getInt64(0), i});
            };
        }
        llvm::Type* counter = last->getType();
        llvm::AllocaInst* index = makeAlloca(counter, "index");
        irbuilder.CreateStore(llvm::ConstantInt::get(counter, 0), index);
        irbuilder.CreateCondBr(isEmpty, leave, body);
        // the next pass is the one after this index, unless this one was the last
        llvm::BasicBlock* onward = llvm::BasicBlock::Create(context, "repeat.onward", body->getParent());
        irbuilder.SetInsertPoint(next);
        llvm::Value* at = irbuilder.CreateLoad(counter, index);
        irbuilder.CreateCondBr(irbuilder.CreateICmpEQ(at, last), leave, onward);
        irbuilder.SetInsertPoint(onward);
        irbuilder.CreateStore(irbuilder.CreateAdd(at, llvm::ConstantInt::get(counter, 1)), index);
        irbuilder.CreateBr(body);
        // a pack takes each element apart, a range's as a value and an array's as the addresses of its parts
        if (repeat.binder->kind == PatternKind::Pack) {
            SemaType* each = asRange(type) ? asRange(type)->element : elementOf(type);
            bool isAddress = !asRange(type);
            std::string what = "an element of " + quoted(repeat.source->span);
            return [this, &repeat, index, counter, element, each, isAddress, guards, what] { bindParts(*repeat.binder, element(irbuilder.CreateLoad(counter, index)), each, isAddress, guards, what); };
        }
        Symbol* symbol = repeat.binder->kind == PatternKind::Binder ? static_cast<BinderPattern&>(*repeat.binder).decl : nullptr;
        if (symbol == nullptr) return nullptr;
        return [this, symbol, index, counter, element, guards] {
            irbuilder.CreateStore(element(irbuilder.CreateLoad(counter, index)), makeSlot(symbol));
            if (symbol->isView) setGuards(symbol, guards);
        };
    }

    // the part an element of a pack pattern takes apart: a record pattern's field, by its name, or otherwise its position
    size_t fieldAt(const PackPattern& pack, size_t i) {
        const std::vector<size_t>* parts = sema.partsOf(&pack);
        return parts ? (*parts)[i] : i;
    }

    // whether any name a pattern binds is a view
    bool bindsView(const Pattern& pattern) {
        if (pattern.kind == PatternKind::Pack) {
            auto& elems = static_cast<const PackPattern&>(pattern).elems;
            return std::any_of(elems.begin(), elems.end(), [&](const PackPatternElem& elem) { return bindsView(*elem.pattern); });
        }
        if (pattern.kind == PatternKind::SetBuilder) return bindsView(*static_cast<const SetBuilderPattern&>(pattern).binder);
        if (pattern.kind == PatternKind::Variant) {
            auto& payload = static_cast<const VariantPattern&>(pattern).payload;
            return payload && bindsView(*payload);
        }
        if (pattern.kind != PatternKind::Binder) return false;
        Symbol* symbol = static_cast<const BinderPattern&>(pattern).decl;
        return symbol && symbol->isView;
    }

    // binds the names a pattern takes apart from a value of a type, or from the address of one when isAddress, which is how a view's names view its parts: a name holds its part, or its part's address when it's a view, a part bound to _ is freed, since the whole was moved into its parts, and a pack goes on into each element
    void bindParts(Pattern& pattern, llvm::Value* value, SemaType* type, bool isAddress, llvm::Value* guards = nullptr, const std::string& what = "") {
        if (guards == nullptr) guards = noGuard();
        // a trap calls the part by what it takes apart at the top, and by its pattern inside
        std::string called = what.empty() ? quoted(pattern.span) : what;
        switch (pattern.kind) {
            case PatternKind::Wildcard:
                if (!isAddress && owns(type)) drop(value, type);
                return;
            case PatternKind::Binder: {
                Symbol* symbol = static_cast<BinderPattern&>(pattern).decl;
                if (symbol == nullptr) return;
                llvm::Value* held = symbol->isView || !isAddress ? value : irbuilder.CreateLoad(lower(type), value);
                if (symbol->isView) setGuards(symbol, guardWhole(value, type, called, guards));
                if (symbol->owner != 0) {
                    irbuilder.CreateStore(held, makeSlot(symbol));
                    return;
                }
                // a top-level loop can run a let more than once, so a global frees what it held first
                llvm::GlobalVariable* global = makeGlobal(symbol);
                if (owns(type)) drop(irbuilder.CreateLoad(lower(type), global), type);
                irbuilder.CreateStore(held, global);
                return;
            }
            case PatternKind::Pack: {
                auto& pack = static_cast<PackPattern&>(pattern);
                TupleSemaType* tuple = asTuple(type);
                std::vector<bool> isTaken(tuple ? tuple->elements.size() : 0, false);
                if (isAddress) guards = guardWhole(value, type, called, guards);
                for (size_t i = 0; i < pack.elems.size(); i++) {
                    size_t field = fieldAt(pack, i);
                    if (tuple) isTaken[field] = true;
                    SemaType* part = tuple ? tuple->elements[field] : asArray(type)->element;
                    llvm::Value* piece;
                    if (!isAddress) {
                        piece = irbuilder.CreateExtractValue(value, {static_cast<unsigned>(field)});
                    } else {
                        piece = partAt(type, value, field);
                    }
                    bindParts(*pack.elems[i].pattern, piece, part, isAddress, guards);
                }
                // the fields a record pattern's ... leaves out are freed, like a part bound to _, since the whole was moved into its parts
                for (size_t field = 0; field < isTaken.size() && !isAddress; field++) {
                    if (!isTaken[field] && owns(tuple->elements[field])) drop(irbuilder.CreateExtractValue(value, {static_cast<unsigned>(field)}), tuple->elements[field]);
                }
                return;
            }
            // a variant's payload is taken apart like a pack, which an arm that takes its subject only reaches once the tag says it holds it
            case PatternKind::Variant: {
                auto variant = sema.patternVariant(&pattern);
                auto& payload = static_cast<VariantPattern&>(pattern).payload;
                if (!variant || !payload || variant->second == nullptr) return;
                SumSemaType& sum = *asSum(type);
                llvm::Value* inside = isAddress ? payloadAddress(sum, value) : payloadOf(sum, value, variant->first);
                bindParts(*payload, inside, variant->second, isAddress, guards);
                return;
            }
            case PatternKind::SetBuilder:
                bindParts(*static_cast<SetBuilderPattern&>(pattern).binder, value, type, isAddress, guards, what);
                return;
            // a literal or a range binds nothing, so what it matched is freed, like a part bound to _
            case PatternKind::Literal:
            case PatternKind::Range:
                if (!isAddress && owns(type)) drop(value, type);
                return;
            default:
                return;
        }
    }

    // emits a block or a chunk as its own scope, which span covers: yields to it store into result and jump to end, and its value is loaded there
    llvm::Value* emitScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, std::optional<Token> name, SemaType* type, Span span) {
        llvm::Function* f = irbuilder.GetInsertBlock()->getParent();
        llvm::BasicBlock* end = llvm::BasicBlock::Create(context, kind == TargetKind::Chunk ? "chunk.end" : "block.end", f);
        llvm::AllocaInst* result = carriesValue(type) ? makeAlloca(lower(type), "result") : nullptr;
        exits.push_back(Exit{kind, labelOf(name), end, result, temporaries.size(), nullptr, nullptr});
        if (debug) debug->enterScope(span);
        emitStmts(stmts);
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&stmts));
        if (debug) debug->leaveScope();
        exits.pop_back();
        if (!irbuilder.GetInsertBlock()->getTerminator()) irbuilder.CreateBr(end);
        irbuilder.SetInsertPoint(end);
        return result ? irbuilder.CreateLoad(result->getAllocatedType(), result) : nullptr;
    }

    // emits an input's default as a function of the inputs before it, each copied into its slot so the default reads them the way the body does
    void defineDefault(FnDecl& fn, size_t index) {
        llvm::Function* f = defaults[&fn.inputs[index]];
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", f));
        auto& params = static_cast<FunctionSemaType*>(fn.decl->type)->params;
        beginFunction(f, params[index], {params.begin(), params.begin() + index}, fn.inputs[index].fallback->span);
        for (size_t i = 0; i < index; i++) {
            Symbol* symbol = fn.inputs[i].decl;
            (f->args().begin() + i)->setName(symbol->name);
            irbuilder.CreateStore(f->args().begin() + i, makeSlot(symbol, i + 1));
        }
        llvm::Value* value = withTemporaries([&] { return emitExpr(*fn.inputs[index].fallback); });
        // the return is at the default, so even a constant default has an instruction with a line, which a debugger needs before it shows the function's inputs
        Located located(irbuilder, debug.get(), fn.inputs[index].fallback->span);
        // a default that never finishes, like one that traps, leaves nothing to return
        if (!irbuilder.GetInsertBlock()->getTerminator()) {
            if (value) {
                irbuilder.CreateRet(value);
            } else {
                irbuilder.CreateUnreachable();
            }
        }
        endFunction();
    }

    // emits a function's body: every parameter is copied into a slot so it acts like a binding, then the statements run in the function's own scope
    void define(FnDecl& fn) {
        llvm::Function* f = functionOf(fn.decl);
        llvm::BasicBlock* definition = llvm::BasicBlock::Create(context, "definition", f);
        irbuilder.SetInsertPoint(definition);
        auto& signature = static_cast<FunctionSemaType&>(*fn.decl->type);
        beginFunction(f, signature.returns, signature.params, fn.span);
        returnsView = asView(signature.returns) != nullptr;
        size_t hidden = fn.inputs.size();
        for (size_t i = 0; i < fn.inputs.size(); i++) {
            Symbol* symbol = fn.inputs[i].decl;
            (f->args().begin() + i)->setName(symbol->name);
            irbuilder.CreateStore(f->args().begin() + i, makeSlot(symbol, i + 1));
            // a view input's guards come after every input
            if (asView(signature.params[i])) {
                llvm::Value* guards = f->getArg(hidden++);
                guards->setName(std::string(symbol->name) + ".guards");
                llvm::AllocaInst* slot = makeAlloca(irbuilder.getPtrTy(), std::string(symbol->name) + ".guards");
                irbuilder.CreateStore(guards, slot);
                guardSlots[symbol] = slot;
            }
        }
        // the body is the function's own scope, so a yield at its top level returns
        exits.push_back(Exit{TargetKind::Function, fn.name.text, nullptr, nullptr, temporaries.size(), nullptr, nullptr});
        emitStmts(fn.body->stmts);
        exits.pop_back();
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropAll(sema.dropsAt(&fn.body->stmts));
        // falling off the end happens at the closing brace, so an empty function still has an instruction with a line
        Located located(irbuilder, debug.get(), Span{fn.body->span.end - 1, fn.body->span.end});
        // a void function can fall off its end, and anything else ending here is a block nothing reaches, like the end of a scope every path left
        if (!irbuilder.GetInsertBlock()->getTerminator()) {
            if (f->getReturnType()->isVoidTy()) {
                irbuilder.CreateRetVoid();
            } else {
                irbuilder.CreateUnreachable();
            }
        }
        endFunction();
    }
public:
    // name is the module's name, the source file's stem, the source manager is only read, for trap messages and debug info, and the debug options say how much debug info to write
    Codegen(std::string_view name, SourceManager& m, const Sema& checked, DebugOptions debugOptions = {}) : module(std::make_unique<llvm::Module>(name, context)), irbuilder(context), symbolPrefix("cheri." + std::string(name)), manager(m), sema(checked) {
        if (debugOptions.level != DebugLevel::None) debug = std::make_unique<DebugInfo>(*module, manager.text(), std::move(debugOptions));
    }
    // says which machine the module is for before anything is emitted, since a sum is as big as its largest payload, which the machine decides
    void target(const llvm::Triple& triple, const llvm::DataLayout& layout) {
        module->setTargetTriple(triple);
        module->setDataLayout(layout);
    }
    // makes cheri_run_test, which the test runtime calls with a test's number, its place among the tests, and which calls that test and returns, where a number that's no test's does nothing
    void emitTestRunner(const std::vector<Test>& tests) {
        auto* type = llvm::FunctionType::get(irbuilder.getVoidTy(), {irbuilder.getInt64Ty()}, false);
        llvm::Function* runner = llvm::Function::Create(type, llvm::Function::ExternalLinkage, "cheri_run_test", *module);
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", runner));
        llvm::BasicBlock* done = llvm::BasicBlock::Create(context, "done", runner);
        llvm::SwitchInst* which = irbuilder.CreateSwitch(runner->getArg(0), done, tests.size());
        for (size_t i = 0; i < tests.size(); i++) {
            llvm::BasicBlock* run = llvm::BasicBlock::Create(context, "test", runner);
            which->addCase(irbuilder.getInt64(i), run);
            irbuilder.SetInsertPoint(run);
            irbuilder.CreateCall(functionOf(tests[i].fn->decl));
            irbuilder.CreateBr(done);
        }
        irbuilder.SetInsertPoint(done);
        irbuilder.CreateRetVoid();
    }

    // lowers a whole checked program: every function is declared first, nested ones included, then every body is defined, then start is exported for the runtime, or, for a file of tests, the runner that calls them
    std::unique_ptr<llvm::Module> generate(std::vector<std::unique_ptr<Stmt>>& program, const std::vector<Test>& tests = {}) {
        // functions can be declared anywhere at the top, including inside top-level blocks, so the whole program is searched
        collectStmts(program, symbolPrefix);
        // everything at the top that isn't a function runs once, in order, in cheri.module.init, which the runtime calls before start
        llvm::Function* init = llvm::Function::Create(llvm::FunctionType::get(irbuilder.getVoidTy(), false), llvm::Function::ExternalLinkage, symbolPrefix + ".init", *module);
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", init));
        beginFunction(init, nullptr, {}, Span{0, 0}, true);
        emitStmts(program);
        irbuilder.CreateRetVoid();
        endFunction();
        llvm::GlobalAlias::create("cheri_init", init);
        // what the top-level bindings own is freed in cheri.module.fini, which the runtime calls once start or a test returns, so a program ends with nothing left on the heap
        llvm::Function* fini = llvm::Function::Create(llvm::FunctionType::get(irbuilder.getVoidTy(), false), llvm::Function::ExternalLinkage, symbolPrefix + ".fini", *module);
        irbuilder.SetInsertPoint(llvm::BasicBlock::Create(context, "definition", fini));
        beginFunction(fini, nullptr, {}, Span{0, 0}, true);
        for (Symbol* symbol : owningGlobals) drop(irbuilder.CreateLoad(lower(symbol->type), globals.at(symbol)), symbol->type);
        irbuilder.CreateRetVoid();
        endFunction();
        llvm::GlobalAlias::create("cheri_fini", fini);
        // externs have no body, so they stay declarations for the linker to fill in
        for (FnDecl* fn : functions) {
            if (fn->body) define(*fn);
            for (size_t i = 0; i < fn->inputs.size(); i++) {
                if (fn->inputs[i].fallback) defineDefault(*fn, i);
            }
        }
        // a predicate's function can check another's, so the list grows as they're defined
        for (size_t i = 0; i < holdsOrder.size(); i++) defineHolds(*holdsOrder[i]);
        // the entry point is the start declared at the top of the file, looking through attributes, and not one nested in a top-level block, which gets the same prefix
        for (auto& stmt : program) {
            Stmt* top = stmt.get();
            while (top != nullptr && top->kind == StmtKind::Attr) top = static_cast<AttrStmt&>(*top).target.get();
            if (top == nullptr || top->kind != StmtKind::Decl) continue;
            auto& decl = *static_cast<DeclStmt&>(*top).decl;
            if (decl.kind == DeclKind::Fn && static_cast<FnDecl&>(decl).name.text == "start") llvm::GlobalAlias::create("cheri_start", declared[static_cast<FnDecl&>(decl).decl]);
        }
        if (!tests.empty()) emitTestRunner(tests);
        if (debug) debug->finish();
        return std::move(module);
    }
};
