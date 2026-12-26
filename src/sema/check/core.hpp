#pragma once

#include <map>
#include <algorithm>
#include <cmath>
#include <deque>
#include <regex>
#include <set>
#include <tuple>
#include <unordered_set>
#include "../cfg.hpp"
#include "codes/sema.hpp"
#include "../coverage.hpp"
#include "../context.hpp"
#include "operators.hpp"
#include "../scope.hpp"
#include "../target.hpp"
#include "ast.hpp"
#include "program.hpp"
#include "prelude.hpp"
#include "../type.hpp"

// one place a name appears, where it's declared or used, and the symbol it means
struct Use {
    Span span;
    Symbol* symbol;
    bool isDeclaration;
};

// every use, which tells what's noted of each as it's added, so a use of a function is a call of it wherever it's made, even in a generic's copy, whose uses are dropped after
struct Uses : std::vector<Use> {
    std::function<void(const Use&)> noted;
    void push_back(const Use& use) {
        if (noted) noted(use);
        std::vector<Use>::push_back(use);
    }
};

// the type an expression's context wanted, which the language server ranks completions by
struct Expectation {
    Span span;
    SemaType* type;
};

// one argument of a call by name: its span, name included, whether it's named, and the input it goes to, when it goes to one
struct CallArg {
    Span span;
    bool isNamed;
    std::optional<size_t> input;
};

// a call of a function by name, with its arguments and where its ) is, which the language server's signature help and parameter hints read, where a pipe's first argument is the piped value, outside any parentheses, and a pipe of a bare name has no )
struct Call {
    Span span;
    Symbol* function;
    std::vector<CallArg> args;
    std::optional<size_t> close;
    bool isPipe;
};

// a function's span and the owner number its own locals get, so the language server can tell which locals a position can reach
struct Body {
    Span span;
    size_t owner;
};

// a step of a forward pipe, or the value the pipe starts from, and the type it gives, which the language server shows at the end of each line of a pipe spread over several
struct Step {
    Span span;
    SemaType* type;
};

// a scope with a name, a function's body or a named block, match, loop, or chunk, whose closing brace the language server labels with that name
struct Label {
    Span span;
    std::string_view name;
};

// what a file is checked as: a module, which is how the language server and the tests check a .moya file, a program that will run, which needs a start, or a .toya file of tests, which can't have one, since cheri test runs its tests instead
enum class Role { Module, Program, Tests };

// a function marked @test, named the way a debugger names it, outer.inner for a nested one, with the text its trap's message has to hold when it's expected to trap, and the seconds it gets when it has a limit
struct Test {
    const FnDecl* fn;
    std::string name;
    std::optional<std::string> traps;
    std::optional<uint64_t> timeout;
};

// where a named pack's values go in its record, the field each one names in the order they're written, and the defaults that fill the fields it leaves out
struct PackLayout {
    std::vector<size_t> positions;
    std::vector<std::pair<size_t, Expr*>> defaults;
};

// sema resolves every name to its symbol and gives every expression a type, writing both straight into the AST
class Sema {
public:
    // what a scan reads: its format's pieces, the function reading each value and whether it's a string, which reads a word, the file, as a place or stdin, whether it reads a whole line, and std.io's isEnded, matchPiece, word, endLine, and skipLine
    struct ScanCall {
        std::vector<std::string> pieces;
        std::vector<Symbol*> readers;
        std::vector<bool> isWords;
        Expr* file = nullptr;
        Symbol* input = nullptr;
        bool isLine = false;
        std::vector<Symbol*> parts;
    };

    // a request a standard module can make of the system: its name, its inputs, its number on x86-64 and ARM64 Linux, and whether it never comes back
    struct SystemCall {
        const char* name;
        const char* inputs;
        int x86;
        int arm64;
        bool isNever = false;
    };

private:
    TypeContext context;
    DiagnosticEngine& engine;
    // every symbol lives here, so the pointers in scopes and identifiers never dangle
    std::deque<Symbol> symbols;
    // the innermost lexical scope
    Scope* scope;
    // which function body is being checked, 0 at the top of the file, and how many have been numbered so far
    size_t owner;
    size_t functions;
    // every construct a yield could target right now, innermost last
    std::vector<Target> targets;
    // what the language server reads once checking is done: every use of a name, every expected type, every call, every function body, every binding whose type was inferred, every pipe step, and every named scope
    Uses uses;
    // what each function does to the world, io and alloc, by itself, through what it calls, and all of it, and the functions whose written effects are checked
    static constexpr unsigned effectIo = 1;
    static constexpr unsigned effectAlloc = 2;
    std::vector<const FnDecl*> effectOwners;
    std::unordered_map<const FnDecl*, unsigned> directEffects;
    std::unordered_map<const FnDecl*, std::set<const FnDecl*>> callees;
    std::unordered_map<const FnDecl*, unsigned> effects;
    std::vector<const FnDecl*> effectChecked;
    std::vector<Expectation> expectations;
    std::vector<Call> calls;
    std::vector<Body> bodies;
    std::vector<const Symbol*> inferred;
    std::vector<Step> steps;
    std::vector<Label> labels;
    // what the file is checked as, every test found so far, and the functions around the one being checked, outermost first, which a nested test's name starts with
    Role role = Role::Module;
    std::vector<Test> tests;
    // the value of every immutable binding whose initializer folds to an integer, which array sizes and constant indices can use
    std::unordered_map<const Symbol*, uint64_t> constants;
    std::vector<std::string_view> enclosing;
    // the module being checked, by its file's number, every module's scope, what each exports, and the fields that go with an exported type
    size_t currentModule = 0;
    std::unordered_map<size_t, std::unique_ptr<Scope>> moduleScopes;
    std::vector<std::unique_ptr<Scope>> importScopes;
    std::unordered_set<const Symbol*> exported;
    std::vector<const Symbol*> imported;
    std::unordered_map<const NamedSemaType*, std::unordered_set<std::string>> exportedFields;
    // the modules that asked for the copy of a generic being checked, whose functions are what its types follow their bounds by, and the ones that asked for each copy
    std::vector<size_t> witnesses;
    std::unordered_map<const FnDecl*, std::vector<size_t>> askedFrom;
    // a literal in a generic's body that goes to one of its type parameters, or an argument of one's call, and what it needs of the type: an integer's value, a float's, a NaN, or a character
    struct LiteralNeed {
        enum Kind { Integer, Float, Nan, Character } kind;
        unsigned __int128 value;
        long double real;
        bool isNegated;
        std::string text;
        Span span;
    };

    // a protocol only built-in types follow: the one it's written as, Int for Int[32], and its width in bits, or 0 for any
    struct NumberProtocol {
        NamedSemaType* family;
        unsigned bits;
    };

