# Commit 6.12: Nothing, `[]`, in Maybe and Generic Sums

## The Feature

- **Either side of a `Maybe` can hold nothing,** written `[]`, the empty pack, which is also what a side holds when it isn't written. The prelude declares it as `type Maybe[T <- [], E <- []]`, which gives four forms: one or many ways to succeed, by one or many ways to fail:

  | | fails with why | fails without |
  |---|---|---|
  | **succeeds with a value** | `Maybe[T, E]`, `Some[T] \| None[E]` | `Maybe[T]`, `Some[T] \| None` |
  | **succeeds without one** | `Maybe[[], E]`, `Some \| None[E]` | `Maybe`, `Some \| None` |

- **`Maybe[[], E]` is for what only works or doesn't,** like closing a file or making a folder, which made do with `Maybe[bool, E]` before. Its `Some` is a variant that holds nothing, so it's made and matched alone, like an enum's:

  ```
  type Why <- Odd | Negative;

  let (n :: i64) -> checkEven -> (r :: Maybe[[], Why]) {
      match {
          (n < 0) -> { (None <- [Negative]) -| checkEven }
          (n % 2 = 1) -> { (None <- [Odd]) -| checkEven }
          _ -> { }
      }
      Some -|
  }

  let w <- match (checkEven(4)) { Some -> { 1 -| } None[Odd] -> { 2 -| } None[Negative] -> { 3 -| } };
  ```

  `Some[v]` on it is S127, since there's nothing for `v` to be, and a value doesn't flow into it as a `Some`: `let m :: Maybe[[], Why] <- 5;` is `cherimoya expected a value of type 'Maybe[[], Why]', got 'i64' instead`.
- **`Maybe` alone** is `Some | None`, whether something is there and nothing more.
- **Any generic sum's variant holds nothing when its type parameters are all given `[]`,** the same way `Some` does:

  ```
  type Box[T] <- Full[T] | Empty;
  type Two[A, B] <- Both[A, B] | Neither;

  let e :: Box[[]] <- Full;
  let w :: Two[[], []] <- Both;
  let n <- match (e) { Full -> { 1 -| } Empty -> { 0 -| } };
  ```

- **`_` still fits a variant emptied this way,** so a generic that ignores a payload works for every type it's given, `[]` too:

  ```
  let [T] (m :: Maybe[T, Why]) -> isOk -> (r :: bool) {
      match (m) { Some[_] -> { true -| } None[_] -> { false -| } } -|
  }
  let [A, B] (t :: Two[A, B]) -> isBoth -> (r :: bool) {
      match (t) { Both[_, _] -> { true -| } Neither -> { false -| } } -|
  }

  isOk(checkEven(2))      # true, with T = []
  isOk(half(3))           # with T = i64, the same function
  isBoth(w)               # true, with A = B = []
  ```

  A variant that never held anything, like `Dot` in `Circle[r :: f64] | Dot`, is still S127 with `Dot[_]`.
- **Nothing is printed as `[]`,** in messages, in the editor's hover, and in a function's type, `() : []`, since that's how it's written. A `Some` that holds nothing prints as `Some`, and `Box[[]]`'s `Full` as `Full`.

## Why

- **A result should say what it gives back.** `Maybe[bool, E]` holds a `bool` that means nothing, which every caller has to match and then ignore, and a reader can't tell whether `false` is a third outcome. `std.posix` (9.3) has many calls like this: `close`, `mkdir`, `rmdir`, `kill`, `dup2`, `chdir`. A reversed `Maybe[E]`, where `Some` is the failure, was considered and dropped, since `Some` meaning "it went wrong" reads backwards everywhere it's matched.
- **`[]` was already the type of nothing.** The empty pack has resolved to the compiler's void type since tuples were built, and a function whose outputs are `()` yields that type. So "nothing" had a spelling, and adding `void` as a second name for it would be two ways to write one thing. `void` had only been spelled in the prelude's `E <- void`, which `resolveDefaults` special-cased because it named nothing a program could write.
- **`()` stays punctuation.** `()` is the empty list of a function's inputs or outputs, not a type, the way `(x :: i64)` is a list of one. A function with no outputs yields `[]`, which is why its type prints as `() : []`.
- **Defaults on both sides, not a fifth form.** With `T <- []` as well as `E <- []`, `Maybe`, `Maybe[T]`, `Maybe[[], E]`, and `Maybe[T, E]` are the same type constructor with fewer arguments written, so they share every pattern, conversion, comparison, and coverage rule, and a function that later yields a value only changes its `[]`.
- **A generic has to work for every type it's given.** A variant that holds something is matched with its payload (S126) and one that holds nothing alone (S127). A generic over `Maybe[T, E]` doesn't know which `T` is, so no one spelling fit both. `_` already means "whatever's there, ignored", and ignoring nothing loses nothing. The other way, letting a bare `Some` fit a full one, would quietly drop a value, which is what S126 exists to stop.
- **Only an emptied variant takes `[_]`.** In a sum's own definition, whether a variant holds anything is fixed, so `Dot[_]` can only be a mistake, and S127 keeps catching it. Only a variant that held a type parameter can hold nothing in one copy and something in another, so that's where `_` has to fit both.
- **All of a variant's elements, or none.** A variant whose elements are all `[]` holds nothing. One that holds some `[]` and something else, `Both[[], i64]`, keeps its `[]`, since dropping it would change how many values the generic's own patterns take apart, `Both[_, x]`.

