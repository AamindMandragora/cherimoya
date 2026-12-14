#pragma once

#include <algorithm>
#include <deque>
#include <unordered_set>
#include "cfg.hpp"
#include "codes/sema.hpp"
#include "coverage.hpp"
#include "context.hpp"
#include "operators.hpp"
#include "scope.hpp"
#include "target.hpp"
#include "ast.hpp"
#include "parser.hpp"
#include "type.hpp"

// one place a name appears, where it's declared or used, and the symbol it means
struct Use {
    Span span;
    Symbol* symbol;
    bool isDeclaration;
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
    std::vector<Use> uses;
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
    std::vector<std::unique_ptr<FnDecl>> copyTrees;
    std::deque<std::string> copyNames;
    // the generics whose own check reported an error, whose copies aren't checked, and where each copy was first asked for, which is where its failure is reported
    std::unordered_set<const FnDecl*> failed;
    std::unordered_map<const FnDecl*, Span> askedAt;
    size_t copying = 0;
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

    // what a pack making a generic type's value has learned of its parameters, which it's checked against wherever they're known, and the parameters still being learned
    struct Inferring {
        Given bound;
        std::unordered_set<const SemaType*> params;
    };
    Inferring* inferring = nullptr;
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

    // reports something sema doesn't check yet, and poisons the result
    // what cherimoya calls a type another language names, what it is, and the protocol that will take any of its kind, if one will
    struct TypeHabit {
        std::string fixed;
        std::string what;
        std::string protocol;
    };

    // a type name from another language, or one cherimoya used to have, like int, u8, double, string, or boolf, or nothing for any other name
    std::optional<TypeHabit> typeHabit(std::string_view name) {
        const std::string integers = "'Int', for any integer,";
        const std::string floats = "'Float', for any float,";
        // an integer by its width and sign, named the way cherimoya names it
        auto integer = [&](unsigned bits, bool isSigned) {
            std::string width = std::to_string(bits);
            return TypeHabit{"i" + width + (isSigned ? "" : "u"), (bits == 8 ? "an " : "a ") + width + "-bit " + (isSigned ? "signed" : "unsigned") + " integer", integers};
        };
        if (name == "int" || name == "long" || name == "isize") return integer(64, true);
        if (name == "short") return integer(16, true);
        if (name == "byte") return integer(8, false);
        if (name == "unsigned") return integer(32, false);
        if (name == "usize" || name == "size_t") return integer(64, false);
        // Rust's u8 through u128, and C's int8_t through uint64_t
        for (unsigned bits : {8u, 16u, 32u, 64u, 128u}) {
            std::string width = std::to_string(bits);
            if (name == "u" + width || name == "uint" + width + "_t") return integer(bits, false);
            if (name == "int" + width + "_t") return integer(bits, true);
        }
        if (name == "float" || name == "double") return TypeHabit{"f64", "a 64-bit float", floats};
        if (name == "char") return TypeHabit{"ascii", "an ASCII character", "'Char', for 'ascii' or 'rune',"};
        if (name == "boolf") return TypeHabit{"fool", "a fuzzy boolean", ""};
        if (name == "boolean") return TypeHabit{"bool", "a boolean", ""};
        if (name == "string" || name == "str") return TypeHabit{"arr[i8u]", "a string of UTF-8 bytes", "'arr[ascii]' and 'arr[rune]' are the other kinds, and 'String', for any of them,"};
        return std::nullopt;
    }

    // what a protocol for a kind of value will take, and what to write until it does, or nothing for any other name
    std::optional<std::pair<std::string, std::string>> protocolTakes(std::string_view name) {
        if (name == "Int") return std::pair<std::string, std::string>{"any integer", "use a type like 'i64'"};
        if (name == "Float") return std::pair<std::string, std::string>{"any float", "use a type like 'f64'"};
        if (name == "Char") return std::pair<std::string, std::string>{"'ascii' or 'rune'", "use one of them"};
        if (name == "String") return std::pair<std::string, std::string>{"any kind of string", "use 'arr[i8u]', 'arr[ascii]', or 'arr[rune]'"};
        if (name == "Signed") return std::pair<std::string, std::string>{"any signed integer", "use a type like 'i64'"};
        if (name == "Unsigned") return std::pair<std::string, std::string>{"any unsigned integer", "use a type like 'i64u'"};
        return std::nullopt;
    }

    // reports a type named the way another language names it, showing the binding, input, call, or type around it rewritten, with a fix, and gives the type it meant, so nothing after it cascades
    SemaType* habitType(std::string_view name, const TypeHabit& habit, Span span) {
        Span around = habitSpan ? *habitSpan : outerType;
        std::string text = textOf(around);
        // a long or multi-line binding would bury the name, so the message shows only the name then
        if (span.start < around.start || span.end > around.end || text.size() > 80 || text.find('\n') != std::string::npos) around = span;
        std::string shown(textOf(around));
        shown.replace(span.start - around.start, span.end - span.start, habit.fixed);
        std::vector<Note> notes;
        if (!habit.protocol.empty()) notes.push_back({habit.protocol + " comes with protocols (N039)", span});
        engine.printError(codes::typeHabit, "cherimoya uses '" + habit.fixed + "' for " + habit.what + " instead of '" + std::string(name) + "' as follows: '" + shown + "'", span, notes,
            {{"Write '" + habit.fixed + "'", {{span, habit.fixed}}}});
        if (IntSemaType* integer = context.intType(habit.fixed)) return integer;
        if (FloatSemaType* floating = context.floatType(habit.fixed)) return floating;
        if (habit.fixed == "ascii") return context.semaAscii;
        if (habit.fixed == "fool") return context.semaFool;
        if (habit.fixed == "bool") return context.semaBool;
        return context.handleType(HandleKind::Array, context.intType("i8u"));
    }

    SemaType* unsupported(Code code, std::string_view what, Span span) {
        engine.printError(code, "cherimoya doesn't support " + std::string(what) + " yet", span);
        return context.semaError;
    }

    // the span of a token, from where it starts to where its text ends
    Span tokSpan(const Token& tok) {
        return {tok.loc, tok.loc + tok.text.length()};
    }

    // the label a scope can be yielded to by, which is its name if it has one
    std::optional<std::string_view> labelOf(const std::optional<Token>& name) {
        if (name) return name->text;
        return std::nullopt;
    }

    // makes a symbol that lives as long as sema does
    Symbol* makeSymbol(std::string_view name, SymbolKind kind, SemaType* type, std::vector<bool> mutability, Span span, bool isOwned = true) {
        symbols.push_back(Symbol{name, kind, type, std::move(mutability), isOwned, span, owner, {}, nullptr});
        uses.push_back({span, &symbols.back(), true});
        return &symbols.back();
    }

    // checks body with a new lexical scope pushed on top of the current one, covering span
    template <typename F>
    void inScope(Span span, F body) {
        Scope inner(scope, engine, span);
        Scope* saved = scope;
        scope = &inner;
        body();
        scope = saved;
    }

    // hands an owning value on to whatever takes it: a binding, a yield, a pack, a handle being made, or an unscoped input, where the call moves it once every argument is evaluated, so a binding holds nothing after it moves, which the control-flow graph tracks, and a value just made is no longer the statement's to free, where a top-level binding, a borrowed input, binder, or view, and an element can't be moved
    void consume(Expr& e, bool isAtCall = false) {
        if (e.type == nullptr || !owns(e.type)) return;
        if (e.kind == ExprKind::Ann) return consume(*static_cast<AnnExpr&>(e).expr);
        if (isSlice(e)) {
            engine.printError(codes::sliceMoved, "cherimoya requires an array of its own to move, please pass the slice where a view is taken instead, since a slice views elements another array owns", e.span);
            return;
        }
        if (e.kind == ExprKind::Index) {
            auto& index = static_cast<IndexExpr&>(e);
            std::string what = index.field ? "a field" : index.args.empty() ? "a pointer" : "an element";
            engine.printError(codes::moveOutOfElement, "cherimoya doesn't support moving out of " + what + " yet, which take will do", e.span);
            return;
        }
        if (e.kind != ExprKind::Identifier) {
            fresh.erase(std::remove(fresh.begin(), fresh.end(), &e), fresh.end());
            return;
        }
        Symbol* symbol = static_cast<IdentifierExpr&>(e).decl;
        if (symbol == nullptr) return;
        std::string name(symbol->name);
        if (symbol->owner == 0) {
            engine.printError(codes::moveGlobal, "cherimoya requires '" + name + "' to be owned by a function to move it, please use it in place, since every function can use it", e.span, {{"'" + name + "' is declared here", symbol->span}});
        } else if (!symbol->isOwned && takeSubject(*symbol)) {
            facts.moves.insert(&e);
            escaped.insert(symbol);
        } else if (!symbol->isOwned) {
            std::string fix = symbol->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : symbol->isView ? "please move what it views instead" : "please move what it matched instead";
            engine.printError(codes::moveBorrowed, "cherimoya requires '" + name + "' to be owned to move it, " + fix, e.span, {{"'" + name + "' is declared here", symbol->span}});
        } else {
            (isAtCall ? facts.callMoves : facts.moves).insert(&e);
            escaped.insert(symbol);
        }
    }

    // the names a pattern binds, in order, where a bare variant binds nothing
    void namesOf(const Pattern& pattern, std::vector<Symbol*>& names) {
        switch (pattern.kind) {
            case PatternKind::Binder:
                if (Symbol* symbol = static_cast<const BinderPattern&>(pattern).decl) names.push_back(symbol);
                return;
            case PatternKind::Pack:
                for (auto& elem : static_cast<const PackPattern&>(pattern).elems) namesOf(*elem.pattern, names);
                return;
            case PatternKind::Variant:
                if (auto& payload = static_cast<const VariantPattern&>(pattern).payload) namesOf(*payload, names);
                return;
            case PatternKind::SetBuilder:
                namesOf(*static_cast<const SetBuilderPattern&>(pattern).binder, names);
                return;
            default:
                return;
        }
    }

    // moves the subject of the match an arm's name is bound in into that arm's names, which then own their parts the way a let's do, so the name can move out, where the subject has to be something a let could move,
    // which is a move on that arm's path alone, and returns whether the name is one an arm bound
    bool takeSubject(Symbol& name) {
        auto found = armBinders.find(&name);
        if (found == armBinders.end()) return false;
        auto [match, arm] = found->second;
        auto& names = armNames[arm];
        for (Symbol* named : names) {
            if (!named->isView) continue;
            engine.printError(codes::takeViews, "cherimoya doesn't support moving out of a match whose arm views what it matches yet, since the arm's names own their parts once one moves out", named->span);
            return true;
        }
        Expr& subject = *match->subject;
        std::string what = "'" + std::string(name.name) + "'";
        if (subject.kind == ExprKind::Identifier) {
            Symbol* owner = static_cast<IdentifierExpr&>(subject).decl;
            if (owner == nullptr) return true;
            std::string held(owner->name);
            if (owner->owner == 0) {
                engine.printError(codes::moveGlobal, "cherimoya requires '" + held + "' to be owned by a function to move " + what + " out of it, please use it in place, since every function can use it", name.span, {{"'" + held + "' is declared here", owner->span}});
                return true;
            }
            if (!owner->isOwned) {
                std::string fix = owner->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : "please move what it matched instead";
                engine.printError(codes::moveBorrowed, "cherimoya requires '" + held + "' to be owned to move " + what + " out of it, " + fix, name.span, {{"'" + held + "' is declared here", owner->span}});
                return true;
            }
            escaped.insert(owner);
        } else if (subject.kind == ExprKind::Index || isSlice(subject)) {
            engine.printError(codes::moveOutOfElement, "cherimoya doesn't support moving " + what + " out of an element yet, which take will do", name.span);
            return true;
        } else {
            // a value made for the match isn't freed with its statement once an arm takes it, so the arms that don't free it themselves
            fresh.erase(std::remove(fresh.begin(), fresh.end(), &subject), fresh.end());
            facts.takenTemporaries.insert(match);
        }
        facts.takingArms.insert(arm);
        for (Symbol* named : names) {
            named->isOwned = true;
            facts.views.erase(named);
        }
        return true;
    }

    // how many bytes a value of a type takes, which is what decides whether a handle fits on the stack, where a bool takes a byte the way it's stored
    uint64_t byteSize(SemaType* type) {
        if (IntSemaType* integer = asInt(type)) return integer->bits / 8;
        if (FloatSemaType* floating = asFloat(type)) {
            switch (floating->format) {
                case FloatFormat::E4M3: case FloatFormat::E5M2: return 1;
                case FloatFormat::Half: case FloatFormat::BFloat: return 2;
                case FloatFormat::Single: return 4;
                case FloatFormat::Double: return 8;
                case FloatFormat::Quad: return 16;
            }
        }
        if (ArraySemaType* array = asArray(type)) return array->size * byteSize(array->element);
        if (asHeapArray(type)) return 16;
        if (asPointer(type)) return 8;
        if (type == context.semaRune) return 4;
        return 1;
    }

    // how many elements a handle made by calling its type holds, when the program knows when it compiles: a pointer's one value, a fixed array's elements, or n for an n that folds, or nothing for any other expression
    std::optional<uint64_t> madeCount(const Expr& e) {
        if (!madeAs(e) || !asHandle(e.type)) return std::nullopt;
        auto& handle = *asHandle(e.type);
        const Expr* first = nullptr;
        if (e.kind == ExprKind::Call) {
            auto& call = static_cast<const CallExpr&>(e);
            if (call.args.empty()) return std::nullopt;
            first = call.args[0].value.get();
        } else {
            auto& pipe = static_cast<const PipeExpr&>(e);
            first = pipe.op.kind == TokenKind::PipeFwd ? pipe.lhs.get() : pipe.rhs.get();
        }
        if (handle.handle == HandleKind::Pointer) return 1;
        if (ArraySemaType* fixed = asArray(first->type); fixed && fixed->element == handle.element) return fixed->size;
        return std::nullopt;
    }


    // checks whether a type is mutable as a whole value: mut i64, mut arr[3, i64], which can be replaced, or mut with the type left to inference
    bool isMut(const Type& t) {
        if (t.kind == TypeKind::Refined) return isMut(*static_cast<const RefinedType&>(t).inner);
        if (t.kind != TypeKind::Qualified) return false;
        return static_cast<const QualifiedType&>(t).position != QualPosition::Elements;
    }

    // what a binding of a type can write, the binding itself first and then each level in, an array's elements or a pointer's value, outermost first, from where mut sits: mut arr[2, arr[3, i64]] replaces the whole, arr[2, mut arr[3, i64]] writes the outer level, ptr[mut i64] writes the value, and a bare mut on a type left to inference writes everything, where an input's unscoped comes before all of it
    std::vector<bool> mutabilityOf(const Type* t, SemaType* type) {
        size_t depth = 0;
        for (auto inner = elementOf(type); inner; inner = elementOf(inner)) depth++;
        std::vector<bool> levels(depth + 1, false);
        if (t && t->kind == TypeKind::Mode) t = static_cast<const ModeType&>(*t).inner.get();
        if (t) levels[0] = isMut(*t);
        while (t && t->kind == TypeKind::Refined) t = static_cast<const RefinedType&>(*t).inner.get();
        if (t && t->kind == TypeKind::Qualified) {
            auto& qualified = static_cast<const QualifiedType&>(*t);
            if (!qualified.inner) return std::vector<bool>(depth + 1, true);
            t = qualified.inner.get();
        }
        for (size_t level = 1; level <= depth && t && t->kind == TypeKind::Handle; level++) {
            const Type* inner = static_cast<const HandleType&>(*t).inner.get();
            if (inner && inner->kind == TypeKind::Qualified && static_cast<const QualifiedType&>(*inner).position == QualPosition::Elements) {
                levels[level] = true;
                inner = static_cast<const QualifiedType&>(*inner).inner.get();
            }
            t = inner;
        }
        return levels;
    }

    // the value of an integer expression the program knows when it compiles, which is all an array's size or a constant index can be: an integer literal, an immutable binding whose initializer folds, and + - * / % over those, or nothing for anything else, including a result below zero
    std::optional<uint64_t> fold(const Expr& e, bool isHoisting = false) {
        switch (e.kind) {
            case ExprKind::IntLiteral: {
                auto [radix, digits] = literalDigits(static_cast<const IntLiteralExpr&>(e).literal);
                uint64_t value = 0;
                for (char c : digits) {
                    if (value > (UINT64_MAX - hexValue(c)) / radix) return std::nullopt;
                    value = value * radix + hexValue(c);
                }
                return value;
            }
            // a name is found by its symbol once it's checked, and by name while constants are hoisted, before anything has a symbol
            case ExprKind::Identifier: {
                auto& identifier = static_cast<const IdentifierExpr&>(e);
                if (isHoisting) return scope->lookupConstant(identifier.name);
                auto found = constants.find(identifier.decl);
                if (found == constants.end()) return std::nullopt;
                return found->second;
            }
            case ExprKind::Binary: {
                auto& binary = static_cast<const BinaryExpr&>(e);
                auto lhs = fold(*binary.lhs, isHoisting);
                auto rhs = fold(*binary.rhs, isHoisting);
                if (!lhs || !rhs) return std::nullopt;
                switch (binary.op.kind) {
                    case TokenKind::Plus: return *lhs + *rhs >= *lhs ? std::optional<uint64_t>(*lhs + *rhs) : std::nullopt;
                    case TokenKind::Minus: return *lhs >= *rhs ? std::optional<uint64_t>(*lhs - *rhs) : std::nullopt;
                    case TokenKind::Star: return *rhs == 0 || *lhs <= UINT64_MAX / *rhs ? std::optional<uint64_t>(*lhs * *rhs) : std::nullopt;
                    case TokenKind::Slash: return *rhs ? std::optional<uint64_t>(*lhs / *rhs) : std::nullopt;
                    case TokenKind::Percent: return *rhs ? std::optional<uint64_t>(*lhs % *rhs) : std::nullopt;
                    default: return std::nullopt;
                }
            }
            default:
                return std::nullopt;
        }
    }

    // whether an expression fold could read uses a generic's comptime integer, in the generic, where it has no value, or in a copy, where it's a constant
    bool usesSize(const Expr& e) {
        if (e.kind == ExprKind::Identifier) {
            const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
            return sizeParams.count(symbol) > 0 || copyValues.count(symbol) > 0;
        }
        if (e.kind == ExprKind::Binary) return usesSize(*static_cast<const BinaryExpr&>(e).lhs) || usesSize(*static_cast<const BinaryExpr&>(e).rhs);
        return false;
    }

    // the N in arr[N, T], which has to be known when the program compiles: an integer literal, or an immutable binding whose initializer folds to one, where a bare name reaches sema as a type, since arr[A, T] could name an allocator
    std::optional<uint64_t> arraySize(const GenericArg& arg, Span span) {
        std::optional<uint64_t> size;
        if (arg.value) {
            checkExpr(*arg.value);
            size = fold(*arg.value);
        } else if (arg.type && arg.type->kind == TypeKind::Named) {
            auto& named = static_cast<const NamedType&>(*arg.type);
            if (named.path.size() == 1 && named.args.empty()) {
                if (Symbol* symbol = scope->lookup(named.path[0].text)) uses.push_back({arg.type->span, symbol, false});
                size = scope->lookupConstant(named.path[0].text);
            }
        }
        if (!size) engine.printError(codes::arraySizeKnown, "cherimoya requires an array's size to be known when the program compiles, please use an integer literal or an immutable binding of one", span);
        return size;
    }

    // turns a parsed type into a sema type, or null when the type is left to inference (let x :: mut <- 5), where refinements resolve to their base type and their predicates are checked once the subject is in scope
    SemaType* resolveType(const Type& t) {
        // the outermost type is what a habit's message rewrites, when nothing around it, like a binding, says more
        if (typeDepth == 0 && !habitSpan) outerType = t.span;
        struct Depth { size_t& depth; ~Depth() { depth--; } } depth{++typeDepth};
        // only an input's, a binding's, or an output's own type can have a mode, not anything inside it
        bool isInput = isResolvingInput;
        std::string_view holder = isInput ? "input" : modeOwner;
        isResolvingInput = false;
        modeOwner = "";
        switch (t.kind) {
            case TypeKind::Named: {
                auto& named = static_cast<const NamedType&>(t);
                if (named.path.size() == 1 && named.args.empty()) {
                    auto name = named.path[0].text;
                    if (IntSemaType* integer = context.intType(name)) return integer;
                    if (FloatSemaType* floating = context.floatType(name)) return floating;
                    if (name == "bool") return context.semaBool;
                    if (name == "fool") return context.semaFool;
                    if (name == "tool") return context.semaTool;
                    if (name == "ascii") return context.semaAscii;
                    if (name == "rune") return context.semaRune;
                    if (auto habit = typeHabit(name)) return habitType(name, *habit, t.span);
                    if (auto takes = protocolTakes(name)) {
                        engine.printError(codes::protocolType, "cherimoya doesn't support the '" + std::string(name) + "' protocol yet, which will take " + takes->first + ", please " + takes->second, t.span);
                        return context.semaError;
                    }
                }
                if (named.path.size() == 1 && named.path[0].text == "range") return resolveRange(named);
                if (named.path.size() == 1 && (named.path[0].text == "Maybe" || named.path[0].text == "Some")) return resolveMaybe(named);
                if (named.path.size() == 1) {
                    if (Symbol* defined = scope->lookupTypeSymbol(named.path[0].text)) {
                        uses.push_back({tokSpan(named.path[0]), defined, false});
                        NamedSemaType* generic = asNamed(defined->type);
                        if (generic && generic->isGeneric()) return resolveTypeCopy(generic, named);
                        if (!named.args.empty()) {
                            Span brackets{tokSpan(named.path[0]).end, t.span.end};
                            engine.printError(codes::typeArgumentCount, "cherimoya requires '" + std::string(named.path[0].text) + "' to be given no types, please remove '" + textOf(brackets) + "', since it isn't generic", brackets, {}, {{"Remove '" + textOf(brackets) + "'", {{brackets, ""}}}});
                            return context.semaError;
                        }
                        return defined->type;
                    }
                }
                // a type from another module waits for modules
                if (named.path.size() > 1) return unsupported(codes::modules, "modules", t.span);
                std::string name(named.path[0].text);
                // another language's optional or result type is a Maybe, which takes the same types in the same order
                // Rust's Option and Result, Java's Optional, OCaml's option and result, and C#'s Nullable, with or without its types
                bool isResult = name == "Result" || name == "result";
                if (name == "Option" || name == "option" || name == "Optional" || name == "optional" || name == "Nullable" || isResult) {
                    std::string what = isResult ? "a value or why there's none" : "a value that may be missing";
                    std::string fixed = named.args.empty() ? (isResult ? "Maybe[T, E]" : "Maybe[T]") : "Maybe" + textOf(Span{tokSpan(named.path[0]).end, t.span.end});
                    // angle brackets are fixed on their own (P066), so the message shows the brackets they'll be
                    for (char& c : fixed) c = c == '<' ? '[' : c == '>' ? ']' : c;
                    std::vector<Fix> fixes;
                    if (!named.args.empty()) fixes.push_back({"Write 'Maybe'", {{tokSpan(named.path[0]), "Maybe"}}});
                    engine.printError(codes::maybeHabit, "cherimoya uses '" + fixed + "' for " + what + " instead of '" + name + "' as follows: " + fixed, tokSpan(named.path[0]), {}, fixes);
                    return named.args.empty() ? context.semaError : resolveMaybe(named);
                }
                engine.printError(codes::undefinedType, "cherimoya requires a type to be defined to use it, please define '" + name + "' with 'type " + name + " <- ...;'", tokSpan(named.path[0]));
                return context.semaError;
            }
            // where mut sits decides what a binding can write, which mutabilityOf reads, so the type is the same either way
            case TypeKind::Qualified: {
                auto& qualified = static_cast<const QualifiedType&>(t);
                return qualified.inner ? resolveType(*qualified.inner) : nullptr;
            }
            case TypeKind::Refined:
                return resolveType(*static_cast<const RefinedType&>(t).inner);
            // arr[N, T] is a fixed array, and arr[T] without a size, or ptr[T], is a handle to memory on the heap, where what's in brackets on a handle names an allocator, which come later
            case TypeKind::Handle: {
                auto& handle = static_cast<const HandleType&>(t);
                if (handle.handle.kind == TokenKind::KwAddr) return resolveAddress(handle);
                bool isPointer = handle.handle.kind == TokenKind::KwPtr;
                if (isPointer && handle.arg) return unsupported(codes::allocators, "allocators", t.span);
                std::optional<uint64_t> size;
                // arr[N, T] with a comptime integer parameter N is sized by it, which only an unsigned one can be
                if (handle.arg && handle.arg->type && handle.arg->type->kind == TypeKind::Named) {
                    auto& named = static_cast<NamedType&>(*handle.arg->type);
                    if (named.args.empty() && named.path.size() == 1) {
                        auto* symbol = scope->lookup(named.path[0].text);
                        auto found = sizeParams.find(symbol);
                        if (found != sizeParams.end()) {
                            uses.push_back({named.span, symbol, false});
                            auto& integerType = static_cast<IntSemaType&>(*symbol->type);
                            if (integerType.isSigned) {
                                engine.printError(codes::sizeUnsigned, "cherimoya requires '" + std::string(named.path[0].text) + "' to be unsigned to size an array, please declare it '[" + std::string(named.path[0].text) + " :: i64u]', since a size below 0 means nothing", named.span);
                                return context.semaError;
                            }
                            SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
                            if (element == nullptr || isPoisoned(element)) return context.semaError;
                            return context.sizedArrayType(element, found->second);
                        }
                    }
                }
                if (handle.arg) {
                    size = arraySize(*handle.arg, handle.arg->value ? handle.arg->value->span : handle.arg->type->span);
                    if (!size) return context.semaError;
                }
                SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
                if (element == nullptr || isPoisoned(element)) return context.semaError;
                if (size) return context.arrayType(element, *size);
                return context.handleType(isPointer ? HandleKind::Pointer : HandleKind::Array, element);
            }
            // an input can be unscoped, which takes over what it's given, and everything else waits for ownership's modes
            // an input, a binding, or an output can be a view, peek, which has the type of what it views, or unscoped, which owns heap memory it has to move on, where wit's verifier-only values wait for contracts
            case TypeKind::Mode: {
                auto& mode = static_cast<const ModeType&>(t);
                if (mode.mode.kind == TokenKind::KwWit) return unsupported(codes::witMode, "'wit'", t.span);
                if (holder.empty()) return unsupported(codes::modePosition, "'" + std::string(mode.mode.text) + "' on anything but an input, a binding, or an output", t.span);
                // a binding is already scoped, and an output is its caller's, so only an input can be scoped
                if (mode.mode.kind == TokenKind::KwScoped && holder != "input") {
                    std::string why = holder == "output" ? "an output is its caller's to free" : "a binding is already freed at the end of its scope";
                    engine.printError(codes::scopedInput, "cherimoya requires 'scoped' to be on an input, please remove it, since " + why, tokSpan(mode.mode), {}, {{"Remove 'scoped'", {{Span{mode.mode.loc, mode.inner ? mode.inner->span.start : tokSpan(mode.mode).end}, ""}}}});
                    return context.semaError;
                }
                SemaType* inner = mode.inner ? resolveType(*mode.inner) : nullptr;
                // a copy's type parameter can be an i64, which its generic was already checked as able to be anything
                bool isTaking = mode.mode.kind == TokenKind::KwUnscoped || mode.mode.kind == TokenKind::KwScoped;
                if (isTaking && copying == 0 && inner && !isPoisoned(inner) && !owns(inner)) {
                    std::string word(mode.mode.text);
                    engine.printError(codes::unscopedOwns, "cherimoya requires " + std::string(word == "scoped" ? "a scoped " : "an unscoped ") + std::string(holder) + " to hold an array or a pointer, please remove '" + word + "'", tokSpan(mode.mode));
                    return context.semaError;
                }
                return inner;
            }
            // [i64, f64] is a tuple, [i64, i64] is arr[2, i64], the same type spelled as a tuple, and [] is ()
            case TypeKind::Tuple: {
                std::vector<SemaType*> elements;
                for (auto& element : static_cast<const TupleType&>(t).elems) {
                    SemaType* resolved = resolveType(*element);
                    if (!resolved || isPoisoned(resolved)) return context.semaError;
                    elements.push_back(resolved);
                }
                // the empty tuple holds nothing, which is what () is
                if (elements.empty()) return context.semaVoid;
                return context.tupleType(elements);
            }
            // [x :: f64, y :: f64] is a record, its fields in the order they're written, where only a type definition's record can give a field a default, since a record written anywhere else is only its shape
            case TypeKind::Record: {
                bool isDefinition = isDefiningProduct;
                isDefiningProduct = false;
                std::vector<SemaType*> elements;
                std::vector<std::string> names;
                bool isWrong = false;
                for (auto& field : static_cast<const RecordType&>(t).fields) {
                    std::string name(field.name.text);
                    if (std::find(names.begin(), names.end(), name) != names.end()) {
                        engine.printError(codes::fieldsDistinct, "cherimoya requires a record's fields to have distinct names, please rename this '" + name + "'", tokSpan(field.name));
                        isWrong = true;
                    }
                    if (field.fallback && !isDefinition) {
                        engine.printError(codes::fieldDefault, "cherimoya requires a field's default to be in a type definition, please define the record with 'type Name <- [...];', since a record written anywhere else is only its shape", field.fallback->span);
                        isWrong = true;
                    }
                    SemaType* type = field.type ? resolveType(*field.type) : nullptr;
                    if (type == nullptr || isPoisoned(type)) isWrong = true;
                    elements.push_back(type);
                    names.push_back(name);
                }
                if (isWrong) return context.semaError;
                return context.recordType(elements, names);
            }
            default:
                return context.semaError;
        }
    }

    // resolves the built-in sum, Maybe[T] or Maybe[T, E], where Maybe[T] is Maybe[T, void], or Some[T], a T known to be there
    SemaType* resolveMaybe(const NamedType& named) {
        bool isSome = named.path[0].text == "Some";
        std::string shape = isSome ? "'Some[T]'" : "'Maybe[T]' or 'Maybe[T, E]'";
        if (named.args.empty() || named.args.size() > (isSome ? 1u : 2u)) {
            engine.printError(codes::maybeTypeArgs, "cherimoya expected " + std::string(isSome ? "1 type" : "1 or 2 types") + " in " + shape + ", got " + std::to_string(named.args.size()) + " instead", named.span);
            return context.semaError;
        }
        std::vector<SemaType*> types;
        for (auto& arg : named.args) {
            if (!arg.type) {
                engine.printError(codes::maybeTypeArgs, "cherimoya expected a type in " + shape + ", got '" + textOf(arg.value->span) + "' instead", arg.value->span);
                return context.semaError;
            }
            SemaType* type = resolveType(*arg.type);
            if (type == nullptr || isPoisoned(type)) return context.semaError;
            types.push_back(type);
        }
        if (isSome) return context.someType(types[0]);
        return context.maybeType(types[0], types.size() > 1 ? types[1] : context.semaVoid);
    }