    // each generic's parameters and each copy's, in order, where a type parameter is a type symbol, which in a copy names the type it was given, and a comptime integer is an immutable value of its integer type
    std::unordered_map<const FnDecl*, std::vector<Symbol*>> genericParams;
    // what stands for a comptime integer parameter's value in a type, like the N in arr[N, T], by the parameter's symbol
    std::unordered_map<const Symbol*, ParamSemaType*> sizeParams;
    // the value a copy's comptime integer parameter was given, by its symbol in the copy
    std::unordered_map<const Symbol*, uint64_t> copyValues;
    // the statements each generic is declared in, whose end is where its copies are checked, since its scope is still open there
    std::unordered_map<const FnDecl*, const void*> declaredIn;
    // every copy of a generic made so far, by the generic and the types it was given, the generic each comes from, and the copies still to check, where sema owns each copy's tree and its name
    std::map<std::pair<const FnDecl*, std::vector<std::pair<SemaType*, uint64_t>>>, Symbol*> instances;
    std::unordered_map<const FnDecl*, const FnDecl*> copyOf;
    std::unordered_map<const FnDecl*, std::vector<FnDecl*>> copies;
    std::vector<FnDecl*> pending;
    // the statements each generic type is declared in, the copies whose predicate and defaults are still to check there, each in a tree of its own, where the copy was first asked for, and the generic types whose own check reported an error, whose copies aren't checked
    std::unordered_map<const NamedSemaType*, const void*> typeDeclaredIn;
    std::vector<std::unique_ptr<TypeDecl>> typeTrees;
    std::vector<TypeDecl*> pendingChecks;
    std::unordered_map<const NamedSemaType*, Span> typeAskedAt;
    std::unordered_set<const NamedSemaType*> failedTypes;
    std::optional<Span> askingSpan;
    std::vector<std::unique_ptr<FnDecl>> copyTrees;
    std::deque<std::string> copyNames;
    // the generics whose own check reported an error, whose copies aren't checked, and where each copy was first asked for, which is where its failure is reported
    std::unordered_set<const FnDecl*> failed;
    std::unordered_map<const FnDecl*, Span> askedAt;
    size_t copying = 0;
    // every number protocol, with those given a width, and the literals each type parameter bounded by one has to hold, its own and those of the parameters it's given to, found by scanning each generic's body where it's declared, once, before a call picks its types
    std::unordered_map<const NamedSemaType*, NumberProtocol> numberProtocols;
    std::map<std::pair<NamedSemaType*, unsigned>, NamedSemaType*> widthProtocols;
    std::unordered_map<const SemaType*, std::vector<LiteralNeed>> literalNeeds;
    std::unordered_map<const SemaType*, std::vector<const SemaType*>> needsFrom;
    std::unordered_set<const FnDecl*> scanned;
    std::unordered_map<const FnDecl*, Scope*> genericScopes;
    size_t scanning = 0;
    // the type a range of a type parameter's length is, an unsigned integer only a copy knows the width of, by the parameter, and the parameter each is for
    std::unordered_map<const SemaType*, SemaType*> lengthParams;
    std::unordered_map<const SemaType*, SemaType*> measured;
    NamedSemaType* lengthProtocol = nullptr;
    // the arguments converted to the wider type their call picked, and the calls of a type parameter, T(x), which convert
    std::unordered_map<const Expr*, SemaType*> widened;
    std::unordered_set<const Expr*> typeConversions;

    // a comptime integer a generic is given: its value, or inside another generic, that generic's own parameter, whose value only its copies know
    struct Size {
        uint64_t value = 0;
        ParamSemaType* param = nullptr;
    };

    // what a generic's call gives its parameters, by what stands for each: a type for each type parameter, and a size for each comptime integer
    struct Given {
        std::unordered_map<const SemaType*, SemaType*> types;
        std::unordered_map<const SemaType*, Size> sizes;
        bool empty() const { return types.empty() && sizes.empty(); }
    };

    // a generic operator used on some types, with what its type parameters are for them
    struct Derived {
        Symbol* generic;
        Given given;
    };

    // what a pack making a generic type's value has learned of its parameters, which it's checked against wherever they're known, and the parameters still being learned
    struct Inferring {
        Given bound;
        std::unordered_set<const SemaType*> params;
    };

    // reports something sema doesn't check yet, and poisons the result
    // what cherimoya calls a type another language names, what it is, and the protocol that will take any of its kind, if one will
    struct TypeHabit {
        std::string fixed;
        std::string what;
        std::string protocol;
    };

    // where an arm's pattern is in the subject, when the subject is a place: the paths a view of it views, and how writable it is, level by level
    struct PartPlace {
        std::optional<std::vector<Path>> paths;
        std::vector<bool> levels;
    };

    // an argument as sema checks it: the name it's given, if any, its value, and the span of both, where a pipe's value is an argument with no name
    struct Argument {
        std::optional<Token> name;
        Expr* value;
        Span span;
    };

    // a variant a name was taken to be: the type of its values, the sum that type is, and where the variant is in it, which a Some makes a Some[T] of instead
    struct VariantChoice {
        SemaType* type;
        SumSemaType* sum;
        size_t index;
        Symbol* symbol = nullptr;
    };

public:
    // a call of cmp: the type it orders and the values it compares, which codegen reads
    struct OrderCall {
        SemaType* type;
        std::vector<Expr*> operands;
        bool isPartial = false;
    };

private:

