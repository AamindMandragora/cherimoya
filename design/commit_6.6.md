# Commit 6.6: Effects

## The Feature

- **A function's effects say what it does to the world:** `io` when it reads or writes outside the program, and `alloc` when it makes memory on the heap.
- **They're worked out,** from what it does and what it calls, and shown on hover.
- **They can be written after the name,** `-> io & alloc (outputs)`, or `-> pure (outputs)` for none, and are then checked.

## Why

- **`Maybe` is the only way to handle an error.** Effects aren't another one; they only say what a function touches.
- **A pure function can be run while compiling (6.5), folded in parallel, and reasoned about by Z3 (8),** so knowing which ones are matters.
- **`&`,** since protocols bundle with it too.

Handlers come once functions are values (7.1): an effect is a protocol and a hidden input, `greet(io <- captured)`, with a copy of a function for each handler.

## Implementation

- **`src/parser/parse/declarations.hpp`:** `FnDecl::effects` holds what's written.
- **`src/sema/check/effects.hpp`:** each function's own effects and what it calls, which `inferEffects` goes round until nothing changes, so recursion works, then checks what's written. Every use of a function is a call of it, which `Uses` notes as it's added, so a generic's copies count even though their uses are dropped. Literals made by `fromInt`, `output`s, and drops are calls too.

## Tests

`tests/unit/sema/test_modules.cpp`, and the grammar's corpus.