## Implementation

### Types

- **`SumVariant`** (`src/sema/type.hpp`) has `isEmptied`, whether it holds nothing because the type parameters it held were given `[]`. That's what lets `_` still fit it.
- **`maybeType`** (`src/sema/context.hpp`) leaves `Some` without elements when `T` is void, as it already did `None` when `E` was, and marks each one `isEmptied`. Everything downstream treats an empty variant as it treats an enum's: a bare variant is made by `bareVariant`, matched by its tag, printed by its name, and compared by its tag.
- **The void type prints as `[]`,** `PrimitiveSemaType::toString`, so `Maybe[[], E]` and `() : []` read as they're written.

### Sema

- **Defaults:** the prelude's `T <- []` and `E <- []` resolve through `resolveTypeArg` like any type argument, since `[]` resolves to void in `resolveType`. So `resolveDefaults` (`src/sema/check/generics.hpp`) no longer special-cases a written `void` in the prelude.
- **`resolveMaybe`** (`src/sema/check/types.hpp`) takes zero, one, or two types, where a side that isn't given is void. `Some[T]` still takes exactly one.
- **`substitute`** (`src/sema/check/generics.hpp`) empties a generic sum's variant whose elements all became void, clearing its names too, and marks it `isEmptied`. A `Maybe` goes through `maybeType`, which does the same for its two variants.
- **`checkVariantPattern`** (`src/sema/check/matches.hpp`) takes a payload of only `_`s on an emptied variant as the variant alone: it drops the payload from the pattern, so coverage, the control-flow graph, and codegen see a bare variant and need nothing of their own. A generic's copy is a clone of its `FnDecl` (`instantiate`), so dropping the payload in `isOk[[]]` never reaches `isOk` itself or `isOk[i64]`. A binder, `Some[v]`, or a payload on a variant that never held anything, `Dot[_]`, is still S127.

### Codegen

Nothing changes. An emptied variant has no elements, so `lower` gives the sum the layout an enum's variant would have in it, and `makeVariant`, `tagOf`, and the pattern tests already handle variants with no payload.

### Language Server

Hover on `Maybe` shows the prelude's `type Maybe[T <- [], E <- []]`, and types with nothing in them hover as `[]`. Going to `Maybe`'s definition opens the prelude a line lower, past its new doc line.

### Tree-sitter

Nothing changes: `[]` was already a type, so `Maybe[[], Why]` parses, and `tests/run/maybe_nothing.moya` parses without errors.

### Diagnostics

- **Changed:**
  - S123 is now `Maybe` taking at most two types: `cherimoya expected at most 2 types in 'Maybe', 'Maybe[T]', or 'Maybe[T, E]', got 3 instead`.
  - S127 doesn't fire for a payload of only `_`s on a variant emptied by `[]`.
- **No new codes.**

## Tests

- **`tests/unit/sema/test_types.cpp`:** "Sema: sums and Maybe" checks:
  - `Maybe[[], bool]` made with a bare `Some` and with `None <- [true]`, and `Maybe` alone
  - `5` not flowing into a `Maybe[[], bool]`, with the message naming it as written
  - S127 for `Some[v]` on one
  - a generic's `Some[_]` taking `T = []`
  - `Box[[]]`'s `Full` made and matched alone, with S127 for `Full[v]`
- **`tests/unit/lsp/test_lsp.cpp`:** the prelude's hover text, its line, and both of `Maybe`'s parameters having a default of `[]`.
- **`tests/unit/sema/test_functions.cpp`:** a function with no outputs prints as `() : []`.
- **`tests/run/maybe_nothing.moya`** prints `Some None[Odd] None true false`, from a `Maybe[[], Why]`, `Maybe` alone, and a generic `isOk` given both a `Maybe[[], Why]` and a `None`.
- **Totals:** 550 tests with 0 failures.

## Current Limitations

- **A variant holding some `[]` and something else,** `Both[[], i64]`, can't be made, since nothing makes a `[]`, and `[]` isn't a value: `let x <- [];` asks for an empty array's type (S070).
- **A generic that binds a payload,** `Some[v]`, has no copy for `T = []`. It's reported as N042 at the call, which names the copy. A bound saying a type holds something, so a generic could ask for it where it's written, waits for protocols over types.
- **`[]` is the only spelling of nothing.** A `void` keyword was considered and left out, since it would be a second name for `[]`.