    Inferring* inferring = nullptr;
    // every operator's definitions, by its spelling, and the definition each use of one calls, by the expression or the compound assignment that uses it
    std::unordered_map<std::string, std::vector<Symbol*>> operators;
    std::unordered_map<const void*, Symbol*> operatorCalls;
    // the generic operators, by their spelling, and the generic ==s, cmps, and partialCmps, whose copies join the ones written for a type, what's being worked out from them now, and what stands for one whose use is already reported
    std::unordered_map<std::string, std::vector<Symbol*>> genericOperators;
    std::vector<Symbol*> genericEqualities;
    std::vector<Symbol*> genericCmps;
    std::vector<Symbol*> genericShows;
    std::vector<Symbol*> genericPartialCmps;
    std::set<std::pair<std::string, std::vector<SemaType*>>> deriving;
    Symbol* broken = nullptr;
    // the prelude's declarations the compiler knows by name, parsed from its source and declared in a scope around the program's, with their own symbols, which the language server finds in the prelude instead
    SourceManager langSource;
    DiagnosticEngine langEngine{langSource};
    std::vector<Token> langTokens;
    std::vector<std::unique_ptr<Stmt>> langProgram;
    std::deque<Symbol> langStore;
    std::unordered_set<const Symbol*> langSymbols;
    NamedSemaType* orderType = nullptr;
    SumSemaType* partialOrder = nullptr;
    NamedSemaType* defaultProtocol = nullptr;
    // whether the program checked is the prelude itself, which a module never imports, so what it declares is the prelude's
    bool isPrelude = false;
    // every cmp a program writes, by the type it orders, every partialCmp, by the type it orders partly, every == it writes, by the type it tells apart, and every call of cmp or partialCmp
    std::unordered_map<const SemaType*, Symbol*> cmps;
    std::unordered_map<const SemaType*, Symbol*> partialCmps;
    // the show written for each type, every function that is one, the calls of show, with the value each shows, and the protocol
    std::unordered_map<const SemaType*, Symbol*> shows;
    std::unordered_set<const Symbol*> showing;
    std::unordered_map<const Expr*, Expr*> showCalls;
    // the calls of outputArr, which show a string by its characters
    std::unordered_set<const Expr*> elementCalls;
    NamedSemaType* showProtocol = nullptr;
    // the functions that make a type from a literal, by the type and whether the literal is a float, and the one each literal or call of fromInt or fromFloat is made by
    std::map<std::pair<const SemaType*, bool>, Symbol*> makers;
    std::unordered_map<const Expr*, Symbol*> madeBy;
    // the system call each syscall makes
    std::unordered_map<const Expr*, const SystemCall*> systemCalls;
    // what each scan reads
    std::unordered_map<const Expr*, ScanCall> scanCalls;
    NamedSemaType* intExpressible = nullptr;
    NamedSemaType* floatExpressible = nullptr;
    NamedSemaType* integerProtocol = nullptr;
    NamedSemaType* floatingProtocol = nullptr;
    NamedSemaType* stringProtocol = nullptr;
    // the input written for each type, which reads it from a text, and the protocol
    std::unordered_map<const SemaType*, Symbol*> inputs;
    NamedSemaType* scanProtocol = nullptr;
    std::unordered_map<const SemaType*, Symbol*> equalities;
    // the default written for each type, let () -> default -> (r :: T), and the type each call of default() makes
    std::unordered_map<const SemaType*, Symbol*> writtenDefaults;
    std::unordered_map<const Expr*, SemaType*> defaultCalls;
    // every protocol declared, by its type: the type parameters, the type that follows it first, and the signature of each of its members over them
    // each member's symbol is what a call names inside a default, where the protocol's type follows it, and a member with a body is a generic over the protocol's type parameters that a type following it gets a copy of unless it defines its own
    struct Protocol {
        TypeDecl* decl;
        const void* statements;
        std::vector<Symbol*> params;
        std::vector<FunctionSemaType*> signatures;
        std::vector<Symbol*> members;
    };
    std::unordered_map<const NamedSemaType*, Protocol> protocols;
    std::vector<NamedSemaType*> pendingProtocols;
    // the protocol each default belongs to, and the protocols whose members are in force, inside a default, where its type follows its protocol
    std::unordered_map<const FnDecl*, NamedSemaType*> defaultOf;
    // each call of a protocol's method, x.m(y) or x |> .m(y), by the call, and the name it calls as m(x, y)
    std::unordered_map<const Expr*, IdentifierExpr*> methodCalls;
    // what each type parameter is bounded by, [T :: Ordered] or [C :: Holds[i64]], the protocol it follows, the protocol's other type parameters, and where it's written
    struct Bound {
        NamedSemaType* protocol;
        std::vector<SemaType*> rest;
        Span span;
    };
    std::unordered_map<const Symbol*, std::vector<Bound>> paramBounds;
    // what each of a generic's parameters is when nothing says, [A, B <- A], over the parameters before it
    std::unordered_map<const Symbol*, TypeArg> paramDefaults;
    // a protocol in force for the types its parameters stand for, inside a default for its own, and inside a bounded generic for the parameter it bounds, with its members over them, and what it added to the operators and orderings, which go again when it does
    struct Assumption {
        NamedSemaType* protocol;
        std::vector<SemaType*> types;
        std::vector<Symbol*> members;
        std::vector<std::pair<std::string, size_t>> added;
        std::vector<std::pair<const SemaType*, bool>> ordered;
    };
    std::vector<Assumption> assumed;
    // the generic types given their arguments while declarations are still being found, whose bounds are checked once every function that could follow them is declared, with the protocols in force where each was written
    struct WaitingBound {
        NamedSemaType* generic;
        std::vector<TypeArg> args;
        Span span;
        std::vector<std::pair<NamedSemaType*, std::vector<SemaType*>>> assumed;
    };
    std::vector<WaitingBound> waitingBounds;
    bool isHoisting = false;
    // every function whose name is overloaded, which codegen names by its inputs too
    std::unordered_set<const Symbol*> overloaded;
    std::unordered_map<const Expr*, OrderCall> orderCalls;
    // each generic type's parameters, every copy of one made so far, by the generic and what it was given, the copies made before their generic's definition was resolved, whose definitions wait for it, the generic type whose definition is being resolved, and how deep copies are being made inside each other
    std::unordered_map<const NamedSemaType*, std::vector<Symbol*>> typeParams;
    std::map<std::pair<NamedSemaType*, std::vector<TypeArg>>, NamedSemaType*> typeCopies;
    std::vector<NamedSemaType*> pendingTypes;
    NamedSemaType* definingType = nullptr;
    size_t copyDepth = 0;
    bool isCopyTooDeep = false;
    // what sema learns about ownership as it checks each function, which the control-flow graph is built from once the function is checked, and the owning values made in the statements being checked that nothing has moved yet
    Facts facts;
    std::vector<Expr*> fresh;
    // what codegen reads: the bindings to free wherever control leaves a scope, keyed by the yield, the statements whose end it reaches, the match no arm of which matched, or the loop whose condition failed, every owning value nothing moved, which is freed once its statement is done with it, and every assignment that frees what its binding held
    std::unordered_map<const void*, std::vector<Symbol*>> drops;
    std::unordered_set<const Expr*> temporaries;
    std::unordered_set<const AssignStmt*> replaces;
    // whether an input's type is being resolved, which is the one place unscoped can go without saying what holds it, and what a mode is on while one is being resolved, binding or output, which can take modes too
    bool isResolvingInput = false;
    std::string_view modeOwner;
    // every call that yields a view, with the paths of the arguments it could view, or nothing when one of them isn't a place, and what of its result can be written
    std::unordered_map<const Expr*, std::optional<std::vector<Path>>> viewCalls;
    std::unordered_map<const Expr*, std::vector<bool>> viewLevels;
    // every call that yields addresses, with the paths of the places they could name, or nothing when one of them isn't a place
    std::unordered_map<const Expr*, std::optional<std::vector<Path>>> addressCalls;
    // the inputs written as views, peek, which unlike a borrowed handle can be written whole, through to what they view
    std::unordered_set<const Symbol*> writtenViews;
    // what can go on the stack instead of the heap: every binding in a function made straight from a handle of a size known when the program compiles, with what made it, the bindings that moved or were replaced, which can't, and what's left of the first once the whole file is checked, along with the temporaries of a known size, each within stackLimit bytes
    std::unordered_map<Symbol*, Expr*> stackCandidates;
    std::unordered_set<const Symbol*> escaped;
    // every for-each binder, over a range's values or an array's elements, which say how to make them writable in their own way
    std::unordered_set<const Symbol*> rangeBinders;
    std::unordered_set<const Symbol*> elementBinders;
    // set while a slice's ends are checked, so a signed one is pointed at i64u like an index is
    bool isSliceEnds = false;
    // how deep resolveType is, the outermost type it's resolving, and what a habit's message rewrites around it, a binding, an input, or a call, when there is one
    size_t typeDepth = 0;
    Span outerType{};
    std::optional<Span> habitSpan;
    // every view of a slice, whose handle lives in the function that made it
    std::unordered_set<const Symbol*> sliceViews;
    // the places each for-each around what's being checked goes over, innermost last, which stay the same until it ends
    std::vector<std::vector<Path>> looped;
    std::unordered_map<const Expr*, uint64_t> stackMade;
    std::unordered_set<const Symbol*> stackOwners;
    static constexpr uint64_t stackLimit = 4096;
    // the length every arr[n, T](...) is made with, keyed by its callee, where a lone name in the brackets reaches sema as a type, so sema makes the name it stands for and keeps it here
    std::unordered_map<const Expr*, Expr*> lengths;
    // every name a destructuring or a match arm binds, which says it's mut in its pattern
    std::unordered_set<const Symbol*> destructured;
    // whether a type definition's predicate or defaults are being checked, which read nothing local
    bool isCheckingDefinition = false;
    // whether the record being resolved is a type definition's own, which is the only place a field can have a default
    bool isDefiningProduct = false;
    // the field each element of a record pattern takes apart
    std::unordered_map<const PackPattern*, std::vector<size_t>> recordPatterns;
    // what each assignment writes inside of whose type has a predicate, innermost first
    std::unordered_map<const AssignStmt*, std::vector<std::pair<const Expr*, NamedSemaType*>>> invariantWrites;
    // where a named pack's values go in its record, and the defaults that fill the fields it leaves out
    std::unordered_map<const PackExpr*, PackLayout> packLayouts;
    // the calls that convert a value into a defined type, which have the value's representation already
    std::unordered_set<const Expr*> namedConversions;
    // the refinements and invariants each expression has to hold where it flows into a type with a predicate, checked when codegen makes it, innermost first
    std::unordered_map<const Expr*, std::vector<NamedSemaType*>> refinementChecks;
    // the Maybes each value is wrapped in as a Some where it flows into one, innermost first
    std::unordered_map<const Expr*, std::vector<SumSemaType*>> maybeWraps;
    // the variant each bare name, qualified name, or construction makes, by its sum and its position there
    std::unordered_map<const Expr*, std::pair<SumSemaType*, size_t>> madeVariants;
    // the variant a pattern matches, a bare name like None or a variant pattern like Circle[r], by its position in the subject's sum, and the type of the payload it takes apart
    std::unordered_map<const Pattern*, size_t> patternVariants;
    std::unordered_map<const Pattern*, SemaType*> payloadTypes;
    // how many Maybes a literal or a range pattern looks through, which it matches the Some of, so 5 on a Maybe[i64] is Some[5]
    std::unordered_map<const Pattern*, size_t> somePatterns;
    // the match and arm each name an arm binds is bound in, and the names each arm binds, which an arm that's moved out of makes owners
    std::unordered_map<const Symbol*, std::pair<const MatchExpr*, const MatchArm*>> armBinders;
    std::unordered_map<const MatchArm*, std::vector<Symbol*>> armNames;
    // the type a name in a pattern says, which S040's fix makes mutable in place
    std::unordered_map<const Symbol*, const Type*> patternTypes;
    // the type each destructured name says it has, resolved once, and the types those say each element of a pack bound right there has, where a name with none leaves its element to itself
    std::unordered_map<const Type*, SemaType*> binderTypes;
    std::unordered_map<const Expr*, std::vector<SemaType*>> packHints;
    // the element every index into a tuple reads, which sema folded, since its elements have different types
    std::unordered_map<const Expr*, uint64_t> tupleIndices;
    // every fixed array passed to an input that borrows an arr[T], which lends it as one, its elements where they are and their count
    std::unordered_set<const Expr*> lent;
    std::deque<std::unique_ptr<Expr>> madeNames;
    // every range of floats with no stride, and every immutable binding of one, which can be asked whether it holds a value but not counted, indexed, or looped over
    std::unordered_set<const Expr*> unstrided;
    std::unordered_set<const Symbol*> unstridedBindings;

