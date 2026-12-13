#pragma once

#include <optional>
#include <string_view>
#include "diagnostics.hpp"
#include "type.hpp"

// what kind of construct a yield can target
enum class TargetKind {
    Function,
    Block,
    Arm,
    Match,
    Loop,
    Chunk
};

// one entry on the yield-target stack: every function, block, match arm, match, loop, and chunk pushes one while it's checked, where a function knows the type it yields and everything else learns it from the first yield
struct Target {
    TargetKind kind;
    std::optional<std::string_view> label;
    // the type every yield to a function has to have, or, for any other scope, the type wanted where it goes, which its yields convert into when they can, or null when the type comes from the yields
    SemaType* expected;
    // the type of the first yield that reached this target, and where it was, or null if nothing has yet
    SemaType* yielded;
    Span first;
    // whether a loop has no header, so it only ends by a yield
    bool isInfinite;
    // where the construct is, for notes
    Span span;
    // a for-each's binder, whose name is a yield target that goes on to the loop's next pass, or empty
    std::string_view binder;
    // the loop itself, which a yield going on to its next pass records, or null for anything else
    const Expr* loop;
    // the values yielded out of a loop with a header, which each leave it as a Some of the Maybe it gives
    std::vector<const Expr*> values = {};
};