    // resolves a range type, range[T], whose elements are integers, characters, floats, or fools
    SemaType* resolveRange(const NamedType& named) {
        if (named.args.size() != 1) {
            engine.printError(codes::rangeTypeArgs, "cherimoya expected 1 type in 'range[T]', got " + std::to_string(named.args.size()) + " instead", named.span);
            return context.semaError;
        }
        auto& arg = named.args[0];
        if (!arg.type) {
            engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + textOf(arg.value->span) + "' instead", arg.value->span);
            return context.semaError;
        }
        SemaType* element = resolveType(*arg.type);
        if (element == nullptr || isPoisoned(element)) return context.semaError;
        if (!isRangeElement(element)) {
            engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + element->toString() + "' instead", arg.type->span);
            return context.semaError;
        }
        return context.rangeType(element);
    }

    // checks whether a type can be a range's elements: an integer, a character, a float, or a fool
    bool isRangeElement(SemaType* type) {
        return asInt(type) || isCharacter(type) || asFloat(type) || isFool(type) || isEnumType(type);
    }

    // whether an expression is a variant named alone that more than one sum in scope has, which only something else can choose between
    bool isSharedVariant(const Expr& e) {
        if (e.kind != ExprKind::Identifier) return false;
        auto& name = static_cast<const IdentifierExpr&>(e).name;
        return scope->lookupVariants(name).size() > 1;
    }

    // whether a type is a Maybe whose None holds an error, Maybe[T, E], which can't be discarded
    bool holdsError(SemaType* type) {
        SumSemaType* maybe = asMaybe(type);
        return maybe && !asNamed(type) && !maybe->variants[1].elements.empty();
    }

    // reports discarding a Maybe[T, E], with a match in its place that handles both ways it can go
    void refuseDiscard(const Expr& value, SemaType* type, Span statement) {
        std::string matched = "match (" + textOf(value.span) + ") { Some[_] -> { } None[e] -> { } }";
        engine.printError(codes::errorDiscarded, "cherimoya requires a '" + type->toString() + "' to be matched instead of discarded, please match its 'None[e]', since it holds why there's no value", value.span, {},
            {{"Match it", {{statement, matched}}}});
    }

    // whether a type is an enum, a sum whose variants hold nothing, which counts and ranges by its variants' order
    bool isEnumType(SemaType* type) {
        SumSemaType* sum = asSum(type);
        return sum && sum->isEnum() && asNamed(type) && asNamed(type)->form == NamedForm::Sum;
    }

    // the type a range's length is, the unsigned integer as wide as its elements, so a range of i8 is counted by an i8u, where a char and a fool take a byte, a rune 32 bits, and a float its encoding's width
    IntSemaType* lengthType(const RangeSemaType& range) {
        unsigned bits = 8;
        if (IntSemaType* integer = asInt(range.element)) bits = integer->bits;
        if (range.element == context.semaRune) bits = 32;
        if (FloatSemaType* floating = asFloat(range.element)) bits = byteSize(floating) * 8;
        if (isEnumType(range.element)) bits = asSum(range.element)->variants.size() <= 256 ? 8 : asSum(range.element)->variants.size() <= 65536 ? 16 : 32;
        return context.intType("i" + std::to_string(bits) + "u");
    }

    // the value of a range's end the program knows when it compiles, a number or character literal, negated or not, or an integer that folds, which is enough to check its stride and its markers, or nothing for anything else
    std::optional<long double> constantOf(const Expr& e) {
        if (e.kind == ExprKind::CharLiteral) return (long double)charLiteralValue(static_cast<const CharLiteralExpr&>(e).literal);
        if (const Expr* literal = literalOf(e)) {
            long double value = 0;
            if (literal->kind == ExprKind::FloatLiteral) {
                if (static_cast<const FloatLiteralExpr&>(*literal).isNan) return std::nullopt;
                value = floatLiteralValue(static_cast<const FloatLiteralExpr&>(*literal).literal);
            } else {
                auto whole = intLiteralValue(static_cast<const IntLiteralExpr&>(*literal).literal);
                if (!whole) return std::nullopt;
                value = (long double)*whole;
            }
            return literal == &e ? value : -value;
        }
        if (auto folded = fold(e)) return (long double)*folded;
        // an enum's variant counts as where it is in the enum
        if (auto variant = variantOf(&e); variant && variant->first && variant->first->isEnum()) return (long double)variant->second;
        return std::nullopt;
    }

    // checks whether a range is one of floats with no stride, written out or bound to an immutable name, which sema can tell can't be counted
    bool isUnstrided(const Expr& e) {
        if (e.kind == ExprKind::Ann) return isUnstrided(*static_cast<const AnnExpr&>(e).expr);
        if (e.kind == ExprKind::Identifier) return unstridedBindings.count(static_cast<const IdentifierExpr&>(e).decl) > 0;
        return unstrided.count(&e) > 0;
    }

    // reports counting, indexing, or looping over a range of floats with no stride, where what says which, like "to count it"
    void requireStride(const Expr& range, std::string_view what) {
        engine.printError(codes::floatStride, "cherimoya requires a range of floats to have a stride " + std::string(what) + ", please give it a second element, like '[0.0, 0.5, ..., 2.0]'", range.span);
    }

    // checks a range, [a, ..., b], whose elements share one type, picked the way a pack's are, where the first two values before the ... give its stride and markers say whether an end is left out, and a range of floats with no stride is an interval, which can only be asked what it holds
    SemaType* checkRange(RangeExpr& range, SemaType* expected) {
        // the values in order, and how many come before the ...
        std::vector<Expr*> values;
        size_t before = 0;
        for (auto& elem : range.elems) {
            if (!elem.value) {
                before = values.size();
                continue;
            }
            values.push_back(elem.value.get());
        }
        // a range with no bound is already reported by the parser, and so is a type it was meant to have that's broken, so its values are only checked
        if (values.empty()) return context.semaError;
        if (expected == context.semaError) {
            for (Expr* value : values) checkExpr(*value);
            return context.semaError;
        }
        SemaType* element = asRange(expected) ? asRange(expected)->element : nullptr;
        bool isExpected = element != nullptr;
        // a variant two sums share waits for one that says which, so [N, ..., W] is Dir's when only Dir has W
        for (Expr* value : values) {
            if (element == nullptr && !isLiteral(*value) && !isSharedVariant(*value)) element = checkExpr(*value);
        }
        for (Expr* value : values) {
            if (element == nullptr && isFloatLiteral(*value)) element = checkExpr(*value);
        }
        if (element == nullptr) element = checkExpr(*values[0]);
        Expr* decider = nullptr;
        for (Expr* value : values) {
            if (value->type && !decider) decider = value;
        }
        for (Expr* value : values) {
            // a shared variant is already reported once when nothing chose between its sums
            if (!value->type && isPoisoned(element) && isSharedVariant(*value)) continue;
            auto type = value->type ? value->type : checkExpr(*value, element);
            if (isCompatible(element, type, value) || isPoisoned(element)) continue;
            if (isPoisoned(type)) return context.semaError;
            // a slice's ends are indices, which say how to make a signed one unsigned
            if (isSliceEnds && asInt(type) && asInt(type)->isSigned) {
                engine.printError(codes::indexUnsigned, "cherimoya requires a slice's ends to be unsigned, please convert them, like 'i64u(" + textOf(value->span) + ")'", value->span, {},
                    {{"Convert it with 'i64u(...)'", {insertion(value->span.start, "i64u("), insertion(value->span.end, ")")}}});
            } else if (isExpected) {
                mismatch(element, type, value->span);
            } else {
                engine.printError(codes::rangeOneType, "cherimoya requires a range's elements to have one type, please convert one of them", range.span,
                    {{"this one is '" + element->toString() + "'", decider ? decider->span : values[0]->span}, {"this one is '" + type->toString() + "'", value->span}});
            }
            return context.semaError;
        }
        if (isPoisoned(element)) return element;
        if (!isRangeElement(element)) {
            engine.printError(codes::rangeElement, "cherimoya expected a range of integers, characters, floats, fools, or an enum's variants, got '" + element->toString() + "' instead", range.span);
            return context.semaError;
        }
        // the way it counts, when the program knows it when it compiles: by its stride, or else by a marker, where > on its start and < on its end count up
        int direction = 0;
        if (before == 2) {
            auto first = constantOf(*values[0]);
            auto second = constantOf(*values[1]);
            if (first && second && *first == *second) {
                engine.printError(codes::strideZero, "cherimoya requires a range's first two elements to differ, please make the second the next element, like '[0, 2, ..., 10]'", values[1]->span);
                return context.semaError;
            }
            if (first && second) direction = *second > *first ? 1 : -1;
        }
        auto& start = range.elems.front().marker;
        auto& end = range.elems.back().value ? range.elems.back().marker : range.elems.front().marker;
        bool hasEnd = range.elems.back().value != nullptr;
        if (direction == 0 && start) direction = start->kind == TokenKind::Gt ? 1 : -1;
        if (direction == 0 && hasEnd && end) direction = end->kind == TokenKind::Lt ? 1 : -1;
        // a marker that counts the other way contradicts the range, so it's an error, not an empty range
        auto agrees = [&](const std::optional<Token>& marker, bool isEnd) {
            if (!marker || direction == 0) return true;
            bool isUp = direction > 0;
            bool countsUp = isEnd ? marker->kind == TokenKind::Lt : marker->kind == TokenKind::Gt;
            if (countsUp == isUp) return true;
            std::string wanted = isEnd == isUp ? "<" : ">";
            engine.printError(codes::markerDirection, "cherimoya expected '" + wanted + "' to " + (isEnd ? "end" : "start") + " a range that counts " + (isUp ? "up" : "down") + ", got '" + std::string(marker->text) + "' instead", tokSpan(*marker));
            return false;
        };
        if (!agrees(start, false) || (hasEnd && !agrees(end, true))) return context.semaError;
        if (asFloat(element) && before < 2) unstrided.insert(&range);
        return context.rangeType(element);
    }

    // resolves an address type, addr[T], which names a place of T
    SemaType* resolveAddress(const HandleType& handle) {
        SemaType* named = handle.inner ? resolveType(*handle.inner) : nullptr;
        if (named == nullptr || isPoisoned(named)) return context.semaError;
        // a pointer's address is what it points at, so an address never names a pointer
        if (HandleSemaType* pointer = asPointer(named)) {
            engine.printError(codes::addressOfPointer, "cherimoya requires an address to name what a pointer points at, please write 'addr[" + pointer->element->toString() + "]'", handle.span);
            return context.semaError;
        }
        return context.addressType(named);
    }

    // checks every refinement predicate in a type against its subject: the subject's own name on parameters, or the binder
    void checkRefinements(const Type& t, Symbol* subject) {
        if (t.kind == TypeKind::Qualified) {
            auto& qualified = static_cast<const QualifiedType&>(t);
            if (qualified.inner) checkRefinements(*qualified.inner, subject);
            return;
        }
        if (t.kind != TypeKind::Refined) return;
        auto& refined = static_cast<const RefinedType&>(t);
        checkRefinements(*refined.inner, subject);
        inScope(refined.span, [&] {
            if (refined.binder) scope->insert(makeSymbol(refined.binder->text, SymbolKind::Binding, subject->type, {false}, tokSpan(*refined.binder)));
            expectBool(*refined.predicate, "a refinement");
        });
    }

    // the source text of a span, which a fix quotes or rewrites
    std::string textOf(Span span) {
        return std::string(engine.getManager().text().substr(span.start, span.length()));
    }

    // turns a fool into a bool with the usual cutoff, where anything but a name, a call, or a literal goes in parentheses, since > binds tighter than && and ||
    Fix cutoff(const Expr& e, Span replaced) {
        bool isAtom = e.kind == ExprKind::Identifier || e.kind == ExprKind::Call || isLiteral(e);
        std::string value = isAtom ? textOf(e.span) : "(" + textOf(e.span) + ")";
        return {"Compare it with a cutoff, '> 0.5'", {{replaced, value + " > 0.5"}}};
    }

    // makes a binding or parameter mutable where it's declared: mut goes in front of its type, or :: mut after its name when it has none, where making its elements writable only has a fix when it has no type, since a bare mut writes every level
    std::vector<Fix> mutability(const Symbol& symbol, bool isElements = false) {
        std::string_view text = engine.getManager().text();
        size_t at = symbol.span.end;
        while (at < text.size() && text[at] == ' ') at++;
        std::string title = "Make '" + std::string(symbol.name) + "' mutable";
        if (text.compare(at, 2, "::") == 0) {
            at += 2;
            while (at < text.size() && text[at] == ' ') at++;
            if (isElements) return {};
            return {{title, {insertion(at, "mut ")}}};
        }
        if (text.compare(at, 2, "<-") == 0) return {{title, {insertion(symbol.span.end, " :: mut")}}};
        return {};
    }

    // adds an arm for what a match misses, a catch-all unless something more specific is given, before its closing brace: on a line of its own, one level in from the brace, when the brace is alone on its line, and right before it otherwise
    std::vector<Fix> missingArm(const MatchExpr& m, const std::string& pattern = "_") {
        std::string_view text = engine.getManager().text();
        size_t brace = m.span.end - 1;
        if (m.span.length() == 0 || text[brace] != '}') return {};
        size_t lineStart = brace;
        while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t')) lineStart--;
        std::string title = "Add a '" + pattern + " -> { }' arm";
        if (lineStart == 0 || text[lineStart - 1] == '\n') {
            std::string indent(text.substr(lineStart, brace - lineStart));
            return {{title, {insertion(lineStart, indent + "    " + pattern + " -> { }\n")}}};
        }
        return {{title, {insertion(brace, pattern + " -> { } ")}}};
    }

    // checks a predicate and requires it to be a bool
    void expectBool(Expr& e, std::string_view what) {
        auto type = checkExpr(e);
        if (type == context.semaBool || type == context.semaError) return;
        // a fool is never a condition, since a match or a loop has to go one way, so it gets its own fix, the cutoff
        if (type == context.semaFool) {
            engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please compare the fool with a cutoff, like 'x > 0.5'", e.span, {}, {cutoff(e, e.span)});
            return;
        }
        // a tool has to say what indet does, which a match makes it
        if (type == context.semaTool) {
            engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please match the tool to decide what 'indet' does", e.span);
            return;
        }
        engine.printError(codes::conditionBool, "cherimoya requires " + std::string(what) + " to be a bool, please compare it to something", e.span);
    }

    // turns a function's outputs into the type it yields: () is void, and one output is that output's type
    SemaType* outputType(const FnDecl& fn) {
        if (fn.outputs.empty()) return context.semaVoid;
        // several outputs are yielded as a pack, [q, r] -|, so the function yields a tuple of their types
        if (fn.outputs.size() > 1) {
            std::vector<SemaType*> elements;
            for (auto& output : fn.outputs) {
                if (!output.type) {
                    engine.printError(codes::signatureTyped, "cherimoya requires every output to have a type, please write '" + std::string(output.name.text) + " :: i64'", tokSpan(output.name));
                    return context.semaError;
                }
                modeOwner = "output";
                habitSpan = Span{output.name.loc, output.type->span.end};
                SemaType* type = resolveType(*output.type);
                habitSpan.reset();
                if (!type || isPoisoned(type)) return context.semaError;
                if (modeOf(output.type.get()) == TokenKind::KwPeek) return unsupported(codes::multipleOutputs, "a view among several outputs", output.type->span);
                elements.push_back(type);
            }
            return context.tupleType(elements);
        }
        auto& output = fn.outputs[0];
        if (!output.type) {
            engine.printError(codes::signatureTyped, "cherimoya requires every output to have a type, please write '" + std::string(output.name.text) + " :: i64'", tokSpan(output.name));
            return context.semaError;
        }
        modeOwner = "output";
        habitSpan = Span{output.name.loc, output.type->span.end};
        auto type = resolveType(*output.type);
        habitSpan.reset();
        if (!type) return context.semaError;
        // a view is yielded as the address of what it views
        if (!isPoisoned(type) && modeOf(output.type.get()) == TokenKind::KwPeek) return context.viewType(type);
        return type;
    }

    // the first pass over a list of statements: finds the value of every constant let in it, then declares every function in it, so a signature's array sizes can use the constants, and the functions can be used before they're defined
    void hoist(std::vector<std::unique_ptr<Stmt>>& stmts) {
        for (auto& s : stmts) {
            if (s->kind != StmtKind::Let) continue;
            auto& let = static_cast<LetStmt&>(*s);
            if (let.pattern->kind != PatternKind::Binder || (let.type && isMut(*let.type))) continue;
            if (auto value = fold(*let.init, true)) scope->insertConstant(static_cast<BinderPattern&>(*let.pattern).name.text, *value);
        }
        hoistTypes(stmts);
        for (auto& s : stmts) {
            auto found = fnOf(s.get());
            for (Stmt* attr = s.get(); attr && attr->kind == StmtKind::Attr; attr = static_cast<AttrStmt&>(*attr).target.get()) {
                if (static_cast<AttrStmt&>(*attr).name.text == "test") checkTest(static_cast<AttrStmt&>(*attr), found);
            }
            if (found == nullptr) continue;
            auto& fn = *found;
            // a name that's an operator is overloading it, and anything else, like a keyword, the parser already reported
            if (fn.name.kind != TokenKind::Identifier) {
                if (fn.name.op != nullptr) unsupported(codes::operatorOverloading, "operator overloading", tokSpan(fn.name));
                continue;
            }
            // a generic's signature sees its type parameters
            FunctionSemaType* type = nullptr;
            if (fn.generics.empty()) {
                type = signatureOf(fn);
            } else {
                declareGeneric(fn, &stmts);
                withTypes(fn, [&] { type = signatureOf(fn); });
            }
            auto symbol = makeSymbol(fn.name.text, SymbolKind::Function, type, {false}, tokSpan(fn.name));
            symbol->function = &fn;
            scope->insert(symbol);
            fn.decl = symbol;
        }
    }

    // checks an input's default against the input's type, where it sees the inputs before it and nothing a yield could target, since it runs before the function does
    void checkDefault(Expr& fallback, SemaType* type) {
        auto saved = std::move(targets);
        targets.clear();
        auto actual = checkExpr(fallback, type);
        if (!isCompatible(type, actual, &fallback)) mismatch(type, actual, fallback.span);
        targets = std::move(saved);
    }

    // checks a @test: it goes in a .toya file, on a function that takes and yields nothing, and its arguments are named, traps a string the trap's message has to hold, and timeout a whole number of seconds, where a test that passes all of that is recorded
    void checkTest(AttrStmt& attr, FnDecl* fn) {
        if (role != Role::Tests) {
            engine.printError(codes::testInToya, "cherimoya requires tests to be in a .toya file, please move it to one", tokSpan(attr.name));
            return;
        }
        if (fn == nullptr) {
            engine.printError(codes::testOnFunction, "cherimoya requires '@test' to be on a function, please put it before one like 'let () -> name -> ()'", tokSpan(attr.name));
            return;
        }
        if (!fn->inputs.empty() || !fn->outputs.empty()) {
            engine.printError(codes::testWithSignature, "cherimoya doesn't support tests with inputs and outputs yet, which it will fuzz against their contracts", tokSpan(fn->name));
            return;
        }
        std::string name;
        for (auto outer : enclosing) name += std::string(outer) + ".";
        Test test{fn, name + std::string(fn->name.text), std::nullopt, std::nullopt};
        bool isValid = true;
        std::vector<std::string_view> seen;
        for (auto& arg : attr.args) {
            if (!arg.name) {
                engine.printError(codes::testArgument, "cherimoya requires '@test' arguments to be named, please write 'traps <- \"message\"' or 'timeout <- 5'", arg.value->span);
                isValid = false;
                continue;
            }
            std::string_view key = arg.name->text;
            bool isTraps = key == "traps";
            if (!isTraps && key != "timeout") {
                engine.printError(codes::testArgument, "cherimoya requires '@test' arguments to be 'traps' or 'timeout', please remove '" + std::string(key) + " <-'", tokSpan(*arg.name));
                isValid = false;
                continue;
            }
            if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
                engine.printError(codes::testArgument, "cherimoya requires each '@test' argument once, please remove the second '" + std::string(key) + "'", tokSpan(*arg.name));
                isValid = false;
                continue;
            }
            seen.push_back(key);
            if (isTraps) {
                if (arg.value->kind == ExprKind::StringLiteral) {
                    test.traps = stringLiteralValue(static_cast<StringLiteralExpr&>(*arg.value).literal);
                } else {
                    engine.printError(codes::testArgumentValue, "cherimoya requires 'traps' to be a string, please write the text its trap's message should contain, like 'traps <- \"overflowed\"'", arg.value->span);
                    isValid = false;
                }
                continue;
            }
            // a timeout is an integer literal above 0, which a day's worth of seconds or a little more always fits
            std::optional<uint64_t> seconds;
            if (arg.value->kind == ExprKind::IntLiteral) {
                auto [radix, digits] = literalDigits(static_cast<IntLiteralExpr&>(*arg.value).literal);
                uint64_t value = 0;
                for (char c : digits) {
                    value = value * radix + hexValue(c);
                    if (value > 1000000000) break;
                }
                if (value > 0 && value <= 1000000000) seconds = value;
            }
            if (seconds) {
                test.timeout = seconds;
            } else {
                engine.printError(codes::testArgumentValue, "cherimoya requires 'timeout' to be a whole number of seconds above 0, please write one like 'timeout <- 5'", arg.value->span);
                isValid = false;
            }
        }
        if (isValid) tests.push_back(test);
    }

    // the mode a written type starts with, peek or unscoped, or nothing for any other type
    TokenKind modeOf(const Type* t) {
        return t && t->kind == TypeKind::Mode ? static_cast<const ModeType&>(*t).mode.kind : TokenKind::Error;
    }

    // checks whether an input is unscoped, which takes over what it's given
    bool isUnscoped(const Param& p) {
        return modeOf(p.type.get()) == TokenKind::KwUnscoped;
    }

    // checks whether an input takes over what it's given, scoped or unscoped, so its caller's argument moves in
    bool isTaking(const Param& p) {
        return isUnscoped(p) || modeOf(p.type.get()) == TokenKind::KwScoped;
    }

    // checks a function, where a generic's body sees its type parameters, and one that reports an error isn't copied
    void checkFn(FnDecl& fn) {
        if (fn.name.kind != TokenKind::Identifier || genericParams.count(&fn) == 0) return checkBody(fn);
        size_t before = engine.errorCount();
        withTypes(fn, [&] { checkBody(fn); });
        if (engine.errorCount() > before) failed.insert(&fn);
    }

    // the last pass for a function: its parameters, their defaults, and their refinements, its obligations, then its body in a scope of its own, and then its ownership, over its control-flow graph
    void checkBody(FnDecl& fn) {
        if (fn.name.kind != TokenKind::Identifier) return;
        // the signature was resolved when the function was hoisted, so its parameters and outputs are only ever reported once
        auto signature = static_cast<FunctionSemaType*>(fn.decl->type);
        size_t saved = owner;
        owner = ++functions;
        bodies.push_back({fn.span, owner});
        auto savedFresh = std::move(fresh);
        fresh.clear();
        if (fn.body) labels.push_back({fn.body->span, fn.name.text});
        inScope(fn.span, [&] {
            for (size_t i = 0; i < fn.inputs.size(); i++) {
                auto& p = fn.inputs[i];
                // an input that's a view has the type of what it views, and one that takes something over has to move it before the function ends
                SemaType* type = unview(signature->params[i]);
                if (p.fallback) checkDefault(*p.fallback, type);
                // a scoped input is freed wherever it isn't moved, like a binding, and an unscoped one has to be moved on
                bool isTakenOver = isTaking(p) && owns(type);
                auto param = makeSymbol(p.name.text, SymbolKind::Param, type, mutabilityOf(p.type.get(), type), tokSpan(p.name), isTakenOver);
                param->isScoped = isTakenOver && !isUnscoped(p);
                if (isTakenOver && isUnscoped(p)) facts.mustMove.insert(param);
                // an input holding addresses names places its caller keeps where they are, so it names itself
                if (holdsAddress(type)) facts.views[param] = {Path{param, {}}};
                if (asView(signature->params[i])) {
                    param->isView = true;
                    facts.views[param] = {Path{param, {}}};
                    if (modeOf(p.type.get()) == TokenKind::KwPeek) writtenViews.insert(param);
                }
                p.decl = param;
                scope->insert(param);
                if (p.type) checkRefinements(*p.type, param);
            }
            // outputs are only visible to contracts, so they get a scope the body never sees, where each of several outputs is its element of the tuple the function yields
            inScope(fn.span, [&] {
                TupleSemaType* yielded = asTuple(signature->returns);
                ArraySemaType* uniform = asArray(signature->returns);
                for (size_t i = 0; i < fn.outputs.size(); i++) {
                    auto& o = fn.outputs[i];
                    if (o.fallback) {
                        size_t from = o.type ? o.type->span.end : tokSpan(o.name).end;
                        engine.printError(codes::outputDefault, "cherimoya requires defaults to be on a function's inputs, please remove '<- " + textOf(o.fallback->span) + "'", o.fallback->span, {}, {{"Remove the default", {{{from, o.fallback->span.end}, ""}}}});
                    }
                    SemaType* type = fn.outputs.size() == 1 ? unview(signature->returns) : yielded ? yielded->elements[i] : uniform ? uniform->element : context.semaError;
                    auto output = makeSymbol(o.name.text, SymbolKind::Param, type, {false}, tokSpan(o.name), false);
                    scope->insert(output);
                    if (o.type) checkRefinements(*o.type, output);
                }
                if (fn.obligations) expectBool(*fn.obligations, "a function's obligations");
            });
            // the body is the function's own scope, so a yield at its top level yields the function's result
            if (fn.body) {
                auto output = signature->returns;
                auto name = tokSpan(fn.name);
                targets.push_back(Target{TargetKind::Function, fn.name.text, output, nullptr, {}, false, name, {}, nullptr});
                enclosing.push_back(fn.name.text);
                bool completes = checkStmts(fn.body->stmts);
                enclosing.pop_back();
                targets.pop_back();
                // the checked body becomes a control-flow graph, which ownership is worked out over: what moves, what's freed where, and what views keep in place
                Ownership(engine, facts, drops, replaces).check(fn, fn.name.text);
                output = unview(output);
                fn.body->type = output;
                if (completes && output != context.semaVoid && !isPoisoned(output)) {
                    engine.printError(codes::everyPathYields, "cherimoya requires every path through '" + std::string(fn.name.text) + "' to yield '" + output->toString() + "', please end it with a yield",
                        Span{fn.body->span.end - 1, fn.body->span.end}, {{"'" + std::string(fn.name.text) + "' is declared to yield '" + output->toString() + "' here", name}});
                }
            }
        });
        owner = saved;
        fresh = std::move(savedFresh);
    }

    // a let binds one name for now, typed by its annotation, its initializer, or both when they agree
    void checkLet(LetStmt& let) {
        TokenKind mode = modeOf(let.type.get());
        modeOwner = "binding";
        habitSpan = let.span;
        SemaType* declared = let.type ? resolveType(*let.type) : nullptr;
        habitSpan.reset();
        modeOwner = "";
        SemaType* type = declared;
        bool isView = mode == TokenKind::KwPeek;
        if (let.init->kind == ExprKind::Wildcard) {
            if (isView) {
                engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.span);
                type = context.semaError;
            } else if (declared == nullptr) {
                engine.printError(codes::uninitializedBindingTyped, "cherimoya requires an uninitialized binding to have a type, please write 'let x :: mut i64 <- _;'", let.span);
                type = context.semaError;
            } else if (owns(declared)) {
                // nothing can prove an uninitialized handle is written before it's freed until contracts arrive
                engine.printError(codes::uninitializedBindingOwns, "cherimoya requires an uninitialized binding to own nothing, please give it a value", let.span);
            } else if (!isPoisoned(declared)) {
                // an array whose elements can be written can start out uninitialized too, since that's how it gets its values
                auto levels = mutabilityOf(let.type.get(), declared);
                bool isWritable = levels[0] || (levels.size() > 1 && levels[1]);
                if (!isWritable) engine.printError(codes::uninitializedBindingMutable, "cherimoya requires an uninitialized binding to be mutable, please write 'let x :: mut i64 <- _;'", let.span);
            }
        } else {
            if (let.pattern->kind == PatternKind::Pack) hintPack(*let.pattern, *let.init);
            auto init = checkExpr(*let.init, declared);
            if (declared == nullptr) {
                type = init;
            } else if (!isCompatible(declared, init, let.init.get())) {
                mismatch(declared, init, let.init->span);
            }
        }
        // a view, like a slice or what a function yields through a view output, can only be held as one, so binding one makes a view whatever its type says
        bool isInferredView = !isView && mode == TokenKind::Error && let.init->kind != ExprKind::Wildcard && !isPoisoned(type) && (isSlice(*let.init) || viewCalls.count(let.init.get()));
        isView = isView || isInferredView;
        if (type == context.semaVoid) {
            engine.printError(codes::bindingVoid, "cherimoya requires a binding to hold a value, please write it as its own statement instead", let.init->span);
            type = context.semaError;
        }
        if (let.pattern->kind == PatternKind::Wildcard) {
            if (holdsError(type)) refuseDiscard(*let.init, type, let.span);
            return;
        }
        if (let.pattern->kind != PatternKind::Binder) {
            destructure(let, type);
            return;
        }
        auto& binder = static_cast<BinderPattern&>(*let.pattern);
        // a view takes the address of the place it's made from and never owns it, so nothing moves, and it can only write what that place lets be written
        std::optional<std::vector<Path>> viewed;
        std::string name(binder.name.text);
        if (isView && let.init->kind != ExprKind::Wildcard && !isPoisoned(type)) {
            viewed = pathsOf(*let.init);
            if (!viewed) engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.init->span);
        }
        // a top-level view or address would outlive what any function can free, so they're only made in functions
        bool holdsAddresses = holdsAddress(type) && !isPoisoned(type);
        if ((viewed || holdsAddresses) && owner == 0) {
            std::string what = viewed ? "a view, please view it" : "an address, please take it";
            engine.printError(codes::topLevelView, "cherimoya requires '" + name + "' to be in a function to be " + what + " where it's used, since a top-level binding lives as long as the program", let.span);
            viewed = std::nullopt;
            holdsAddresses = false;
        }
        // what an address names has to be traced to the places it was taken of
        std::optional<std::vector<Path>> named;
        if (holdsAddresses && let.init->kind != ExprKind::Wildcard) {
            named = addressesOf(*let.init);
            if (!named) engine.printError(codes::addressOfPlace, "cherimoya requires an address to be taken of a place, please take it with 'addr' where it's bound", let.init->span);
        }
        // the binding takes what it's given, where let _ <- value binds nothing, so the value is freed with its statement, like any it discards
        if (!isView && let.init->kind != ExprKind::Wildcard) consume(*let.init);
        auto symbol = makeSymbol(binder.name.text, SymbolKind::Binding, type, mutabilityOf(let.type.get(), type), binder.span, !isView);
        if (named) facts.views[symbol] = *named;
        // an address names one place for as long as it's used, so it's never mut
        if (holdsAddresses && std::find(symbol->mutability.begin(), symbol->mutability.end(), true) != symbol->mutability.end()) {
            engine.printError(codes::addressImmutable, "cherimoya requires '" + name + "' to be immutable, please remove 'mut', since an address names one place for as long as it's used", let.type ? let.type->span : let.span);
        }
        if (viewed) {
            symbol->isView = true;
            facts.views[symbol] = *viewed;
            // one made without peek writes what the place it views lets be written
            if (isInferredView) {
                auto place = placeLevels(*let.init);
                for (size_t i = 0; i < symbol->mutability.size() && i < place.size(); i++) symbol->mutability[i] = place[i];
            }
            // a slice's handle lives in the function that made it, which a view of it can't be yielded past
            bool isOfSlice = isSlice(*let.init) || (let.init->kind == ExprKind::Identifier && sliceViews.count(static_cast<IdentifierExpr&>(*let.init).decl));
            if (isOfSlice) sliceViews.insert(symbol);
            // a view that can replace what it views whole could free what's there, so that can't live on the stack
            if (!symbol->mutability.empty() && symbol->mutability[0] && owns(type)) {
                for (auto& path : *viewed) escaped.insert(path.root);
            }
            auto& levels = symbol->mutability;
            auto place = placeLevels(*let.init);
            for (size_t i = 0; i < levels.size(); i++) {
                if (!levels[i] || (i < place.size() && place[i])) continue;
                engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", let.init->span);
                break;
            }
        }
        // an unscoped binding owns heap memory it has to move before its scope ends, which a top-level one, a global every function can use, never can
        if (mode == TokenKind::KwUnscoped && owns(type)) {
            if (owner == 0) {
                engine.printError(codes::topLevelUnscoped, "cherimoya requires '" + std::string(binder.name.text) + "' to be in a function to be unscoped, please remove 'unscoped', since a top-level binding is freed when the program ends", let.type->span);
            } else {
                facts.mustMove.insert(symbol);
            }
        }
        // a binding left to inference can write what the handle it's made from says it can, so the mut in let b <- arr[n, mut i64](0) means something
        if (!let.type) {
            if (const Type* made = madeAs(*let.init)) {
                auto levels = mutabilityOf(made, type);
                for (size_t i = 1; i < levels.size(); i++) symbol->mutability[i] = levels[i];
            }
        }
        binder.decl = symbol;
        scope->insert(symbol);
        if (owner != 0 && asHandle(type) && !isView && mode != TokenKind::KwUnscoped && let.init->kind != ExprKind::Wildcard) stackCandidates[symbol] = let.init.get();
        if (let.type) checkRefinements(*let.type, symbol);
        if (!symbol->isMutable() && !isView && let.init->kind != ExprKind::Wildcard) {
            if (auto value = fold(*let.init)) constants[symbol] = *value;
            if (isUnstrided(*let.init)) unstridedBindings.insert(symbol);
        }
        if (!let.type && !isPoisoned(type)) inferred.push_back(symbol);
    }

    // takes a let's value apart into the names its pattern binds, which own their parts, where the whole is moved into them and a part bound to _ is freed with the statement, unless a name views its part, [xs :: peek, n], which leaves the whole where it is, so the other names copy theirs
    void destructure(LetStmt& let, SemaType* type) {
        // each name says its own type, so a type on the whole is reported, and a bare mode or mut on it is then given to each name, so nothing after it cascades
        const Type* shared = nullptr;
        if (let.type) {
            misplacedType(*let.pattern, *let.type);
            bool isBareMode = let.type->kind == TypeKind::Mode && !static_cast<const ModeType&>(*let.type).inner;
            bool isBareMut = let.type->kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(*let.type).inner;
            if (isBareMode || isBareMut) shared = let.type.get();
        }
        if (let.init->kind == ExprKind::Wildcard) {
            engine.printError(codes::bindingPattern, "cherimoya requires a value to take apart, please give the destructuring one", let.init->span);
            return;
        }
        bool isView = hasViews(*let.pattern, shared);
        std::optional<std::vector<Path>> viewed;
        if (isView && !isPoisoned(type)) {
            viewed = pathsOf(*let.init);
            if (!viewed) engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", let.init->span);
            if (viewed && owner == 0) {
                engine.printError(codes::topLevelView, "cherimoya requires the names in '" + textOf(let.pattern->span) + "' to be in a function to be views, please view them where they're used, since a top-level binding lives as long as the program", let.span);
                viewed = std::nullopt;
            }
        }
        if (!isView) consume(*let.init);
        if (isPoisoned(type)) return;
        bindParts(*let.pattern, type, viewed, isView ? placeLevels(*let.init) : std::vector<bool>{}, false, shared);
    }

    // whether a name in a pattern views its part, x :: peek, or every name does, when peek was written on the whole
    bool hasViews(const Pattern& pattern, const Type* shared) {
        if (pattern.kind == PatternKind::Pack) {
            auto& elems = static_cast<const PackPattern&>(pattern).elems;
            return std::any_of(elems.begin(), elems.end(), [&](const PackPatternElem& elem) { return hasViews(*elem.pattern, shared); });
        }
        if (pattern.kind != PatternKind::Binder) return false;
        auto& binder = static_cast<const BinderPattern&>(pattern);
        return modeOf(binder.type.get()) == TokenKind::KwPeek || modeOf(shared) == TokenKind::KwPeek;
    }

    // the type a destructured name says it has, resolved the first time it's asked for, or null when it says none, like a bare mut
    SemaType* binderType(const BinderPattern& binder) {
        if (!binder.type) return nullptr;
        auto found = binderTypes.find(binder.type.get());
        if (found != binderTypes.end()) return found->second;
        // a name's type is a binding's, so it can say peek
        modeOwner = "binding";
        SemaType* resolved = resolveType(*binder.type);
        modeOwner = "";
        return binderTypes[binder.type.get()] = resolved;
    }

    // gives a pack bound right where it's destructured the types its names say, so in let [r :: i8, b] <- [1, true], the 1 is an i8, where nested packs get their own
    void hintPack(Pattern& pattern, Expr& init) {
        if (pattern.kind != PatternKind::Pack || init.kind != ExprKind::Pack) return;
        auto& elems = static_cast<PackPattern&>(pattern).elems;
        auto& values = static_cast<PackExpr&>(init).elems;
        if (elems.size() != values.size()) return;
        // a record's fields are matched by name, so only packs in order hint by position
        bool isNamed = std::any_of(elems.begin(), elems.end(), [](const PackPatternElem& e) { return e.name.has_value(); }) || std::any_of(values.begin(), values.end(), [](const Elem& e) { return e.name.has_value(); });
        if (isNamed) return;
        std::vector<SemaType*> hints;
        bool isHinted = false;
        for (size_t i = 0; i < elems.size(); i++) {
            Pattern& part = *elems[i].pattern;
            SemaType* hint = part.kind == PatternKind::Binder ? binderType(static_cast<BinderPattern&>(part)) : nullptr;
            if (hint && isPoisoned(hint)) hint = nullptr;
            hintPack(part, *values[i].value);
            isHinted = isHinted || hint;
            hints.push_back(hint);
        }
        if (isHinted) packHints[&init] = hints;
    }

    // reports a type written on a whole destructuring, [g, h] :: mut, with the pattern rewritten so each name says it, [g :: mut, h :: mut], where a tuple's types go to its names in order
    void misplacedType(const Pattern& pattern, const Type& type) {
        std::optional<std::string> rewritten;
        if (pattern.kind == PatternKind::Pack) {
            auto& elems = static_cast<const PackPattern&>(pattern).elems;
            const TupleType* tuple = type.kind == TypeKind::Tuple ? &static_cast<const TupleType&>(type) : nullptr;
            bool isBareMode = (type.kind == TypeKind::Mode && !static_cast<const ModeType&>(type).inner) || (type.kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(type).inner);
            if ((isBareMode || (tuple && tuple->elems.size() == elems.size())) && !elems.empty()) {
                std::string text = "[";
                for (size_t i = 0; i < elems.size(); i++) {
                    auto& part = *elems[i].pattern;
                    auto* binder = part.kind == PatternKind::Binder ? &static_cast<const BinderPattern&>(part) : nullptr;
                    // a name that already says mut or its type keeps it, behind a peek written on the whole: [a :: mut, b] :: peek is [a :: peek mut, b :: peek]
                    bool isPeekOver = binder && binder->type && type.kind == TypeKind::Mode && modeOf(binder->type.get()) == TokenKind::Error;
                    if (isPeekOver) {
                        text += (i ? ", " : "") + std::string(binder->name.text) + " :: " + textOf(type.span) + " " + textOf(binder->type->span);
                        continue;
                    }
                    text += (i ? ", " : "") + textOf(part.span);
                    if (binder && !binder->type) text += " :: " + textOf(tuple ? tuple->elems[i]->span : type.span);
                }
                rewritten = text + "]";
            }
        }
        std::string fixed = rewritten ? *rewritten : "[q :: mut, r]";
        std::string message = "cherimoya requires each destructured name to say its own type, please write it in the pattern, like '" + fixed + "'";
        if (!rewritten) {
            engine.printError(codes::destructureType, message, type.span);
            return;
        }
        engine.printError(codes::destructureType, message, type.span, {}, {{"Write the type in the pattern", {{Span{pattern.span.start, type.span.end}, fixed}}}});
    }

    // declares the names a pattern binds in a value of a type: a name takes the whole, _ nothing, and a pack takes apart a tuple or a fixed array of as many values, where a view's names view their parts, which go on from what the whole views, and are only as writable as what they view
    void bindParts(Pattern& pattern, SemaType* type, const std::optional<std::vector<Path>>& viewed, const std::vector<bool>& place, bool isElement = false, const Type* shared = nullptr) {
        bool isView = viewed.has_value();
        switch (pattern.kind) {
            case PatternKind::Wildcard:
            case PatternKind::Error:
                return;
            case PatternKind::Binder: {
                auto& binder = static_cast<BinderPattern&>(pattern);
                std::string name(binder.name.text);
                const Type* written = binder.type ? binder.type.get() : shared;
                SemaType* declared = binderType(binder);
                if (declared && !isPoisoned(declared) && !isCompatible(declared, type)) mismatch(declared, type, binder.type->span);
                auto levels = mutabilityOf(written, type);
                // beside names that view their parts, the whole stays where it is, so a name that doesn't view copies its part, which it can only do when the part owns nothing
                bool isPartView = isView && (isElement || modeOf(written) == TokenKind::KwPeek || modeOf(shared) == TokenKind::KwPeek);
                if (isView && !isPartView && owns(type)) {
                    unsupported(codes::moveOutOfElement, "moving a part out of what other names view", binder.span);
                }
                isView = isPartView;
                Symbol* symbol = makeSymbol(binder.name.text, SymbolKind::Binding, type, levels, binder.span, !isView);
                destructured.insert(symbol);
                if (binder.type) patternTypes[symbol] = binder.type.get();
                if (isView) {
                    symbol->isView = true;
                    facts.views[symbol] = *viewed;
                    if (isElement) elementBinders.insert(symbol);
                    for (size_t i = 0; i < levels.size(); i++) {
                        if (!levels[i] || (i < place.size() && place[i])) continue;
                        engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", binder.span);
                        break;
                    }
                    // a view that can replace an owning part could free what's there, so that can't live on the stack
                    if (levels[0] && owns(type)) {
                        for (auto& path : *viewed) escaped.insert(path.root);
                    }
                }
                binder.decl = symbol;
                scope->insert(symbol);
                if (!binder.type && !isPoisoned(type)) inferred.push_back(symbol);
                return;
            }
            case PatternKind::Pack: {
                auto& pack = static_cast<PackPattern&>(pattern);
                TupleSemaType* tuple = asTuple(type);
                ArraySemaType* array = asArray(type);
                // a record is taken apart by its fields' names, in any order
                if (isNamedPattern(pack)) {
                    if (!tuple || !tuple->isRecord()) {
                        engine.printError(codes::destructureShape, "cherimoya expected a record to take apart by its fields, got '" + type->toString() + "' instead", pattern.span);
                        return;
                    }
                    auto parts = recordParts(pack, tuple, type);
                    if (!parts) return;
                    for (size_t i = 0; i < pack.elems.size(); i++) {
                        size_t at = (*parts)[i];
                        std::optional<std::vector<Path>> paths = viewed;
                        if (paths) {
                            for (auto& path : *paths) path.steps.push_back(PathStep{false, at});
                        }
                        bindParts(*pack.elems[i].pattern, tuple->elements[at], paths, tuplePart(place, tuple->elements[at]), isElement, shared);
                    }
                    return;
                }
                uint64_t count = tuple ? tuple->elements.size() : array ? array->size : 0;
                if ((!tuple && !array) || pack.elems.size() != count) {
                    std::string what = tuple || array ? std::to_string(count) + " names to take apart '" + type->toString() + "'" : "a tuple or a fixed array to take apart";
                    engine.printError(codes::destructureShape, "cherimoya expected " + what + ", got " + (tuple || array ? std::to_string(pack.elems.size()) : "'" + type->toString() + "'") + " instead", pattern.span);
                    return;
                }
                for (size_t i = 0; i < pack.elems.size(); i++) {
                    // a tuple's parts are as writable as it is, and an array's as its elements
                    std::vector<bool> part = tuple ? tuplePart(place, tuple->elements[i]) : place;
                    if (array && !part.empty()) part.erase(part.begin());
                    std::optional<std::vector<Path>> paths = viewed;
                    if (paths) {
                        for (auto& path : *paths) path.steps.push_back(PathStep{false, i});
                    }
                    bindParts(*pack.elems[i].pattern, tuple ? tuple->elements[i] : array->element, paths, part, isElement, shared);
                }
                return;
            }
            default:
                // a let takes a value apart where it can fail with a match it binds the parts from, which yields them, or leaves
                if (!isElement) {
                    engine.printError(codes::bindingPattern, "cherimoya requires a binding's pattern to match every value, please match the value instead, like 'let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| f } };', since a binding's pattern is names, '_', and packs of them", pattern.span);
                    return;
                }
                engine.printError(codes::bindingPattern, "cherimoya requires a binding's pattern to match every value, please match it with 'match' instead, since a binding's pattern is names, '_', and packs of them", pattern.span);
                return;
        }
    }

    // finds what an assignment writes whose type has a predicate, innermost first, which has to hold again once the write is done: what the place is inside of, p in p.x <- 1, and the place itself when an operator works out its new value, p +<- 1 for a refinement
    void invariantsWritten(AssignStmt& assign) {
        std::vector<std::pair<const Expr*, NamedSemaType*>> written;
        const Expr* place = assign.place.get();
        while (place->kind == ExprKind::Ann) place = static_cast<const AnnExpr*>(place)->expr.get();
        NamedSemaType* own = asNamed(place->type);
        if (assign.op && own && own->predicate) written.push_back({place, own});
        for (auto& object : invariantObjects(*place)) written.push_back(object);
        if (!written.empty()) invariantWrites[&assign] = written;
    }