    // what every check uses: symbols, spans, and reporting what's wrong or not built yet, in check/basics.hpp
    SemaType* unsupported(Code code, std::string_view what, Span span);
    Span tokSpan(const Token& tok);
    std::optional<std::string_view> labelOf(const std::optional<Token>& name);
    Symbol* makeSymbol(std::string_view name, SymbolKind kind, SemaType* type, std::vector<bool> mutability, Span span, bool isOwned = true);
    std::string textOf(Span span);
    void mismatch(SemaType* expected, SemaType* actual, Span span);
    bool isPoisoned(SemaType* type);

    // other languages' habits, caught with what cherimoya writes instead, in check/habits.hpp
    std::optional<TypeHabit> typeHabit(std::string_view name);
    std::optional<std::pair<std::string, std::string>> protocolTakes(std::string_view name);
    SemaType* habitType(std::string_view name, const TypeHabit& habit, Span span);
    bool isLengthName(std::string_view name);
    SemaType* lenFunction(Expr& callee, const std::vector<Argument>& args, Span span, bool isPipe);
    SemaType* rangeFunction(const std::vector<Argument>& args, Span span);

    // written types turned into sema types, and how types relate, in check/types.hpp
    uint64_t byteSize(SemaType* type);
    std::optional<uint64_t> madeCount(const Expr& e);
    bool isMut(const Type& t);
    std::vector<bool> mutabilityOf(const Type* t, SemaType* type);
    std::optional<uint64_t> fold(const Expr& e, bool isHoisting = false);
    bool usesSize(const Expr& e);
    std::optional<uint64_t> arraySize(const GenericArg& arg, Span span);
    SemaType* resolveType(const Type& t);
    SemaType* resolveMaybe(const NamedType& named);
    SemaType* resolveRange(const NamedType& named);
    bool isRangeElement(SemaType* type);
    bool holdsError(SemaType* type);
    bool isEnumType(SemaType* type);
    IntSemaType* lengthType(SemaType* element);

    SemaType* lengthParam(SemaType* element);
    SemaType* resolveAddress(const HandleType& handle);
    void checkRefinements(const Type& t, Symbol* subject);
    std::vector<Fix> mutability(const Symbol& symbol, bool isElements = false);
    SemaType* outputType(const FnDecl& fn);
    TokenKind modeOf(const Type* t);
    bool isLendable(SemaType* heap, SemaType* actual);
    bool isComparableArrays(SemaType* lhs, SemaType* rhs);
    bool isCompatible(SemaType* expected, SemaType* actual, const Expr* flowing = nullptr);
    bool isWidening(SemaType* expected, SemaType* actual);
    bool isNumeric(SemaType* type);
    bool isByte(SemaType* type);

    // type definitions: newtypes, refinements, products, and sums, in check/definitions.hpp
    void checkTypeDecl(TypeDecl& decl);

    void checkDefinition(TypeDecl& decl);

    bool checkTypeCopies(const void* statements);
    TypeDecl* typeDeclOf(Stmt* stmt);
    void hoistTypes(std::vector<std::unique_ptr<Stmt>>& stmts);
    bool holdsItself(SemaType* type, NamedSemaType* target, std::unordered_map<NamedSemaType*, SemaType*>& bases, std::unordered_set<SemaType*>& seen);
    void declareVariants(TypeDecl& decl, NamedSemaType* named);
    SemaType* resolveSum(const TypeDecl& decl, NamedSemaType* named);

    // protocols: declaring them, and whether a type follows one, in check/protocols.hpp
    void declareProtocol(TypeDecl& decl, const void* statements);
    void resolveProtocols();
    void checkDefaults(TypeDecl& decl);
    std::vector<Symbol*> protocolFunctions(std::string_view name);
    std::optional<Given> followingGiven(Symbol* candidate, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots);
    template <typename F>
    void assuming(NamedSemaType* protocol, F body);
    bool hasProtocolMethod(SemaType* type, std::string_view name);
    SemaType* checkProtocolMethod(Expr& call, Expr& object, const MemberExpr& method, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, SemaType* expected);
    NamedSemaType* protocolOf(const Type& bound, const std::string& form);
    bool protocolArgs(NamedSemaType* protocol, SemaType* type, const Type& bound, std::vector<SemaType*>& rest);
    std::vector<Symbol*> memberCandidates(const FnDecl& member, SemaType* first);
    SemaType* builtinGives(const OpInfo& op, const std::vector<SemaType*>& params);
    bool requireOperatorBound(const OpInfo& op, const std::vector<SemaType*>& operands, Span span);
    bool requireUndecided(const std::vector<Symbol*>& params, Symbol* unknown, const Given& bound, Span span);
    std::string boundText(NamedSemaType* protocol, const Given& given);
    void resolveDefaults(const std::vector<GenericParam>& generics, const std::vector<Symbol*>& params);
    std::optional<TypeArg> resolveTypeArg(const GenericArg& arg, const Symbol& param, const std::string& name);
    bool giveDefault(Symbol* param, Given& given);
    size_t requiredCount(const std::vector<Symbol*>& params);
    void solveBounds(const std::vector<Symbol*>& params, Given& bound);
    std::vector<size_t> missingMembers(NamedSemaType* protocol, const Given& given);
    std::vector<std::pair<NamedSemaType*, Given>> requiredOf(NamedSemaType* protocol, const Given& given);
    bool follows(NamedSemaType* protocol, const Given& given);
    bool requireFollows(SemaType* type, NamedSemaType* protocol, const Given& given, Span span, std::vector<Note> also = {});
    void resolveBounds(const std::vector<GenericParam>& generics, const std::vector<Symbol*>& params);
    void resolveBound(const Type& written, Symbol* param);
    bool requireTypeBounds(NamedSemaType* generic, const std::vector<TypeArg>& args, Span span);
    void checkWaitingBounds();
    void assume(NamedSemaType* protocol, const std::vector<SemaType*>& types);
    void assumeBounds(const std::vector<Symbol*>& params);
    void unassume(size_t to);
    bool requireBounds(const std::vector<Symbol*>& params, const Given& given, const std::string& of, Span span);
    void checkWitness(WitStmt& wit);

    // the prelude's lang items, and Ordered: the cmp a type is ordered by, written or derived, in check/lang.hpp
    void declareLang(Scope& lang);
    FunctionSemaType* declareCmp(FnDecl& fn, const void* statements);
    bool isBuiltinOrdered(SemaType* type);
    SemaType* unorderedPart(SemaType* type, bool isPartial);
    bool requireOrdered(SemaType* type, const std::string& by, Span span, bool isPartial);
    SemaType* checkCmp(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span, bool isPartial);

    // functions: hoisting, signatures, bodies, tests, and the entry point, in check/functions.hpp
    void hoist(std::vector<std::unique_ptr<Stmt>>& stmts);
    void checkDefault(Expr& fallback, SemaType* type);
    void checkTest(AttrStmt& attr, FnDecl* fn);
    bool isUnscoped(const Param& p);
    bool isTaking(const Param& p);
    void checkFn(FnDecl& fn);
    void checkBody(FnDecl& fn);
    FnDecl* fnOf(Stmt* stmt);
    FunctionSemaType* signatureOf(FnDecl& fn);
    SemaType* passedAs(const Param& p, SemaType* type);
    void checkStart(Scope& global);

