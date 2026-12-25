#pragma once

#include <cmath>
#include <utility>
#include <optional>
#include "../debug.hpp"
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

    // the owning values made in each statement being emitted, and in each condition inside one, innermost last, which are freed once it's done with them
    struct Temporary {
        llvm::Value* value;
        SemaType* type;
        bool isOnStack;
    };
    std::vector<std::vector<Temporary>> temporaries;
    // the function ordering each type that's ordered by what it's made of, which compares its parts in order
    std::unordered_map<SemaType*, llvm::Function*> orderFunctions;
    // the function showing each type by what it's made of, and std.text's functions, by their names
    std::unordered_map<SemaType*, llvm::Function*> showFunctions;
    std::unordered_map<std::string, Symbol*> textFunctions;
    // a text being made: where its buffer is, and the line it's made on, for a trap
    struct Making {
        llvm::Value* buffer;
        llvm::Value* line;
    };

    // a range's flags: whether it counts down, whether it's empty, whether its floats are more than its index can count, whether it's an interval of floats with no stride, and whether an interval leaves out its start or its end
    enum RangeFlag : uint8_t { CountsDown = 1, IsEmpty = 2, IsSaturated = 4, IsUnstrided = 8, StartOpen = 16, EndOpen = 32 };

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

    // sema types lowered to LLVM types, in emit/types.hpp
    const llvm::fltSemantics& semantics(FloatFormat format);
    bool isFp8(const FloatSemaType& type);
    llvm::Type* lower(SemaType* type);
    bool isNullable(const SumSemaType& sum);
    llvm::IntegerType* tagType(const SumSemaType& sum);
    llvm::StructType* payloadType(const SumSemaType& sum, size_t variant);
    llvm::Value* sizeOf(llvm::Type* type);
    SemaType* flowedType(const Expr& e);

    // functions: declaring, defining, and the whole program, in emit/functions.hpp
    void beginFunction(llvm::Function* f, SemaType* returns, const std::vector<SemaType*>& params, Span span, bool isArtificial = false);
    void endFunction();
    llvm::Function* functionOf(Symbol* symbol);
    void declare(FnDecl& fn, std::string prefix);
    llvm::FunctionType* withGuards(FnDecl& fn, llvm::FunctionType* type);
    void collectStmts(std::vector<std::unique_ptr<Stmt>>& stmts, const std::string& prefix);
    void collectStmt(Stmt& s, const std::string& prefix);
    void collectExpr(Expr& e, const std::string& prefix);
    void defineDefault(FnDecl& fn, size_t index);
    void define(FnDecl& fn);

    // the runtime's traps, which stop the program with what went wrong, in emit/traps.hpp
    llvm::Function* trap();
    void trapIf(llvm::Value* fails, const std::string& message, Span span);
    llvm::Function* indexTrap();
    llvm::Function* sliceTrap(bool isDown);
    std::string sourceText(Span span);

    uint64_t lineOf(Span span);
    std::string quoted(Span span);

    // memory: slots, globals, the heap, and freeing and copying what's owned, in emit/memory.hpp
    void storeWhole(llvm::Value* value, llvm::Value* address);
    // strings with values in them, and show, in emit/text.hpp
    llvm::StructType* bufferType();
    llvm::Function* appendFunction();
    void append(const Making& text, llvm::Value* bytes, llvm::Value* count);
    void append(const Making& text, const std::string& written);
    void appendMade(const Making& text, Symbol* function, const std::vector<llvm::Value*>& values);
    Symbol* textFunction(const std::string& name);
    void appendString(const Making& text, llvm::Value* bytes, llvm::Value* count, bool isRunes, bool isNested);
    void appendFloat(const Making& text, llvm::Value* value, FloatFormat format);
    void appendShown(const Making& text, llvm::Value* value, SemaType* type, bool isNested);
    llvm::Function* showFunction(SemaType* type);
    llvm::Value* makeText(Span span, const std::function<void(const Making&)>& fill);
    llvm::Value* emitText(TextExpr& e);
    llvm::Value* emitShow(Expr& value, bool isByElement, Span span);
    llvm::Value* emitSyscall(const Sema::SystemCall& asked, CallExpr& call);
    llvm::Value* addressList(llvm::Value* strings, llvm::Type* string);
    llvm::Value* callPart(Symbol* function, std::vector<llvm::Value*> args);
    llvm::Value* emitScan(const Sema::ScanCall& scan, Expr& e);

    void freeMemory(llvm::Value* memory);
    llvm::Value* allocate(llvm::Value* count, llvm::Type* element, bool isZeroed, Span span);
    llvm::Value* heapArray(llvm::Type* type, llvm::Value* data, llvm::Value* length);
    void drop(llvm::Value* value, SemaType* type, bool isFreed = true);
    llvm::Function* ownedFunction(NamedSemaType& named, bool isCopy);
    llvm::Value* copy(llvm::Value* value, SemaType* type, Span span);
    void dropAll(const std::vector<Symbol*>& symbols);
    void dropTemporaries(size_t depth);
    llvm::AllocaInst* makeAlloca(llvm::Type* type, std::string_view name);
    llvm::AllocaInst* makeSlot(Symbol* symbol, unsigned input = 0);
    llvm::Type* slotType(Symbol* symbol);
    llvm::Value* addressOf(Symbol* symbol);
    llvm::GlobalVariable* makeGlobal(Symbol* symbol);

    // places: bindings, elements, slices, and addresses, in emit/places.hpp
    llvm::Value* placeAddress(Expr& e);
    llvm::Value* findPlace(Expr& e);
    const Expr* stripped(const Expr* e);
    llvm::Value* elementAddress(IndexExpr& index);
    llvm::Value* emitSlice(IndexExpr& index);
    llvm::Value* emitAddress(Expr& place);
    llvm::Value* lend(Expr& e, bool isWritten);
    llvm::Value* partAt(SemaType* type, llvm::Value* address, size_t index);

    // refinements, invariants, and the guards a view's writes check, in emit/guards.hpp
    void setGuards(Symbol* symbol, llvm::Value* guards);
    llvm::Value* rootGuards(Expr& place);
    llvm::Value* guardWhole(llvm::Value* address, SemaType* type, Span span, llvm::Value* outside);
    llvm::Value* guardWhole(llvm::Value* address, SemaType* type, const std::string& what, llvm::Value* outside);
    std::pair<llvm::Value*, llvm::Value*> guardedPlace(Expr& place, bool isWhole);
    void checkRefinement(llvm::Value* value, NamedSemaType& refinement, Span span);
    std::string brokenMessage(Span span, NamedSemaType& named);
    std::string brokenMessage(const std::string& what, NamedSemaType& named);
    llvm::Function* holdsFunction(NamedSemaType& named);
    void defineHolds(NamedSemaType& named);
    llvm::StructType* guardType();
    llvm::Value* makeGuard(llvm::Value* object, NamedSemaType& named, const std::string& message, llvm::Value* outside);
    llvm::Value* joinGuards(llvm::Value* a, llvm::Value* b);
    llvm::Constant* noGuard();
    void checkGuards(llvm::Value* chain, Span span);
    llvm::Function* guardsFunction();

    // sums: tags, payloads, and comparing them, in emit/sums.hpp
    llvm::Value* tagOf(SumSemaType& sum, llvm::Value* value);
    llvm::Value* makeVariant(SumSemaType& sum, size_t variant, const std::vector<llvm::Value*>& elements);
    llvm::Value* payloadAddress(SumSemaType& sum, llvm::Value* address);
    llvm::Value* payloadOf(SumSemaType& sum, llvm::Value* value, size_t variant);
    void forOwningVariants(SumSemaType& sum, llvm::Value* value, const std::function<void(size_t, llvm::Value*)>& each);
    llvm::Value* compareSums(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SumSemaType& sum);

    // comparing addresses, handles, tuples, and arrays, and ordering anything ordered, in emit/comparisons.hpp
    llvm::Value* orderOf(SemaType* type, llvm::Value* a, llvm::Value* b);
    llvm::Value* emitOrderCall(const Sema::OrderCall& call);
    // a range's lowest and highest elements, and whether an interval leaves each out
    struct RangeBounds {
        llvm::Value* low;
        llvm::Value* lowOpen;
        llvm::Value* high;
        llvm::Value* highOpen;
    };
    RangeBounds rangeBounds(llvm::Value* range, RangeSemaType& type);
    llvm::Value* orderRanges(llvm::Value* a, llvm::Value* b, RangeSemaType& type);
    llvm::Function* orderFunction(SemaType* type);
    llvm::Value* compareAddresses(TokenKind op, llvm::Value* lhs, llvm::Value* rhs);
    llvm::Value* compareHeapArrays(TokenKind same, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& array);
    llvm::Value* compareAny(TokenKind op, llvm::Value* lhs, SemaType* lhsType, llvm::Value* rhs, SemaType* rhsType);
    llvm::Value* compareHandles(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, HandleSemaType& handle);
    llvm::Value* compareTuples(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, TupleSemaType& tuple);
    llvm::Value* compareArrays(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, ArraySemaType& array);
    llvm::Value* compare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type);

    // ranges: making them, their elements, and comparing them, in emit/ranges.hpp
    llvm::Value* rangeFlag(llvm::Value* range, RangeFlag flag);
    llvm::Value* flagIf(llvm::Value* condition, RangeFlag flag);
    llvm::Value* rangeKey(llvm::Value* value, SemaType* element);
    llvm::Value* rangeMaxKey(SemaType* element);
    llvm::Type* rangeWork(FloatSemaType& element);
    llvm::Value* toWork(llvm::Value* value, FloatSemaType& element);
    llvm::Value* fromWork(llvm::Value* value, FloatSemaType& element, Span span);
    llvm::Value* farthest(FloatSemaType& element, bool isNegative);
    std::optional<bool> countsUp(RangeExpr& range);
    llvm::Value* emitRange(RangeExpr& range);
    llvm::Value* emitFloatRange(RangeExpr& range, FloatSemaType& element, llvm::Value* start, llvm::Value* second, llvm::Value* end, bool isStartOpen, bool isEndOpen);
    std::pair<llvm::Value*, llvm::Value*> surrogates(llvm::Value* range);
    std::pair<llvm::Value*, llvm::Value*> rangeLast(llvm::Value* range, RangeSemaType& type);
    void trapIfUnstrided(llvm::Value* range, RangeSemaType& type, Span span);
    std::string uncountable(llvm::Value* last);
    llvm::Value* rangeLength(llvm::Value* range, RangeSemaType& type, Span span);
    llvm::Value* rangeElement(llvm::Value* range, RangeSemaType& type, llvm::Value* i, Span span);
    llvm::Value* emitRangeIndex(IndexExpr& index);
    llvm::Value* rangeHas(llvm::Value* range, RangeSemaType& type, llvm::Value* x);
    llvm::Value* compareRanges(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, RangeSemaType& type);

    // numbers: arithmetic, comparisons, and conversions on integers, floats, characters, fools, and tools, in emit/numbers.hpp
    llvm::Value* checked(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span);
    llvm::Value* divide(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span);
    llvm::Value* shift(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span);
    llvm::Value* intArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type, Span span);
    llvm::Value* intCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, IntSemaType& type);
    llvm::Value* intToInt(llvm::Value* value, IntSemaType& from, IntSemaType& to, Span span);
    IntSemaType& codePointOf(SemaType* type);
    llvm::Value* convertCharacter(llvm::Value* value, SemaType* from, SemaType* to, Span span);
    llvm::Value* foolProduct(llvm::Value* lhs, llvm::Value* rhs);
    llvm::Value* foolXor(llvm::Value* lhs, llvm::Value* rhs, bool isTool = false);
    llvm::Value* convertFool(llvm::Value* value, SemaType* from, SemaType* to, Span span);
    llvm::Value* convertTool(llvm::Value* value, SemaType* from, SemaType* to, Span span);
    llvm::Value* isNaN(llvm::Value* value);
    llvm::Value* floatArithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type, Span span);
    llvm::Value* floatCompare(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, FloatSemaType& type);
    llvm::Value* intToFloat(llvm::Value* value, IntSemaType& from, llvm::Type* to);
    void trapIfNaNInto(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span);
    llvm::Value* floatToInt(llvm::Value* value, IntSemaType& to, Span span);
    llvm::Value* floatToFloat(llvm::Value* value, FloatSemaType& from, FloatSemaType& to, Span span);
    llvm::Function* fp8Conversion(const FloatSemaType& type, std::string_view direction, llvm::Type* result, llvm::Type* param);
    llvm::Value* widen(llvm::Value* byte, FloatSemaType& type);
    llvm::Value* narrow(llvm::Value* value, FloatSemaType& type, Span span);
    llvm::Value* arithmetic(TokenKind op, llvm::Value* lhs, llvm::Value* rhs, SemaType* type, Span span);
    llvm::Value* negate(llvm::Value* value, SemaType* type, Span span);
    llvm::Value* convert(llvm::Value* value, SemaType* from, SemaType* to, Span span);
    llvm::Value* floatConstant(const llvm::APFloat& value, FloatSemaType& type);
    llvm::Value* exclusiveOr(llvm::Value* lhs, llvm::Value* rhs, SemaType* type);

    // expressions, literals, packs, methods, and making handles, in emit/exprs.hpp
    llvm::Value* emitPack(PackExpr& pack);
    llvm::Value* emitIntLiteral(IntLiteralExpr& literal);
    llvm::Value* emitFloatLiteral(FloatLiteralExpr& literal);
    llvm::Value* shortCircuit(bool isAnd, llvm::Value* lhs, SemaType* type, Expr& rhsExpr);
    llvm::Value* emitConversion(Expr& callee, Expr& arg, Span span);
    bool isMethod(const Expr& callee);
    llvm::Value* emitMethod(const Expr& callee, Expr& object, const std::vector<Expr*>& args, Span span);
    SemaType* arrayElement(SemaType* type);
    llvm::Value* convertString(const std::vector<Expr*>& args, HandleSemaType& handle, Span span);
    llvm::Value* emitMake(Expr& made, Expr& callee, const std::vector<Expr*>& args, Span span);
    llvm::Value* emitExpr(Expr& e);
    llvm::Value* emitMade(Expr& e, Symbol* maker);
    llvm::Value* emitValue(Expr& e);

    // calls, and the views they yield, in emit/calls.hpp
    llvm::Value* callDefinition(Symbol* definition, const std::vector<llvm::Value*>& values);
    IdentifierExpr& calledName(Expr& callee);
    Symbol* viewCallee(Expr& e);
    llvm::Value* callOperator(Expr& e, Symbol* definition, const std::vector<Expr*>& operands);
    llvm::Value* readView(Expr& e, llvm::Value* result);
    llvm::Value* emitView(Expr& e, Symbol* function);
    llvm::Value* emitArguments(Symbol* function, std::vector<Expr*> written, const std::vector<Expr*>& inputs, Expr& call);
    llvm::Value* emitCall(llvm::Function* f, std::vector<llvm::Value*> args);
    void neverAfter();
    bool isZeroDefault(SemaType* type);
    llvm::Value* emitDefault(SemaType* type, Expr& at);

    // statements, scopes, and yields, in emit/stmts.hpp
    std::optional<std::string_view> labelOf(const std::optional<Token>& name);
    Exit& resolveExit(YieldStmt& yield);
    bool carriesValue(SemaType* type);
    void emitStmt(Stmt& s);
    void emitStatement(Stmt& s);
    void emitStmts(std::vector<std::unique_ptr<Stmt>>& stmts);
    llvm::Value* emitScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, std::optional<Token> name, SemaType* type, Span span);

    // matches, their patterns, and destructuring, in emit/matches.hpp
    void testPattern(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, TokenKind equality, llvm::BasicBlock* fail);
    void bindArm(Pattern& pattern, llvm::Value* value, llvm::Value* address, SemaType* type, llvm::Value* guards = nullptr, const std::string& what = "");
    llvm::Value* emitMatch(MatchExpr& match);
    size_t fieldAt(const PackPattern& pack, size_t i);
    bool bindsView(const Pattern& pattern);
    void bindParts(Pattern& pattern, llvm::Value* value, SemaType* type, bool isAddress, llvm::Value* guards = nullptr, const std::string& what = "");

    // loops, in emit/loops.hpp
    llvm::Value* emitRepeat(RepeatExpr& repeat);
    std::function<void()> beginForEach(RepeatExpr& repeat, llvm::BasicBlock* body, llvm::BasicBlock* leave, llvm::BasicBlock* next);

    // sema interns its types, so each one is lowered once and looked up by pointer after that
    std::unordered_map<SemaType*, llvm::Type*> lowered;

    // the LLVM function for every function symbol, filled in before any body is emitted so calls can reach functions defined later
    std::unordered_map<Symbol*, llvm::Function*> declared;
    // every function in the order it was declared, nested ones included, so they can all be defined once every signature exists
    std::vector<FnDecl*> functions;

    // the LLVM function for every input's default, which takes the inputs before it and gives the default's value
    std::unordered_map<const Param*, llvm::Function*> defaults;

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

    std::unordered_map<NamedSemaType*, llvm::Function*> dropFunctions;
    std::unordered_map<NamedSemaType*, llvm::Function*> copyFunctions;

    // emits body with a frame of temporaries of its own, freed once it's done, for a condition or anything else that runs apart from the rest of its statement
    template <typename Body>
    auto withTemporaries(Body body) {
        temporaries.emplace_back();
        auto value = body();
        if (!irbuilder.GetInsertBlock()->getTerminator()) dropTemporaries(temporaries.size() - 1);
        temporaries.pop_back();
        return value;
    }

    // the guards on what each view is inside of, in a slot beside its own, for the views that have any
    std::unordered_map<Symbol*, llvm::Value*> guardSlots;

    // the guards each view argument of the call being made is given
    std::unordered_map<const Expr*, llvm::Value*> argumentGuards;

    // the place a compound assignment calls a defined operator on, which is found before the call, so its index runs once
    struct FoundPlace {
        Expr* place;
        llvm::Value* address;
        llvm::Value* guards;
    };
    std::optional<FoundPlace> foundPlace;
    // the guards a call that yields a view gave its inputs, which the view it yields could be inside of
    std::unordered_map<const Expr*, llvm::Value*> calledGuards;

    // the addresses of the objects an assignment writes inside of whose invariants it checks again, filled in as its place is found
    std::unordered_map<const Expr*, llvm::Value*> objectAddresses;

    // the unsigned integer type a character is converted and compared as, which holds its code point: a char is 8 bits and a rune 32, named after the character, so a trap says which one a value didn't fit in
    IntSemaType charBits{8, false, false, "char"};
    IntSemaType runeBits{32, false, false, "rune"};

    // the unsigned byte a fool is compared as, where 0 stands for 0 and 255 for 1, so the steps compare in order
    IntSemaType foolBits{8, false, false, "fool"};
    // an address compares as an unsigned number
    IntSemaType addressBits{64, false, false, "addr"};

    // a tool's values as its byte, ordered the way && and || take them, false 0, indet 1, and true 2, so ! is 2 - x
    static constexpr uint8_t toolIndet = 1;
    static constexpr uint8_t toolTrue = 2;
    IntSemaType toolBits{8, false, false, "tool"};

    // a double, NaN-free, which a fool becomes on its way to any float, since it holds every k / 255 closer than any narrower float can, so the value rounds only once, when it's narrowed
    FloatSemaType semaDouble{FloatFormat::Double, true, 53, 1.79769313486231570815e308L, "f64"};

    std::unordered_map<NamedSemaType*, llvm::Function*> holdsFunctions;
    std::vector<NamedSemaType*> holdsOrder;

    // whether the function being defined yields a view, so its yields to it yield addresses
    bool returnsView = false;

    // the stack slot of every local and parameter
    std::unordered_map<Symbol*, llvm::AllocaInst*> locals;

    // the global for every top-level binding, which the init function fills in before start runs, and the ones that own something, in the order they're made, which the fini function frees last made first
    std::unordered_map<Symbol*, llvm::GlobalVariable*> globals;
    std::vector<Symbol*> owningGlobals;

public:
    // name is the module's name, the source file's stem, the source manager is only read, for trap messages and debug info, and the debug options say how much debug info to write
    Codegen(std::string_view name, SourceManager& m, const Sema& checked, DebugOptions debugOptions = {}) : module(std::make_unique<llvm::Module>(name, context)), irbuilder(context), symbolPrefix("cheri." + std::string(name)), manager(m), sema(checked) {
        if (debugOptions.level != DebugLevel::None) debug = std::make_unique<DebugInfo>(*module, manager, std::move(debugOptions));
    }
    void target(const llvm::Triple& triple, const llvm::DataLayout& layout);
    static bool isSystemKnown(const llvm::Triple& triple);
    // whether the program asks the system for anything
    bool usesSystem = false;
    void emitTestRunner(const std::vector<Test>& tests);

    std::unique_ptr<llvm::Module> generate(const std::vector<Unit>& units, const std::vector<Test>& tests = {});
    void writeFileNames();
    std::string prefixOf(size_t file);
};