public:
    // what a place is inside of whose type has a predicate, innermost first, p in p.x for a product with an invariant, which writing to the place can break
    std::vector<std::pair<const Expr*, NamedSemaType*>> invariantObjects(const Expr& place) const {
        std::vector<std::pair<const Expr*, NamedSemaType*>> objects;
        const Expr* e = &place;
        while (e->kind == ExprKind::Ann) e = static_cast<const AnnExpr*>(e)->expr.get();
        while (e->kind == ExprKind::Index) {
            const Expr* object = static_cast<const IndexExpr*>(e)->object.get();
            while (object->kind == ExprKind::Ann) object = static_cast<const AnnExpr*>(object)->expr.get();
            NamedSemaType* named = asNamed(object->type);
            if (named && named->predicate) objects.push_back({object, named});
            e = object;
        }
        return objects;
    }

private:

    // whether a pack pattern takes a record apart by its fields' names, [x -> 0, ...], where one that names some elements and not others is reported, and taken as named
    bool isNamedPattern(PackPattern& pack) {
        size_t named = std::count_if(pack.elems.begin(), pack.elems.end(), [](const PackPatternElem& e) { return e.name.has_value(); });
        if (named == 0) return pack.hasRest;
        if (named < pack.elems.size()) {
            for (auto& e : pack.elems) {
                if (e.name) continue;
                engine.printError(codes::packNamesMixed, "cherimoya requires a pack's values to be all named or all unnamed, please name this one, like 'name -> " + textOf(e.pattern->span) + "'", e.pattern->span);
                break;
            }
        }
        return true;
    }

    // the field each element of a record pattern takes apart, which every field has to be named in unless it ends with ..., or nothing once one is reported
    std::optional<std::vector<size_t>> recordParts(PackPattern& pack, TupleSemaType* record, SemaType* subject) {
        std::vector<size_t> parts;
        std::vector<bool> isNamed(record->elements.size(), false);
        bool isWrong = false;
        for (auto& e : pack.elems) {
            if (!e.name) { isWrong = true; continue; }
            std::string name(e.name->text);
            auto at = record->field(name);
            if (!at) {
                std::string fields;
                for (size_t j = 0; j < record->names.size(); j++) fields += (j ? ", '" : "'") + record->names[j] + "'";
                engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + subject->toString() + "', which has " + fields + ", got '" + name + "' instead", tokSpan(*e.name));
                isWrong = true;
                continue;
            }
            if (isNamed[*at]) {
                engine.printError(codes::fieldsDistinct, "cherimoya requires a record pattern to name each field once, please remove this '" + name + "'", tokSpan(*e.name));
                isWrong = true;
                continue;
            }
            isNamed[*at] = true;
            parts.push_back(*at);
        }
        if (isWrong) return std::nullopt;
        if (!pack.hasRest) {
            std::vector<std::string> missing;
            for (size_t i = 0; i < isNamed.size(); i++) if (!isNamed[i]) missing.push_back(record->names[i]);
            if (!missing.empty()) {
                std::string listed, written;
                for (size_t i = 0; i < missing.size(); i++) {
                    listed += (i ? ", '" : "'") + missing[i] + "'";
                    written += ", " + missing[i] + " -> _";
                }
                SourceLoc close = pack.span.end - 1;
                engine.printError(codes::fieldsUnmatched, "cherimoya requires a record pattern to name every field of '" + subject->toString() + "', please name " + listed + " or end it with '...'", pack.span, {},
                    {{"Name " + listed, {insertion(close, written)}}, {"End it with '...'", {insertion(close, ", ...")}}});
                return std::nullopt;
            }
        }
        recordPatterns[&pack] = parts;
        return parts;
    }

    // the paths a place is, which is what a view of it views: a binding, or what a view views, and every index and pointer after it, or the inputs a call that yields a view could view, or nothing for a value that isn't a place, or a call whose view would be of one
    std::optional<std::vector<Path>> pathsOf(const Expr& e) {
        switch (e.kind) {
            case ExprKind::Ann:
                return pathsOf(*static_cast<const AnnExpr&>(e).expr);
            case ExprKind::Identifier: {
                const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
                if (symbol == nullptr || symbol->kind == SymbolKind::Function) return std::nullopt;
                if (symbol->isView) return facts.views.at(symbol);
                return std::vector<Path>{Path{symbol, {}}};
            }
            case ExprKind::Index: {
                auto& index = static_cast<const IndexExpr&>(e);
                auto base = pathsOf(*index.object);
                if (!base) return std::nullopt;
                PathStep step{index.args.empty() && !index.field, index.field ? std::optional<uint64_t>(tupleIndices[&index]) : index.args.empty() ? std::nullopt : fold(*index.args[0])};
                for (auto& path : *base) path.steps.push_back(step);
                return base;
            }
            case ExprKind::Call:
            case ExprKind::Pipe: {
                auto viewed = viewCalls.find(&e);
                if (viewed == viewCalls.end()) return std::nullopt;
                return viewed->second;
            }
            default:
                return std::nullopt;
        }
    }

    // the places a value holding addresses names, which stay where they are while it's used, or nothing when they can't be traced
    std::optional<std::vector<Path>> addressesOf(const Expr& e) {
        switch (e.kind) {
            case ExprKind::Ann:
                return addressesOf(*static_cast<const AnnExpr&>(e).expr);
            // a handle's address names a place inside it, which replacing the handle frees
            case ExprKind::Addr: {
                auto& operand = *static_cast<const AddrExpr&>(e).operand;
                auto paths = pathsOf(operand);
                if (!paths) return std::nullopt;
                std::vector<PathStep> inside;
                SemaType* type = operand.type;
                for (HandleSemaType* pointer = asPointer(type); pointer; pointer = asPointer(type)) {
                    inside.push_back(PathStep{true, std::nullopt});
                    type = pointer->element;
                }
                if (asHeapArray(type)) inside.push_back(PathStep{false, std::nullopt});
                for (auto& path : *paths) path.steps.insert(path.steps.end(), inside.begin(), inside.end());
                return paths;
            }
            // a binding or an input of addresses names what it was given
            case ExprKind::Identifier: {
                const Symbol* symbol = static_cast<const IdentifierExpr&>(e).decl;
                auto named = symbol ? facts.views.find(symbol) : facts.views.end();
                if (named == facts.views.end()) return std::nullopt;
                if (!symbol->isView || symbol->kind == SymbolKind::Param) return named->second;
                // a view of bindings of addresses names what they name
                std::vector<Path> through;
                for (auto& path : named->second) {
                    auto held = facts.views.find(path.root);
                    if (held == facts.views.end()) return std::nullopt;
                    through.insert(through.end(), held->second.begin(), held->second.end());
                }
                return through;
            }
            // an element of an array of addresses could be any of them, and a pointer's holds what it was made with
            case ExprKind::Index:
                return addressesOf(*static_cast<const IndexExpr&>(e).object);
            // a construction names what its pack does
            case ExprKind::Construct:
                return addressesOf(*static_cast<const ConstructExpr&>(e).pack);
            // a pack of addresses names what each of its elements does
            case ExprKind::Pack: {
                std::vector<Path> named;
                for (auto& element : static_cast<const PackExpr&>(e).elems) {
                    auto paths = addressesOf(*element.value);
                    if (!paths) return std::nullopt;
                    named.insert(named.end(), paths->begin(), paths->end());
                }
                return named;
            }
            // a handle made from addresses names what they do
            case ExprKind::Call:
            case ExprKind::Pipe: {
                if (auto made = madeFrom(e)) return made;
                // and a call yielding addresses names what its arguments do
                auto named = addressCalls.find(&e);
                if (named == addressCalls.end()) return std::nullopt;
                return named->second;
            }
            default:
                return std::nullopt;
        }
    }

    // the places a handle made by calling its type names, through what it's made from that holds addresses, or nothing for any other call
    std::optional<std::vector<Path>> madeFrom(const Expr& e) {
        std::vector<const Expr*> sources;
        if (e.kind == ExprKind::Call) {
            auto& call = static_cast<const CallExpr&>(e);
            if (call.callee->kind != ExprKind::TypeExpr) return std::nullopt;
            for (auto& arg : call.args) sources.push_back(arg.value.get());
        } else {
            auto& pipe = static_cast<const PipeExpr&>(e);
            if (pipe.rhs->kind != ExprKind::TypeExpr) return std::nullopt;
            sources.push_back(pipe.lhs.get());
        }
        // a length isn't a place, so only what holds addresses is traced
        std::vector<Path> named;
        for (const Expr* source : sources) {
            if (!holdsAddress(source->type)) continue;
            auto paths = addressesOf(*source);
            if (!paths) return std::nullopt;
            named.insert(named.end(), paths->begin(), paths->end());
        }
        return named;
    }

    // what of a place can be written, itself first and then each level in, the way a binding's mutability says, or everything for a value that isn't a place, which is a copy nothing else sees
    // how writable a tuple's part is: a tuple has one level of its own, so its parts are as writable as it is all the way in
    std::vector<bool> tuplePart(const std::vector<bool>& levels, SemaType* part) {
        return std::vector<bool>(mutabilityOf(nullptr, part).size(), !levels.empty() && levels[0]);
    }

    std::vector<bool> placeLevels(const Expr& e) {
        if (e.kind == ExprKind::Ann) return placeLevels(*static_cast<const AnnExpr&>(e).expr);
        if (e.kind == ExprKind::Identifier && static_cast<const IdentifierExpr&>(e).decl) return static_cast<const IdentifierExpr&>(e).decl->mutability;
        // a slice writes the elements its array lets be written, but never replaces itself, since its array owns them
        if (isSlice(e)) {
            auto levels = placeLevels(*static_cast<const IndexExpr&>(e).object);
            if (!levels.empty()) levels[0] = false;
            return levels;
        }
        if (e.kind == ExprKind::Index) {
            auto& index = static_cast<const IndexExpr&>(e);
            auto levels = placeLevels(*index.object);
            if (index.object->type && asTuple(index.object->type)) return tuplePart(levels, e.type);
            if (!levels.empty()) levels.erase(levels.begin());
            return levels;
        }
        auto levels = viewLevels.find(&e);
        if (levels != viewLevels.end()) return levels->second;
        return std::vector<bool>(16, true);
    }

    // checks whether a value of type actual is a fixed array of the elements an array on the heap holds, which is lent as one
    bool isLendable(SemaType* heap, SemaType* actual) {
        return asHeapArray(heap) && asArray(actual) && isWidening(asHeapArray(heap)->element, asArray(actual)->element);
    }

    // checks whether two arrays compare across their lengths or their kinds of string: one on the heap and one fixed, of the same elements, or chars against bytes, which are the same bytes
    bool isComparableArrays(SemaType* lhs, SemaType* rhs) {
        return isLendable(lhs, rhs) || isLendable(rhs, lhs) || isWidening(lhs, rhs) || isWidening(rhs, lhs);
    }

    // checks whether a value of type actual can go where expected is wanted, where errors and never fit anywhere
    bool isCompatible(SemaType* expected, SemaType* actual, const Expr* flowing = nullptr) {
        if (expected == actual || expected == context.semaError || actual == context.semaError || actual == context.semaNever || isWidening(expected, actual)) return true;
        // a value flows into a Maybe of what it is as a Some, which only a value can, not a part of a pattern
        if (SumSemaType* maybe = asMaybe(expected); maybe && flowing && !asNamed(expected) && isCompatible(maybe->some, actual, flowing)) {
            maybeWraps[flowing].push_back(maybe);
            return true;
        }
        // a value flows into a refinement of its type when it holds the predicate, which is checked where it flows, so only a value can, not a part of a pattern
        NamedSemaType* refinement = asNamed(expected);
        if (flowing == nullptr || refinement == nullptr || refinement->form != NamedForm::Refinement || !isCompatible(refinement->base, actual, flowing)) return false;
        auto& checks = refinementChecks[flowing];
        if (std::find(checks.begin(), checks.end(), refinement) == checks.end()) checks.push_back(refinement);
        return true;
    }

    // checks whether a value of type actual already is one of type expected, bit for bit, which a string of chars is of a string of bytes, since ASCII is valid UTF-8, all the way through arrays and pointers of them, so nothing has to convert it
    bool isWidening(SemaType* expected, SemaType* actual) {
        if (expected == actual) return true;
        // a refinement flows into its base freely, since it's a subtype, while a newtype or a product is only ever itself
        NamedSemaType* given = asNamed(actual);
        if (given && given->form == NamedForm::Refinement && given->base && isWidening(expected, given->base)) return true;
        // Some[T] is a T known to be there, laid out as the T, so it flows both ways with T
        if (given && given->form == NamedForm::Some && isWidening(expected, given->base)) return true;
        if (NamedSemaType* some = asNamed(expected); some && some->form == NamedForm::Some && isWidening(some->base, actual)) return true;
        if (asNamed(expected) || given) return false;
        // a Maybe of what a Maybe holds is one only when what each holds is, bit for bit
        if (asMaybe(expected) && asMaybe(actual)) return asMaybe(expected)->none == asMaybe(actual)->none && isWidening(asMaybe(expected)->some, asMaybe(actual)->some) && isWidening(asMaybe(actual)->some, asMaybe(expected)->some);
        if (expected == context.intType("i8u") && actual == context.semaAscii) return true;
        if (asArray(expected) && asArray(actual)) return asArray(expected)->size == asArray(actual)->size && isWidening(asArray(expected)->element, asArray(actual)->element);
        if (asHandle(expected) && asHandle(actual)) return asHandle(expected)->handle == asHandle(actual)->handle && isWidening(asHandle(expected)->element, asHandle(actual)->element);
        // a record and a tuple of the same types convert both ways, laid out the same, but two records only when their names agree
        TupleSemaType* wanted = asTuple(expected);
        TupleSemaType* tuple = asTuple(actual);
        std::vector<SemaType*> wantedElements = wanted ? wanted->elements : asArray(expected) ? std::vector<SemaType*>(asArray(expected)->size, asArray(expected)->element) : std::vector<SemaType*>{};
        std::vector<SemaType*> givenElements = tuple ? tuple->elements : asArray(actual) ? std::vector<SemaType*>(asArray(actual)->size, asArray(actual)->element) : std::vector<SemaType*>{};
        bool isRecords = wanted && tuple && wanted->isRecord() && tuple->isRecord();
        if ((wanted || tuple) && !wantedElements.empty() && wantedElements.size() == givenElements.size() && (!isRecords || wanted->names == tuple->names)) {
            for (size_t i = 0; i < wantedElements.size(); i++) {
                if (!isWidening(wantedElements[i], givenElements[i])) return false;
            }
            return true;
        }
        return false;
    }

    // reports a value of the wrong type
    void mismatch(SemaType* expected, SemaType* actual, Span span) {
        engine.printError(codes::typeMismatch, "cherimoya expected a value of type '" + expected->toString() + "', got '" + actual->toString() + "' instead", span);
    }

    // checks a type definition once the functions around it are declared: a refinement's predicate, or a product's invariant, with its own name for the value, and a product's field defaults against their fields
    void checkTypeDecl(TypeDecl& decl) {
        NamedSemaType* named = decl.named;
        if (named == nullptr || isPoisoned(named->base)) return;
        const Type* rhs = decl.rhs.get();
        if (rhs && rhs->kind == TypeKind::Refined) {
            auto& refined = static_cast<const RefinedType&>(*rhs);
            // the predicate runs wherever a value becomes the type, so it's its own function, which can't read the locals around it
            size_t saved = owner;
            owner = ++functions;
            isCheckingDefinition = true;
            inScope(refined.span, [&] {
                if (refined.binder) {
                    named->binder = makeSymbol(refined.binder->text, SymbolKind::Binding, named->base, {false}, tokSpan(*refined.binder));
                    scope->insert(named->binder);
                }
                expectBool(*refined.predicate, "a refinement");
            });
            isCheckingDefinition = false;
            owner = saved;
            named->predicate = refined.predicate.get();
            rhs = refined.inner.get();
        }
        if (named->form != NamedForm::Product || rhs == nullptr || rhs->kind != TypeKind::Record) return;
        auto& fields = static_cast<const RecordType&>(*rhs).fields;
        TupleSemaType* record = asTuple(named->base);
        size_t saved = owner;
        owner = ++functions;
        isCheckingDefinition = true;
        for (size_t i = 0; i < fields.size(); i++) {
            if (fields[i].fallback) checkDefault(*fields[i].fallback, record->elements[i]);
        }
        isCheckingDefinition = false;
        owner = saved;
    }

    // finds the type definition a statement is, or null if it isn't one
    TypeDecl* typeDeclOf(Stmt* stmt) {
        if (stmt == nullptr || stmt->kind != StmtKind::Decl) return nullptr;
        auto& decl = *static_cast<DeclStmt&>(*stmt).decl;
        return decl.kind == DeclKind::Type ? &static_cast<TypeDecl&>(decl) : nullptr;
    }

    // defines the types a list of statements defines: every name first, so definitions can name each other in any order, then what each is made of, where a type that holds itself other than through a handle would be infinitely large, which a cycle of newtypes is too
    void hoistTypes(std::vector<std::unique_ptr<Stmt>>& stmts) {
        std::vector<NamedSemaType*> defined;
        for (auto& s : stmts) {
            TypeDecl* decl = typeDeclOf(s.get());
            if (decl == nullptr) continue;
            // protocols come with generics
            if (decl->form == TypeForm::Protocol) {
                unsupported(codes::typeDefinitions, "protocols", decl->span);
                continue;
            }
            // a refinement's condition over a generic's parameters waits for bounds, which say what they can do
            if (!decl->generics.empty() && decl->form == TypeForm::Refinement) {
                unsupported(codes::genericTypes, "a refinement with a generic's parameters", decl->span);
                continue;
            }
            bool isSum = decl->form == TypeForm::Sum || decl->form == TypeForm::Enum;
            NamedForm form = isSum ? NamedForm::Sum : decl->form == TypeForm::Refinement ? NamedForm::Refinement : decl->form == TypeForm::Product ? NamedForm::Product : NamedForm::Newtype;
            NamedSemaType* named = context.namedType(std::string(decl->name.text), form, decl);
            named->symbol = makeSymbol(decl->name.text, SymbolKind::Type, named, {false}, tokSpan(decl->name));
            scope->insertType(named->symbol);
            decl->named = named;
            defined.push_back(named);
            // a generic type's arguments are its own parameters, a type for each type parameter and what stands for each comptime integer
            if (!decl->generics.empty()) {
                typeParams[named] = declareParams(decl->generics);
                for (Symbol* param : typeParams[named]) {
                    named->args.push_back(param->kind == SymbolKind::Type ? TypeArg{param->type, 0, nullptr} : TypeArg{nullptr, 0, sizeParams[param]});
                }
            }
            if (isSum) declareVariants(*decl, named);
        }
        // what each is made of, where a refinement's predicate, or a product's invariant, is checked with the definition's statement, once the functions it can call are declared
        std::unordered_map<NamedSemaType*, SemaType*> bases;
        for (NamedSemaType* named : defined) {
            auto resolve = [&] {
                if (named->form == NamedForm::Sum) {
                    bases[named] = resolveSum(*named->decl, named);
                    return;
                }
                const Type* rhs = named->decl->rhs.get();
                if (rhs && rhs->kind == TypeKind::Refined) rhs = static_cast<const RefinedType&>(*rhs).inner.get();
                isDefiningProduct = named->form == NamedForm::Product;
                SemaType* base = rhs ? resolveType(*rhs) : nullptr;
                isDefiningProduct = false;
                bases[named] = base ? base : context.semaError;
            };
            // a generic type's definition names its parameters
            if (!named->isGeneric()) {
                resolve();
                continue;
            }
            definingType = named;
            withTypeParams(named, resolve);
            definingType = nullptr;
        }
        for (NamedSemaType* named : defined) {
            std::unordered_set<SemaType*> seen;
            if (holdsItself(bases[named], named, bases, seen)) {
                std::string name = named->toString();
                engine.printError(codes::typeHoldsItself, "cherimoya requires a type to hold itself only through a handle, please hold it as 'ptr[" + name + "]' or 'arr[" + name + "]', since '" + name + "' would never end", tokSpan(named->decl->name));
                bases[named] = context.semaError;
            }
        }
        for (NamedSemaType* named : defined) named->base = bases[named];
        // copies asked for before their generic's definition was resolved are made of it now, which can ask for more, whose generics are resolved
        while (!pendingTypes.empty()) {
            NamedSemaType* copy = pendingTypes.back();
            pendingTypes.pop_back();
            if (copy->origin->base) resolveCopy(copy);
            else copy->base = context.semaError;
        }
    }

    // checks whether a type holds a named type in itself, directly or through other definitions in the same list, but not through a handle, whose memory is somewhere else
    bool holdsItself(SemaType* type, NamedSemaType* target, std::unordered_map<NamedSemaType*, SemaType*>& bases, std::unordered_set<SemaType*>& seen) {
        if (type == nullptr || !seen.insert(type).second) return type == target;
        if (type == target) return true;
        switch (type->kind) {
            // a copy of a generic type holds what its generic does
            case SemaTypeKind::Named: {
                NamedSemaType* named = static_cast<NamedSemaType*>(type);
                if (named->origin) named = named->origin;
                if (named == target) return true;
                auto found = bases.find(named);
                SemaType* base = found != bases.end() ? found->second : named->base;
                return holdsItself(base, target, bases, seen);
            }
            case SemaTypeKind::Array:
                return holdsItself(static_cast<ArraySemaType*>(type)->element, target, bases, seen);
            case SemaTypeKind::Tuple:
                for (SemaType* element : static_cast<TupleSemaType*>(type)->elements) {
                    if (holdsItself(element, target, bases, seen)) return true;
                }
                return false;
            case SemaTypeKind::Sum:
                for (auto& variant : static_cast<SumSemaType*>(type)->variants) {
                    for (SemaType* element : variant.elements) {
                        if (holdsItself(element, target, bases, seen)) return true;
                    }
                }
                return false;
            default:
                return false;
        }
    }

    // declares a sum's variants as names in the scope it's defined in, each a value of the sum, where one sum can't name two variants the same, though two sums can share one
    void declareVariants(TypeDecl& decl, NamedSemaType* named) {
        std::unordered_set<std::string_view> seen;
        for (auto& variant : decl.variants) {
            if (variant.name.kind == TokenKind::Error) continue;
            if (!seen.insert(variant.name.text).second) {
                std::string name(variant.name.text);
                engine.printError(codes::namesDistinct, "cherimoya requires a sum's variants to have distinct names, please rename this '" + name + "'", tokSpan(variant.name));
                continue;
            }
            Symbol* symbol = makeSymbol(variant.name.text, SymbolKind::Variant, named, {false}, tokSpan(variant.name));
            scope->insertVariant(symbol);
        }
    }

    // what a sum is made of: each variant's payload, positional, Circle[f64], or named, Rect[w :: f64, h :: f64], which is all one or the other
    SemaType* resolveSum(const TypeDecl& decl, NamedSemaType* named) {
        std::vector<SumVariant> variants;
        std::unordered_set<std::string_view> seen;
        bool isWrong = false;
        for (auto& variant : decl.variants) {
            if (variant.name.kind == TokenKind::Error || !seen.insert(variant.name.text).second) {
                isWrong = true;
                continue;
            }
            SumVariant made{std::string(variant.name.text), {}, {}};
            size_t namedCount = std::count_if(variant.names.begin(), variant.names.end(), [](const std::optional<Token>& n) { return n.has_value(); });
            if (namedCount > 0 && namedCount < variant.names.size()) {
                for (size_t i = 0; i < variant.names.size(); i++) {
                    if (variant.names[i]) continue;
                    engine.printError(codes::packNamesMixed, "cherimoya requires a payload's values to be all named or all unnamed, please name this one, like 'name :: " + textOf(variant.payload[i]->span) + "'", variant.payload[i]->span);
                    break;
                }
                isWrong = true;
            }
            std::unordered_set<std::string_view> fields;
            for (size_t i = 0; i < variant.payload.size(); i++) {
                SemaType* element = resolveType(*variant.payload[i]);
                made.elements.push_back(element ? element : context.semaError);
                if (namedCount != variant.names.size() || !variant.names[i]) continue;
                if (!fields.insert(variant.names[i]->text).second) {
                    engine.printError(codes::fieldsDistinct, "cherimoya requires a payload's values to have distinct names, please rename this '" + std::string(variant.names[i]->text) + "'", tokSpan(*variant.names[i]));
                    isWrong = true;
                }
                made.names.push_back(std::string(variant.names[i]->text));
            }
            if (namedCount != variant.names.size()) made.names.clear();
            variants.push_back(std::move(made));
        }
        if (isWrong) return context.semaError;
        SumSemaType* sum = context.sumType(std::move(variants));
        // each variant's symbol, which its name is declared as in this scope
        for (auto& variant : sum->variants) {
            for (Symbol* symbol : scope->lookupVariants(variant.name)) {
                if (symbol->type == named) variant.symbol = symbol;
            }
        }
        return sum;
    }

    // finds the function a statement declares, looking through any attributes on it, or null if it isn't one
    FnDecl* fnOf(Stmt* stmt) {
        while (stmt != nullptr && stmt->kind == StmtKind::Attr) stmt = static_cast<AttrStmt&>(*stmt).target.get();
        if (stmt == nullptr || stmt->kind != StmtKind::Decl) return nullptr;
        auto& decl = *static_cast<DeclStmt&>(*stmt).decl;
        return decl.kind == DeclKind::Fn ? &static_cast<FnDecl&>(decl) : nullptr;
    }

    // checks a list of statements in three passes: function signatures, then everything else in order, then function bodies, so a body sees every name declared around it no matter where it is, then returns whether control can reach the end of the list, warning once about statements after one that always yields
    bool checkStmts(std::vector<std::unique_ptr<Stmt>>& stmts) {
        hoist(stmts);
        bool completes = true;
        bool warned = false;
        for (size_t i = 0; i < stmts.size(); i++) {
            auto& s = stmts[i];
            if (fnOf(s.get()) != nullptr) continue;
            if (!completes && !warned) {
                // the fix removes every statement from here on but the functions, which are hoisted, so something before the yield can still call them
                Fix fix{"Remove the statements that never run", {}};
                for (size_t j = i; j < stmts.size(); j++) {
                    if (fnOf(stmts[j].get()) == nullptr) fix.edits.push_back(removal(engine.getManager().text(), stmts[j]->span));
                }
                engine.printWarning(codes::unreachableStatement, "cherimoya never runs this statement, since every path before it yields", s->span, {}, {fix});
                warned = true;
            }
            // whatever owning value the statement made and didn't move is its temporary, freed once the statement is done with it
            size_t mark = fresh.size();
            if (checkStmt(*s)) completes = false;
            for (size_t j = mark; j < fresh.size(); j++) temporaries.insert(fresh[j]);
            fresh.resize(std::min(mark, fresh.size()));
        }
        for (auto& s : stmts) {
            if (auto fn = fnOf(s.get())) checkFn(*fn);
        }
        checkCopies(&stmts);
        return completes;
    }

    // checks statements as a scope a yield can target, in a new lexical scope, and gives the type of what reaches its end, where what names the scope for diagnostics
    SemaType* checkScope(std::vector<std::unique_ptr<Stmt>>& stmts, TargetKind kind, const std::optional<Token>& name, Span span, std::string_view what, SemaType* expected = nullptr) {
        targets.push_back(Target{kind, labelOf(name), expected, nullptr, {}, false, span, {}, nullptr});
        if (name) labels.push_back({span, name->text});
        bool completes = true;
        inScope(span, [&] { completes = checkStmts(stmts); });
        auto target = targets.back();
        targets.pop_back();
        return finish(target, completes, what);
    }

    // checks a block, which is a match arm's body when kind is Arm
    SemaType* checkBlock(BlockExpr& block, TargetKind kind = TargetKind::Block, SemaType* expected = nullptr) {
        block.type = checkScope(block.stmts, kind, block.name, block.span, "this block", expected);
        return block.type;
    }

    // works out a scope's type once it's checked: what was yielded to it, joined with void if control can fall off its end, or never if nothing reaches past it at all
    SemaType* finish(const Target& target, bool completes, std::string_view what) {
        if (target.yielded == nullptr) return completes ? context.semaVoid : context.semaNever;
        if (!completes || target.yielded == context.semaVoid || isPoisoned(target.yielded)) return target.yielded;
        engine.printError(codes::everyPathYields, "cherimoya requires every path through " + std::string(what) + " to yield '" + target.yielded->toString() + "', please end it with a yield",
            Span{target.span.end - 1, target.span.end}, {{"this yield gives it '" + target.yielded->toString() + "'", target.first}});
        return context.semaError;
    }

    // finds the target a yield goes to, searching outward from the innermost and never past the nearest function
    Target* resolveTarget(const YieldStmt& y) {
        for (size_t i = targets.size(); i-- > 0;) {
            auto& target = targets[i];
            // -| () goes back to the innermost loop's header, and -| outer () to the header of the loop named outer
            if (y.isHeader) {
                if (target.kind == TargetKind::Loop && (!y.target || target.label == y.target->text)) return &target;
            } else {
                if (!y.target) return &target;
                auto kind = y.target->kind;
                if (kind == TokenKind::KwMatch && target.kind == TargetKind::Match) return &target;
                if (kind == TokenKind::KwRepeat && target.kind == TargetKind::Loop) return &target;
                if (kind == TokenKind::Identifier && (target.label == y.target->text || target.binder == y.target->text)) return &target;
            }
            if (target.kind == TargetKind::Function) break;
        }
        return nullptr;
    }

    // checks whether a yield goes on to its loop's next pass, as -| () and a yield to a for-each's binder do, instead of leaving it
    bool isSkip(const YieldStmt& y, const Target& target) {
        if (target.kind != TargetKind::Loop) return false;
        return y.isHeader || (y.target && y.target->kind == TokenKind::Identifier && target.label != y.target->text);
    }

    // checks a yield against its target, and records its type for the target's own type
    void checkYield(YieldStmt& y) {
        // the target is found first, so the value can take the type it wants: a function's output, or whatever an earlier yield gave a scope
        auto target = resolveTarget(y);
        bool skips = target && isSkip(y, *target);
        SemaType* wanted = nullptr;
        if (target && !skips) wanted = target->kind == TargetKind::Function ? unview(target->expected) : target->expected ? target->expected : target->yielded;
        bool isView = target && target->kind == TargetKind::Function && asView(target->expected);
        auto value = y.value ? checkExpr(*y.value, wanted) : context.semaVoid;
        auto span = y.value ? y.value->span : y.span;
        // a function that yields a view hands back where something already is, which has to be one of its inputs that are views, since anything else is gone once it returns, and anything else is moved out
        bool isOfSlice = y.value && (isSlice(*y.value) || (y.value->kind == ExprKind::Identifier && sliceViews.count(static_cast<IdentifierExpr&>(*y.value).decl)));
        if (isView && isOfSlice && !isPoisoned(value)) {
            unsupported(codes::sliceYield, "yielding a slice out of a function", span);
        } else if (y.value && isView && !isPoisoned(value)) {
            auto viewed = pathsOf(*y.value);
            bool isInput = viewed && std::all_of(viewed->begin(), viewed->end(), [&](const Path& path) {
                return path.root->kind == SymbolKind::Param && path.root->owner == owner && (path.root->isView || (!path.root->isOwned && owns(path.root->type)));
            });
            if (!isInput) engine.printError(codes::yieldViewOfInput, "cherimoya requires '" + std::string(*target->label) + "' to yield a view of one of its inputs, please yield a view of one, or a copy", span);
        } else if (y.value && target && target->kind == TargetKind::Function && holdsAddress(target->expected) && !isPoisoned(value)) {
            // and one that yields addresses names only places its caller gave it, since the rest are gone once it returns
            auto named = addressesOf(*y.value);
            bool isInput = named && std::all_of(named->begin(), named->end(), [&](const Path& path) {
                return path.root->kind == SymbolKind::Param && path.root->owner == owner && (path.root->isView || holdsAddress(path.root->type) || (!path.root->isOwned && owns(path.root->type)));
            });
            if (!isInput) engine.printError(codes::yieldAddressOfInput, "cherimoya requires '" + std::string(*target->label) + "' to yield an address of one of its inputs, please yield the address of one", span);
            // a handle holding them still moves out, like any it yields
            consume(*y.value);
        } else if (y.value) {
            consume(*y.value);
        }
        // the value can hold scopes that push targets of their own, which can move the stack, so the target is found again instead of kept
        target = resolveTarget(y);
        if (target == nullptr) {
            if (y.isHeader) {
                std::string named = y.target ? " named '" + std::string(y.target->text) + "'" : "";
                std::string written = y.target ? std::string(y.target->text) + " ()" : "()";
                engine.printError(codes::yieldTarget, "cherimoya expected a loop" + named + " around '-| " + written + "', got none instead", y.span);
            } else if (!y.target) {
                engine.printError(codes::yieldOutside, "cherimoya requires a yield to be inside a function or scope, please move it into one", y.span);
            } else {
                std::string name(y.target->text);
                engine.printError(codes::yieldTarget, "cherimoya expected a function or scope named '" + name + "' around this yield, got none instead", tokSpan(*y.target));
            }
            return;
        }
        // going on to a loop's next pass carries nothing, since a loop's passes have no value
        if (skips) {
            y.skipped = target->loop;
            std::string to = y.isHeader ? (y.target ? std::string(y.target->text) + " ()" : "()") : std::string(y.target->text);
            if (y.value) engine.printError(codes::skipValue, "cherimoya requires a yield to '" + to + "' to have no value, please remove it, since it only goes on to the loop's next pass", y.value->span);
            return;
        }
        if (isPoisoned(value)) return;
        // a function's yields have to match its output
        if (target->kind == TargetKind::Function) {
            SemaType* expected = unview(target->expected);
            if (!isCompatible(expected, value, y.value.get())) {
                engine.printError(codes::yieldType, "cherimoya expected a yield of type '" + expected->toString() + "' to '" + std::string(*target->label) + "', got '" + value->toString() + "' instead",
                    span, {{"'" + std::string(*target->label) + "' is declared to yield '" + expected->toString() + "' here", target->span}});
            }
            return;
        }
        // a value out of a loop with a header leaves it as a Some, once the loop knows what it gives
        if (target->kind == TargetKind::Loop && !target->isInfinite && y.value && value != context.semaVoid) target->values.push_back(y.value.get());
        // a scope wanted as a type its yields convert into gives that type, so i64 and None can both leave one wanted as a Maybe[i64]
        if (target->expected && value != context.semaNever && isCompatible(target->expected, value, y.value.get())) value = target->expected;
        contribute(*target, value, span);
    }

    // gives a target one more way to finish: the first one sets its type, and every later one has to agree
    void contribute(Target& target, SemaType* value, Span span) {
        if (value == context.semaNever) return;
        if (target.yielded == nullptr || isPoisoned(target.yielded)) {
            target.yielded = value;
            target.first = span;
        } else if (target.yielded != value && !isPoisoned(value)) {
            engine.printError(codes::yieldsAgree, "cherimoya requires every yield to one scope to have the same type, please make this one '" + target.yielded->toString() + "'",
                span, {{"this yield gives it '" + target.yielded->toString() + "'", target.first}});
        }
    }

    // where an arm's pattern is in the subject, when the subject is a place: the paths a view of it views, and how writable it is, level by level
    struct PartPlace {
        std::optional<std::vector<Path>> paths;
        std::vector<bool> levels;
    };

    // the place of a pack pattern's part, one step further in, where an array's elements are a level less writable than the array, and a tuple's parts are as writable as it is
    PartPlace partOf(const PartPlace& at, size_t index, SemaType* whole, SemaType* type) {
        PartPlace part = at;
        if (part.paths) {
            for (auto& path : *part.paths) path.steps.push_back(PathStep{false, index});
        }
        if (asTuple(whole)) {
            part.levels = tuplePart(at.levels, type);
        } else if (!part.levels.empty()) {
            part.levels.erase(part.levels.begin());
        }
        return part;
    }

    // checks one arm's pattern against the subject's type, declaring what it binds: a name borrows what it matches, or views it with peek, or copies it with mut, a pack matches a tuple's or an array's elements, a range the values it has, and a set-builder the values its predicates hold for
    void checkPattern(Pattern& p, SemaType* subject, const PartPlace& at) {
        // a literal or a range on a Maybe matches the Some of a value, through every Maybe around it
        if (p.kind == PatternKind::Literal || p.kind == PatternKind::Range) {
            size_t layers = 0;
            while (asMaybe(subject) && !asNamed(subject)) {
                subject = asMaybe(subject)->some;
                layers++;
            }
            if (layers) somePatterns[&p] = layers;
        }
        bool isPoisonedSubject = isPoisoned(subject);
        switch (p.kind) {
            case PatternKind::Wildcard:
            case PatternKind::Error:
                return;
            case PatternKind::Binder:
                if (isVariantPattern(static_cast<BinderPattern&>(p), subject)) return;
                bindArm(static_cast<BinderPattern&>(p), subject, at);
                return;
            case PatternKind::Literal: {
                auto type = checkExpr(*static_cast<LiteralPattern&>(p).literal, subject);
                // a string matches an array of bytes of any length, which it does by length and then its bytes, where a fixed subject of another length never does
                if (asArray(type) && asArray(subject) && asArray(type)->element == asArray(subject)->element && type != subject) {
                    engine.printWarning(codes::patternNeverMatches, "cherimoya never matches this arm, since the subject holds " + std::to_string(asArray(subject)->size) + " elements and this pattern " + std::to_string(asArray(type)->size), p.span);
                    return;
                }
                if (isComparableArrays(subject, type)) return;
                if (!isPoisonedSubject && !isPoisoned(type) && type != subject) {
                    engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + type->toString() + "' instead", p.span);
                }
                return;
            }
            case PatternKind::Guard:
                expectBool(*static_cast<GuardPattern&>(p).cond, "a guard");
                return;
            case PatternKind::Variant:
                checkVariantPattern(static_cast<VariantPattern&>(p), subject, at);
                return;
            // a pack matches a tuple's elements or a fixed array's, or an array on the heap with as many as it has
            case PatternKind::Pack: {
                auto& pack = static_cast<PackPattern&>(p);
                TupleSemaType* tuple = asTuple(subject);
                ArraySemaType* array = asArray(subject);
                HandleSemaType* heap = asHeapArray(subject);
                if (isPoisonedSubject) {
                    for (auto& elem : pack.elems) checkPattern(*elem.pattern, context.semaError, PartPlace{});
                    return;
                }
                // a record pattern matches the fields it names, in any order
                if (isNamedPattern(pack)) {
                    std::optional<std::vector<size_t>> parts;
                    if (!tuple || !tuple->isRecord()) {
                        engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a record pattern instead", p.span);
                    } else {
                        parts = recordParts(pack, tuple, subject);
                    }
                    for (size_t i = 0; i < pack.elems.size(); i++) {
                        if (!parts) {
                            checkPattern(*pack.elems[i].pattern, context.semaError, PartPlace{});
                            continue;
                        }
                        size_t field = (*parts)[i];
                        checkPattern(*pack.elems[i].pattern, tuple->elements[field], partOf(at, field, subject, tuple->elements[field]));
                    }
                    return;
                }
                size_t count = tuple ? tuple->elements.size() : array ? array->size : pack.elems.size();
                if ((!tuple && !array && !heap) || pack.elems.size() != count) {
                    engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a pack of " + std::to_string(pack.elems.size()) + " instead", p.span);
                    for (auto& elem : pack.elems) checkPattern(*elem.pattern, context.semaError, PartPlace{});
                    return;
                }
                for (size_t i = 0; i < pack.elems.size(); i++) {
                    SemaType* part = tuple ? tuple->elements[i] : array ? array->element : heap->element;
                    checkPattern(*pack.elems[i].pattern, part, partOf(at, i, subject, part));
                }
                return;
            }
            // a range matches the values it has, so it's a range of the subject's type
            case PatternKind::Range: {
                auto& range = *static_cast<RangePattern&>(p).range;
                bool isRangeable = !isPoisonedSubject && isRangeElement(subject);
                if (!isRangeable) {
                    checkExpr(range, context.semaError);
                    if (!isPoisonedSubject) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got a range instead", p.span);
                    return;
                }
                SemaType* wanted = context.rangeType(subject);
                SemaType* type = checkExpr(range, wanted);
                if (!isPoisoned(type) && type != wanted) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + type->toString() + "' instead", p.span);
                return;
            }
            // a set-builder's name is like any name an arm binds, for its predicates to decide
            case PatternKind::SetBuilder: {
                auto& builder = static_cast<SetBuilderPattern&>(p);
                bindArm(*builder.binder, subject, at);
                for (auto& predicate : builder.predicates) expectBool(*predicate, "a set-builder's predicate");
                return;
            }
        }
    }

    // the sum a pattern's subject is, a defined sum or a Maybe, or null when it's neither
    SumSemaType* subjectSum(SemaType* subject) {
        if (subject == nullptr || isPoisoned(subject)) return nullptr;
        NamedSemaType* named = asNamed(subject);
        if (named && named->form != NamedForm::Sum && named->form != NamedForm::Refinement) return nullptr;
        return asSum(subject);
    }

    // a variant matched with each value it holds as _, Circle[_] or Rect[_, _]
    std::string wildPayload(const std::string& written, const SumVariant& variant) {
        std::string fixed = written + "[_";
        for (size_t i = 1; i < variant.elements.size(); i++) fixed += ", _";
        return fixed + "]";
    }

    // whether a name in a pattern is a variant, which it matches instead of binding: one of the subject's sum, where one that holds something needs its payload matched, Circle[_], or a variant of another sum, which is reported, since it never matches
    bool isVariantPattern(BinderPattern& binder, SemaType* subject) {
        std::string name(binder.name.text);
        SumSemaType* sum = subjectSum(subject);
        auto at = sum ? sum->variant(name) : std::nullopt;
        if (at) {
            auto& variant = sum->variants[*at];
            if (variant.symbol) uses.push_back({binder.span, variant.symbol, false});
            patternVariants[&binder] = *at;
            if (!variant.elements.empty()) {
                std::string fixed = wildPayload(name, variant);
                engine.printError(codes::variantPayload, "cherimoya requires '" + name + "' to match what it holds, please write '" + fixed + "'", binder.span, {}, {{"Write '" + fixed + "'", {{binder.span, fixed}}}});
            }
            return true;
        }
        bool isVariant = !scope->lookupVariants(name).empty() || ((name == "Some" || name == "None") && scope->lookup(name) == nullptr);
        if (!isVariant) return false;
        if (!isPoisoned(subject)) engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got the variant '" + name + "' instead", binder.span);
        return true;
    }

    // checks a variant pattern against the subject's sum: Circle[r] takes its payload apart like a pack, by position or by name, Rect[w -> a, ...], and Dir.N says the sum it's of, which has to be the subject's
    void checkVariantPattern(VariantPattern& p, SemaType* subject, const PartPlace& at) {
        std::string name(p.name.text);
        auto skip = [&] {
            if (p.payload) checkPattern(*p.payload, context.semaError, PartPlace{});
        };
        if (isPoisoned(subject)) return skip();
        if (p.sum) {
            std::string sumName(p.sum->text);
            SemaType* defined = scope->lookupType(sumName);
            if (defined == nullptr || !asNamed(defined) || asNamed(defined)->form != NamedForm::Sum) {
                engine.printError(codes::undefinedType, "cherimoya requires a sum to be defined to match its variants, please define '" + sumName + "' with 'type " + sumName + " <- ...;'", tokSpan(*p.sum));
                return skip();
            }
            uses.push_back({tokSpan(*p.sum), asNamed(defined)->symbol, false});
            if (unrefined(defined) != unrefined(subject)) {
                engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got '" + sumName + "." + name + "' instead", p.span);
                return skip();
            }
        }
        SumSemaType* sum = subjectSum(subject);
        if (sum == nullptr) {
            engine.printError(codes::patternType, "cherimoya expected a pattern of type '" + subject->toString() + "', got the variant '" + name + "' instead", p.span);
            return skip();
        }
        auto index = sum->variant(name);
        if (!index) {
            std::string variants;
            for (size_t i = 0; i < sum->variants.size(); i++) variants += (i ? ", '" : "'") + sum->variants[i].name + "'";
            engine.printError(codes::patternType, "cherimoya expected a variant of '" + subject->toString() + "', which has " + variants + ", got '" + name + "' instead", tokSpan(p.name));
            return skip();
        }
        auto& variant = sum->variants[*index];
        if (variant.symbol) uses.push_back({tokSpan(p.name), variant.symbol, false});
        patternVariants[&p] = *index;
        std::string written = (p.sum ? std::string(p.sum->text) + "." : "") + name;
        if (!p.payload) {
            if (variant.elements.empty()) return;
            std::string fixed = wildPayload(written, variant);
            engine.printError(codes::variantPayload, "cherimoya requires '" + name + "' to match what it holds, please write '" + fixed + "'", p.span, {}, {{"Write '" + fixed + "'", {{p.span, fixed}}}});
            return;
        }
        if (variant.elements.empty()) {
            engine.printError(codes::variantEmpty, "cherimoya requires a variant that holds nothing to be matched alone, please write '" + written + "'", p.span, {}, {{"Write '" + written + "'", {{p.span, written}}}});
            return skip();
        }
        // the payload is a pack of its values, which a pack pattern takes apart, where a named payload is a record
        SemaType* payload = variant.names.empty() ? context.tupleType(variant.elements) : static_cast<SemaType*>(context.recordType(variant.elements, variant.names));
        payloadTypes[&p] = payload;
        PartPlace part = at;
        if (part.paths) {
            for (auto& path : *part.paths) path.steps.push_back(PathStep{false, *index});
        }
        part.levels = tuplePart(at.levels, payload);
        checkPattern(*p.payload, payload, part);
    }

    // declares a name an arm binds: it borrows what it matches, or views it with peek, which writes through with peek mut when the subject's place is mutable, or is a mutable copy with mut, which can only copy what owns nothing
    void bindArm(BinderPattern& binder, SemaType* subject, const PartPlace& at) {
        std::string name(binder.name.text);
        const Type* written = binder.type.get();
        SemaType* declared = binderType(binder);
        if (declared && !isPoisoned(declared) && !isPoisoned(subject) && !isCompatible(declared, subject)) mismatch(declared, subject, binder.type->span);
        auto levels = mutabilityOf(written, subject);
        bool isView = modeOf(written) == TokenKind::KwPeek;
        if (isView && !at.paths && !isPoisoned(subject)) {
            engine.printError(codes::viewOfPlace, "cherimoya requires a view to be of a place, please bind the value first and view the binding", binder.span);
            isView = false;
        }
        if (!isView && !levels.empty() && levels[0] && owns(subject) && !isPoisoned(subject)) {
            engine.printError(codes::matchCopyOwns, "cherimoya requires '" + name + "' to view what it matches to be mutable, please declare it as '" + name + " :: peek mut', since it holds memory the subject owns", binder.span);
        }
        Symbol* symbol = makeSymbol(binder.name.text, SymbolKind::Binding, subject, levels, binder.span, false);
        // a name that borrows memory the subject owns points into it as much as a view does, so the subject can't be replaced or moved while the name is used
        if (!isView && at.paths && owns(subject) && !isPoisoned(subject)) facts.views[symbol] = *at.paths;
        if (isView) {
            symbol->isView = true;
            facts.views[symbol] = *at.paths;
            for (size_t i = 0; i < levels.size(); i++) {
                if (!levels[i] || (i < at.levels.size() && at.levels[i])) continue;
                engine.printError(codes::viewWritable, "cherimoya requires what '" + name + "' views to be mutable to write it through '" + name + "', please make it mutable or view it with 'peek'", binder.span);
                break;
            }
            if (levels[0] && owns(subject)) {
                for (auto& path : *at.paths) escaped.insert(path.root);
            }
        }
        binder.decl = symbol;
        scope->insert(symbol);
        destructured.insert(symbol);
        if (written) patternTypes[symbol] = written;
        if (!written && !isPoisoned(subject)) inferred.push_back(symbol);
    }

    // checks a match: each arm is a target of its own whose value goes to the match, and the arms have to cover every value when a missing one would matter, which coverage works out arm by arm, warning about an arm no value reaches
    SemaType* checkMatch(MatchExpr& m, SemaType* expected) {
        auto subject = m.subject ? checkExpr(*m.subject) : nullptr;
        targets.push_back(Target{TargetKind::Match, labelOf(m.name), expected, nullptr, {}, false, m.span, {}, nullptr});
        if (m.name) labels.push_back({m.span, m.name->text});
        bool isPoisonedSubject = subject && isPoisoned(subject);
        // where the subject is, when it's a place, which an arm's view views
        PartPlace at;
        if (m.subject && !isPoisonedSubject) {
            at.paths = pathsOf(*m.subject);
            if (at.paths) at.levels = placeLevels(*m.subject);
        }
        // an arm whose pattern has an error matches nothing coverage can tell, so what the match misses is only reported once they're right
        bool isAnyArmWrong = false;
        Coverage coverage({context.semaBool, context.semaTool, context.semaAscii, context.semaRune, context.semaFool}, [this](const Expr& e) { return constantOf(e); }, [this](const PackPattern& pack) { return partsOf(&pack); },
            [this](const Pattern& pattern) { return patternVariant(&pattern); }, isPoisonedSubject ? nullptr : subject);
        const Pattern* completedBy = nullptr;
        bool isWarnedAll = false;
        for (size_t i = 0; i < m.arms.size(); i++) {
            auto& arm = m.arms[i];
            SemaType* type = nullptr;
            inScope(arm.span, [&] {
                size_t errors = engine.errorCount();
                checkPattern(*arm.pattern, subject ? subject : context.semaError, at);
                // the names it bound, which moving one out of makes the arm take the subject
                if (m.subject) {
                    std::vector<Symbol*> names;
                    namesOf(*arm.pattern, names);
                    for (Symbol* named : names) armBinders[named] = {&m, &arm};
                    armNames[&arm] = std::move(names);
                }
                // a pattern with an error already has its own message, which is all it needs
                bool isWrong = engine.errorCount() > errors;
                isAnyArmWrong = isAnyArmWrong || isWrong;
                // a wrong pattern, like a variant of another sum, covers nothing, so it doesn't make later arms look unreachable
                bool isUseful = isWrong || coverage.add(*arm.pattern);
                if (!isUseful && !isPoisonedSubject && !isWrong && !isWarnedAll) {
                    if (completedBy) {
                        // every arm from here on is just as unreachable, so the fix removes them all
                        std::vector<Note> notes;
                        bool isCatchAll = completedBy->kind == PatternKind::Wildcard || (completedBy->kind == PatternKind::Binder && !patternVariants.count(completedBy));
                        if (isCatchAll) notes.push_back({"this arm matches every value", completedBy->span});
                        Fix fix{"Remove the arms that never run", {}};
                        for (size_t j = i; j < m.arms.size(); j++) fix.edits.push_back(removal(engine.getManager().text(), m.arms[j].span));
                        engine.printWarning(codes::unreachableArm, "cherimoya never reaches this arm, since the arms before it match every value", arm.pattern->span, notes, {fix});
                        isWarnedAll = true;
                    } else {
                        engine.printWarning(codes::unreachableArm, "cherimoya never reaches this arm, since the arms before it match every value it does", arm.pattern->span, {},
                            {{"Remove the arm", {removal(engine.getManager().text(), arm.span)}}});
                    }
                }
                if (!completedBy && coverage.isComplete()) completedBy = arm.pattern.get();
                type = checkBlock(*arm.body, TargetKind::Arm, expected);
            });
            contribute(targets.back(), type, arm.body->span);
        }
        bool isCovered = completedBy != nullptr;
        // a match that covers every value has no way past its arms, which the control-flow graph needs to know
        if (isCovered) facts.covered.insert(&m);
        auto target = targets.back();
        targets.pop_back();
        if (isCovered || isPoisonedSubject) return finish(target, false, "this match");
        if (isAnyArmWrong) return context.semaError;
        bool yieldsValue = target.yielded != nullptr && target.yielded != context.semaVoid && !isPoisoned(target.yielded);
        if (isNumeric(subject) || isCharacter(subject) || subject == context.semaFool || asArray(subject) || asHeapArray(subject) || asTuple(subject) || subjectSum(subject) || yieldsValue) {
            std::string what = subject ? "a match on '" + subject->toString() + "'" : "a match that yields a value";
            // the value it misses, when that's more than a catch-all, is the arm it asks for
            std::string missed = coverage.missing().value_or("_");
            std::string ask = missed == "_" ? "please add a '_ -> { ... }' arm" : "please add an arm for '" + missed + "'";
            engine.printError(codes::matchCovers, "cherimoya requires " + what + " to cover every value, " + ask, Span{m.span.start, m.span.start + 5}, {}, missingArm(m, missed));
            return context.semaError;
        }
        return finish(target, true, "this match");
    }

    // checks a loop: a for-each binds each element of an array or a range in turn, and one with a condition goes on while it holds, where either gives a Maybe of what it yields, None when its header ends it, or nothing when it yields no value, and one without a header only ends by a yield, so it takes that yield's type
    SemaType* checkRepeat(RepeatExpr& r, SemaType* expected = nullptr) {
        SemaType* element = r.binder ? checkLoopSource(r) : nullptr;
        if (r.cond) expectBool(*r.cond, "a loop's condition");
        std::string_view binder = r.binder && r.binder->kind == PatternKind::Binder ? static_cast<BinderPattern&>(*r.binder).name.text : std::string_view{};
        bool hasHeader = r.cond || r.binder;
        // a loop with a header wanted as a Maybe[T] wants T from its yields, which it wraps itself
        SemaType* wanted = expected;
        if (hasHeader) wanted = asMaybe(expected) && !asNamed(expected) ? asMaybe(expected)->some : nullptr;
        targets.push_back(Target{TargetKind::Loop, labelOf(r.name), wanted, nullptr, {}, !hasHeader, r.span, binder, &r});
        if (r.name) labels.push_back({r.span, r.name->text});
        // an array a for-each views the elements of stays the same array until the loop ends
        auto viewed = r.binder && !asRange(r.source->type) ? pathsOf(*r.source) : std::nullopt;
        looped.push_back(viewed ? *viewed : std::vector<Path>{});
        inScope(r.span, [&] {
            if (r.binder) bindElement(r, element);
            if (r.invariant) expectBool(*r.invariant, "a loop's invariant");
            checkStmts(r.body->stmts);
        });
        looped.pop_back();
        auto target = targets.back();
        targets.pop_back();
        r.body->type = context.semaVoid;
        if (!hasHeader) return target.yielded ? target.yielded : context.semaNever;
        SemaType* yielded = target.yielded;
        if (yielded == nullptr || yielded == context.semaVoid) return context.semaVoid;
        if (isPoisoned(yielded)) return context.semaError;
        SumSemaType* maybe = context.maybeType(yielded, context.semaVoid);
        for (const Expr* value : target.values) maybeWraps[value].push_back(maybe);
        return maybe;
    }

    // checks taking an address, which has to be of a place
    SemaType* checkAddress(AddrExpr& a) {
        SemaType* type = checkExpr(*a.operand);
        if (isPoisoned(type)) return context.semaError;
        if (!pathsOf(*a.operand)) {
            engine.printError(codes::addressOfPlace, "cherimoya requires an address to be of a place, please bind the value first and take the binding's address", a.operand->span);
            return context.semaError;
        }
        // a pointer's address is what it points at, through every pointer to a pointer
        while (HandleSemaType* pointer = asPointer(type)) type = pointer->element;
        return context.addressType(type);
    }

    // checks a chunk, which is checked like a block, since it only differs once it has an allocator
    SemaType* checkChunk(ChunkExpr& c) {
        c.body->type = checkScope(c.body->stmts, TargetKind::Chunk, c.name, c.span, "this chunk");
        return c.body->type;
    }

    // checks one statement, and returns whether control never continues past it
    bool checkStmt(Stmt& s) {
        switch (s.kind) {
            case StmtKind::Let: {
                auto& let = static_cast<LetStmt&>(s);
                checkLet(let);
                return let.init->type == context.semaNever;
            }
            case StmtKind::Assign: {
                auto& assign = static_cast<AssignStmt&>(s);
                if (assign.place->kind == ExprKind::Wildcard) {
                    auto value = checkExpr(*assign.value);
                    assign.place->type = value;
                    if (holdsError(value)) refuseDiscard(*assign.value, value, s.span);
                    return value == context.semaNever;
                }
                // the place is checked first, so the value can take its type: x <- 5 and x +<- 1 both make the literal x's type
                auto place = checkPlace(*assign.place);
                auto value = checkExpr(*assign.value, place);
                consume(*assign.value);
                // a binding that owns what it holds frees it first, unless it moved, which the control-flow graph works out, and writing through a view frees what the place it views held, while a borrowed binding can't be replaced, since its owner frees what it holds, and writing over what owns memory frees it, which nothing a view points into can have happen to it
                if (assign.place->kind == ExprKind::Identifier && !assign.op && owns(place)) {
                    Symbol* symbol = static_cast<IdentifierExpr&>(*assign.place).decl;
                    if (symbol && symbol->isView && (symbol->kind != SymbolKind::Param || writtenViews.count(symbol))) {
                        replaces.insert(&assign);
                    } else if (symbol && !symbol->isOwned) {
                        std::string name(symbol->name);
                        std::string fix = symbol->kind == SymbolKind::Param ? "please declare it 'scoped' to take it over" : "please assign what it matched instead";
                        engine.printError(codes::replaceBorrowed, "cherimoya requires '" + name + "' to be owned to replace it, " + fix, assign.place->span, {{"'" + name + "' is declared here", symbol->span}});
                    } else if (symbol) {
                        escaped.insert(symbol);
                    }
                }
                if (!assign.op && owns(place)) {
                    if (auto harmed = pathsOf(*assign.place)) facts.assignHarms[&assign] = *harmed;
                }
                invariantsWritten(assign);
                // place op<- value is place <- place op value, which has to give back the place's type
                if (assign.op && assign.op->op->base->category == OpCategory::Extra) {
                    unsupported(codes::extraOperators, "extra operators", Span{assign.op->loc, assign.op->loc + assign.op->text.length()});
                } else if (assign.op) {
                    auto result = binaryType(*assign.op->op->base, place, assign.place->span, value, assign.value->span);
                    // a refinement's operators work on its base, so the new value is its base's, which is checked once it's written
                    NamedSemaType* refined = asNamed(place);
                    bool isRechecked = refined && refined->form == NamedForm::Refinement && refined->base && isCompatible(refined->base, result);
                    if (!isRechecked && !isCompatible(place, result)) mismatch(place, result, assign.value->span);
                } else if (!isCompatible(place, value, assign.value.get())) {
                    mismatch(place, value, assign.value->span);
                }
                return value == context.semaNever;
            }
            // a value can't be dropped on the floor: it has to be used or explicitly discarded
            case StmtKind::Expr: {
                auto& expr = *static_cast<ExprStmt&>(s).expr;
                auto type = checkExpr(expr);
                if (type == context.semaVoid || isPoisoned(type)) return type == context.semaNever;
                if (holdsError(type)) {
                    refuseDiscard(expr, type, s.span);
                    return false;
                }
                engine.printError(codes::valueDiscarded, "cherimoya requires a value to be used or discarded, please write '_ <- " + textOf(expr.span) + ";'", expr.span, {}, {{"Discard it with '_ <- '", {insertion(expr.span.start, "_ <- ")}}});
                return false;
            }
            case StmtKind::Yield:
                checkYield(static_cast<YieldStmt&>(s));
                return true;
            case StmtKind::Wit: {
                auto& wit = static_cast<WitStmt&>(s);
                if (wit.bound) {
                    unsupported(codes::protocolAssertions, "protocols", wit.span);
                    break;
                }
                expectBool(*wit.predicate, "a 'wit' obligation");
                break;
            }
            case StmtKind::Assert:
                expectBool(*static_cast<AssertStmt&>(s).cond, "an assertion");
                break;
            case StmtKind::Decl: {
                auto& decl = *static_cast<DeclStmt&>(s).decl;
                switch (decl.kind) {
                    case DeclKind::Type:
                        checkTypeDecl(static_cast<TypeDecl&>(decl));
                        break;
                    case DeclKind::Export:
                    case DeclKind::Import:
                        unsupported(codes::modules, "modules", decl.span);
                        break;
                    default:
                        break;
                }
                break;
            }
            case StmtKind::Attr: {
                auto& attr = static_cast<AttrStmt&>(s);
                return attr.target && checkStmt(*attr.target);
            }
            default:
                break;
        }
        return false;
    }

    // gives an identifier its symbol, and stops nested functions from reaching the locals of the function around them
    SemaType* checkIdentifier(IdentifierExpr& id, bool callee) {
        auto symbol = scope->lookup(id.name);
        if (symbol == nullptr) {
            std::string name(id.name);
            // another language's word for no value is None
            if (name == "null" || name == "nil" || name == "NULL" || name == "nullptr" || name == "undefined" || name == "Nothing") {
                engine.printError(codes::maybeHabit, "cherimoya uses 'None' for a missing value instead of '" + name + "' as follows: None", id.span, {}, {{"Write 'None'", {{id.span, "None"}}}});
                return context.semaError;
            }
            engine.printError(codes::undeclaredName, "cherimoya requires names to be declared before they're used, please declare '" + name + "' with 'let " + name + " <- ...;'", id.span);
            return context.semaError;
        }
        if (symbol->kind != SymbolKind::Function && symbol->owner != 0 && symbol->owner != owner) {
            std::string name(id.name);
            if (isCheckingDefinition) {
                engine.printError(codes::definitionLocal, "cherimoya requires a type's predicate and defaults to read only what's outside every function, please move '" + name + "' out of the function, since they run wherever the type is made", id.span, {{"'" + name + "' is declared here", symbol->span}});
                return context.semaError;
            }
            engine.printError(codes::nestedCapture, "cherimoya uses closures to capture '" + name + "' instead of nested functions as follows: let f <- [" + name + "] (...) -> { ... };",
                id.span, {{"'" + name + "' is declared here, in the function around this one", symbol->span}});
            return context.semaError;
        }
        id.decl = symbol;
        uses.push_back({id.span, symbol, false});
        if (symbol->kind == SymbolKind::Function && !callee) return unsupported(codes::functionValues, "functions as values", id.span);
        return symbol->type;
    }

    // the type a level of what a type holds has to be written as so it can be written: arr[2, arr[3, i64]] at level 1 is arr[2, arr[3, mut i64]], and ptr[i64] at level 0 is ptr[mut i64]
    std::string writableAt(SemaType* type, size_t level) {
        // a tuple's parts are as writable as the tuple, so it's the tuple that's mut
        if (asTuple(type)) return "mut " + type->toString();
        SemaType* element = elementOf(type);
        if (!element) return type->toString();
        std::string head = asArray(type) ? "arr[" + std::to_string(asArray(type)->size) + ", " : asPointer(type) ? "ptr[" : "arr[";
        return head + (level == 0 ? "mut " + element->toString() : writableAt(element, level - 1)) + "]";
    }

    // checks an element as the left side of an assignment, xs[i] or m[i][j], where the array has to be a binding whose elements at that depth can be written
    SemaType* checkElementPlace(IndexExpr& place) {
        auto type = checkExpr(place);
        // a range works its elements out instead of storing them, so there's nothing to write
        if (asRange(place.object->type)) {
            engine.printError(codes::rangeAssign, "cherimoya requires an array to assign to an element, since an array is a collection that stores its elements while a range is one that lazily calculates them from how it was made, please make an array from the range", place.span);
            return type;
        }
        // a slice's elements are its array's, at the same depth, and a slice itself is never replaced
        if (isSlice(place)) {
            if (!isPoisoned(type)) engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding or its elements, please assign to the slice's elements one at a time", place.span);
            return type;
        }
        size_t depth = 0;
        Expr* root = &place;
        while (root->kind == ExprKind::Index) {
            if (!isSlice(*root)) depth++;
            root = static_cast<IndexExpr&>(*root).object.get();
        }
        auto symbol = root->kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(*root).decl : nullptr;
        if (symbol == nullptr || symbol->kind == SymbolKind::Function) {
            if (!isPoisoned(type)) engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding or its elements, please store the value in a 'let' first", place.span);
            return type;
        }
        checkLooped(place);
        // what the place lets be written, which goes through a tuple's parts at the tuple's own level
        auto levels = placeLevels(place);
        if (isPoisoned(type) || (!levels.empty() && levels[0])) return type;
        std::string name(symbol->name);
        // what holds the place, depth - 1 levels in, says whether it's elements or a pointer's value
        SemaType* holder = symbol->type;
        for (size_t i = 1; i < depth && holder; i++) holder = elementOf(holder);
        // a slice's elements are its array's, which is where they'd be made writable
        if (sliceViews.count(symbol) && !facts.views[symbol].empty()) {
            const Path& viewed = facts.views[symbol].front();
            size_t level = depth - 1 + viewed.steps.size() - 1;
            std::string array(viewed.root->name);
            engine.printError(codes::elementsImmutable, "cherimoya requires the elements of '" + array + "' to be mutable to write them through '" + name + "', please declare it as '" + writableAt(viewed.root->type, level) + "'",
                place.span, {{"'" + array + "' is declared here", viewed.root->span}}, mutability(*viewed.root, true));
            return type;
        }
        // a record's parts are its fields
        TupleSemaType* record = asTuple(holder);
        std::string parts = record && record->isRecord() ? "the fields of '" : "the elements of '";
        std::string what = asPointer(holder) ? "the value of '" + name + "' to be mutable to assign to it" : parts + name + "' to be mutable to assign to them";
        engine.printError(codes::elementsImmutable, "cherimoya requires " + what + ", please declare it as '" + writableAt(symbol->type, depth - 1) + "'",
            place.span, {{"'" + name + "' is declared here", symbol->span}}, mutability(*symbol, true));
        return type;
    }

    // checks what a for-each goes over, an array or a range, and gives the type of its elements, or the error type
    SemaType* checkLoopSource(RepeatExpr& r) {
        auto type = checkExpr(*r.source);
        if (isPoisoned(type)) return context.semaError;
        if (RangeSemaType* range = asRange(type)) {
            if (isUnstrided(*r.source)) requireStride(*r.source, "to loop over it");
            return range->element;
        }
        if (asArray(type) || asHeapArray(type)) return elementOf(type);
        engine.printError(codes::loopSource, "cherimoya expected an array or a range to loop over, got '" + type->toString() + "' instead", r.source->span);
        return context.semaError;
    }

    // binds a for-each's binder to each element in turn: a range's is a value, and an array's is a view of the element, which (x :: mut) writes through
    void bindElement(RepeatExpr& r, SemaType* element) {
        if (r.binder->kind == PatternKind::Wildcard) return;
        // a pack takes each element apart, which over an array views the element's parts
        if (r.binder->kind != PatternKind::Binder) {
            if (r.binderType) misplacedType(*r.binder, *r.binderType);
            if (isPoisoned(element)) return;
            if (asRange(r.source->type)) {
                bindParts(*r.binder, element, std::nullopt, {});
                return;
            }
            auto viewed = pathsOf(*r.source);
            std::vector<Path> paths = viewed ? *viewed : std::vector<Path>{};
            for (auto& path : paths) path.steps.push_back(PathStep{false, std::nullopt});
            auto place = placeLevels(*r.source);
            if (!place.empty()) place.erase(place.begin());
            bindParts(*r.binder, element, paths, place, true);
            return;
        }
        auto& binder = static_cast<BinderPattern&>(*r.binder);
        std::string name(binder.name.text);
        SemaType* declared = r.binderType ? resolveType(*r.binderType) : nullptr;
        if (declared && !isPoisoned(element) && !isCompatible(declared, element)) mismatch(declared, element, r.binderType->span);
        auto levels = mutabilityOf(r.binderType.get(), element);
        bool isView = !isPoisoned(element) && !asRange(r.source->type);
        if (!isView) {
            if (levels[0] && asRange(r.source->type)) {
                // the fix drops ' :: mut' when that's all the annotation says, and 'mut ' from in front of a type otherwise
                auto& written = *r.binderType;
                bool isBare = written.kind == TypeKind::Qualified && !static_cast<const QualifiedType&>(written).inner;
                Span dropped = isBare ? Span{binder.span.end, written.span.end} : Span{written.span.start, static_cast<const QualifiedType&>(written).inner->span.start};
                engine.printError(codes::rangeBinderMut, "cherimoya requires '" + name + "' to be a view of an array's element to be 'mut', please remove 'mut', since a range's elements are values",
                    written.span, {}, {{"Remove 'mut'", {{dropped, ""}}}});
            }
            binder.decl = makeSymbol(binder.name.text, SymbolKind::Binding, element, levels, binder.span);
            rangeBinders.insert(binder.decl);
            scope->insert(binder.decl);
            return;
        }
        auto symbol = makeSymbol(binder.name.text, SymbolKind::Binding, element, levels, binder.span, false);
        symbol->isView = true;
        binder.decl = symbol;
        elementBinders.insert(symbol);
        scope->insert(symbol);
        // it views whichever element the pass is on, which might be any of them
        auto viewed = pathsOf(*r.source);
        std::vector<Path> paths = viewed ? *viewed : std::vector<Path>{};
        for (auto& path : paths) path.steps.push_back(PathStep{false, std::nullopt});
        facts.views[symbol] = paths;
        // replacing an element that owns something frees what was there, so the array can't live on the stack
        if (levels[0] && owns(element)) {
            for (auto& path : paths) escaped.insert(path.root);
        }
        // it can only write what the array lets be written
        auto place = placeLevels(*r.source);
        Expr* root = r.source.get();
        size_t depth = 0;
        while (root->kind == ExprKind::Index) {
            root = static_cast<IndexExpr&>(*root).object.get();
            depth++;
        }
        auto array = root->kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(*root).decl : nullptr;
        for (size_t i = 0; i < levels.size(); i++) {
            if (!levels[i] || (i + 1 < place.size() && place[i + 1]) || array == nullptr) continue;
            std::string source(engine.getManager().text().substr(r.source->span.start, r.source->span.length()));
            engine.printError(codes::elementsImmutable, "cherimoya requires the elements of '" + source + "' to be mutable to write them through '" + name + "', please declare it as '" + writableAt(array->type, depth + i) + "'",
                binder.span, {{"'" + std::string(array->name) + "' is declared here", array->span}}, mutability(*array, true));
            break;
        }
    }

    // reports replacing an array a for-each around it is going over, which its binder views the elements of, where writing one of those elements is fine
    void checkLooped(const Expr& place) {
        auto paths = pathsOf(place);
        if (!paths) return;
        for (auto& viewed : looped) {
            for (auto& loopPath : viewed) {
                for (auto& path : *paths) {
                    if (!reaches(loopPath, path, true)) continue;
                    std::string name(engine.getManager().text().substr(place.span.start, place.span.length()));
                    engine.printError(codes::loopedReplaced, "cherimoya requires '" + name + "' to stay the same array while looping over it, please assign it after the loop", place.span);
                    return;
                }
            }
        }
    }

    // checks the left side of an assignment: it has to be a binding declared mut, or an element it can write, and gives the type it holds
    SemaType* checkPlace(Expr& place) {
        if (place.kind == ExprKind::Index) return checkElementPlace(static_cast<IndexExpr&>(place));
        if (place.kind != ExprKind::Identifier) return checkExpr(place);
        auto& identifier = static_cast<IdentifierExpr&>(place);
        auto type = checkIdentifier(identifier, true);
        place.type = type;
        auto symbol = identifier.decl;
        if (symbol && !symbol->isView) checkLooped(place);
        if (symbol == nullptr || symbol->isMutable()) return type;
        std::string name(identifier.name);
        if (symbol->kind == SymbolKind::Function) {
            engine.printError(codes::assignFunction, "cherimoya requires the left side of an assignment to be a binding, please assign to a 'let' instead of the function '" + name + "'", place.span);
            return context.semaError;
        }
        // a loop's binder over an array writes the element through (x :: mut), and one over a range is a value of that pass, which a new binding holds
        if (rangeBinders.count(symbol)) {
            engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please bind its value to a new name with 'let', since a range's elements are values", place.span, {{"'" + name + "' is declared here", symbol->span}});
            return type;
        }
        if (elementBinders.count(symbol) && !destructured.count(symbol)) {
            engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please declare it as '(" + name + " :: mut)'", place.span, {{"'" + name + "' is declared here", symbol->span}},
                {{"Make '" + name + "' mutable", {insertion(symbol->span.end, " :: mut")}}});
            return type;
        }
        // a name in a pattern says it's mut where it's named, in front of the type it already says, or after peek
        if (destructured.count(symbol)) {
            std::string declared = name + " :: mut";
            std::vector<Edit> edits{insertion(symbol->span.end, " :: mut")};
            auto said = patternTypes.find(symbol);
            if (said != patternTypes.end()) {
                Span span = said->second->span;
                std::string text(engine.getManager().text().substr(span.start, span.length()));
                bool isPeek = text.rfind("peek", 0) == 0;
                text = isPeek ? "peek mut" + text.substr(4) : "mut " + text;
                declared = name + " :: " + text;
                edits = {{span, text}};
            }
            engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please declare it as '" + declared + "' in its pattern", place.span, {{"'" + name + "' is declared here", symbol->span}},
                {{"Make '" + name + "' mutable", edits}});
            return type;
        }
        auto fix = symbol->kind == SymbolKind::Param && !isPoisoned(type) ? "declare it as '" + name + " :: mut " + type->toString() + "'" : "declare it with 'let " + name + " :: mut <- ...;'";
        engine.printError(codes::assignImmutable, "cherimoya requires '" + name + "' to be mutable to assign to it, please " + fix, place.span, {{"'" + name + "' is declared here", symbol->span}}, mutability(*symbol));
        return type;
    }

    // checks whether a type carries an earlier error or comes from a yield, so nothing built from it reports again
    bool isPoisoned(SemaType* type) {
        return type == context.semaError || type == context.semaNever;
    }

    // checks whether a type is one of the numeric types
    bool isNumeric(SemaType* type) {
        return asInt(type) || asFloat(type);
    }

    // checks whether a type is an unsigned byte, i8u or i8uw, which holds a fool's raw bits
    bool isByte(SemaType* type) {
        IntSemaType* integer = asInt(type);
        return integer && integer->bits == 8 && !integer->isSigned;
    }

    // the value of one digit in any base up to 16
    unsigned digitValue(char c) {
        char lower = c | 0x20;
        return ('a' <= lower && lower <= 'f') ? 10 + (lower - 'a') : (c - '0');
    }

    // reads an integer literal's value from its raw text, or nothing if it's wider than 128 bits, which no type holds
    std::optional<unsigned __int128> intLiteralValue(std::string_view text) {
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
    long double floatLiteralValue(std::string_view text) {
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
    bool isExactIn(unsigned __int128 value, const FloatSemaType& type) {
        if ((long double)value > type.max) return false;
        unsigned __int128 odd = value;
        while (odd != 0 && (odd & 1) == 0) odd >>= 1;
        return odd < ((unsigned __int128)1 << type.precision);
    }

    // checks whether a literal's value, negated or not, fits in an integer type
    bool isInRange(unsigned __int128 value, bool negated, const IntSemaType& type) {
        // the largest magnitude the type holds in each direction: an unsigned type holds nothing below zero but zero itself
        unsigned __int128 one = 1;
        unsigned __int128 maxPositive = (type.isSigned) ? (one << (type.bits - 1)) - 1 : (type.bits == 128) ? ~(unsigned __int128)0 : (one << type.bits) - 1;
        unsigned __int128 maxNegative = (type.isSigned) ? (one << (type.bits - 1)) : 0;
        return negated ? value <= maxNegative : value <= maxPositive;
    }

    // types an integer literal, adapting to the expected type when that's an integer and defaulting to i64 otherwise, and checks that its value fits there
    SemaType* intLiteral(IntLiteralExpr& literal, SemaType* expected, bool negated, Span span) {
        auto value = intLiteralValue(literal.literal);
        std::string text = (negated ? "-" : "") + std::string(literal.literal);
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
    SemaType* floatLiteral(FloatLiteralExpr& literal, SemaType* expected, bool negated, Span span) {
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
    SemaType* charLiteral(CharLiteralExpr& literal, SemaType* expected) {
        uint32_t value = charLiteralValue(literal.literal);
        if (expected == context.semaRune) return context.semaRune;
        if (expected == context.semaAscii && value > 0x7F) {
            engine.printError(codes::charLiteralAscii, "cherimoya requires " + std::string(literal.literal) + " to fit in 'ascii', which is ASCII, please use a 'rune'", literal.span);
            return context.semaError;
        }
        return value > 0x7F ? context.semaRune : context.semaAscii;
    }

    // the characters a string literal holds, each one's code point, once its escapes are read
    std::vector<uint32_t> codePoints(std::string_view literal) {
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
    SemaType* stringElement(SemaType* type) {
        SemaType* element = asArray(type) ? asArray(type)->element : asHeapArray(type) ? asHeapArray(type)->element : nullptr;
        if (element == context.semaAscii || element == context.semaRune || element == context.intType("i8u")) return element;
        return nullptr;
    }

    // types a string literal as the kind of string the context wants, a fixed array of its chars, its UTF-8 bytes, or its runes, as many as that takes, and otherwise as chars when every character is ASCII and as bytes when one isn't, where chars can only hold ASCII
    SemaType* stringLiteral(StringLiteralExpr& literal, SemaType* expected) {
        auto points = codePoints(literal.literal);
        bool isAscii = std::all_of(points.begin(), points.end(), [](uint32_t c) { return c <= 0x7F; });
        SemaType* element = stringElement(expected);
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
    const Expr* literalOf(const Expr& e) {
        const Expr* inner = &e;
        if (e.kind == ExprKind::Unary && static_cast<const UnaryExpr&>(e).op.kind == TokenKind::Minus) inner = static_cast<const UnaryExpr&>(e).operand.get();
        return inner->kind == ExprKind::IntLiteral || inner->kind == ExprKind::FloatLiteral ? inner : nullptr;
    }

    // whether an expression names a variant, alone or constructed, which takes its sum from where it goes
    bool isVariantName(const Expr& e) {
        const Expr* named = e.kind == ExprKind::Construct ? static_cast<const ConstructExpr&>(e).target.get() : &e;
        if (named->kind != ExprKind::Identifier) return false;
        std::string_view name = static_cast<const IdentifierExpr&>(*named).name;
        if (scope->lookup(name) != nullptr) return false;
        return name == "Some" || name == "None" || !scope->lookupVariants(name).empty();
    }

    // checks whether an expression is a number literal, possibly negated, a char literal, or a bool literal, which takes its type from around it instead of deciding one
    bool isLiteral(const Expr& e) {
        // indet is only ever a tool, so it decides the type the way a binding would
        if (e.kind == ExprKind::BoolLiteral && static_cast<const BoolLiteralExpr&>(e).isIndet) return false;
        return literalOf(e) != nullptr || e.kind == ExprKind::CharLiteral || e.kind == ExprKind::BoolLiteral;
    }

    // checks whether an expression is a float literal, possibly negated, which decides the type of the whole numbers around it, since they can be exact in a float and never the other way round
    bool isFloatLiteral(const Expr& e) {
        const Expr* literal = literalOf(e);
        return literal != nullptr && literal->kind == ExprKind::FloatLiteral;
    }

    // reports an operand of the wrong type for an operator
    void badOperand(std::string_view wanted, std::string_view side, const OpInfo& op, SemaType* actual, Span span) {
        engine.printError(codes::operandType, "cherimoya expected " + std::string(wanted) + " " + std::string(side) + " '" + op.spelling + "', got '" + actual->toString() + "' instead", span);
    }

    // works out what a prefix operator gives: - on numbers, ! on bools, and ~ on ints
    SemaType* unaryType(const OpInfo& op, SemaType* operand, Span span) {
        if (isPoisoned(operand)) return operand;
        // negating a trapping unsigned value overflows for everything but 0, so only signed and wrapping integers can be negated
        IntSemaType* integer = asInt(operand);
        if (op.spelling == "-" && integer) {
            if (!integer->isSigned && !integer->isWrapping) {
                std::string bits = std::to_string(integer->bits);
                engine.printError(codes::negateUnsigned, "cherimoya requires negation to be on a signed or wrapping integer, please use an 'i" + bits + "' or an 'i" + bits + "uw' instead of '" + integer->toString() + "'", span);
                return context.semaError;
            }
            return operand;
        }
        if (op.spelling == "-" && isNumeric(operand)) return operand;
        if (op.spelling == "!" && (operand == context.semaBool || operand == context.semaFool || operand == context.semaTool)) return operand;
        if (op.spelling == "~" && integer) return operand;
        auto wanted = op.spelling == "-" ? "an integer or a float" : op.spelling == "!" ? "a bool, a fool, or a tool" : "an integer";
        badOperand(wanted, "after", op, operand, span);
        return context.semaError;
    }

    // works out what a built-in binary operator gives, where both sides must have the same type
    SemaType* binaryType(const OpInfo& op, SemaType* lhs, Span lhsSpan, SemaType* rhs, Span rhsSpan) {
        if (lhs == context.semaError || rhs == context.semaError) return context.semaError;
        if (lhs == context.semaNever || rhs == context.semaNever) return context.semaNever;
        // a refinement works as its base, since what an operator gives back doesn't have to hold the predicate, and a newtype as what it's made of, giving back itself
        lhs = unrefined(lhs);
        rhs = unrefined(rhs);
        // whether a side is a type the operator takes, what it takes, and what it gives back
        auto takes = [&](SemaType* named) {
            SemaType* side = structural(named);
            switch (op.category) {
                case OpCategory::Arithmetic:
                    // a fool only takes *, the product, since + and - can leave 0 to 1
                    return isNumeric(side) || (op.spelling == "*" && side == context.semaFool);
                case OpCategory::Comparison:
                    // a comparison is how a cutoff turns a fool into a bool
                    return isNumeric(side) || isCharacter(side) || side == context.semaFool || side == context.semaTool || asAddress(side) != nullptr;
                case OpCategory::Bitwise:
                    return asInt(side) != nullptr;
                case OpCategory::Logical:
                    // both sides having the same type is checked below, so a bool never mixes with a fool or a tool
                    return side == context.semaBool || side == context.semaFool || side == context.semaTool;
                default:
                    return side != context.semaVoid && side->kind != SemaTypeKind::Function;
            }
        };
        std::string_view wanted;
        switch (op.category) {
            case OpCategory::Arithmetic:
                wanted = op.spelling == "*" ? "an integer, a float, or a fool" : "an integer or a float";
                break;
            case OpCategory::Comparison:
                wanted = "an integer, a float, a character, a fool, a tool, or an address";
                break;
            case OpCategory::Bitwise:
                wanted = "an integer";
                break;
            case OpCategory::Logical:
                wanted = "a bool, a fool, or a tool";
                break;
            case OpCategory::Equality:
                wanted = "a value";
                break;
            default:
                return context.semaError;
        }
        // comparisons always give a bool, and logic gives whichever of bool and fool its operands are
        bool givesBool = op.category == OpCategory::Comparison || op.category == OpCategory::Equality;
        SemaType* result = givesBool ? context.semaBool : lhs;
        if (!takes(lhs) || !takes(rhs)) {
            bool left = !takes(lhs);
            badOperand(wanted, left ? "on the left of" : "on the right of", op, left ? lhs : rhs, left ? lhsSpan : rhsSpan);
            return context.semaError;
        }
        // an array on the heap compares with a fixed one by length and then each element, so cmd = "go" works
        if (op.category == OpCategory::Equality && isComparableArrays(lhs, rhs)) return result;
        if (lhs != rhs) {
            engine.printError(codes::operandsSameType, "cherimoya requires both sides of '" + op.spelling + "' to have the same type, please convert one of them", Span{lhsSpan.start, rhsSpan.end},
                {{"this side is '" + lhs->toString() + "'", lhsSpan}, {"this side is '" + rhs->toString() + "'", rhsSpan}});
            return context.semaError;
        }
        return result;
    }

    // an argument as sema checks it: the name it's given, if any, its value, and the span of both, where a pipe's value is an argument with no name
    struct Argument {
        std::optional<Token> name;
        Expr* value;
        Span span;
    };

    // a call's arguments, as sema checks them
    std::vector<Argument> argumentsOf(std::vector<Elem>& elems) {
        std::vector<Argument> args;
        for (auto& e : elems) args.push_back({e.name, e.value.get(), Span{e.name ? e.name->loc : e.value->span.start, e.value->span.end}});
        return args;
    }

    // checks a defined type called on a value, NodeId(3), which makes one from a value of what it's made of, where a refinement checks the value holds its predicate
    SemaType* checkNamedConversion(Expr& call, Expr& callee, SemaType* defined, const std::vector<Argument>& args, Span span) {
        NamedSemaType* named = asNamed(defined);
        callee.type = defined;
        uses.push_back({callee.span, named->symbol, false});
        for (auto& arg : args) {
            if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
        }
        if (args.size() != 1) {
            for (auto& arg : args) checkExpr(*arg.value);
            engine.printError(codes::conversionCount, "cherimoya expected 1 value to convert in the call to '" + defined->toString() + "', got " + std::to_string(args.size()) + " instead", span);
            return context.semaError;
        }
        Expr& value = *args[0].value;
        SemaType* source = checkExpr(value, named->base);
        if (isPoisoned(source) || isPoisoned(named->base)) return context.semaError;
        if (!isCompatible(named->base, source, &value)) {
            mismatch(named->base, source, value.span);
            return context.semaError;
        }
        namedConversions.insert(&call);
        if (named->predicate) checkInvariant(call, named);
        return defined;
    }

    // checks a conversion, a type called on one value: i32(x) converts any number or character to i32, f32(x) any number or fool to f32, rune(x) any integer or character to rune, and fool(x) a float, a byte, or a bool to fool, where codegen checks the ones that can lose the value
    SemaType* checkConversion(TypeExprExpr& callee, const std::vector<Argument>& args, Span span) {
        if (callee.typeExpr->kind == TypeKind::Handle) {
            auto& handle = static_cast<const HandleType&>(*callee.typeExpr);
            if (handle.handle.kind == TokenKind::KwArr && handle.arg) return checkSizedMake(callee, handle, args, span);
        }
        auto target = resolveType(*callee.typeExpr);
        callee.type = target;
        if (asHandle(target)) return checkMake(callee, *asHandle(target), args, span);
        for (auto& arg : args) {
            checkExpr(*arg.value);
            if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
        }
        if (target == nullptr || isPoisoned(target)) return context.semaError;
        if (args.size() != 1) {
            engine.printError(codes::conversionCount, "cherimoya expected 1 value to convert in the call to '" + target->toString() + "', got " + std::to_string(args.size()) + " instead", span);
            return context.semaError;
        }
        auto source = args[0].value->type;
        if (isPoisoned(source)) return context.semaError;
        // numbers convert to each other, and characters convert to each other and to and from integers, but never to or from floats
        bool isValid = (isNumeric(target) && isNumeric(source)) || (isCharacter(target) && (isCharacter(source) || asInt(source))) || (asInt(target) && isCharacter(source));
        // a fool converts to and from floats and its raw byte, and a bool becomes one, but a fool only becomes a bool by a cutoff
        if (target == context.semaFool) isValid = asFloat(source) || isByte(source) || source == context.semaBool || source == context.semaFool;
        if (source == context.semaFool && target != context.semaFool) isValid = asFloat(target) || isByte(target) || target == context.semaTool;
        // a tool comes from a bool, a fool, or a tool, and becomes a bool, which traps on indet, or a fool
        if (target == context.semaTool) isValid = source == context.semaBool || source == context.semaFool || source == context.semaTool;
        if (source == context.semaTool && target != context.semaTool) isValid = target == context.semaBool || target == context.semaFool;
        if (source == context.semaFool && target == context.semaBool) {
            engine.printError(codes::foolCutoff, "cherimoya requires a fool to become a bool by a cutoff, please compare it, like 'x > 0.5'", span, {}, {cutoff(*args[0].value, span)});
            return context.semaError;
        }
        if (!isValid) {
            engine.printError(codes::conversionKinds, "cherimoya requires a conversion to be between numbers, between characters and integers, or between a fool and a float or a byte, or a tool and a bool or a fool, please convert '" + source->toString() + "' to '" + target->toString() + "' some other way", span);
            return context.semaError;
        }
        return callee.type;
    }

    // the type a handle is made as, when an expression makes one by calling its type, arr[mut i64](n) or n |> arr[mut i64], or null for anything else
    const Type* madeAs(const Expr& e) {
        const Expr* callee = nullptr;
        if (e.kind == ExprKind::Call) callee = static_cast<const CallExpr&>(e).callee.get();
        if (e.kind == ExprKind::Pipe) {
            auto& pipe = static_cast<const PipeExpr&>(e);
            callee = pipe.op.kind == TokenKind::PipeFwd ? pipe.rhs.get() : pipe.lhs.get();
            if (callee->kind == ExprKind::Call) callee = static_cast<const CallExpr&>(*callee).callee.get();
        }
        if (callee == nullptr || callee->kind != ExprKind::TypeExpr) return nullptr;
        const Type* type = static_cast<const TypeExprExpr&>(*callee).typeExpr.get();
        return type->kind == TypeKind::Handle ? type : nullptr;
    }

    // checks whether a type has a default, which arr[mut T](n) fills with: every type but a pointer's, which is never null, and anything holding one
    bool hasDefault(SemaType* type) {
        if (asPointer(type)) return false;
        if (ArraySemaType* array = asArray(type)) return hasDefault(array->element);
        return true;
    }

    // checks making an array of a length in brackets, arr[n, T](...): n of T's default, n deep copies of a fill, or n uninitialized elements, where n is any unsigned integer, which makes a fixed array when the program knows it when it compiles, and one on the heap when it doesn't, and the fill is borrowed
    SemaType* checkSizedMake(TypeExprExpr& callee, const HandleType& handle, const std::vector<Argument>& args, Span span) {
        for (auto& arg : args) {
            if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
        }
        SemaType* element = handle.inner ? resolveType(*handle.inner) : nullptr;
        // a lone name in the brackets is a name like any other, so sema reads it as one
        Expr* length = handle.arg->value.get();
        if (!length && handle.arg->type && handle.arg->type->kind == TypeKind::Named && static_cast<const NamedType&>(*handle.arg->type).path.size() == 1) {
            auto& name = static_cast<const NamedType&>(*handle.arg->type).path[0];
            madeNames.push_back(std::make_unique<IdentifierExpr>(name.text, tokSpan(name)));
            length = madeNames.back().get();
        }
        if (!length) {
            for (auto& arg : args) checkExpr(*arg.value);
            return unsupported(codes::allocators, "allocators", handle.arg->type->span);
        }
        auto count = checkExpr(*length, context.intType("i64u"));
        for (auto& arg : args) {
            if (arg.value->kind != ExprKind::Wildcard) checkExpr(*arg.value, element);
        }
        if (element == nullptr || isPoisoned(element) || isPoisoned(count)) return context.semaError;
        std::string made = "arr[" + textOf(length->span) + ", " + element->toString() + "]";
        // a length the program knows when it compiles is a size, which any integer that folds can be, like a fixed array's, and a run-time one has to be unsigned, like an index
        auto size = fold(*length);
        auto integer = asInt(count);
        if (!integer) {
            engine.printError(codes::lengthInteger, "cherimoya expected an unsigned integer as an array's length, got '" + count->toString() + "' instead", length->span);
            return context.semaError;
        }
        if (integer->isSigned && !size) {
            engine.printError(codes::lengthUnsigned, "cherimoya requires an array's length to be unsigned, please convert it, like 'i64u(" + textOf(length->span) + ")'", length->span, {},
                {{"Convert it with 'i64u(...)'", {insertion(length->span.start, "i64u("), insertion(length->span.end, ")")}}});
            return context.semaError;
        }
        if (args.size() > 1) {
            engine.printError(codes::makeCount, "cherimoya expected 0 or 1 values in the call to '" + made + "', got " + std::to_string(args.size()) + " instead", span);
            return context.semaError;
        }
        lengths[&callee] = length;
        SemaType* result = size ? static_cast<SemaType*>(context.arrayType(element, *size)) : context.handleType(HandleKind::Array, element);
        // a length that's exactly a comptime integer makes an arr[N, T], which a copy has already folded, and any other length using one, like N + 1, makes an arr[T] in the generic and its copies alike, since the generic couldn't know its size
        if (length->kind == ExprKind::Identifier && sizeParams.count(static_cast<IdentifierExpr&>(*length).decl)) {
            result = context.sizedArrayType(element, sizeParams[static_cast<IdentifierExpr&>(*length).decl]);
        } else if (length->kind != ExprKind::Identifier && usesSize(*length)) {
            result = context.handleType(HandleKind::Array, element);
        }
        callee.type = result;
        if (args.empty()) {
            if (!hasDefault(element)) {
                engine.printError(codes::elementsDefault, "cherimoya requires the elements of '" + textOf(span) + "' to have a default, please give it a fill, like '" + textOf(callee.span) + "(fill)'", span);
                return context.semaError;
            }
            return result;
        }
        Expr& fill = *args[0].value;
        // _ leaves the elements uninitialized, which only works when they own nothing and can be written, since that's how they get their values
        if (fill.kind == ExprKind::Wildcard) {
            fill.type = element;
            bool isWritable = handle.inner && handle.inner->kind == TypeKind::Qualified && static_cast<const QualifiedType&>(*handle.inner).position == QualPosition::Elements;
            if (owns(element)) {
                engine.printError(codes::uninitializedOwns, "cherimoya requires an uninitialized array's elements to own nothing, please give it a fill", fill.span);
            } else if (!isWritable) {
                engine.printError(codes::uninitializedMutable, "cherimoya requires an uninitialized array's elements to be mutable, please write 'arr[" + textOf(length->span) + ", mut " + element->toString() + "](_)'", span);
            }
            return result;
        }
        if (!isCompatible(element, fill.type, &fill)) mismatch(element, fill.type, fill.span);
        return result;
    }

    // checks making a handle by calling its type: ptr[T](v) puts v on the heap, and arr[T](xs) puts a fixed array's elements there, where what either is made from moves into it, and a length goes in brackets, arr[n, T](fill)
    SemaType* checkMake(TypeExprExpr& callee, HandleSemaType& handle, const std::vector<Argument>& args, Span span) {
        for (auto& arg : args) {
            if (arg.name) engine.printError(codes::conversionUnnamed, "cherimoya requires a conversion's value to be unnamed, please remove '" + std::string(arg.name->text) + " <-'", tokSpan(*arg.name), {}, {{"Remove '" + std::string(arg.name->text) + " <-'", {{{arg.name->loc, arg.value->span.start}, ""}}}});
        }
        std::string made = handle.toString();
        bool isPointer = handle.handle == HandleKind::Pointer;
        size_t most = isPointer ? 1 : 2;
        if (args.empty() || args.size() > most) {
            for (auto& arg : args) checkExpr(*arg.value);
            engine.printError(codes::makeCount, "cherimoya expected " + std::string(isPointer ? "1 value" : "1 or 2 values") + " in the call to '" + made + "', got " + std::to_string(args.size()) + " instead", span);
            return context.semaError;
        }
        Expr& first = *args[0].value;
        if (isPointer) {
            auto value = checkExpr(first, handle.element);
            if (!isCompatible(handle.element, value, &first)) mismatch(handle.element, value, first.span);
            consume(first);
            return &handle;
        }
        // a pack takes the elements' type, and anything else is checked for what it is, where a literal that's a length, which goes in brackets, is an i64u so the fix reads right
        auto expected = first.kind == ExprKind::Pack ? static_cast<SemaType*>(context.arrayType(handle.element, static_cast<PackExpr&>(first).elems.size()))
            : first.kind == ExprKind::StringLiteral ? static_cast<SemaType*>(&handle) : context.intType("i64u");
        auto source = checkExpr(first, expected);
        if (isPoisoned(source)) return context.semaError;
        // one kind of string becomes another by a conversion into a new array: bytes or chars decode into runes, runes encode into bytes, and bytes or runes become chars when they're ASCII
        SemaType* from = stringElement(source);
        if (from && stringElement(&handle) && from != handle.element && (asArray(source) || asHeapArray(source))) {
            if (args.size() == 2) {
                checkExpr(*args[1].value);
                engine.printError(codes::makeCount, "cherimoya expected 1 value in the call to '" + made + "', got 2 instead", span);
                return context.semaError;
            }
            return &handle;
        }
        if (asArray(source)) {
            if (args.size() == 2) checkExpr(*args[1].value);
            if (asArray(source)->element != handle.element) {
                mismatch(context.arrayType(handle.element, asArray(source)->size), source, first.span);
                return context.semaError;
            }
            if (args.size() == 2) {
                engine.printError(codes::makeCount, "cherimoya expected 1 value in the call to '" + made + "' from a fixed array, got 2 instead", span);
                return context.semaError;
            }
            consume(first);
            return &handle;
        }
        // a length goes in brackets, so the fix moves it there, along with what's after it
        if (asInt(source)) {
            auto& type = static_cast<const HandleType&>(*callee.typeExpr);
            size_t after = type.handle.loc + type.handle.text.size() + 1;
            size_t end = args.size() == 2 ? args[1].value->span.start : first.span.end;
            engine.printError(codes::lengthInBrackets, "cherimoya uses brackets for an array's length instead of an argument as follows: 'arr[" + textOf(first.span) + ", " + handle.element->toString() + "](fill)'", first.span, {},
                {{"Move the length into brackets", {insertion(after, textOf(first.span) + ", "), {{first.span.start, end}, ""}}}});
            return context.semaError;
        }
        if (args.size() == 2) checkExpr(*args[1].value);
        engine.printError(codes::makeSource, "cherimoya expected a fixed array or another kind of string in the call to '" + made + "', got '" + source->toString() + "' instead", first.span);
        return context.semaError;
    }

    // checks an annotation, (value :: T), which checks the value against T and never converts it, so a literal takes T's type
    SemaType* checkAnnotation(AnnExpr& annotation) {
        auto target = resolveType(*annotation.annotation);
        auto actual = checkExpr(*annotation.expr, target);
        if (target == nullptr) return actual;
        if (!isCompatible(target, actual, annotation.expr.get())) mismatch(target, actual, annotation.expr->span);
        return target;
    }

    // reports a call with the wrong number of arguments, where bound is "at least " or "at most " when the function's defaults leave a range
    void countMismatch(const std::string& name, size_t expected, const std::string& bound, size_t got, Span span, const std::vector<Note>& notes) {
        engine.printError(codes::argumentCount, "cherimoya expected " + bound + std::to_string(expected) + " argument" + (expected == 1 ? "" : "s") + " in the call to '" + name + "', got " + std::to_string(got) + " instead", span, notes);
    }

    // works out which input of a function each argument goes to, unnamed ones in order and then named ones by name, reporting an argument that goes nowhere and every input without a default that gets nothing, where inputs gets the value each input takes, null where it takes its default, and the result is each argument's input, if it has one
    std::vector<std::optional<size_t>> matchArguments(const Symbol& function, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs) {
        auto& params = function.function->inputs;
        std::string name(function.name);
        std::vector<Note> declared{{"'" + name + "' is declared here", function.span}};
        inputs.assign(params.size(), nullptr);
        std::vector<std::optional<size_t>> slots(args.size());
        // the first input that no argument has gone to yet, which the next unnamed argument goes to
        auto nextFree = [&]() -> std::optional<size_t> {
            for (size_t i = 0; i < params.size(); i++) {
                if (inputs[i] == nullptr) return i;
            }
            return std::nullopt;
        };
        bool hasDefaults = std::any_of(params.begin(), params.end(), [](const Param& p) { return p.fallback != nullptr; });
        size_t required = std::count_if(params.begin(), params.end(), [](const Param& p) { return p.fallback == nullptr; });
        bool isNamed = false;
        size_t position = 0;
        for (size_t i = 0; i < args.size(); i++) {
            auto& arg = args[i];
            std::optional<size_t> slot;
            if (arg.name) {
                auto found = std::find_if(params.begin(), params.end(), [&](const Param& p) { return p.name.text == arg.name->text; });
                // a type's or a variant's name and a pack after it were meant as a construction, which goes on as the argument it was meant to be
                std::string_view called = arg.name->text;
                bool isMade = scope->lookupType(called) || !scope->lookupVariants(called).empty() || called == "Some" || called == "None";
                bool isConstruction = found == params.end() && arg.value->kind == ExprKind::Pack && isMade;
                isNamed = isNamed || !isConstruction;
                if (isConstruction) {
                    std::string written = textOf(Span{arg.name->loc, arg.value->span.end});
                    engine.printError(codes::constructArgument, "cherimoya requires a construction in an argument to be in parentheses, please write '(" + written + ")', since a name and '<-' in front of an argument name it", Span{arg.name->loc, arg.value->span.end}, {},
                        {{"Wrap it in parentheses", {insertion(arg.name->loc, "("), insertion(arg.value->span.end, ")")}}});
                }
                // a variant's pack isn't the variant, so its input is taken without checking the pack against it
                if (isConstruction && position < params.size() && !scope->lookupType(called)) {
                    inputs[position++] = arg.value;
                    continue;
                } else if (isConstruction && position < params.size()) {
                    slot = position++;
                } else if (isConstruction) {
                    continue;
                } else if (found == params.end()) {
                    std::string names;
                    for (size_t j = 0; j < params.size(); j++) names += (j ? ", '" : "'") + std::string(params[j].name.text) + "'";
                    std::string fix = params.empty() ? "please remove it, since it has none" : "please use one of its inputs: " + names;
                    engine.printError(codes::argumentName, "cherimoya requires a named argument to name an input of '" + name + "', " + fix, tokSpan(*arg.name), declared);
                    continue;
                } else {
                    slot = found - params.begin();
                }
            } else if (isNamed) {
                // it still goes to the first input nothing has gone to, so the inputs after it aren't reported as missing too
                engine.printError(codes::argumentOrder, "cherimoya requires unnamed arguments to come before named ones, please name this one too", arg.span);
                slot = nextFree();
            } else if (position < params.size()) {
                slot = position++;
            } else {
                // only the first argument past the end is reported, since the rest are past it too
                if (position++ == params.size()) countMismatch(name, params.size(), hasDefaults ? "at most " : "", args.size(), arg.span, declared);
                continue;
            }
            if (!slot) continue;
            if (inputs[*slot] != nullptr) {
                engine.printError(codes::argumentTwice, "cherimoya requires each input to get one argument, please remove one of the arguments for '" + std::string(params[*slot].name.text) + "'", arg.span, {{"'" + std::string(params[*slot].name.text) + "' already gets this argument", inputs[*slot]->span}});
                continue;
            }
            inputs[*slot] = arg.value;
            slots[i] = slot;
        }
        std::vector<std::string> missing;
        for (size_t i = 0; i < params.size(); i++) {
            if (inputs[i] == nullptr && params[i].fallback == nullptr) missing.push_back("'" + std::string(params[i].name.text) + "'");
        }
        // a call with fewer arguments than the inputs that need one says how many, and one that has enough but leaves a needed input out, which only naming can do, says which
        if (args.size() < required) {
            countMismatch(name, required, hasDefaults ? "at least " : "", args.size(), span, declared);
        } else if (!missing.empty()) {
            std::string list = missing[0];
            for (size_t i = 1; i < missing.size(); i++) list += (i + 1 == missing.size() ? " and " : ", ") + missing[i];
            engine.printError(codes::argumentMissing, "cherimoya requires the call to '" + name + "' to pass " + list + ", please add an argument for " + (missing.size() == 1 ? "it" : "each"), span, declared);
        }
        return slots;
    }

    // checks whether a type has a method by a protocol it implements, where until protocols can be written the built-in ones are Sized, whose len every array and range has, and a range's has, which asks whether a value is one of its elements
    bool hasMethod(SemaType* type, std::string_view name) {
        if (asRange(type)) return name == "len" || name == "has";
        return (asArray(type) != nullptr || asHeapArray(type) != nullptr) && name == "len";
    }

    // the span of the name a member ends with, xs.size or .size, which a fix renames
    Span memberName(const MemberExpr& member) {
        return {member.span.end - member.field.size(), member.span.end};
    }

    // checks whether a name is what another language calls a length: length, size, or count
    bool isLengthName(std::string_view name) {
        return name == "length" || name == "size" || name == "count";
    }

    // reports a method a type doesn't have, where an array's length by the name another language gives it, length, size, or count, gets a fix that calls len, written as the member it renames, with the call's parentheses when it had none
    SemaType* unknownMethod(SemaType* type, std::string_view name, Span span, Span named, bool isCalled) {
        std::vector<Fix> fixes;
        if (isLengthName(name) && hasMethod(type, "len")) fixes.push_back({"Call 'len' instead", {{named, isCalled ? "len" : "len()"}}});
        engine.printError(codes::methodUnknown, "cherimoya expected a method that '" + type->toString() + "' has, got '" + std::string(name) + "' instead", span, {}, fixes);
        return context.semaError;
    }

    // reports a method with no object, .len, anywhere but a pipe, which is what gives it one
    SemaType* unpipedMethod(MemberExpr& member) {
        engine.printError(codes::methodUnpiped, "cherimoya requires a method without its object, '." + std::string(member.field) + "', to be piped into, please write 'x |> ." + std::string(member.field) + "'", member.span);
        return context.semaError;
    }

    // checks a method a pipe gives its object, .len in xs |> .len, where an object's method is always called, since an uncalled name after a dot is a field
    SemaType* checkMember(MemberExpr& member) {
        if (!member.object) return unpipedMethod(member);
        checkExpr(*member.object);
        engine.printError(codes::methodUncalled, "cherimoya requires a method to be called, please write '" + textOf(member.span) + "()'", member.span, {}, {{"Call it with '()'", {insertion(member.span.end, "()")}}});
        return context.semaError;
    }

    // reports len(xs) or xs |> len, the way a language where len is a function writes it, with a fix that calls the method instead, where anything but a name, a call, an index, or a literal goes in parentheses before its dot
    SemaType* lenFunction(Expr& callee, const std::vector<Argument>& args, Span span, bool isPipe) {
        for (auto& arg : args) checkExpr(*arg.value);
        std::string fixed;
        std::vector<Edit> edits;
        if (isPipe) {
            fixed = textOf({span.start, callee.span.start}) + ".len" + textOf({callee.span.end, span.end});
            edits.push_back({callee.span, ".len"});
        } else {
            Expr& object = *args[0].value;
            bool isAtom = object.kind == ExprKind::Identifier || object.kind == ExprKind::Call || object.kind == ExprKind::Index || object.kind == ExprKind::Member || isLiteral(object);
            fixed = (isAtom ? textOf(object.span) : "(" + textOf(object.span) + ")") + ".len()";
            edits.push_back({span, fixed});
        }
        engine.printError(codes::lenFunction, "cherimoya uses a method for an array's length instead of a function as follows: '" + fixed + "'", callee.span, {}, {{"Call the method, '" + fixed + "'", edits}});
        return context.semaError;
    }

    // reports range(n), range(a, b), or range(a, b, s), the way Python counts, with a fix that writes the range it means, where a negative step counts down, so it stops above b
    SemaType* rangeFunction(const std::vector<Argument>& args, Span span) {
        for (auto& arg : args) checkExpr(*arg.value);
        std::string from = args.size() == 1 ? "0" : textOf(args[0].value->span);
        std::string to = textOf(args[args.size() == 1 ? 0 : 1].value->span);
        std::string fixed = "[" + from + ", ..., <" + to + "]";
        if (args.size() == 3) {
            // a negative step counts down, so it's subtracted and stops above b
            Expr& step = *args[2].value;
            auto value = constantOf(step);
            bool isDown = value && *value < 0;
            std::string stride = isDown && step.kind == ExprKind::Unary ? " - " + textOf(static_cast<UnaryExpr&>(step).operand->span) : " + " + textOf(step.span);
            fixed = "[" + from + ", " + from + stride + ", ..., " + (isDown ? ">" : "<") + to + "]";
        }
        engine.printError(codes::rangeFunction, "cherimoya uses a range for counting instead of a function as follows: '" + fixed + "'", span, {}, {{"Write it as '" + fixed + "'", {{span, fixed}}}});
        return context.semaError;
    }

    // checks a method call on an object, the rest of its arguments given, which calls the method a protocol the object's type implements gives it, where Sized's len takes nothing more and gives how many elements an array holds, as an i64u, the type that indexes it
    SemaType* checkMethod(Expr& object, const MemberExpr& method, const std::vector<Argument>& args, Span span) {
        std::string_view name = method.field;
        auto type = object.type ? object.type : checkExpr(object);
        // has takes one of the range's elements, which a literal adapts to
        bool isHas = asRange(type) && name == "has";
        for (auto& arg : args) checkExpr(*arg.value, isHas ? asRange(type)->element : nullptr);
        if (isPoisoned(type)) return type;
        if (!hasMethod(type, name)) return unknownMethod(type, name, span, memberName(method), true);
        size_t wanted = isHas ? 1 : 0;
        if (args.size() != wanted) {
            engine.printError(codes::argumentCount, "cherimoya expected " + std::to_string(wanted) + " argument" + (wanted == 1 ? "" : "s") + " in the call to '" + std::string(name) + "', got " + std::to_string(args.size()) + " instead", span);
            return context.semaError;
        }
        RangeSemaType* range = asRange(type);
        if (!range) return context.intType("i64u");
        if (isHas) {
            auto value = args[0].value->type;
            if (!isCompatible(range->element, value)) {
                mismatch(range->element, value, args[0].value->span);
                return context.semaError;
            }
            return context.semaBool;
        }
        if (isUnstrided(object)) {
            requireStride(object, "to count it");
            return context.semaError;
        }
        return lengthType(*range);
    }

    // checks a pack, [1, 2, 3], whose type is the one expected where it goes, an array or a tuple, which says each element's type, and otherwise each element's own, so [1, 2.5] is [i64, f64] and [1, 2] is arr[2, i64], with nothing converted, where an empty one needs its type from where it goes
    SemaType* checkPack(PackExpr& pack, SemaType* expected) {
        if (pack.hasRest) {
            for (auto& e : pack.elems) checkExpr(*e.value);
            engine.printError(codes::restOutsidePattern, "cherimoya requires a pack's '...' to be in a record pattern, please give every field a value, since a value can't leave its fields out", pack.span);
            return context.semaError;
        }
        // a field's value flows into it, so it's given with <-, where -> is how a record pattern says what a field matches
        for (auto& e : pack.elems) {
            if (!e.name || !e.isMatched) continue;
            std::string_view text = engine.getManager().text();
            SourceLoc at = e.name->loc + e.name->text.size();
            while (at < text.size() && text[at] == ' ') at++;
            Span arrow{at, at + 2};
            engine.printError(codes::valueFieldArrow, "cherimoya uses '<-' for a field's value instead of '->' as follows: [" + std::string(e.name->text) + " <- " + textOf(e.value->span) + "]", arrow, {}, {{"Use '<-'", {{arrow, "<-"}}}});
        }
        size_t named = std::count_if(pack.elems.begin(), pack.elems.end(), [](const Elem& e) { return e.name.has_value(); });
        if (named == pack.elems.size() && named > 0) return checkNamedPack(pack, expected, inferring);
        if (named > 0) {
            for (auto& e : pack.elems) {
                if (e.name) continue;
                engine.printError(codes::packNamesMixed, "cherimoya requires a pack's values to be all named or all unnamed, please name this one, like 'name <- " + textOf(e.value->span) + "'", e.value->span);
                break;
            }
            for (auto& e : pack.elems) checkExpr(*e.value);
            return context.semaError;
        }
        // a tuple expected where the pack goes says each element's type, where what a generic's parameters are is learned from the elements that hold them
        Inferring* infer = inferring;
        inferring = nullptr;
        if (TupleSemaType* tuple = asTuple(expected)) {
            if (pack.elems.size() != tuple->elements.size()) {
                engine.printError(codes::typeMismatch, "cherimoya expected " + std::to_string(tuple->elements.size()) + " values for '" + tuple->toString() + "', got " + std::to_string(pack.elems.size()) + " instead", pack.span);
                return context.semaError;
            }
            bool isPoisonedPack = false;
            for (size_t i = 0; i < pack.elems.size(); i++) {
                SemaType* wanted = inferredWant(tuple->elements[i], infer);
                SemaType* type = checkExpr(*pack.elems[i].value, wanted);
                if (isPoisoned(type)) { isPoisonedPack = true; continue; }
                if (wanted == nullptr) {
                    unify(tuple->elements[i], type, infer->bound);
                    wanted = inferredWant(tuple->elements[i], infer);
                    if (wanted == nullptr) continue;
                }
                if (!isCompatible(wanted, type, pack.elems[i].value.get())) {
                    mismatch(wanted, type, pack.elems[i].value->span);
                    isPoisonedPack = true;
                }
            }
            if (isPoisonedPack) return context.semaError;
            for (auto& e : pack.elems) consume(*e.value);
            return infer ? substitute(tuple, infer->bound) : tuple;
        }
        // an array expected where the pack goes, fixed or on the heap, like a borrowed input it's lent to, gives every element its type
        SemaType* element = asArray(expected) ? asArray(expected)->element : asHeapArray(expected) ? asHeapArray(expected)->element : nullptr;
        if (pack.elems.empty()) {
            if (element) return context.arrayType(element, 0);
            engine.printError(codes::packEmptyType, "cherimoya requires an empty array's type to be known, please annotate it, like '([] :: arr[0, i64])'", pack.span);
            return context.semaError;
        }
        // a pack bound where it's destructured has each element of the type its name says
        auto hinted = packHints.find(&pack);
        std::vector<SemaType*> elements;
        bool isNever = false;
        // an array whose element holds a generic's parameters, as [T, T] is, learns them from its first element
        SemaType* generic = infer ? element : nullptr;
        if (generic) element = inferredWant(generic, infer);
        for (size_t i = 0; i < pack.elems.size(); i++) {
            auto& value = *pack.elems[i].value;
            SemaType* wanted = element ? element : hinted != packHints.end() ? hinted->second[i] : nullptr;
            SemaType* type = checkExpr(value, wanted);
            if (isPoisoned(type)) return context.semaError;
            if (generic && element == nullptr) {
                unify(generic, type, infer->bound);
                element = inferredWant(generic, infer);
                if (element == nullptr) {
                    mismatch(generic, type, value.span);
                    return context.semaError;
                }
            }
            if (type == context.semaVoid) {
                engine.printError(codes::bindingVoid, "cherimoya requires a pack's element to be a value, please write it as its own statement instead", value.span);
                return context.semaError;
            }
            if (element && !isCompatible(element, type, &value)) {
                mismatch(element, type, value.span);
                return context.semaError;
            }
            isNever = isNever || type == context.semaNever;
            elements.push_back(element ? element : type);
        }
        // a pack of handles holds them, so each one moves into it
        for (auto& e : pack.elems) consume(*e.value);
        if (isNever) return context.semaNever;
        return element ? context.arrayType(element, pack.elems.size()) : context.tupleType(elements);
    }

    // checks a named pack, [x <- 1.0, y <- 2.0], which is a record: the one expected where it goes, whose fields it names in any order, with a defined product's defaults for the ones it leaves out, or otherwise its own, in the order it's written
    SemaType* checkNamedPack(PackExpr& pack, SemaType* expected, Inferring* infer = nullptr) {
        TupleSemaType* record = asTuple(expected);
        if (record && !record->isRecord()) record = nullptr;
        std::vector<std::string> names;
        bool isWrong = false;
        for (auto& e : pack.elems) {
            std::string name(e.name->text);
            if (std::find(names.begin(), names.end(), name) != names.end()) {
                engine.printError(codes::fieldsDistinct, "cherimoya requires a record's fields to have distinct names, please rename this '" + name + "'", tokSpan(*e.name));
                isWrong = true;
            }
            names.push_back(name);
        }
        if (record == nullptr) {
            std::vector<SemaType*> elements;
            for (auto& e : pack.elems) {
                SemaType* type = checkExpr(*e.value);
                isWrong = isWrong || isPoisoned(type) || type == context.semaVoid;
                elements.push_back(type);
            }
            if (isWrong) return context.semaError;
            for (auto& e : pack.elems) consume(*e.value);
            return context.recordType(elements, names);
        }
        // each value goes in its field, and a field nothing names takes its default
        PackLayout layout;
        std::vector<bool> isGiven(record->elements.size(), false);
        for (size_t i = 0; i < pack.elems.size(); i++) {
            auto& e = pack.elems[i];
            auto at = record->field(e.name->text);
            if (!at) {
                checkExpr(*e.value);
                std::string fields;
                for (size_t j = 0; j < record->names.size(); j++) fields += (j ? ", '" : "'") + record->names[j] + "'";
                engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + expected->toString() + "', which has " + fields + ", got '" + std::string(e.name->text) + "' instead", tokSpan(*e.name));
                isWrong = true;
                continue;
            }
            isGiven[*at] = true;
            layout.positions.push_back(*at);
            SemaType* wanted = inferredWant(record->elements[*at], infer);
            SemaType* type = checkExpr(*e.value, wanted);
            if (isPoisoned(type)) { isWrong = true; continue; }
            if (wanted == nullptr) {
                unify(record->elements[*at], type, infer->bound);
                wanted = inferredWant(record->elements[*at], infer);
                if (wanted == nullptr) continue;
            }
            if (!isCompatible(wanted, type, e.value.get())) {
                mismatch(wanted, type, e.value->span);
                isWrong = true;
            }
        }
        // a field it misnamed is likely one it's missing, so only a pack that names real ones is told what it left out
        for (size_t i = 0; i < isGiven.size() && !isWrong; i++) {
            if (isGiven[i]) continue;
            if (Expr* fallback = fieldDefault(expected, i)) {
                layout.defaults.push_back({i, fallback});
                continue;
            }
            engine.printError(codes::fieldMissing, "cherimoya requires every field of '" + expected->toString() + "' to have a value, please give '" + record->names[i] + "' one, like '" + record->names[i] + " <- ...'", pack.span);
            isWrong = true;
        }
        if (isWrong) return context.semaError;
        for (auto& e : pack.elems) consume(*e.value);
        packLayouts[&pack] = layout;
        return infer ? substitute(record, infer->bound) : record;
    }

    // the default a defined product gives its field, or null when it has none
    Expr* fieldDefault(SemaType* type, size_t field) {
        NamedSemaType* named = asNamed(type);
        if (named == nullptr || named->form != NamedForm::Product || named->decl->rhs == nullptr) return nullptr;
        const Type* rhs = named->decl->rhs.get();
        if (rhs->kind == TypeKind::Refined) rhs = static_cast<const RefinedType&>(*rhs).inner.get();
        if (rhs->kind != TypeKind::Record) return nullptr;
        auto& fields = static_cast<const RecordType&>(*rhs).fields;
        return field < fields.size() ? fields[field].fallback.get() : nullptr;
    }

    // checks a slice, xs[a, ..., <b], a view of the elements of an array from a up to b, whose open ends are the array's own, and gives it as an arr[T] however the array holds them, where one that skips elements or counts down waits for strided slices
    SemaType* checkSlice(IndexExpr& index) {
        auto object = checkExpr(*index.object);
        auto& range = static_cast<RangeExpr&>(*index.args[0]);
        isSliceEnds = true;
        auto bounds = checkExpr(range, context.rangeType(context.intType("i64u")));
        isSliceEnds = false;
        if (isPoisoned(object) || isPoisoned(bounds)) return context.semaError;
        auto integer = asInt(asRange(bounds)->element);
        if (!integer || integer->isSigned) {
            std::string what = integer ? "unsigned, please convert them, like 'i64u(i)'" : "unsigned integers, please use 'i64u' ends";
            engine.printError(codes::indexUnsigned, "cherimoya requires a slice's ends to be " + what, range.span);
            return context.semaError;
        }
        if (asRange(object)) {
            engine.printError(codes::rangeSlice, "cherimoya doesn't support slicing a range yet, please make a range with the ends you want", index.span);
            return context.semaError;
        }
        if (!asArray(object) && !asHeapArray(object)) {
            engine.printError(codes::indexArray, "cherimoya expected an array or a range before '[...]', got '" + object->toString() + "' instead", index.object->span);
            return context.semaError;
        }
        // a second element before the ... is a stride, which a slice can only have when it's 1
        std::vector<RangeElem*> values;
        size_t before = 0;
        for (auto& elem : range.elems) {
            if (!elem.value) {
                before = values.size();
                continue;
            }
            values.push_back(&elem);
        }
        bool isStrided = before == 2 && !(fold(*values[0]->value) && fold(*values[1]->value) && *fold(*values[1]->value) == *fold(*values[0]->value) + 1);
        // a marker that counts down, or two ends known when compiling that do, make it reversed, which is strided too
        bool isDown = std::any_of(values.begin(), values.end(), [&](RangeElem* e) {
            bool isFirst = e == values.front() && before > 0;
            return e->marker && e->marker->kind == (isFirst ? TokenKind::Lt : TokenKind::Gt);
        });
        if (before == 1 && values.size() == 2 && !values[0]->marker && !values[1]->marker) {
            auto first = fold(*values[0]->value);
            auto last = fold(*values[1]->value);
            isDown = isDown || (first && last && *first > *last);
        }
        if (isStrided || isDown) {
            engine.printError(codes::stridedSlice, "cherimoya doesn't support strided slices yet, please loop over a strided range and index the array, like 'repeat (i) <- [0, 2, ..., <" + textOf(index.object->span) + ".len()] { ... }'", index.span);
            return context.semaError;
        }
        return context.handleType(HandleKind::Array, elementOf(object));
    }

    // checks a field, p.x, which picks a record's part by its name, where a method's name written without its call is reported as that
    SemaType* checkField(IndexExpr& index) {
        if (auto qualified = qualifiedVariant(index)) return bareVariant(index, *qualified);
        auto object = checkExpr(*index.object);
        if (isPoisoned(object)) return object;
        std::string_view name = index.field->text;
        Span named = tokSpan(*index.field);
        TupleSemaType* record = asTuple(object);
        if (record && record->isRecord()) {
            if (auto at = record->field(name)) {
                tupleIndices[&index] = *at;
                return record->elements[*at];
            }
            std::string fields;
            for (size_t i = 0; i < record->names.size(); i++) fields += (i ? ", '" : "'") + record->names[i] + "'";
            engine.printError(codes::fieldUnknown, "cherimoya expected a field of '" + object->toString() + "', which has " + fields + ", got '" + std::string(name) + "' instead", named);
            return context.semaError;
        }
        if (hasMethod(object, name)) {
            engine.printError(codes::methodUncalled, "cherimoya requires a method to be called, please write '" + textOf(index.span) + "()'", index.span, {}, {{"Call it with '()'", {insertion(index.span.end, "()")}}});
            return context.semaError;
        }
        // an array's length by the name another language gives it is len, called
        if (isLengthName(name) && hasMethod(object, "len")) return unknownMethod(object, name, index.span, named, false);
        engine.printError(codes::fieldUnknown, "cherimoya expected a record before '." + std::string(name) + "', got '" + object->toString() + "' instead", index.object->span);
        return context.semaError;
    }

    // checks indexing an array, xs[i], by one unsigned integer, where a literal index is an i64u, and one into a fixed array known when the program compiles has to be below its length, and gives the element's type, or dereferencing a pointer, p[], which gives its value
    SemaType* checkIndex(IndexExpr& index) {
        // a name matched with -> only takes a variant's payload apart in a pattern
        for (size_t i = 0; i < index.names.size(); i++) {
            if (!index.names[i]) continue;
            auto& name = *index.names[i];
            engine.printError(codes::indexUnnamed, "cherimoya requires index arguments to be unnamed, please remove '" + std::string(name.text) + " ->'", tokSpan(name), {}, {{"Remove '" + std::string(name.text) + " ->'", {{Span{name.loc, index.args[i]->span.start}, ""}}}});
        }
        if (index.field) return checkField(index);
        if (isSlice(index)) return checkSlice(index);
        // other languages count from the end with a negative index
        if (index.args.size() == 1 && index.args[0]->kind == ExprKind::Unary) {
            auto& unary = static_cast<UnaryExpr&>(*index.args[0]);
            if (unary.op.kind == TokenKind::Minus && unary.operand->kind == ExprKind::IntLiteral) {
                checkExpr(*index.object);
                std::string object = textOf(index.object->span);
                std::string written = object + ".len() - " + textOf(unary.operand->span);
                engine.printError(codes::negativeIndex, "cherimoya uses 'xs[xs.len() - 1]' for the last element instead of 'xs[-1]' as follows: " + object + "[" + written + "]", unary.span, {},
                    {{"Write '" + written + "'", {{unary.span, written}}}});
                return context.semaError;
            }
        }
        auto object = checkExpr(*index.object);
        if (index.args.empty()) {
            if (isPoisoned(object)) return object;
            if (!asPointer(object)) {
                engine.printError(codes::derefPointer, "cherimoya expected a pointer before '[]', got '" + object->toString() + "' instead", index.object->span);
                return context.semaError;
            }
            return asPointer(object)->element;
        }
        std::vector<SemaType*> positions;
        for (auto& arg : index.args) positions.push_back(checkExpr(*arg, context.intType("i64u")));
        if (isPoisoned(object)) return object;
        auto array = asArray(object);
        auto heap = asHeapArray(object);
        auto range = asRange(object);
        // a tuple's index picks the element, whose type is known only when the index is
        if (TupleSemaType* tuple = asTuple(object)) {
            if (index.args.size() != 1 || isPoisoned(positions[0])) return index.args.size() == 1 ? positions[0] : context.semaError;
            auto value = fold(*index.args[0]);
            if (!value) {
                engine.printError(codes::tupleIndex, "cherimoya requires a tuple's index to be known when the program compiles, please write a number, like '" + textOf(index.object->span) + "[0]', since its elements have different types", index.args[0]->span);
                return context.semaError;
            }
            if (*value >= tuple->elements.size()) {
                engine.printError(codes::indexBounds, "cherimoya expected an index below " + std::to_string(tuple->elements.size()) + " into '" + textOf(index.object->span) + "', got " + std::to_string(*value) + " instead", index.args[0]->span);
                return context.semaError;
            }
            tupleIndices[&index] = *value;
            return tuple->elements[*value];
        }
        if (!array && !heap && !range) {
            engine.printError(codes::indexArray, "cherimoya expected an array or a range before '[...]', got '" + object->toString() + "' instead", index.object->span);
            return context.semaError;
        }
        if (index.args.size() != 1) {
            engine.printError(codes::indexCount, "cherimoya expected 1 index into an array, got " + std::to_string(index.args.size()) + " instead", index.span);
            return context.semaError;
        }
        auto position = positions[0];
        auto& at = *index.args[0];
        if (isPoisoned(position)) return position;
        auto integer = asInt(position);
        if (!integer) {
            engine.printError(codes::indexInteger, "cherimoya expected an unsigned integer as an index, got '" + position->toString() + "' instead", at.span);
            return context.semaError;
        }
        if (integer->isSigned) {
            engine.printError(codes::indexUnsigned, "cherimoya requires an index to be unsigned, please convert it, like 'i64u(" + textOf(at.span) + ")'", at.span, {},
                {{"Convert it with 'i64u(...)'", {insertion(at.span.start, "i64u("), insertion(at.span.end, ")")}}});
            return context.semaError;
        }
        if (range) {
            if (!isUnstrided(*index.object)) return range->element;
            requireStride(*index.object, "to index it");
            return context.semaError;
        }
        if (!array) return heap->element;
        // a constant index past the end is caught here, but an array sized by a comptime integer only has a size in each copy, where it's checked when the program runs, like any other index
        if (auto value = fold(at); value && !array->sizeParam && copying == 0 && *value >= array->size) {
            engine.printError(codes::indexBounds, "cherimoya expected an index below " + std::to_string(array->size) + " into '" + textOf(index.object->span) + "', got " + std::to_string(*value) + " instead", at.span);
            return context.semaError;
        }
        return array->element;
    }

    // a function's signature: each input's type, as it's passed, then what it yields
    FunctionSemaType* signatureOf(FnDecl& fn) {
        std::vector<SemaType*> signature;
        for (auto& p : fn.inputs) {
            isResolvingInput = true;
            if (p.type) habitSpan = Span{p.name.loc, p.type->span.end};
            auto type = p.type ? resolveType(*p.type) : nullptr;
            habitSpan.reset();
            isResolvingInput = false;
            if (type == nullptr) {
                engine.printError(codes::signatureTyped, "cherimoya requires every parameter to have a type, please write '" + std::string(p.name.text) + " :: i64'", tokSpan(p.name));
                type = context.semaError;
            }
            signature.push_back(passedAs(p, type));
        }
        signature.push_back(outputType(fn));
        return context.functionType(signature);
    }

    // a view is passed as the address of what it views, which its signature says, and so is an input of an owning type, which borrows it, since it's a view without saying so
    SemaType* passedAs(const Param& p, SemaType* type) {
        if (isPoisoned(type)) return type;
        bool isBorrowed = owns(type) && !isTaking(p);
        return modeOf(p.type.get()) == TokenKind::KwPeek || isBorrowed ? context.viewType(type) : type;
    }

    // whether a function is a generic's definition, which takes type parameters, rather than one of its copies
    bool isGeneric(const FnDecl& fn) const {
        return genericParams.count(&fn) > 0 && copyOf.count(&fn) == 0;
    }

    // declares a generic function's parameters, and the statements it's declared in
    void declareGeneric(FnDecl& fn, const void* statements) {
        genericParams[&fn] = declareParams(fn.generics);
        declaredIn[&fn] = statements;
    }

    // declares a generic function's or type's parameters, each a type its body knows nothing about or a comptime integer whose value it doesn't know, where what a parameter can't have yet is reported
    std::vector<Symbol*> declareParams(const std::vector<GenericParam>& generics) {
        std::vector<Symbol*> params;
        for (auto& param : generics) {
            if (param.fallback) unsupported(codes::genericBounds, "defaults for a generic's parameters", param.fallback->type ? param.fallback->type->span : param.fallback->value->span);
            // [N :: i64u] is a comptime integer, since its one bound names an integer type
            IntSemaType* integer = nullptr;
            if (param.bounds.size() == 1 && param.bounds[0]->kind == TypeKind::Named) {
                auto& named = static_cast<const NamedType&>(*param.bounds[0]);
                if (named.path.size() == 1 && named.args.empty()) {
                    integer = context.intType(named.path[0].text);
                }
            }
            // an immutable value of that type, with what stands for its value in a type like arr[N, T]
            if (integer) {
                Symbol* integerSymbol = makeSymbol(param.name.text, SymbolKind::Binding, integer, {false}, tokSpan(param.name));
                sizeParams[integerSymbol] = context.paramType(param.name.text);
                params.push_back(integerSymbol);
                continue;
            }
            // any other bound waits for protocols, and the parameter is a type anyway, so the rest of the generic is still checked
            if (!param.bounds.empty()) unsupported(codes::genericBounds, "bounds on a generic's parameters", {param.bounds.front()->span.start, param.bounds.back()->span.end});
            params.push_back(makeSymbol(param.name.text, SymbolKind::Type, context.paramType(param.name.text), {false}, tokSpan(param.name)));
        }
        return params;
    }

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
            body();
        });
    }

    // the type a definition names, which a type parameter isn't, since it could be any type
    SemaType* definedType(std::string_view name) {
        SemaType* type = scope->lookupType(name);
        return asNamed(type) ? type : nullptr;
    }

    // the brackets of a generic's call with its types written, f[i64](x), or null for any other callee
    IndexExpr* writtenTypes(Expr& callee) {
        if (callee.kind != ExprKind::Index) return nullptr;
        auto& index = static_cast<IndexExpr&>(callee);
        if (index.object->kind != ExprKind::Identifier) return nullptr;
        Symbol* found = scope->lookup(static_cast<IdentifierExpr&>(*index.object).name);
        return found && found->kind == SymbolKind::Function && found->function ? &index : nullptr;
    }

    // the type written between a generic's brackets: a built-in type, a defined type or a type parameter by its name, or null where it's anything else, which is reported
    SemaType* typeArgument(Expr& arg, std::string_view generic) {
        if (arg.kind == ExprKind::TypeExpr) return resolveType(*static_cast<TypeExprExpr&>(arg).typeExpr);
        if (arg.kind == ExprKind::Identifier) {
            auto& id = static_cast<IdentifierExpr&>(arg);
            if (Symbol* defined = scope->lookupTypeSymbol(id.name)) {
                uses.push_back({id.span, defined, false});
                return defined->type;
            }
        }
        engine.printError(codes::typeArgument, "cherimoya expected a type between the brackets of '" + std::string(generic) + "[...]', got '" + textOf(arg.span) + "' instead", arg.span);
        return nullptr;
    }


    // what a pack's element is expected to be, its type with what's been learned in place of the parameters, or nothing while it still holds one that hasn't
    SemaType* inferredWant(SemaType* type, Inferring* infer) {
        if (infer == nullptr) return type;
        SemaType* known = substitute(type, infer->bound);
        return holdsParam(known, &infer->params) ? nullptr : known;
    }

    // what stands for each of a generic type's parameters
    std::unordered_set<const SemaType*> paramsOf(NamedSemaType* generic) {
        std::unordered_set<const SemaType*> params;
        for (Symbol* param : typeParams[generic]) params.insert(param->kind == SymbolKind::Type ? param->type : sizeParams[param]);
        return params;
    }

    // the copy of a generic type what's been learned asks for, or the error type where a parameter is still unknown, which is reported with how to say it, where made is the value being made, like 'Nil'
    SemaType* copyFrom(NamedSemaType* generic, const Given& bound, const std::string& made, Span span) {
        std::vector<TypeArg> args;
        std::string example = generic->name + "[";
        auto& params = typeParams[generic];
        for (size_t i = 0; i < params.size(); i++) example += (i ? ", " : "") + std::string(params[i]->kind == SymbolKind::Type ? "i64" : "3");
        example += "]";
        for (Symbol* param : params) {
            if (param->kind == SymbolKind::Type) {
                if (auto found = bound.types.find(param->type); found != bound.types.end()) {
                    args.push_back({found->second, 0, nullptr});
                    continue;
                }
            } else if (auto found = bound.sizes.find(sizeParams[param]); found != bound.sizes.end()) {
                args.push_back({nullptr, found->second.value, found->second.param});
                continue;
            }
            engine.printError(codes::typeArgumentKnown, "cherimoya requires '" + std::string(param->name) + "' to be known to make '" + made + "', please say which '" + generic->toString() + "' it is, like '(" + (made.find(" <- ") == std::string::npos ? made : "(" + made + ")") + " :: " + example + ")', since nothing it holds or is expected to be says what it is", span);
            return context.semaError;
        }
        return typeCopy(generic, args);
    }

    // a comptime integer as it's written, as its type reads it, so a signed one can be below 0, or the parameter it is
    std::string sizeText(const Symbol& param, Size size) {
        if (size.param) return size.param->toString();
        return static_cast<IntSemaType*>(param.type)->isSigned ? std::to_string(static_cast<int64_t>(size.value)) : std::to_string(size.value);
    }

    // runs a resolution of a generic type's definition in a scope that names its parameters
    template <typename F>
    void withTypeParams(NamedSemaType* generic, F body) {
        inScope(generic->decl->span, [&] {
            for (Symbol* param : typeParams[generic]) {
                if (param->kind == SymbolKind::Type) scope->insertType(param);
                else scope->insert(param);
            }
            body();
        });
    }

    // what a copy of a generic type gives each of its parameters
    Given givenFor(NamedSemaType* generic, const std::vector<TypeArg>& args) {
        Given given;
        auto& params = typeParams[generic];
        for (size_t i = 0; i < params.size() && i < args.size(); i++) {
            if (params[i]->kind == SymbolKind::Type) given.types[params[i]->type] = args[i].type;
            else given.sizes[sizeParams[params[i]]] = Size{args[i].value, args[i].size};
        }
        return given;
    }

    // the copy of a generic type given these arguments, which is the generic itself when they're its own parameters, and is made once, before what it's made of, so a type that holds itself finds its copy already there
    NamedSemaType* typeCopy(NamedSemaType* generic, const std::vector<TypeArg>& args) {
        if (args == generic->args) return generic;
        auto key = std::make_pair(generic, args);
        if (auto found = typeCopies.find(key); found != typeCopies.end()) return found->second;
        auto& params = typeParams[generic];
        std::string name = generic->name + "[";
        for (size_t i = 0; i < args.size(); i++) name += (i ? ", " : "") + (args[i].type ? args[i].type->toString() : sizeText(*params[i], Size{args[i].value, args[i].size}));
        NamedSemaType* copy = context.namedType(name + "]", generic->form, generic->decl);
        copy->origin = generic;
        copy->args = args;
        copy->symbol = generic->symbol;
        typeCopies.emplace(key, copy);
        if (generic->base) resolveCopy(copy);
        else pendingTypes.push_back(copy);
        return copy;
    }

    // what a copy of a generic type is made of, its generic's definition with what it was given in place of its parameters, where types that hold each other with ever bigger arguments would never end
    void resolveCopy(NamedSemaType* copy) {
        if (copyDepth >= 64) {
            if (!isCopyTooDeep) unsupported(codes::genericTypes, "generic types that hold each other with other arguments", tokSpan(copy->decl->name));
            isCopyTooDeep = true;
            copy->base = context.semaError;
            return;
        }
        copyDepth++;
        copy->base = substitute(copy->origin->base, givenFor(copy->origin, copy->args));
        copyDepth--;
    }

    // the copy a generic type's name and brackets ask for, Box[i64], where each type parameter takes a type, and each comptime integer a value the program knows when it compiles, or inside another generic, its own comptime integer
    SemaType* resolveTypeCopy(NamedSemaType* generic, const NamedType& named) {
        auto& params = typeParams[generic];
        std::string name(named.path[0].text);
        // the example gives a type for each type parameter and a number for each comptime integer
        if (named.args.size() != params.size()) {
            std::string example = name + "[";
            for (size_t i = 0; i < params.size(); i++) example += (i ? ", " : "") + std::string(params[i]->kind == SymbolKind::Type ? "i64" : "3");
            engine.printError(codes::typeArgumentCount, "cherimoya requires '" + generic->toString() + "' to be given its parameters, please write them, like '" + example + "]'", named.span);
            return context.semaError;
        }
        std::vector<TypeArg> args;
        for (size_t i = 0; i < params.size(); i++) {
            auto& arg = named.args[i];
            Span span = arg.type ? arg.type->span : arg.value->span;
            if (params[i]->kind == SymbolKind::Type) {
                if (!arg.type) {
                    engine.printError(codes::typeArgument, "cherimoya expected a type for '" + std::string(params[i]->name) + "' between the brackets of '" + name + "[...]', got '" + textOf(span) + "' instead", span);
                    return context.semaError;
                }
                SemaType* type = resolveType(*arg.type);
                if (type == nullptr || isPoisoned(type)) return context.semaError;
                args.push_back({type, 0, nullptr});
                continue;
            }
            // a bare name is read as a type, so a comptime integer or a constant written by name is found here
            if (arg.type) {
                const NamedType* bare = arg.type->kind == TypeKind::Named ? &static_cast<const NamedType&>(*arg.type) : nullptr;
                Symbol* symbol = bare && bare->path.size() == 1 && bare->args.empty() ? scope->lookup(bare->path[0].text) : nullptr;
                if (auto found = sizeParams.find(symbol); symbol && found != sizeParams.end()) {
                    uses.push_back({span, symbol, false});
                    if (symbol->type != params[i]->type) {
                        mismatch(params[i]->type, symbol->type, span);
                        return context.semaError;
                    }
                    args.push_back({nullptr, 0, found->second});
                    continue;
                }
                // a constant is known before its symbol is, since constants are hoisted for signatures like this one
                if (auto value = bare ? scope->lookupConstant(bare->path[0].text) : std::nullopt) {
                    if (symbol) uses.push_back({span, symbol, false});
                    args.push_back({nullptr, *value, nullptr});
                    continue;
                }
                engine.printError(codes::typeArgument, "cherimoya expected a value for '" + std::string(params[i]->name) + "' between the brackets of '" + name + "[...]', got the type '" + textOf(span) + "' instead", span);
                return context.semaError;
            }
            auto value = comptimeValue(*arg.value, *params[i], name);
            if (!value) return context.semaError;
            args.push_back({nullptr, *value, nullptr});
        }
        // inside its own definition, a generic type only names itself with its own parameters, List[T] in List[T], since List[arr[T]] would make each copy need a bigger one
        if (generic == definingType && args != generic->args) {
            unsupported(codes::genericTypes, "a generic type holding itself with other arguments", named.span);
            return context.semaError;
        }
        return typeCopy(generic, args);
    }

    // the value written between a generic's brackets for a comptime integer, checked as its parameter's type, so a literal that doesn't fit is reported the way it is anywhere, and folded, where a negative one is kept as its type's bits, the way the copy's constant holds it, or nothing where it's reported
    std::optional<uint64_t> comptimeValue(Expr& arg, const Symbol& param, std::string_view generic) {
        std::string name(param.name);
        // a type where a value goes, zeros[i64, i64], is reported as one, rather than as a value it isn't
        bool isType = arg.kind == ExprKind::TypeExpr || (arg.kind == ExprKind::Identifier && scope->lookupTypeSymbol(static_cast<IdentifierExpr&>(arg).name) && !scope->lookup(static_cast<IdentifierExpr&>(arg).name));
        if (isType) {
            engine.printError(codes::typeArgument, "cherimoya expected a value for '" + name + "' between the brackets of '" + std::string(generic) + "[...]', got the type '" + textOf(arg.span) + "' instead", arg.span);
            return std::nullopt;
        }
        SemaType* type = checkExpr(arg, param.type);
        if (isPoisoned(type)) return std::nullopt;
        if (!isCompatible(param.type, type, &arg)) {
            mismatch(param.type, type, arg.span);
            return std::nullopt;
        }
        bool isNegated = arg.kind == ExprKind::Unary && static_cast<UnaryExpr&>(arg).op.kind == TokenKind::Minus;
        auto value = fold(isNegated ? *static_cast<UnaryExpr&>(arg).operand : arg);
        if (!value) {
            engine.printError(codes::comptimeKnown, "cherimoya requires '" + name + "' to be known when the program compiles, please write an integer literal or an immutable binding of one, like '" + std::string(generic) + "[3]'", arg.span);
            return std::nullopt;
        }
        return isNegated ? uint64_t(0) - *value : *value;
    }

    // a type with the types a generic was given in place of its parameters
    SemaType* substitute(SemaType* type, const Given& given) {
        if (type == nullptr || given.empty()) return type;
        switch (type->kind) {
            case SemaTypeKind::Param: {
                auto found = given.types.find(type);
                return found == given.types.end() ? type : found->second;
            }
            // an array sized by a comptime integer takes the size it was given, which is a number, or inside another generic, that generic's own parameter
            case SemaTypeKind::Array: {
                auto& array = static_cast<ArraySemaType&>(*type);
                SemaType* element = substitute(array.element, given);
                if (!array.sizeParam) return context.arrayType(element, array.size);
                auto found = given.sizes.find(array.sizeParam);
                if (found == given.sizes.end()) return context.sizedArrayType(element, array.sizeParam);
                return found->second.param ? context.sizedArrayType(element, found->second.param) : context.arrayType(element, found->second.value);
            }
            case SemaTypeKind::Handle: {
                auto& handle = static_cast<HandleSemaType&>(*type);
                return context.handleType(handle.handle, substitute(handle.element, given));
            }
            case SemaTypeKind::View:
                return context.viewType(substitute(static_cast<ViewSemaType&>(*type).viewed, given));
            case SemaTypeKind::Address:
                return context.addressType(substitute(static_cast<AddressSemaType&>(*type).named, given));
            case SemaTypeKind::Range:
                return context.rangeType(substitute(static_cast<RangeSemaType&>(*type).element, given));
            case SemaTypeKind::Tuple: {
                auto& tuple = static_cast<TupleSemaType&>(*type);
                std::vector<SemaType*> elements;
                for (SemaType* element : tuple.elements) elements.push_back(substitute(element, given));
                return tuple.names.empty() ? context.tupleType(elements) : context.recordType(elements, tuple.names);
            }
            // a generic sum's definition holds its parameters in its variants, and its copies hold what they were given
            case SemaTypeKind::Sum: {
                auto& sum = static_cast<SumSemaType&>(*type);
                if (sum.isMaybe()) return context.maybeType(substitute(sum.some, given), substitute(sum.none, given));
                if (!holdsParam(type)) return type;
                std::vector<SumVariant> variants = sum.variants;
                for (auto& variant : variants) {
                    for (SemaType*& element : variant.elements) element = substitute(element, given);
                }
                return context.sumType(std::move(variants));
            }
            // a generic type, or a copy of one inside another generic, is the copy given what its arguments become
            case SemaTypeKind::Named: {
                auto& named = static_cast<NamedSemaType&>(*type);
                if (named.form == NamedForm::Some) return context.someType(substitute(named.base, given));
                if (named.args.empty()) return type;
                std::vector<TypeArg> args;
                for (const TypeArg& arg : named.args) {
                    auto found = arg.size ? given.sizes.find(arg.size) : given.sizes.end();
                    if (arg.type) args.push_back({substitute(arg.type, given), 0, nullptr});
                    else if (found != given.sizes.end()) args.push_back({nullptr, found->second.value, found->second.param});
                    else args.push_back(arg);
                }
                return typeCopy(named.origin ? named.origin : &named, args);
            }
            case SemaTypeKind::Function: {
                auto& fn = static_cast<FunctionSemaType&>(*type);
                std::vector<SemaType*> signature;
                for (SemaType* param : fn.params) signature.push_back(substitute(param, given));
                signature.push_back(substitute(fn.returns, given));
                return context.functionType(signature);
            }
            default:
                return type;
        }
    }

    // whether a type holds a type parameter anywhere in it, so it isn't known until a generic's copy is, or one of only these, when they're given
    bool holdsParam(SemaType* type, const std::unordered_set<const SemaType*>* only = nullptr) {
        if (type == nullptr) return false;
        switch (type->kind) {
            case SemaTypeKind::Param:
                return only == nullptr || only->count(type) > 0;
            case SemaTypeKind::Array:
                return isSizeParam(static_cast<ArraySemaType&>(*type).sizeParam, only) || holdsParam(static_cast<ArraySemaType&>(*type).element, only);
            case SemaTypeKind::Handle:
                return holdsParam(static_cast<HandleSemaType&>(*type).element, only);
            case SemaTypeKind::View:
                return holdsParam(static_cast<ViewSemaType&>(*type).viewed, only);
            case SemaTypeKind::Address:
                return holdsParam(static_cast<AddressSemaType&>(*type).named, only);
            case SemaTypeKind::Range:
                return holdsParam(static_cast<RangeSemaType&>(*type).element, only);
            case SemaTypeKind::Tuple: {
                auto& elements = static_cast<TupleSemaType&>(*type).elements;
                return std::any_of(elements.begin(), elements.end(), [&](SemaType* element) { return holdsParam(element, only); });
            }
            case SemaTypeKind::Sum: {
                auto& sum = static_cast<SumSemaType&>(*type);
                if (sum.isMaybe()) return holdsParam(sum.some, only) || holdsParam(sum.none, only);
                for (auto& variant : sum.variants) {
                    if (std::any_of(variant.elements.begin(), variant.elements.end(), [&](SemaType* element) { return holdsParam(element, only); })) return true;
                }
                return false;
            }
            // a generic type holds its own parameters, and a copy holds them where what it was given does
            case SemaTypeKind::Named: {
                auto& named = static_cast<NamedSemaType&>(*type);
                if (named.form == NamedForm::Some) return holdsParam(named.base, only);
                return std::any_of(named.args.begin(), named.args.end(), [&](const TypeArg& arg) { return isSizeParam(arg.size, only) || holdsParam(arg.type, only); });
            }
            case SemaTypeKind::Function: {
                auto& fn = static_cast<FunctionSemaType&>(*type);
                return holdsParam(fn.returns, only) || std::any_of(fn.params.begin(), fn.params.end(), [&](SemaType* param) { return holdsParam(param, only); });
            }
            default:
                return false;
        }
    }

    // whether what stands for a comptime integer is one of those asked about, or any when nothing is
    bool isSizeParam(const ParamSemaType* size, const std::unordered_set<const SemaType*>* only) {
        return size && (only == nullptr || only->count(size) > 0);
    }

    // whether a type could be an input's type holding parameters, part by part, where a parameter fits anything, so an argument that doesn't fit can't be what decides it
    bool fits(SemaType* param, SemaType* actual) {
        param = unview(param);
        actual = unview(actual);
        if (asParam(param) || isPoisoned(actual)) return true;
        if (asMaybe(param) && !asNamed(param)) return true;
        if (ArraySemaType* array = asArray(param)) {
            ArraySemaType* given = asArray(actual);
            return given && (array->sizeParam || given->sizeParam || array->size == given->size) && fits(array->element, given->element);
        }
        if (HandleSemaType* handle = asHandle(param)) {
            if (HandleSemaType* given = asHandle(actual)) return given->handle == handle->handle && fits(handle->element, given->element);
            ArraySemaType* array = asArray(actual);
            return array && handle->handle == HandleKind::Array && fits(handle->element, array->element);
        }
        if (TupleSemaType* tuple = asTuple(param)) {
            TupleSemaType* given = asTuple(actual);
            if (given == nullptr || given->elements.size() != tuple->elements.size()) return asArray(actual) && asArray(actual)->size == tuple->elements.size();
            for (size_t i = 0; i < tuple->elements.size(); i++) {
                if (!fits(tuple->elements[i], given->elements[i])) return false;
            }
            return true;
        }
        if (RangeSemaType* range = asRange(param)) return asRange(actual) && fits(range->element, asRange(actual)->element);
        // a copy of a generic type holding parameters only fits a copy of the same generic, whose arguments fit
        if (NamedSemaType* named = asNamed(param); named && named->form != NamedForm::Some && holdsParam(param)) {
            NamedSemaType* given = asNamed(actual);
            if (given == nullptr || originOf(given) != originOf(named) || given->args.size() != named->args.size()) return false;
            for (size_t i = 0; i < named->args.size(); i++) {
                if (named->args[i].type && !fits(named->args[i].type, given->args[i].type)) return false;
            }
            return true;
        }
        return true;
    }

    // the generic type a copy comes from, or the type itself when it isn't a copy
    NamedSemaType* originOf(NamedSemaType* named) {
        return named->origin ? named->origin : named;
    }

    // works out the type parameters an input's type holds from the type of what it's given, matching them part by part, where the first type a parameter meets is its, and what doesn't fit is reported once the call is checked against them
    void unify(SemaType* param, SemaType* actual, Given& bound) {
        if (param == nullptr || actual == nullptr || isPoisoned(actual) || actual == context.semaNever) return;
        param = unview(param);
        actual = unview(actual);
        if (asParam(param)) {
            bound.types.emplace(param, actual);
            return;
        }
        // a value flows into a Maybe of it, and a Some is the value it holds
        if (SumSemaType* maybe = asMaybe(param); maybe && !asNamed(param)) {
            if (SumSemaType* given = asMaybe(actual); given && !asNamed(actual)) {
                unify(maybe->some, given->some, bound);
                unify(maybe->none, given->none, bound);
                return;
            }
            NamedSemaType* some = asNamed(actual);
            return unify(maybe->some, some && some->form == NamedForm::Some ? some->base : actual, bound);
        }
        if (asNamed(param) || asNamed(actual)) {
            NamedSemaType* p = asNamed(param);
            NamedSemaType* a = asNamed(actual);
            if (p && a && p->form == NamedForm::Some && a->form == NamedForm::Some) unify(p->base, a->base, bound);
            // two copies of one generic type match argument by argument, Box[T] against Box[i64]
            if (p && a && !p->args.empty() && originOf(p) == originOf(a) && p->args.size() == a->args.size()) {
                for (size_t i = 0; i < p->args.size(); i++) {
                    if (p->args[i].type) unify(p->args[i].type, a->args[i].type, bound);
                    else if (p->args[i].size) bound.sizes.emplace(p->args[i].size, Size{a->args[i].value, a->args[i].size});
                }
            }
            return;
        }
        switch (param->kind) {
            case SemaTypeKind::Array: {
                auto* paramArray = asArray(param);
                auto* actualArray = asArray(actual);
                if (actualArray) {
                    if (paramArray->sizeParam) {
                        Size size = actualArray->sizeParam ? Size{0, actualArray->sizeParam} : Size{actualArray->size, nullptr};
                        bound.sizes.emplace(paramArray->sizeParam, size);
                    }
                    unify(paramArray->element, actualArray->element, bound);
                }
                break;
            }
            case SemaTypeKind::Handle: {
                auto& handle = static_cast<HandleSemaType&>(*param);
                // a fixed array is lent to an input that borrows an arr[T]
                if (HandleSemaType* given = asHandle(actual); given && given->handle == handle.handle) unify(handle.element, given->element, bound);
                else if (ArraySemaType* array = asArray(actual); array && handle.handle == HandleKind::Array) unify(handle.element, array->element, bound);
                break;
            }
            case SemaTypeKind::Address:
                if (actual->kind == SemaTypeKind::Address) unify(static_cast<AddressSemaType&>(*param).named, static_cast<AddressSemaType&>(*actual).named, bound);
                break;
            case SemaTypeKind::Range:
                if (RangeSemaType* given = asRange(actual)) unify(static_cast<RangeSemaType&>(*param).element, given->element, bound);
                break;
            case SemaTypeKind::Tuple: {
                auto& elements = static_cast<TupleSemaType&>(*param).elements;
                if (TupleSemaType* given = asTuple(actual); given && given->elements.size() == elements.size()) {
                    for (size_t i = 0; i < elements.size(); i++) unify(elements[i], given->elements[i], bound);
                } else if (ArraySemaType* array = asArray(actual); array && array->size == elements.size()) {
                    for (SemaType* element : elements) unify(element, array->element, bound);
                }
                break;
            }
            case SemaTypeKind::Function:
                if (actual->kind == SemaTypeKind::Function) {
                    auto& fn = static_cast<FunctionSemaType&>(*param);
                    auto& given = static_cast<FunctionSemaType&>(*actual);
                    if (given.params.size() != fn.params.size()) break;
                    for (size_t i = 0; i < fn.params.size(); i++) unify(fn.params[i], given.params[i], bound);
                    unify(fn.returns, given.returns, bound);
                }
                break;
            default:
                break;
        }
    }

    // the signature a generic's call has once its types are worked out: those written between its brackets, then those its arguments give, checked in order so one whose input is already known is checked against it, where what's written right there goes after the type the value is expected to be, a type nothing decides is reported, and a call with every type known calls the generic's copy for them
    FunctionSemaType* specialize(IdentifierExpr& name, IndexExpr* written, Symbol& generic, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots, SemaType* expected, Span span, size_t errorsBefore) {
        const FnDecl& fn = *generic.function;
        auto& params = genericParams[&fn];
        Given bound;
        if (written) {
            auto& given = written->args;
            if (given.size() > params.size()) {
                std::string many = params.size() == 1 ? "1 type" : std::to_string(params.size()) + " types";
                Span extra{given[params.size() - 1]->span.end, given.back()->span.end};
                if (params.empty()) extra = written->args.front()->span;
                engine.printError(codes::typeArgumentCount, "cherimoya requires '" + std::string(name.name) + "' to be given at most " + many + ", please remove '" + textOf(Span{given[params.size()]->span.start, given.back()->span.end}) + "'", Span{given[params.size()]->span.start, given.back()->span.end}, {}, {{"Remove the extra types", {{extra, ""}}}});
                return nullptr;
            }
            for (size_t i = 0; i < given.size(); i++) {
                // a comptime integer takes a value, and a type parameter a type
                if (params[i]->kind != SymbolKind::Type) {
                    auto value = comptimeValue(*given[i], *params[i], name.name);
                    if (!value) return nullptr;
                    bound.sizes[sizeParams[params[i]]] = Size{*value, nullptr};
                    continue;
                }
                SemaType* type = typeArgument(*given[i], name.name);
                if (type == nullptr) return nullptr;
                given[i]->type = type;
                bound.types[params[i]->type] = type;
            }
        }
        // a value written right there takes its type from where it goes, so the other arguments decide first, then the type the call's value is expected to be, then literals and packs, which have a type of their own when nothing decides, and last variants, which don't, and an argument that's already wrong decides nothing, so a type it leaves unknown isn't reported again
        bool isPoisonedArg = false;
        auto tier = [&](const Expr& e) {
            if (isVariantName(e)) return 2;
            return isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::Range || e.kind == ExprKind::StringLiteral ? 1 : 0;
        };
        for (int each : {0, 1, 2}) {
            if (each == 1 && expected && !isPoisoned(expected)) unify(substitute(unview(signature.returns), bound), expected, bound);
            for (size_t i = 0; i < args.size(); i++) {
                if (!slots[i] || args[i].value->type || tier(*args[i].value) != each) continue;
                SemaType* input = substitute(unview(signature.params[*slots[i]]), bound);
                if (!holdsParam(input)) continue;
                SemaType* actual = checkExpr(*args[i].value);
                isPoisonedArg = isPoisonedArg || isPoisoned(actual);
                unify(input, actual, bound);
            }
        }
        // each parameter's type or value, where one nothing decides is reported with an example that writes them all
        auto isKnown = [&](Symbol* param) { return param->kind == SymbolKind::Type ? bound.types.count(param->type) > 0 : bound.sizes.count(sizeParams[param]) > 0; };
        std::vector<std::pair<SemaType*, uint64_t>> given;
        bool isInGeneric = false;
        for (Symbol* param : params) {
            if (!isKnown(param)) {
                if (isPoisonedArg || engine.errorCount() > errorsBefore) return nullptr;
                // an argument that couldn't say what it is, since it doesn't fit its input at all, like a bool given to an arr[N, T], is the mistake
                for (size_t i = 0; i < args.size(); i++) {
                    if (!slots[i] || !args[i].value->type) continue;
                    SemaType* input = substitute(unview(signature.params[*slots[i]]), bound);
                    if (!holdsParam(input) || fits(input, args[i].value->type)) continue;
                    mismatch(input, args[i].value->type, args[i].value->span);
                    return nullptr;
                }
                std::string example = std::string(name.name) + "[";
                for (size_t i = 0; i < params.size(); i++) {
                    std::string shown = params[i]->kind == SymbolKind::Type ? "i64" : "1";
                    if (isKnown(params[i])) shown = params[i]->kind == SymbolKind::Type ? bound.types[params[i]->type]->toString() : sizeText(*params[i], bound.sizes[sizeParams[params[i]]]);
                    example += (i ? ", " : "") + shown;
                }
                example += "](" + std::string(args.empty() ? "" : "...") + ")";
                engine.printError(codes::typeArgumentKnown, "cherimoya requires '" + std::string(param->name) + "' to be known to call '" + std::string(name.name) + "', please write it, like '" + example + "', since nothing given to it or expected of it says what it is", name.span);
                return nullptr;
            }
            if (param->kind != SymbolKind::Type) {
                Size size = bound.sizes[sizeParams[param]];
                isInGeneric = isInGeneric || size.param != nullptr;
                given.push_back({nullptr, size.value});
                continue;
            }
            SemaType* type = bound.types[param->type];
            if (isPoisoned(type)) return nullptr;
            isInGeneric = isInGeneric || holdsParam(type);
            given.push_back({type, 0});
        }
        // inside a generic, a call given one of its parameters is checked against them, and each of its copies calls a copy
        if (isInGeneric) return static_cast<FunctionSemaType*>(substitute(&signature, bound));
        Symbol* copy = instantiate(generic, given, span);
        name.decl = copy;
        return static_cast<FunctionSemaType*>(copy->type);
    }

    // the copy of a generic for some types, made the first time it's asked for, which is the generic parsed again from its tokens and checked at the end of the statements the generic is declared in, with its type parameters naming the types, and named for them, like 'first[i64]'
    Symbol* instantiate(Symbol& generic, const std::vector<std::pair<SemaType*, uint64_t>>& given, Span at) {
        const FnDecl& fn = *generic.function;
        auto& params = genericParams[&fn];
        auto key = std::make_pair(&fn, given);
        if (auto found = instances.find(key); found != instances.end()) return found->second;
        std::unique_ptr<FnDecl> copy;
        engine.muted([&] { copy = Parser(*fn.tokens, engine).reparse(fn); });
        std::string name = std::string(fn.name.text) + "[";
        Given bound;
        for (size_t i = 0; i < params.size(); i++) {
            bool isType = params[i]->kind == SymbolKind::Type;
            if (isType) bound.types[params[i]->type] = given[i].first;
            else bound.sizes[sizeParams[params[i]]] = Size{given[i].second, nullptr};
            name += (i ? ", " : "") + (isType ? given[i].first->toString() : sizeText(*params[i], Size{given[i].second, nullptr}));
        }
        copyNames.push_back(name + "]");
        // the copy's inputs are passed as their types are, so a T that's an i64 is passed as one, rather than lent the way an owning T is
        auto& signature = static_cast<FunctionSemaType&>(*generic.type);
        std::vector<SemaType*> passed;
        for (size_t i = 0; i < signature.params.size(); i++) passed.push_back(passedAs(fn.inputs[i], substitute(unview(signature.params[i]), bound)));
        passed.push_back(substitute(signature.returns, bound));
        Symbol* symbol = makeSymbol(copyNames.back(), SymbolKind::Function, context.functionType(passed), {false}, generic.span);
        // a copy is never named in the source, so only its generic is a use
        uses.pop_back();
        symbol->function = copy.get();
        copy->decl = symbol;
        auto& named = genericParams[copy.get()];
        // a type parameter names the type it was given, and a comptime integer is an immutable value of its type that's a constant
        for (size_t i = 0; i < params.size(); i++) {
            bool isType = params[i]->kind == SymbolKind::Type;
            named.push_back(makeSymbol(params[i]->name, params[i]->kind, isType ? given[i].first : params[i]->type, {false}, params[i]->span));
            uses.pop_back();
            // it belongs where the generic's own parameter does, not to whichever function asked for the copy
            named.back()->owner = params[i]->owner;
            if (!isType) copyValues[named.back()] = given[i].second;
        }
        copyOf[copy.get()] = &fn;
        copies[&fn].push_back(copy.get());
        askedAt[copy.get()] = at;
        pending.push_back(copy.get());
        instances.emplace(key, symbol);
        copyTrees.push_back(std::move(copy));
        return symbol;
    }

    // checks every copy asked for of a generic declared in these statements, which can ask for more, where a copy reports nothing, since its generic was checked for every type, and what the editor learns from it is dropped, since it has the generic's spans, but a copy its check rejects is reported where it was first asked for
    void checkCopies(const void* statements) {
        for (size_t i = 0; i < pending.size();) {
            FnDecl* copy = pending[i];
            const FnDecl* generic = copyOf[copy];
            if (declaredIn[generic] != statements) {
                i++;
                continue;
            }
            pending.erase(pending.begin() + i);
            i = 0;
            if (failed.count(generic)) continue;
            size_t marks[] = {uses.size(), expectations.size(), calls.size(), bodies.size(), inferred.size(), steps.size(), labels.size(), tests.size()};
            copying++;
            size_t errors = engine.muted([&] { checkFn(*copy); });
            copying--;
            uses.resize(marks[0]);
            expectations.resize(marks[1]);
            calls.resize(marks[2]);
            bodies.resize(marks[3]);
            inferred.resize(marks[4]);
            steps.resize(marks[5]);
            labels.resize(marks[6]);
            tests.resize(marks[7]);
            if (errors > 0) {
                std::string name(copy->decl->name);
                engine.printError(codes::genericCopy, "cherimoya doesn't support calling '" + std::string(generic->name.text) + "' this way yet, which its check let through but its copy '" + name + "' doesn't", askedAt[copy]);
                failed.insert(generic);
            }
        }
    }

    // checks a call: the callee has to be a function's name, and each argument has to match the input it goes to, where close is where the call's ) is, if it has one, and inputs gets the value each input takes
    SemaType* checkCall(Expr& call, Expr& callee, const std::vector<Argument>& args, Span span, std::vector<Expr*>& inputs, std::optional<size_t> close, bool isPipe = false, SemaType* expected = nullptr) {
        // object.name(args) calls a method, and a call by a method's name calls a function by that name, if there is one
        if (callee.kind == ExprKind::Member) {
            auto& member = static_cast<MemberExpr&>(callee);
            if (!member.object) return unpipedMethod(member);
            return checkMethod(*member.object, member, args, span);
        }
        if (callee.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(callee).name == "len" && !args.empty() && scope->lookup("len") == nullptr) return lenFunction(callee, args, span, isPipe);
        bool isNamed = std::any_of(args.begin(), args.end(), [](const Argument& arg) { return arg.name.has_value(); });
        if (callee.kind == ExprKind::Identifier && static_cast<IdentifierExpr&>(callee).name == "range" && !isPipe && !isNamed && !args.empty() && args.size() <= 3 && scope->lookup("range") == nullptr) return rangeFunction(args, span);
        // i64(x) and u8(x) are conversions written the way another language writes them, and a defined type called on a value converts it
        if (callee.kind == ExprKind::Identifier && scope->lookup(static_cast<IdentifierExpr&>(callee).name) == nullptr) {
            std::string_view name = static_cast<IdentifierExpr&>(callee).name;
            if (SemaType* defined = definedType(name)) return checkNamedConversion(call, callee, defined, args, span);
            // a variant called like a function, Some(x), or another language's Ok(x) and Err(e), is a construction, where Ok is a Some and Err a None
            bool isVariantCall = !scope->lookupVariants(name).empty() || name == "Some" || name == "None" || name == "Ok" || name == "Err";
            if (isVariantCall && !isPipe) {
                std::string variant = name == "Ok" ? "Some" : name == "Err" ? "None" : std::string(name);
                std::string values;
                for (size_t i = 0; i < args.size(); i++) values += (i ? ", " : "") + textOf(args[i].value->span);
                std::string fixed = variant + " <- [" + values + "]";
                engine.printError(codes::maybeHabit, "cherimoya uses '" + fixed + "' for making a variant instead of '" + textOf(span) + "' as follows: " + fixed, span, {}, {{"Write '" + fixed + "'", {{span, fixed}}}});
                for (auto& arg : args) checkExpr(*arg.value);
                return context.semaError;
            }
            if (auto habit = typeHabit(name)) {
                for (auto& arg : args) checkExpr(*arg.value);
                habitSpan = span;
                SemaType* type = habitType(name, *habit, callee.span);
                habitSpan.reset();
                return asHandle(type) ? context.semaError : type;
            }
        }
        // a generic called with its types written, f[i64](x), is called by its name, and an argument already reported leaves its types unreported
        size_t errorsBefore = engine.errorCount();
        IndexExpr* written = writtenTypes(callee);
        Expr& named = written ? *written->object : callee;
        SemaType* type;
        if (named.kind == ExprKind::Identifier) {
            type = checkIdentifier(static_cast<IdentifierExpr&>(named), true);
        } else if (named.kind == ExprKind::TypeExpr) {
            return checkConversion(static_cast<TypeExprExpr&>(named), args, span);
        } else {
            type = unsupported(codes::calleeName, "calling anything but a function's name", named.span);
        }
        Symbol* function = named.kind == ExprKind::Identifier ? static_cast<IdentifierExpr&>(named).decl : nullptr;
        bool isFunction = function && function->kind == SymbolKind::Function && type->kind == SemaTypeKind::Function;
        std::vector<std::optional<size_t>> slots(args.size());
        if (isFunction) {
            slots = matchArguments(*function, args, span, inputs);
            std::vector<CallArg> recorded;
            for (size_t i = 0; i < args.size(); i++) recorded.push_back({args[i].span, args[i].name.has_value(), slots[i]});
            calls.push_back({span, function, recorded, close, isPipe});
        }
        // a function that isn't generic takes no types, so it's called without them
        if (written && !(isFunction && isGeneric(*function->function))) {
            Span brackets{written->object->span.end, written->span.end};
            engine.printError(codes::typeArgumentCount, "cherimoya requires '" + textOf(named.span) + "' to be given no types, please remove '" + textOf(brackets) + "', since it isn't generic", brackets, {}, {{"Remove '" + textOf(brackets) + "'", {{brackets, ""}}}});
            written = nullptr;
        }
        // a generic's call works out its types, and calls its copy for them once they're all known
        if (isFunction && isGeneric(*function->function)) {
            type = specialize(static_cast<IdentifierExpr&>(named), written, *function, *static_cast<FunctionSemaType*>(type), args, slots, expected, span, errorsBefore);
            if (type == nullptr) {
                for (auto& arg : args) {
                    if (!arg.value->type) checkExpr(*arg.value);
                }
                callee.type = named.type = context.semaError;
                return context.semaError;
            }
            function = static_cast<IdentifierExpr&>(named).decl;
        }
        callee.type = named.type = type;
        // each argument takes the type of the input it goes to, when it goes to one
        auto fnType = isFunction ? static_cast<FunctionSemaType*>(type) : nullptr;
        std::vector<SemaType*> actual;
        for (size_t i = 0; i < args.size(); i++) {
            SemaType* parameter = slots[i] ? unview(fnType->params[*slots[i]]) : nullptr;
            // the first argument is already checked when the call was looked at as a method's first
            actual.push_back(args[i].value->type ? args[i].value->type : checkExpr(*args[i].value, parameter));
            // chars only go where bytes are wanted when nothing can write them there, since bytes that aren't ASCII would break the chars, whether they're passed as they are or lent
            if (parameter && parameter != actual.back()) {
                bool isLentAcross = isLendable(parameter, actual.back()) && asArray(actual.back())->element != asHeapArray(parameter)->element;
                auto& input = function->function->inputs[*slots[i]];
                auto levels = mutabilityOf(input.type.get(), parameter);
                bool writes = !isTaking(input) && std::find(levels.begin() + 1, levels.end(), true) != levels.end();
                if (writes && (isWidening(parameter, actual.back()) || isLentAcross)) {
                    mismatch(parameter, actual.back(), args[i].value->span);
                    continue;
                }
            }
            // a fixed array goes to an input that borrows an arr[T] of its elements by lending it, where it already is
            if (parameter && isLendable(parameter, actual.back()) && !isTaking(function->function->inputs[*slots[i]])) {
                lent.insert(args[i].value);
                continue;
            }
            if (parameter && !isCompatible(parameter, actual.back(), args[i].value)) mismatch(parameter, actual.back(), args[i].value->span);
        }
        if (isFunction) passArguments(call, *function, *fnType, args, slots);
        if (type == context.semaError) return context.semaError;
        if (type->kind != SemaTypeKind::Function) {
            engine.printError(codes::calleeFunction, "cherimoya requires a call's callee to be a function, please call a function by name", callee.span);
            return context.semaError;
        }
        bool neverReturns = std::find(actual.begin(), actual.end(), context.semaNever) != actual.end();
        return neverReturns ? context.semaNever : unview(static_cast<FunctionSemaType*>(type)->returns);
    }

    // what a type holds depth levels in, itself at depth 0, the elements of an array or a pointer's value at 1, and so on
    SemaType* typeAt(SemaType* type, size_t depth) {
        for (size_t i = 0; i < depth && type; i++) type = elementOf(type);
        return type;
    }

    // what passing each argument does: an unscoped input takes over what it's given, which moves once every argument is evaluated, so another argument can still read it first, and an input that's a view, written or, for an owning type, not, borrows it, where what it can write has to be writable where it comes from, and what it could free or move, by writing over what owns memory, is recorded for the views that point into it, and a call that yields a view views every argument it borrows
    void passArguments(Expr& call, const Symbol& function, FunctionSemaType& signature, const std::vector<Argument>& args, const std::vector<std::optional<size_t>>& slots) {
        std::vector<Path> viewed;
        std::vector<Path> named;
        bool isViewOfPlaces = true;
        for (size_t i = 0; i < args.size(); i++) {
            if (!slots[i]) continue;
            Expr& arg = *args[i].value;
            auto& input = function.function->inputs[*slots[i]];
            SemaType* type = unview(signature.params[*slots[i]]);
            if (isPoisoned(type) || !arg.type || isPoisoned(arg.type)) continue;
            auto paths = pathsOf(arg);
            if (isTaking(input)) {
                consume(arg, true);
                if (paths) {
                    for (auto& path : *paths) facts.callHarms[&call].push_back({path, true});
                }
                continue;
            }
            bool isView = asView(signature.params[*slots[i]]) != nullptr;
            // an input holding addresses keeps what they name where it is for the call, and so does what a call yields from it
            if (holdsAddress(type)) {
                if (auto held = addressesOf(arg)) named.insert(named.end(), held->begin(), held->end());
            }
            if (!isView && !owns(type)) continue;
            if (paths) {
                viewed.insert(viewed.end(), paths->begin(), paths->end());
            } else {
                isViewOfPlaces = false;
            }
            // a borrowed handle can't be rebound, so only a written view can write the place itself
            auto levels = mutabilityOf(input.type.get(), type);
            auto place = placeLevels(arg);
            bool isHarmful = false;
            for (size_t level = isView ? 0 : 1; level < levels.size(); level++) {
                if (!levels[level]) continue;
                if (owns(typeAt(type, level))) isHarmful = true;
                if (!paths || (level < place.size() && place[level])) continue;
                std::string name = textOf(arg.span);
                std::string fn(function.name);
                if (level == 0) {
                    engine.printError(codes::passImmutable, "cherimoya requires '" + name + "' to be mutable to pass it to '" + fn + "', please declare it with 'let " + name + " :: mut <- ...;'", arg.span);
                } else {
                    engine.printError(codes::passImmutable, "cherimoya requires the elements of '" + name + "' to be mutable to pass it to '" + fn + "', please declare it as '" + writableAt(arg.type, level - 1) + "'", arg.span);
                }
                break;
            }
            if (isHarmful && paths) {
                for (auto& path : *paths) facts.callHarms[&call].push_back({path, false});
            }
            // a view that can replace what it views whole could free what's there, so that can't live on the stack
            if (isView && !levels.empty() && levels[0] && owns(type) && paths) {
                for (auto& path : *paths) escaped.insert(path.root);
            }
        }
        // a call yielding addresses names any place it was given a view of or an address of
        if (holdsAddress(signature.returns)) {
            named.insert(named.end(), viewed.begin(), viewed.end());
            addressCalls[&call] = isViewOfPlaces ? std::optional<std::vector<Path>>(named) : std::nullopt;
        }
        if (!asView(signature.returns)) return;
        viewCalls[&call] = isViewOfPlaces ? std::optional<std::vector<Path>>(viewed) : std::nullopt;
        auto& output = function.function->outputs;
        if (output.size() == 1 && output[0].type) viewLevels[&call] = mutabilityOf(output[0].type.get(), unview(signature.returns));
    }

    // gives an expression its type and returns it, where expected is the type the context wants, if it knows, which literals adapt to
    SemaType* checkExpr(Expr& e, SemaType* expected = nullptr) {
        if (expected) expectations.push_back({e.span, expected});
        // a literal or a pack where a Maybe or a Some is wanted is what it holds, which then flows into it
        SemaType* wanted = expected;
        bool isWritten = isLiteral(e) || e.kind == ExprKind::Pack || e.kind == ExprKind::StringLiteral || e.kind == ExprKind::Range;
        while (isWritten && wanted && !isPoisoned(wanted)) {
            if (SumSemaType* maybe = asMaybe(wanted); maybe && !asNamed(wanted)) wanted = maybe->some;
            else if (NamedSemaType* some = asNamed(wanted); some && some->form == NamedForm::Some) wanted = some->base;
            else break;
        }
        e.type = adopted(e, typeOf(e, wanted), wanted);
        // an owning value made here, by a call, a pack, or a scope's yield, is the statement's to free unless something takes it
        bool isMade = e.kind == ExprKind::Call || e.kind == ExprKind::Pipe || e.kind == ExprKind::Pack || e.kind == ExprKind::Construct || e.kind == ExprKind::Block || e.kind == ExprKind::Match || e.kind == ExprKind::Repeat || e.kind == ExprKind::Chunk || madeVariants.count(&e);
        if (isMade && owns(e.type) && !isPoisoned(e.type) && !viewCalls.count(&e)) fresh.push_back(&e);
        return e.type;
    }

    // the type a value written right there, a literal or a pack, takes from a newtype or a product it's checked against, which it couldn't flow into otherwise, where a refinement keeps the base, since what flows into it is checked
    SemaType* adopted(const Expr& e, SemaType* type, SemaType* expected) {
        NamedSemaType* named = asNamed(expected);
        if (named == nullptr || named->form == NamedForm::Refinement || type == nullptr || isPoisoned(type)) return type;
        bool isWritten = isLiteral(e) || e.kind == ExprKind::Pack || (e.kind == ExprKind::FloatLiteral && static_cast<const FloatLiteralExpr&>(e).isNan);
        if (!isWritten || !named->base || !isWidening(named->base, type)) return type;
        if (named->predicate) checkInvariant(e, named);
        return expected;
    }

    // records that a value made into a type with a predicate has to hold it, which codegen checks once the value is made
    void checkInvariant(const Expr& e, NamedSemaType* named) {
        auto& checks = refinementChecks[&e];
        if (std::find(checks.begin(), checks.end(), named) == checks.end()) checks.push_back(named);
    }

    // checks a construction, Point <- [x <- 1.0, y <- 2.0], which makes a defined type from a pack of what it's made of, and gives that type
    // a variant a name was taken to be: the type of its values, the sum that type is, and where the variant is in it, which a Some makes a Some[T] of instead
    struct VariantChoice {
        SemaType* type;
        SumSemaType* sum;
        size_t index;
        Symbol* symbol = nullptr;
    };

    // whether a name is a variant of the sum a value is expected to be
    bool isVariantOf(std::string_view name, SemaType* expected) {
        if (expected == nullptr) return false;
        if (asMaybe(expected) && !asNamed(expected)) return name == "Some" || name == "None";
        SumSemaType* sum = asSum(expected);
        return sum && asNamed(expected) && asNamed(expected)->form == NamedForm::Sum && sum->variant(name).has_value();
    }

    // the variant a name is: the one of the sum expected, or the only sum's in scope with the name, or a Maybe's Some or None, where a name two sums share needs its sum's name when nothing expected says which, and None needs a Maybe expected
    std::optional<VariantChoice> chooseVariant(std::string_view name, SemaType* expected, Span span) {
        std::vector<VariantChoice> choices;
        for (Symbol* symbol : scope->lookupVariants(name)) {
            SumSemaType* sum = asSum(symbol->type);
            if (sum == nullptr || isPoisoned(structural(symbol->type))) continue;
            if (auto index = sum->variant(name)) choices.push_back({symbol->type, sum, *index, symbol});
        }
        auto chosen = [&](const VariantChoice& choice) {
            uses.push_back({span, choice.symbol, false});
            return choice;
        };
        for (auto& choice : choices) {
            if (choice.type == expected) return chosen(choice);
        }
        // a generic sum's variant is of the copy expected, Nil where a List[i64] goes
        if (NamedSemaType* wanted = asNamed(expected); wanted && wanted->origin) {
            for (auto& choice : choices) {
                if (choice.type == wanted->origin) return chosen({expected, asSum(expected), choice.index, choice.symbol});
            }
        }
        bool isBuiltin = name == "Some" || name == "None";
        if (isBuiltin && asMaybe(expected) && !asNamed(expected)) return VariantChoice{expected, asMaybe(expected), name == "Some" ? 0u : 1u};
        if (choices.size() == 1) return chosen(choices[0]);
        if (choices.size() > 1) {
            std::string named(name);
            std::string options;
            std::vector<Fix> fixes;
            for (size_t i = 0; i < choices.size(); i++) {
                std::string qualified = choices[i].type->toString() + "." + named;
                options += (i == 0 ? "'" : i + 1 == choices.size() ? "' or '" : "', '") + qualified;
                fixes.push_back({"Write '" + qualified + "'", {{span, qualified}}});
            }
            engine.printError(codes::variantAmbiguous, "cherimoya requires '" + named + "' to say which sum it's a variant of, please write " + options + "'", span, {}, fixes);
            return std::nullopt;
        }
        // a Some with nothing expected is a Some[T] of whatever it holds, which is decided once it's checked
        if (name == "Some") return VariantChoice{nullptr, nullptr, 0};
        engine.printError(codes::noneType, "cherimoya requires a type for 'None', please say which Maybe it is, like '(None :: Maybe[i64])'", span);
        return std::nullopt;
    }

    // the variant a qualified name is, Shape.Circle, where the sum's name isn't a value, or nothing when it isn't one
    std::optional<VariantChoice> qualifiedVariant(Expr& e) {
        if (e.kind != ExprKind::Index) return std::nullopt;
        auto& index = static_cast<IndexExpr&>(e);
        if (!index.field || index.object->kind != ExprKind::Identifier) return std::nullopt;
        auto& id = static_cast<IdentifierExpr&>(*index.object);
        if (scope->lookup(id.name) != nullptr || !scope->lookupVariants(id.name).empty()) return std::nullopt;
        SemaType* defined = definedType(id.name);
        SumSemaType* sum = defined ? asSum(defined) : nullptr;
        if (sum == nullptr || asNamed(defined)->form != NamedForm::Sum) return std::nullopt;
        uses.push_back({id.span, asNamed(defined)->symbol, false});
        id.type = defined;
        auto at = sum->variant(index.field->text);
        if (!at) {
            std::string variants;
            for (size_t i = 0; i < sum->variants.size(); i++) variants += (i ? ", '" : "'") + sum->variants[i].name + "'";
            engine.printError(codes::fieldUnknown, "cherimoya expected a variant of '" + defined->toString() + "', which has " + variants + ", got '" + std::string(index.field->text) + "' instead", tokSpan(*index.field));
            return VariantChoice{context.semaError, nullptr, 0};
        }
        if (Symbol* symbol = sum->variants[*at].symbol) uses.push_back({tokSpan(*index.field), symbol, false});
        return VariantChoice{defined, sum, *at};
    }

    // a variant named alone, which has to be one that holds nothing
    SemaType* bareVariant(Expr& e, const VariantChoice& choice) {
        if (choice.sum == nullptr) {
            if (choice.type == context.semaError) return context.semaError;
            engine.printError(codes::variantPayload, "cherimoya requires 'Some' to have what it holds, please write 'Some <- [...]'", e.span);
            return context.semaError;
        }
        auto& variant = choice.sum->variants[choice.index];
        if (!variant.elements.empty()) {
            std::string what = variant.elements.size() == 1 ? "a '" + variant.elements[0]->toString() + "'" : "its payload";
            engine.printError(codes::variantPayload, "cherimoya requires '" + variant.name + "' to have what it holds, please write '" + variant.name + " <- [...]' with " + what, e.span);
            return context.semaError;
        }
        // a generic sum's variant that holds nothing says nothing of its parameters, so the copy has to be expected
        if (NamedSemaType* generic = asNamed(choice.type); generic && generic->isGeneric()) {
            SemaType* copy = copyFrom(generic, Given{}, variant.name, e.span);
            if (isPoisoned(copy)) return copy;
            madeVariants[&e] = {asSum(copy), choice.index};
            return copy;
        }
        madeVariants[&e] = {choice.sum, choice.index};
        return choice.type;
    }

    // a variant made from a pack of what it holds, Circle <- [1.0] or Rect <- [w <- 2.0, h <- 3.0], where Some <- [x] is the x it holds, a Some[T]
    SemaType* constructVariant(ConstructExpr& construct, const VariantChoice& choice) {
        Expr& pack = *construct.pack;
        if (choice.type == context.semaError) {
            checkExpr(pack);
            return context.semaError;
        }
        std::string name = choice.sum ? choice.sum->variants[choice.index].name : "Some";
        auto& elems = static_cast<PackExpr&>(pack).elems;
        if (choice.sum && choice.sum->variants[choice.index].elements.empty()) {
            checkExpr(pack);
            engine.printError(codes::variantEmpty, "cherimoya requires a variant that holds nothing to be written alone, please write '" + name + "'", construct.span, {}, {{"Write '" + name + "'", {{construct.span, name}}}});
            return context.semaError;
        }
        // a Some holds one value, which it is
        if (name == "Some" && (choice.sum == nullptr || choice.sum->isMaybe())) {
            if (pack.kind != ExprKind::Pack || elems.size() != 1 || elems[0].name) {
                checkExpr(pack);
                engine.printError(codes::variantPayload, "cherimoya requires 'Some' to hold one value, please write 'Some <- [x]'", pack.span);
                return context.semaError;
            }
            SemaType* held = checkExpr(*elems[0].value, choice.sum ? choice.sum->some : nullptr);
            if (isPoisoned(held)) return held;
            if (choice.sum && !isCompatible(choice.sum->some, held, elems[0].value.get())) {
                mismatch(choice.sum->some, held, elems[0].value->span);
                return context.semaError;
            }
            pack.type = held;
            consume(*elems[0].value);
            // a Some is the value it holds, which becomes a Maybe where it flows into one
            madeVariants[&construct] = {nullptr, 0};
            return context.someType(choice.sum ? choice.sum->some : held);
        }
        auto& variant = choice.sum->variants[choice.index];
        SemaType* payload = variant.names.empty() ? context.tupleType(variant.elements) : context.recordType(variant.elements, variant.names);
        // a generic sum's variant learns its parameters from what it holds
        NamedSemaType* generic = asNamed(choice.type);
        if (generic && generic->isGeneric()) {
            Inferring infer{{}, paramsOf(generic)};
            if (pack.kind == ExprKind::Pack) inferring = &infer;
            SemaType* made = checkExpr(pack, payload);
            inferring = nullptr;
            if (isPoisoned(made)) return context.semaError;
            unify(payload, made, infer.bound);
            SemaType* copy = copyFrom(generic, infer.bound, variant.name + " <- " + textOf(pack.span), construct.span);
            if (isPoisoned(copy)) return copy;
            SemaType* filled = substitute(payload, infer.bound);
            if (!isCompatible(filled, made, &pack)) {
                mismatch(filled, made, pack.span);
                return context.semaError;
            }
            consume(pack);
            madeVariants[&construct] = {asSum(copy), choice.index};
            return copy;
        }
        SemaType* made = checkExpr(pack, payload);
        if (isPoisoned(made)) return context.semaError;
        if (!isCompatible(payload, made, &pack)) {
            mismatch(payload, made, pack.span);
            return context.semaError;
        }
        consume(pack);
        madeVariants[&construct] = {choice.sum, choice.index};
        return choice.type;
    }

    SemaType* checkConstruct(ConstructExpr& construct, SemaType* expected) {
        Expr& target = *construct.target;
        // a variant, by its name or qualified by its sum's, Shape.Circle
        if (auto qualified = qualifiedVariant(target)) return constructVariant(construct, *qualified);
        if (target.kind != ExprKind::Identifier) {
            checkExpr(*construct.pack);
            return unsupported(codes::construction, "constructing anything but a defined type's name or a variant", target.span);
        }
        std::string name(static_cast<IdentifierExpr&>(target).name);
        // a type parameter could be any type, so nothing knows how to make one
        if (asParam(scope->lookupType(name))) {
            checkExpr(*construct.pack);
            engine.printError(codes::undefinedType, "cherimoya requires a construction's type to be defined, please construct a defined type, since '" + name + "' could be any type", target.span);
            return context.semaError;
        }
        SemaType* defined = definedType(name);
        // a name that's a variant of the sum expected is that variant, even when a type has the name too, like a product a variant holds
        bool isVariant = !scope->lookupVariants(name).empty() || name == "Some" || name == "None";
        if (isVariant && (defined == nullptr || isVariantOf(name, expected))) {
            auto choice = chooseVariant(name, expected, target.span);
            if (!choice) {
                checkExpr(*construct.pack);
                return context.semaError;
            }
            return constructVariant(construct, *choice);
        }
        if (defined == nullptr) {
            checkExpr(*construct.pack);
            if (scope->lookup(name)) {
                engine.printError(codes::constructValue, "cherimoya expected a type before '<-' in a construction, got the value '" + name + "' instead", target.span);
            } else {
                engine.printError(codes::undefinedType, "cherimoya requires a type to be defined to use it, please define '" + name + "' with 'type " + name + " <- ...;'", target.span);
            }
            return context.semaError;
        }
        NamedSemaType* named = asNamed(defined);
        uses.push_back({target.span, named->symbol, false});
        Expr& pack = *construct.pack;
        // a generic product is the copy expected, or the one what it's made of says
        if (named->isGeneric()) {
            if (NamedSemaType* wanted = asNamed(expected); wanted && wanted->origin == named) {
                defined = wanted;
                named = wanted;
            } else if (pack.kind == ExprKind::Pack) {
                Inferring infer{{}, paramsOf(named)};
                inferring = &infer;
                SemaType* made = checkExpr(pack, defined);
                inferring = nullptr;
                if (isPoisoned(made) || isPoisoned(named->base)) return context.semaError;
                SemaType* copy = copyFrom(named, infer.bound, name + " <- " + textOf(pack.span), construct.span);
                if (isPoisoned(copy)) return copy;
                target.type = copy;
                // the pack takes on the copy, as it would have the type had it been expected
                made = pack.type = adopted(pack, made, copy);
                if (!isCompatible(copy, made, &pack)) {
                    mismatch(copy, made, pack.span);
                    return context.semaError;
                }
                consume(pack);
                return copy;
            }
        }
        target.type = defined;
        // a type that isn't made of parts is made from one value by calling it
        SemaType* shape = structural(defined);
        if (!isPoisoned(shape) && pack.kind == ExprKind::Pack && !asTuple(shape) && !asArray(shape) && !asHeapArray(shape)) {
            checkExpr(pack);
            auto& elems = static_cast<PackExpr&>(pack).elems;
            std::string value = elems.size() == 1 && !elems[0].name ? textOf(elems[0].value->span) : "x";
            std::string call = name + "(" + value + ")";
            std::vector<Fix> fixes;
            if (elems.size() == 1 && !elems[0].name) fixes.push_back({"Call '" + name + "'", {{construct.span, call}}});
            engine.printError(codes::constructScalar, "cherimoya uses a call for making a '" + name + "' from one value instead of construction as follows: " + call, construct.span, {}, fixes);
            return context.semaError;
        }
        SemaType* made = checkExpr(pack, defined);
        if (isPoisoned(made) || isPoisoned(named->base)) return context.semaError;
        if (!isCompatible(defined, made, &pack)) {
            mismatch(defined, made, pack.span);
            return context.semaError;
        }
        // what the pack holds is the construction's now
        consume(pack);
        return defined;
    }

    // checks both operands of a binary operator, where a literal on one side takes the other side's type, so in 1 + x the 1 is x's type whichever side x is on
    std::pair<SemaType*, SemaType*> checkOperands(Expr& lhs, Expr& rhs, SemaType* expected) {
        // a variant takes its sum from the other side, so None = m works like m = None
        if (isVariantName(lhs) && !isVariantName(rhs)) {
            auto right = checkExpr(rhs, expected);
            return {checkExpr(lhs, right), right};
        }
        // two literals of different kinds, like 1 + 2.5, are typed from the float side
        if (isLiteral(lhs) && (!isLiteral(rhs) || isFloatLiteral(rhs))) {
            auto right = checkExpr(rhs, expected);
            return {checkExpr(lhs, right), right};
        }
        auto left = checkExpr(lhs, expected);
        return {left, checkExpr(rhs, left)};
    }

    // works out an expression's type, checking its parts along the way
    SemaType* typeOf(Expr& e, SemaType* expected) {
        switch (e.kind) {
            case ExprKind::IntLiteral:
                return intLiteral(static_cast<IntLiteralExpr&>(e), expected, false, e.span);
            case ExprKind::FloatLiteral:
                return floatLiteral(static_cast<FloatLiteralExpr&>(e), expected, false, e.span);
            // true and false are 1 and 0 where a fool is expected, and a tool's ends where a tool is, and indet is only ever a tool
            case ExprKind::BoolLiteral:
                if (static_cast<BoolLiteralExpr&>(e).isIndet) return context.semaTool;
                return expected == context.semaFool || expected == context.semaTool ? expected : context.semaBool;
            case ExprKind::CharLiteral:
                return charLiteral(static_cast<CharLiteralExpr&>(e), expected);
            case ExprKind::StringLiteral:
                return stringLiteral(static_cast<StringLiteralExpr&>(e), expected);
            case ExprKind::Ann:
                return checkAnnotation(static_cast<AnnExpr&>(e));
            case ExprKind::Identifier: {
                // a name a variant has, where no binding is nearer, is that variant
                auto& id = static_cast<IdentifierExpr&>(e);
                bool isBuiltin = (id.name == "Some" || id.name == "None") && scope->lookup(id.name) == nullptr;
                if (!scope->lookupVariants(id.name).empty() || isBuiltin) {
                    auto choice = chooseVariant(id.name, expected, id.span);
                    return choice ? bareVariant(e, *choice) : context.semaError;
                }
                return checkIdentifier(id, false);
            }
            case ExprKind::Wildcard:
                engine.printError(codes::wildcardValue, "cherimoya requires '_' to be a place or an initializer, please use a value here", e.span);
                return context.semaError;
            case ExprKind::Addr:
                return checkAddress(static_cast<AddrExpr&>(e));
            // a negated literal is checked as a whole, since -128 fits in an i8 when 128 doesn't
            case ExprKind::Unary: {
                auto& unary = static_cast<UnaryExpr&>(e);
                if (const Expr* literal = literalOf(e)) {
                    auto type = literal->kind == ExprKind::FloatLiteral ? floatLiteral(static_cast<FloatLiteralExpr&>(*unary.operand), expected, true, e.span)
                        : intLiteral(static_cast<IntLiteralExpr&>(*unary.operand), expected, true, e.span);
                    return unaryType(*unary.op.op, type, unary.operand->span);
                }
                return unaryType(*unary.op.op, checkExpr(*unary.operand, expected), unary.operand->span);
            }
            // arithmetic, bitwise, and logical operators give their operands' type, so what the context wants flows into them, which is how 0.5 && x makes the 0.5 a fool, while comparisons give a bool
            case ExprKind::Binary: {
                auto& binary = static_cast<BinaryExpr&>(e);
                auto category = binary.op.op->category;
                bool passes = category == OpCategory::Arithmetic || category == OpCategory::Bitwise || category == OpCategory::Logical;
                auto [lhs, rhs] = checkOperands(*binary.lhs, *binary.rhs, passes ? expected : nullptr);
                // a value compares with a Maybe of what it is as that Maybe's Some, so m = 5 works
                if (category == OpCategory::Equality && lhs != rhs && !isPoisoned(lhs) && !isPoisoned(rhs)) {
                    if (asMaybe(lhs) && isCompatible(lhs, rhs, binary.rhs.get())) rhs = lhs;
                    else if (asMaybe(rhs) && isCompatible(rhs, lhs, binary.lhs.get())) lhs = rhs;
                }
                return binaryType(*binary.op.op, lhs, binary.lhs->span, rhs, binary.rhs->span);
            }
            // a chain is each neighboring pair compared, all joined with &&
            case ExprKind::Chain: {
                auto& chain = static_cast<ChainExpr&>(e);
                // the first operand that isn't a literal decides the type every literal in the chain takes
                SemaType* common = nullptr;
                for (auto& operand : chain.operands) {
                    if (!isLiteral(*operand)) {
                        common = checkExpr(*operand);
                        break;
                    }
                }
                // a chain of nothing but literals takes a float literal's type if it has one
                if (common == nullptr) {
                    for (auto& operand : chain.operands) {
                        if (isFloatLiteral(*operand)) {
                            common = checkExpr(*operand);
                            break;
                        }
                    }
                }
                std::vector<SemaType*> types;
                for (auto& operand : chain.operands) types.push_back(operand->type ? operand->type : checkExpr(*operand, common));
                SemaType* result = context.semaBool;
                for (size_t i = 0; i < chain.ops.size(); i++) {
                    auto pair = binaryType(*chain.ops[i].op, types[i], chain.operands[i]->span, types[i + 1], chain.operands[i + 1]->span);
                    if (isPoisoned(pair) && result != context.semaError) result = pair;
                }
                return result;
            }
            case ExprKind::ExtraBinary: {
                auto& extra = static_cast<ExtraBinaryExpr&>(e);
                checkExpr(*extra.lhs);
                checkExpr(*extra.rhs);
                return unsupported(codes::extraOperators, "extra operators", tokSpan(extra.op));
            }
            case ExprKind::Pack:
                return checkPack(static_cast<PackExpr&>(e), expected);
            case ExprKind::Member:
                return checkMember(static_cast<MemberExpr&>(e));
            case ExprKind::Index:
                return checkIndex(static_cast<IndexExpr&>(e));
            case ExprKind::Call: {
                auto& call = static_cast<CallExpr&>(e);
                return checkCall(e, *call.callee, argumentsOf(call.args), e.span, call.inputs, e.span.end - 1, false, expected);
            }
            // x |> f and f <| x are both f(x), and x |> f(b <- 2) is f(x, b <- 2)
            case ExprKind::Pipe: {
                auto& pipe = static_cast<PipeExpr&>(e);
                bool forward = pipe.op.kind == TokenKind::PipeFwd;
                auto& fn = forward ? *pipe.rhs : *pipe.lhs;
                auto& arg = forward ? *pipe.lhs : *pipe.rhs;
                // a call in the function's place gives the rest of the arguments, after the piped value, and a method with no object, x |> .len, is the piped value's
                std::vector<Argument> args{{std::nullopt, &arg, arg.span}};
                Expr* callee = &fn;
                std::optional<size_t> close = std::nullopt;
                if (fn.kind == ExprKind::Call) {
                    auto& call = static_cast<CallExpr&>(fn);
                    for (auto& a : argumentsOf(call.args)) args.push_back(a);
                    callee = call.callee.get();
                    close = call.span.end - 1;
                }
                bool isMethod = callee->kind == ExprKind::Member && !static_cast<MemberExpr&>(*callee).object;
                auto type = isMethod ? checkMethod(arg, static_cast<MemberExpr&>(*callee), {args.begin() + 1, args.end()}, e.span)
                    : checkCall(e, *callee, args, e.span, pipe.inputs, close, true, expected);
                if (fn.kind == ExprKind::Call) fn.type = type;
                // a forward pipe reads top to bottom, so each one is a step, and so is the value it starts from, when that isn't a forward pipe itself, where a step with a poisoned type has nothing to show
                if (forward) {
                    bool continues = arg.kind == ExprKind::Pipe && static_cast<PipeExpr&>(arg).op.kind == TokenKind::PipeFwd;
                    if (!continues && !isPoisoned(arg.type)) steps.push_back({arg.span, arg.type});
                    if (!isPoisoned(type)) steps.push_back({e.span, type});
                }
                return type;
            }
            case ExprKind::Block:
                return checkBlock(static_cast<BlockExpr&>(e), TargetKind::Block, expected ? unview(expected) : nullptr);
            case ExprKind::Match:
                return checkMatch(static_cast<MatchExpr&>(e), expected ? unview(expected) : nullptr);
            case ExprKind::Repeat:
                return checkRepeat(static_cast<RepeatExpr&>(e), expected);
            case ExprKind::Chunk:
                return checkChunk(static_cast<ChunkExpr&>(e));
            case ExprKind::Error:
                return context.semaError;
            // the kinds of expression sema doesn't check yet, where an operator alone is only ever a fold's reducer
            case ExprKind::OpRef:
                return unsupported(codes::folds, "operators as values", e.span);
            case ExprKind::Old:
                return unsupported(codes::oldValues, "'old'", e.span);
            case ExprKind::Construct:
                return checkConstruct(static_cast<ConstructExpr&>(e), expected);
            case ExprKind::Range:
                return checkRange(static_cast<RangeExpr&>(e), expected);
            case ExprKind::Compr:
                return unsupported(codes::comprehensions, "comprehensions", e.span);
            case ExprKind::Fold:
                return unsupported(codes::folds, "folds", e.span);
            case ExprKind::TypeExpr:
                return unsupported(codes::typeValues, "types as values", e.span);
            case ExprKind::Closure:
                return unsupported(codes::closures, "closures", e.span);
            default:
                return context.semaError;
        }
    }
    // checks the entry point of a program that will run: a top-level start, declared the way the runtime calls it
    void checkStart(Scope& global) {
        Symbol* entry = global.lookup("start");
        if (entry == nullptr) {
            std::string_view text = engine.getManager().text();
            std::string lead = text.empty() ? "" : text.back() == '\n' ? "\n" : "\n\n";
            engine.printError(codes::startMissing, "cherimoya requires a program to have a 'start' function, please add 'let () -> start -> (code :: i64) { 0 -| }'", Span{0, 0}, {},
                {{"Add a 'start' function", {insertion(text.size(), lead + "let () -> start -> (code :: i64) { 0 -| }\n")}}});
            return;
        }
        if (isPoisoned(entry->type)) return;
        if (entry->kind != SymbolKind::Function || entry->type != context.functionType({context.semaI64})) {
            engine.printError(codes::startSignature, "cherimoya requires 'start' to be declared as 'let () -> start -> (code :: i64)', please change its inputs and outputs", entry->span);
        }
    }
public:
    Sema(DiagnosticEngine& e) : engine(e), scope(nullptr), owner(0), functions(0) {}

    // checks a whole file as one list of statements, as the role says: a program has to have a start to run, and a file of tests can't have one, and gets a warning when it has no tests
    void check(std::vector<std::unique_ptr<Stmt>>& program, Role checked = Role::Module) {
        role = checked;
        Scope global(nullptr, engine, Span{0, engine.getManager().text().size()});
        scope = &global;
        checkStmts(program);
        if (role == Role::Program) checkStart(global);
        // a handle of a known size that never leaves its binding's scope, or a temporary of one, can live on the stack, since nothing outlives the function that made it
        auto fits = [&](const Expr* e) {
            auto count = madeCount(*e);
            uint64_t element = count ? byteSize(asHandle(e->type)->element) : 0;
            return count && (element == 0 || *count <= stackLimit / element);
        };
        for (auto& [symbol, made] : stackCandidates) {
            if (escaped.count(symbol) || !fits(made)) continue;
            stackOwners.insert(symbol);
            stackMade[made] = *madeCount(*made);
        }
        for (const Expr* temporary : temporaries) {
            if (asHandle(temporary->type) && fits(temporary)) stackMade[temporary] = *madeCount(*temporary);
        }
        if (role == Role::Tests) {
            if (Symbol* entry = global.lookup("start")) {
                engine.printError(codes::testsStart, "cherimoya requires a .toya file to have no 'start', since cheri test runs its tests instead, please rename it", entry->span);
            }
            if (tests.empty()) engine.printWarning(codes::testsMissing, "cherimoya never runs a test in this file, since none is marked '@test', please mark one", Span{0, 0});
            // a nested test is found when the function around it is checked, after the top-level ones, so they're put back in the order they're written
            std::sort(tests.begin(), tests.end(), [](const Test& a, const Test& b) { return a.fn->span.start < b.fn->span.start; });
        }
        scope = nullptr;
    }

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
};