    // modules: what each imports and exports, in check/modules.hpp
    size_t moduleOf(const NamedSemaType* named);
    std::string moduleName(size_t module);
    bool isExported(const Symbol* symbol);
    bool isFieldHidden(SemaType* type, const std::string& field);
    bool refuseHidden(SemaType* type, const std::string& field, Span span);
    void declareMissing(const ModuleItem& item);
    void declareImports(const Unit& unit, Scope& along);
    void declareExports(const Unit& unit);
    std::vector<Symbol*> witnessed(std::string_view name);
    void checkWaiting(const std::vector<Unit>& units, size_t count);

    // generic functions and types: parameters, copies, inference, and substitution, in check/generics.hpp
    bool isGeneric(const FnDecl& fn) const;
    void declareGeneric(FnDecl& fn, const void* statements);

    std::vector<SemaType*> numberTypes(NamedSemaType* protocol);

    void collectNumbers(NamedSemaType* protocol, std::vector<NamedSemaType*>& found, std::unordered_set<NamedSemaType*>& seen);

    std::vector<SemaType*> typesOfAll(const std::vector<NamedSemaType*>& numbers);

    std::vector<SemaType*> boundedTypes(Symbol* param);

    std::vector<SemaType*> assumedTypes(SemaType* type);

    SemaType* numberKind(SemaType* type);

    bool requireNumber(const Expr& left, SemaType* lhs, const Expr& right, SemaType* rhs);

    bool followsNumber(NamedSemaType* protocol, SemaType* type);

    NamedSemaType* widthProtocol(NamedSemaType* family, const NamedType& bound);

    bool holdsLiteral(SemaType* type, const LiteralNeed& need);

    SemaType* paramLiteral(LiteralNeed need, SemaType* expected);

    std::vector<LiteralNeed> needsOf(const SemaType* param, bool isLength = false);

    void scanLiterals(const FnDecl& fn);

    bool holdsEvery(SemaType* to, SemaType* from);

    std::optional<LiteralNeed> needOf(const Expr& e);

    bool chooseNumbers(const FnDecl& fn, const std::vector<Symbol*>& params, const FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots, const std::unordered_set<const SemaType*>& fixed, Given& bound, Span span);

    SemaType* checkParamConversion(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span);

    SemaType* convertTo(Expr& callee, const std::vector<Argument>& args, Span span);
    std::vector<Symbol*> declareParams(const std::vector<GenericParam>& generics);
    SemaType* definedType(std::string_view name);
    IndexExpr* writtenTypes(Expr& callee);
    SemaType* typeArgument(Expr& arg, std::string_view generic);
    SemaType* inferredWant(SemaType* type, Inferring* infer);
    std::unordered_set<const SemaType*> paramsOf(NamedSemaType* generic);
    SemaType* copyFrom(NamedSemaType* generic, const Given& bound, const std::string& made, Span span);
    std::string sizeText(const Symbol& param, Size size);
    Given givenFor(NamedSemaType* generic, const std::vector<TypeArg>& args);
    NamedSemaType* typeCopy(NamedSemaType* generic, const std::vector<TypeArg>& args);
    void resolveCopy(NamedSemaType* copy);
    SemaType* resolveTypeCopy(NamedSemaType* generic, const NamedType& named);
    std::optional<uint64_t> comptimeValue(Expr& arg, const Symbol& param, std::string_view generic);
    SemaType* substitute(SemaType* type, const Given& given);
    bool holdsParam(SemaType* type, const std::unordered_set<const SemaType*>* only = nullptr);
    bool isSizeParam(const ParamSemaType* size, const std::unordered_set<const SemaType*>* only);
    bool fits(SemaType* param, SemaType* actual);
    NamedSemaType* originOf(NamedSemaType* named);
    void unify(SemaType* param, SemaType* actual, Given& bound);
    FunctionSemaType* specialize(IdentifierExpr& name, IndexExpr* written, Symbol& generic, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots, SemaType* expected, Span span, size_t errorsBefore);
    Symbol* instantiate(Symbol& generic, const std::vector<std::pair<SemaType*, uint64_t>>& given, Span at);
    bool checkCopies(const void* statements);

    // operator definitions and the uses that call them, in check/overloads.hpp
    void declareOperator(FnDecl& fn, const void* statements);

    // generic operators, orderings, and equalities, and the defaults protocols give operators, in check/derived.hpp
    FunctionSemaType* genericSignature(FnDecl& fn, const void* statements);

    std::vector<Symbol*> genericsFor(const OpInfo& op, size_t count, bool isDefault);

    std::optional<Given> deriveGiven(Symbol* generic, const std::vector<SemaType*>& types, const std::vector<Expr*>* operands = nullptr, std::optional<Derived>* unfollowed = nullptr);

    std::vector<Derived> derivedFor(const OpInfo& op, const std::vector<SemaType*>& types, const std::vector<Expr*>* operands = nullptr, std::optional<Derived>* unfollowed = nullptr);

    SemaType* derivedGives(const OpInfo& op, const std::vector<SemaType*>& params);

    Symbol* derivedSymbol(const Derived& derived, Span span);

    Symbol* brokenOperator();

    Symbol* findDerived(const OpInfo& op, const std::vector<Expr*>& operands);

    void findComparisons(SemaType* type);

    // what a literal can make, in check/expressible.hpp
    SemaType* literalInput(bool isFloat);
    bool isMakerShaped(const FnDecl& fn, FunctionSemaType* type);
    void declareMaker(FnDecl& fn, Symbol* symbol);
    Symbol* makerOf(SemaType* type, bool isFloat);
    SemaType* makerInput(Symbol* maker);
    bool isExpressible(SemaType* type, bool isFloat);
    void requireMaker(SemaType* type, bool isFloat, Span span);
    std::vector<SemaType*> literalTypes(Symbol* param);
    SemaType* checkMadeLiteral(Expr& e, SemaType* expected);
    SemaType* checkMaker(Expr& call, Expr& callee, const std::vector<Argument>& args, SemaType* expected, Span span);

    // reading a value from a text, in check/input.hpp
    SemaType* readOf(SemaType* type);
    SemaType* unnamedSome(SemaType* type);
    bool isInputShaped(const FnDecl& fn, FunctionSemaType* type);
    void declareInput(FnDecl& fn, Symbol* symbol);
    void declareDrop(FnDecl& fn, Symbol* symbol);
    bool dropsItself(SemaType* type);
    bool isReadable(SemaType* type);
    std::tuple<uint64_t, uint64_t, uint64_t> floatShape(const FloatSemaType& type);
    Symbol* readerOf(SemaType* type, Span span);
    SemaType* checkInput(Expr& call, Expr& callee, const std::vector<Argument>& args, SemaType* expected, Span span);

    // asking the system for something, in check/system.hpp
    static const SystemCall* systemCall(std::string_view name);
    SemaType* systemInputType(char input);

    // how <-| passes a None on, in check/passing.hpp: as it is, made by a fromError, with no reason, or out of start as an exit code, or not at all, where why was already reported
    enum class PassKind { Same, Converted, Bare, Exit, Invalid };
    struct Passing {
        PassKind kind;
        // the fromError a Converted one calls
        Symbol* conversion = nullptr;
    };
    Passing passingOf(SemaType* given, Span span);
    bool makePassingArms(MatchExpr& m, SemaType* subject);
    std::unique_ptr<BlockExpr> exitBlock(SemaType* reason, Span span);
    // the syscall each <-| in start writes its reason with, which works outside std, and the text of the codes they exit with
    std::unordered_set<const Expr*> madeSyscalls;
    std::deque<std::string> exitCodes;
    SemaType* checkSyscall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span);
    std::string_view standardModuleOf(std::string_view name) const;

    // what functions do to the world, in check/effects.hpp
    void useEffect(unsigned effect);
    void callsFunction(const Symbol* function);
    void callsWritten(SemaType* type, bool isShown);
    std::optional<unsigned> writtenEffects(const FnDecl& fn);
    void inferEffects();
    std::string calledText(const FnDecl* callee);
    static std::string effectText(unsigned effect);

    // reading values in a format, in check/scan.hpp
    Scope* ioScope();
    SemaType* checkScan(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span);

    // strings with values in them, and the show that makes each value's text, in check/text.hpp
    SemaType* textType();
    bool isBuiltinShown(SemaType* type);
    void declareShow(FnDecl& fn, Symbol* symbol);
    void findShows(SemaType* type);
    SemaType* unshownPart(SemaType* type);
    bool requireShown(SemaType* type, Span span);
    bool followsString(SemaType* type);
    SemaType* checkText(TextExpr& text);
    bool isShowCall(std::string_view name, const std::vector<Argument>& args, size_t count);
    SemaType* checkShow(const Expr& call, Expr& value);
    SemaType* checkShowArr(const Expr& call, Expr& value, std::string_view name);

    bool isBuiltinOperator(const OpInfo& op, const std::vector<SemaType*>& params);
    Symbol* findOperator(const OpInfo& op, const std::vector<Expr*>& operands);
    SemaType* callOperator(const void* at, Expr& call, Span spelled, Symbol& definition, const std::vector<Expr*>& operands);
    SemaType* undefinedOperator(const OpInfo& op, SemaType* lhs, SemaType* rhs, Span span);

    // statements, scopes, and the yields that leave them, in check/stmts.hpp
    bool checkStmts(std::vector<std::unique_ptr<Stmt>>& stmts);
    SemaType* checkScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, const std::optional<Token>& name, Span span, std::string_view what, SemaType* expected = nullptr);
    SemaType* checkBlock(BlockExpr& block, TargetKind kind = TargetKind::Block, SemaType* expected = nullptr);
    SemaType* finish(const Target& target, bool completes, std::string_view what);
    Target* resolveTarget(const YieldStmt& y);
    bool isSkip(const YieldStmt& y, const Target& target);
    void checkYield(YieldStmt& y);
    void contribute(Target& target, SemaType* value, Span span);
    SemaType* checkChunk(ChunkExpr& c);
    bool checkStmt(Stmt& s);

    // lets and destructuring, in check/bindings.hpp
    void namesOf(const Pattern& pattern, std::vector<Symbol*>& names);
    void checkLet(LetStmt& let);
    void destructure(LetStmt& let, SemaType* type);
    bool hasViews(const Pattern& pattern, const Type* shared);
    SemaType* binderType(const BinderPattern& binder);
    void hintPack(Pattern& pattern, Expr& init);
    void misplacedType(const Pattern& pattern, const Type& type);
    void bindParts(Pattern& pattern, SemaType* type, const std::optional<std::vector<Path>>& viewed, const std::vector<bool>& place, bool isElement = false, const Type* shared = nullptr);
    bool isNamedPattern(PackPattern& pack);
    std::optional<std::vector<size_t>> recordParts(PackPattern& pack, TupleSemaType* record, SemaType* subject);

    // places: what an assignment writes, and the invariants it can break, in check/places.hpp
    void invariantsWritten(AssignStmt& assign);
    SemaType* checkAddress(AddrExpr& a);
    std::string writableAt(SemaType* type, size_t level);
    SemaType* checkElementPlace(IndexExpr& place);
    SemaType* checkPlace(Expr& place);

    // ownership: what moves, what's taken over, and the paths views point into, in check/ownership.hpp
    void consume(Expr& e, bool isAtCall = false);
    bool takeSubject(Symbol& name);
    std::optional<std::vector<Path>> pathsOf(const Expr& e);
    std::optional<std::vector<Path>> addressesOf(const Expr& e);
    std::optional<std::vector<Path>> madeFrom(const Expr& e);
    std::vector<bool> tuplePart(const std::vector<bool>& levels, SemaType* part);
    std::vector<bool> placeLevels(const Expr& e);
    SemaType* typeAt(SemaType* type, size_t depth);
    void passArguments(Expr& call, const Symbol& function, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots);
    std::optional<size_t> refuseTakenTwice(const Symbol& function, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots);

    // matches and their patterns, in check/matches.hpp
    std::vector<Fix> missingArm(const MatchExpr& m, const std::string& pattern = "_");
    PartPlace partOf(const PartPlace& at, size_t index, SemaType* whole, SemaType* type);
    void checkPattern(Pattern& p, SemaType* subject, const PartPlace& at);
    SumSemaType* subjectSum(SemaType* subject);
    std::string wildPayload(const std::string& written, const SumVariant& variant);
    bool isVariantPattern(BinderPattern& binder, SemaType* subject);
    void checkVariantPattern(VariantPattern& p, SemaType* subject, const PartPlace& at);
    void bindArm(BinderPattern& binder, SemaType* subject, const PartPlace& at);
    SemaType* checkMatch(MatchExpr& m, SemaType* expected);

    // loops and ranges, in check/loops.hpp
    std::optional<long double> constantOf(const Expr& e);
    bool isUnstrided(const Expr& e);
    void requireStride(const Expr& range, std::string_view what);
    SemaType* checkRange(RangeExpr& range, SemaType* expected);
    SemaType* checkRepeat(RepeatExpr& r, SemaType* expected = nullptr);
    SemaType* checkLoopSource(RepeatExpr& r);
    void bindElement(RepeatExpr& r, SemaType* element);
    void checkLooped(const Expr& place);

    // expressions and the built-in operators, in check/exprs.hpp
    Fix cutoff(const Expr& e, Span replaced);
    void expectBool(Expr& e, std::string_view what);
    SemaType* checkIdentifier(IdentifierExpr& id, bool callee);
    void badOperand(std::string_view wanted, std::string_view side, const OpInfo& op, SemaType* actual, Span span);
    SemaType* unaryType(const OpInfo& op, SemaType* operand, Span span);
    SemaType* binaryType(const OpInfo& op, SemaType* lhs, Span lhsSpan, SemaType* rhs, Span rhsSpan);
    SemaType* checkAnnotation(AnnExpr& annotation);
    SemaType* checkExpr(Expr& e, SemaType* expected = nullptr);
    SemaType* adopted(const Expr& e, SemaType* type, SemaType* expected);
    void checkInvariant(const Expr& e, NamedSemaType* named);
    std::pair<SemaType*, SemaType*> checkOperands(Expr& lhs, Expr& rhs, SemaType* expected);
    SemaType* typeOf(Expr& e, SemaType* expected);

    // literals, which adapt to the type expected, in check/literals.hpp
    unsigned digitValue(char c);
    std::optional<unsigned __int128> intLiteralValue(std::string_view text);
    long double floatLiteralValue(std::string_view text);
    bool isExactIn(unsigned __int128 value, const FloatSemaType& type);
    bool isInRange(unsigned __int128 value, bool negated, const IntSemaType& type);
    SemaType* intLiteral(IntLiteralExpr& literal, SemaType* expected, bool negated, Span span);
    SemaType* floatLiteral(FloatLiteralExpr& literal, SemaType* expected, bool negated, Span span);
    SemaType* charLiteral(CharLiteralExpr& literal, SemaType* expected);
    std::vector<uint32_t> codePoints(std::string_view literal);
    SemaType* stringElement(SemaType* type);
    SemaType* stringLiteral(StringLiteralExpr& literal, SemaType* expected);
    const Expr* literalOf(const Expr& e);
    bool isLiteral(const Expr& e);
    bool isFloatLiteral(const Expr& e);

    // calls, conversions, and making handles, in check/calls.hpp
    std::vector<Argument> argumentsOf(std::vector<Elem>& elems);
    SemaType* checkNamedConversion(Expr& call, Expr& callee, SemaType* defined, const std::vector<Argument>& args, Span span);
    SemaType* checkConversion(TypeExprExpr& callee, const std::vector<Argument>& args, Span span);
    const Type* madeAs(const Expr& e);
    bool hasDefault(SemaType* type);
    SemaType* checkDefaultCall(Expr& call, Expr& callee, SemaType* expected, Span span);
    SemaType* checkSizedMake(TypeExprExpr& callee, const HandleType& handle, const std::vector<Argument>& args, Span span);
    SemaType* checkMake(TypeExprExpr& callee, HandleSemaType& handle, const std::vector<Argument>& args, Span span);
    void countMismatch(const std::string& name, size_t expected, const std::string& bound, size_t got, Span span, const std::vector<Note>& notes);
    std::vector<std::optional<size_t>> matchArguments(const Symbol& function, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs);
    Symbol* chooseOverload(IdentifierExpr& name, const std::vector<Symbol*>& candidates, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, SemaType* expected);
    SemaType* checkCall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, std::optional<size_t> close, bool isPipe = false, SemaType* expected = nullptr);

    // built-in methods, in check/methods.hpp
    bool hasMethod(SemaType* type, std::string_view name);
    Span memberName(const MemberExpr& member);
    SemaType* unknownMethod(SemaType* type, std::string_view name, Span span, Span named, bool isCalled);
    SemaType* unpipedMethod(MemberExpr& member);
    SemaType* checkMember(MemberExpr& member);
    SemaType* checkMethod(Expr& object, const MemberExpr& method, const std::vector<Argument>& args, Span span);

    // packs, named packs, and constructions, in check/packs.hpp
    SemaType* checkPack(PackExpr& pack, SemaType* expected);
    SemaType* checkNamedPack(PackExpr& pack, SemaType* expected, Inferring* infer = nullptr);
    Expr* fieldDefault(SemaType* type, size_t field);
    SemaType* checkConstruct(ConstructExpr& construct, SemaType* expected);

    // fields, indices, and slices, in check/elements.hpp
    SemaType* checkSlice(IndexExpr& index);
    SemaType* checkField(IndexExpr& index);
    SemaType* checkIndex(IndexExpr& index);

    // variants: named alone, qualified, or constructed, in check/variants.hpp
    bool isSharedVariant(const Expr& e);
    void refuseDiscard(const Expr& value, SemaType* type, Span statement);
    bool isVariantName(const Expr& e);
    bool isVariantOf(std::string_view name, SemaType* expected);
    std::optional<VariantChoice> chooseVariant(std::string_view name, SemaType* expected, Span span);
    std::optional<VariantChoice> qualifiedVariant(Expr& e);
    SemaType* bareVariant(Expr& e, const VariantChoice& choice);
    SemaType* constructVariant(ConstructExpr& construct, const VariantChoice& choice);

    // checks body with a new lexical scope pushed on top of the current one, covering span
    template <typename F>
    void inScope(Span span, F body) {
        Scope inner(scope, engine, span);
        Scope* saved = scope;
        scope = &inner;
        body();
        scope = saved;
    }

public:
    std::vector<std::pair<const Expr*, NamedSemaType*>> invariantObjects(const Expr& place) const;

private:
    // runs a check of a generic or its copy in a scope that names its type parameters, as themselves or as the types a copy was given
    // a parameter named twice is reported where the signature is checked, and the body only sees the first
    template <typename F>
    void withTypes(const FnDecl& fn, F body) {
        bool isSignature = fn.decl == nullptr;
        inScope(fn.span, [&] {
            auto& params = genericParams[&fn];
            for (size_t i = 0; i < params.size(); i++) {
                bool isRepeated = std::any_of(params.begin(), params.begin() + i, [&](Symbol* earlier) { return earlier->name == params[i]->name; });
                if (!isSignature && isRepeated) continue;
                // a type parameter is named among types, and a comptime integer among values
                if (params[i]->kind == SymbolKind::Type) {
                    scope->insertType(params[i]);
                    continue;
                }
                scope->insert(params[i]);
                // in a copy, a comptime integer is a constant, which folds where a value has to be known, like an array's size
                if (auto value = copyValues.find(params[i]); value != copyValues.end()) {
                    scope->insertConstant(params[i]->name, value->second);
                    constants[params[i]] = value->second;
                }
            }
            // a bounded parameter follows what it's bounded by, so the body can use what that gives it, where a copy's parameters are the types it was given
            size_t mark = assumed.size();
            assumeBounds(params);
            body();
            unassume(mark);
        });
    }

    // runs a resolution of a generic type's definition in a scope that names its parameters
    template <typename F>
    void withTypeParams(NamedSemaType* generic, F body) {
        inScope(generic->decl->span, [&] {
            for (Symbol* param : typeParams[generic]) {
                if (param->kind == SymbolKind::Type) scope->insertType(param);
                else scope->insert(param);
            }
            size_t mark = assumed.size();
            assumeBounds(typeParams[generic]);
            body();
            unassume(mark);
        });
    }

public:
    Sema(DiagnosticEngine& e) : engine(e), scope(nullptr), owner(0), functions(0) {
        uses.noted = [this](const Use& use) {
            if (!use.isDeclaration && use.symbol && use.symbol->kind == SymbolKind::Function) callsFunction(use.symbol);
        };
    }
    Sema(const Sema&) = delete;

    void check(const std::vector<Unit>& units, Role checked);
    void check(std::vector<std::unique_ptr<Stmt>>& program, Role checked = Role::Module);

    // the bindings to free wherever control leaves a scope there: at a yield, at the end of a list of statements, past a match no arm of which matched, or where a loop's condition fails, last declared first
    const std::vector<Symbol*>& dropsAt(const void* site) const {
        static const std::vector<Symbol*> none;
        auto found = drops.find(site);
        return found == drops.end() ? none : found->second;
    }

    // which element an index into a tuple reads
    uint64_t tupleIndex(const Expr* e) const { return tupleIndices.at(e); }

    // the value of a copy's comptime integer parameter, which has no storage, since it's a constant, or nothing for any other symbol
    std::optional<uint64_t> copyValueOf(const Symbol* symbol) const {
        auto found = copyValues.find(symbol);
        return found == copyValues.end() ? std::nullopt : std::optional<uint64_t>(found->second);
    }

    // the definition a use of an operator calls, by the expression or the compound assignment, or null where it's built in
    Symbol* operatorOf(const void* at) const {
        auto found = operatorCalls.find(at);
        return found == operatorCalls.end() ? nullptr : found->second;
    }

    // whether a function is a generic, which codegen never emits, and the copies of it its calls asked for, which it does
    bool isGenericFn(const FnDecl& fn) const { return isGeneric(fn); }
    const std::vector<FnDecl*>& copiesOf(const FnDecl& fn) const {
        static const std::vector<FnDecl*> none;
        auto found = copies.find(&fn);
        return found == copies.end() ? none : found->second;
    }

    // whether an expression makes an owning value that nothing moves, which its statement frees once it's done with it
    bool isTemporary(const Expr* e) const { return temporaries.count(e) > 0; }

    // whether an arm takes its match's subject, since a name is moved out of it, and whether a match's subject is a value made for it that such an arm takes
    bool isTakingArm(const MatchArm* arm) const { return facts.takingArms.count(arm) > 0; }
    bool isTakenTemporary(const MatchExpr* match) const { return facts.takenTemporaries.count(match) > 0; }

    // what an assignment writes inside of whose type has a predicate, innermost first, or null when there's nothing
    const std::vector<std::pair<const Expr*, NamedSemaType*>>* invariantsOf(const AssignStmt* assign) const {
        auto found = invariantWrites.find(assign);
        return found == invariantWrites.end() ? nullptr : &found->second;
    }

    // the field each element of a record pattern takes apart, or null for a pack pattern whose elements are in order
    const std::vector<size_t>* partsOf(const PackPattern* pack) const {
        auto found = recordPatterns.find(pack);
        return found == recordPatterns.end() ? nullptr : &found->second;
    }

    // where a named pack's values go, or null for a pack whose values are in order
    const PackLayout* layoutOf(const PackExpr* pack) const {
        auto found = packLayouts.find(pack);
        return found == packLayouts.end() ? nullptr : &found->second;
    }

    // whether a call converts a value into a defined type
    // the wider type an argument converts to where its generic's call picked one, or null
    SemaType* widenedTo(const Expr* e) const {
        auto found = widened.find(e);
        return found == widened.end() ? nullptr : found->second;
    }

    // whether a call is of a type parameter, T(x), which converts the value
    bool isTypeConversion(const Expr* e) const { return typeConversions.count(e) > 0; }

    bool isNamedConversion(const Expr* e) const { return namedConversions.count(e) > 0; }

    // the refinements a value has to hold where it flows into them, innermost first, which codegen checks once it's made
    const std::vector<NamedSemaType*>* refinementsOf(const Expr* e) const {
        auto found = refinementChecks.find(e);
        return found == refinementChecks.end() ? nullptr : &found->second;
    }

    // the Maybes a value is wrapped in as a Some where it flows into one, innermost first, or null when it isn't
    const std::vector<SumSemaType*>* wrapsOf(const Expr* e) const {
        auto found = maybeWraps.find(e);
        return found == maybeWraps.end() ? nullptr : &found->second;
    }

    // how many Maybes a literal or a range pattern looks through to the value it compares with, or 0
    size_t someLayers(const Pattern* p) const {
        auto found = somePatterns.find(p);
        return found == somePatterns.end() ? 0 : found->second;
    }

    // the variant a pattern matches by its position in the subject's sum, and the type of the payload it takes apart, which is null when it takes none apart, or nothing when it isn't a variant
    std::optional<std::pair<size_t, SemaType*>> patternVariant(const Pattern* p) const {
        auto found = patternVariants.find(p);
        if (found == patternVariants.end()) return std::nullopt;
        auto payload = payloadTypes.find(p);
        return std::make_pair(found->second, payload == payloadTypes.end() ? nullptr : payload->second);
    }

    // the variant a bare name, a qualified name, or a construction makes, by its sum and position, where a Some's sum is null, since it's the value it holds, or nothing when it doesn't make one
    std::optional<std::pair<SumSemaType*, size_t>> variantOf(const Expr* e) const {
        auto found = madeVariants.find(e);
        if (found == madeVariants.end()) return std::nullopt;
        return found->second;
    }

    // whether a handle is made on the stack, which codegen puts in the function's frame instead of allocating, with as many elements as sema folded, and whether a binding holds one, which frees what its elements own but not the handle's own memory
    bool isOnStack(const Expr* e) const { return stackMade.count(e) > 0; }
    uint64_t stackCount(const Expr* e) const { return stackMade.at(e); }

    // the rune and char types, which codegen tells string literals of runes and the ends of ranges by
    SemaType* runeType() const { return context.semaRune; }
    SemaType* charType() const { return context.semaAscii; }

    // an integer type by the name it's written with, which codegen tells a string of bytes by
    SemaType* intType(std::string_view name) const { return context.intType(name); }

    // whether a fixed array is lent to an input that borrows an arr[T]
    bool isLent(const Expr* e) const { return lent.count(e) > 0; }

    // the length an arr[n, T](...) is made with, by its callee
    Expr* lengthOf(const Expr* callee) const { return lengths.at(callee); }
    bool isOnStack(const Symbol* symbol) const { return stackOwners.count(symbol) > 0; }

    // whether an assignment frees what its binding held before it stores the new value
    bool isReplacing(const AssignStmt* assign) const { return replaces.count(assign) > 0; }

    // every test the file holds, in the order sema found them
    const std::vector<Test>& allTests() const { return tests; }

    // the cmp a program wrote for a type, looking through its refinements, or null where its order is built in or derived
    // the show written for a type, or null when it's built in or made from its parts
    Symbol* showOf(SemaType* type) const {
        auto found = shows.find(type);
        return found == shows.end() ? nullptr : found->second;
    }
    // the function that makes a literal, or a call of fromInt or fromFloat, a value of a type that has one, or null
    Symbol* makerFor(const Expr* e) const {
        auto found = madeBy.find(e);
        return found == madeBy.end() ? nullptr : found->second;
    }
    // a function's effects as they're written, io & alloc, or pure for none
    std::string effectsOf(const FnDecl* fn) const {
        auto found = effects.find(fn);
        return effectText(found == effects.end() ? 0 : found->second);
    }
    // what a scan reads, or null for any other expression
    const ScanCall* scanCallOf(const Expr* e) const {
        auto found = scanCalls.find(e);
        return found == scanCalls.end() ? nullptr : &found->second;
    }
    // the system call a syscall makes, or null for any other expression
    const SystemCall* systemCallOf(const Expr* e) const {
        auto found = systemCalls.find(e);
        return found == systemCalls.end() ? nullptr : found->second;
    }
    // what kind of string a type holds, by its elements, or null when it isn't one
    SemaType* elementOfString(SemaType* type) const { return const_cast<Sema*>(this)->stringElement(type); }
    // the function a statement declares, or null
    FnDecl* functionIn(Stmt* stmt) const { return const_cast<Sema*>(this)->fnOf(stmt); }
    // whether a call shows an array element by element, a string too
    bool isShowingElements(const Expr* call) const { return elementCalls.count(call) > 0; }
    // the value a call of show shows, or null for any other call
    Expr* shownBy(const Expr* call) const {
        auto found = showCalls.find(call);
        return found == showCalls.end() ? nullptr : found->second;
    }
    Symbol* cmpOf(SemaType* type) const { return orderingIn(cmps, type); }
    // the partialCmp written for a type, which orders it only partly, unless a cmp is written for it too
    Symbol* partialCmpOf(SemaType* type) const { return cmpOf(type) ? nullptr : orderingIn(partialCmps, type); }
    Symbol* orderingIn(const std::unordered_map<const SemaType*, Symbol*>& table, SemaType* type) const {
        for (SemaType* at = type; at;) {
            auto found = table.find(at);
            if (found != table.end()) return found->second;
            NamedSemaType* named = asNamed(at);
            at = named && named->form == NamedForm::Refinement ? named->base : nullptr;
        }
        return nullptr;
    }
    // what partialCmp gives, a Maybe[Order]
    SumSemaType* partialOrderType() const { return partialOrder; }
    // the == a program wrote for a type, looking through its refinements, or null where its deep equality is built in
    Symbol* equalityOf(SemaType* type) const {
        for (SemaType* at = type; at;) {
            auto found = equalities.find(at);
            if (found != equalities.end()) return found->second;
            NamedSemaType* named = asNamed(at);
            at = named && named->form == NamedForm::Refinement ? named->base : nullptr;
        }
        return nullptr;
    }
    // a call of cmp, with the type it orders and the values it compares, or null for any other call
    // the type whose default a call of default() is, or null for any other call
    SemaType* defaultCallOf(const Expr* call) const {
        auto found = defaultCalls.find(call);
        return found == defaultCalls.end() ? nullptr : found->second;
    }
    // the default written for a type, or null where it's built in or derived
    Symbol* writtenDefaultOf(const SemaType* type) const {
        auto found = writtenDefaults.find(type);
        return found == writtenDefaults.end() ? nullptr : found->second;
    }
    // the default a defined product gives its field, or null when it has none
    Expr* fieldDefaultOf(SemaType* type, size_t field) const { return const_cast<Sema*>(this)->fieldDefault(type, field); }
    const OrderCall* orderCallOf(const Expr* call) const {
        auto found = orderCalls.find(call);
        return found == orderCalls.end() ? nullptr : &found->second;
    }
    NamedSemaType* orderOfType() const { return orderType; }
    // whether a function's name is overloaded, so it's one of several functions by that name
    bool isOverloaded(const Symbol* function) const { return overloaded.count(function); }
    // the name a call of a protocol's method calls, with its object as the first argument, or null for any other call
    IdentifierExpr* methodOf(const Expr* call) const {
        auto found = methodCalls.find(call);
        return found == methodCalls.end() ? nullptr : found->second;
    }

    // every symbol sema declared, in order
    const std::deque<Symbol>& allSymbols() const { return symbols; }

    // every place a name is declared or used, every expected type, every call by name, every function body, every binding with an inferred type, every pipe step, and every named scope, in the order sema met them
    const std::vector<Use>& allUses() const { return uses; }
    const std::vector<Expectation>& allExpectations() const { return expectations; }
    const std::vector<Call>& allCalls() const { return calls; }
    const std::vector<Body>& allBodies() const { return bodies; }
    const std::vector<const Symbol*>& allInferred() const { return inferred; }
    const std::vector<Step>& allSteps() const { return steps; }
    const std::vector<Label>& allLabels() const { return labels; }
    // what the file being built imports
    const std::vector<const Symbol*>& allImported() const { return imported; }
    void keepMain(size_t end);
};
