# Commit 5.3: Range, Pack and Set-Builder Patterns, and Intervals

## The Feature

- **Every pattern the parser read is built.** A `match` takes literals, names and `_` as before, and now:

  ```
  match ([a, b]) {
      [true, _]      -> { 1 -| }
      [false, true]  -> { 2 -| }
      [false, false] -> { 3 -| }
  } -|

  match (n) {
      [..., <0]  -> { -1 -| }
      0          -> { 0 -| }
      [>0, ...]  -> { 1 -| }
  } -|

  match (byte) {
      [0, 2, ..., 254] -> { 0 -| }
      [1, 3, ..., 255] -> { 1 -| }
  } -|

  match (n) {
      [x : x % 2 = 0 && x > 0] -> { x / 2 -| }
      _ -> { 0 -| }
  } -|
  ```

  - **Packs** match a tuple's or a fixed array's elements one by one, nested to any depth, and an array on the heap with exactly as many elements as the pack has, `[]`, `[a]`, `[a, b]`.
  - **Ranges** match the values the range has, so a strided range matches only its members.
  - **Set-builders** name the subject for their predicates, and match when every one holds.
  - **`nan`** is a new keyword, the float that isn't a number. It takes the expected float type, which has to be NaN-carrying (S107), and is `f64n` otherwise. As a pattern it matches every NaN.
- **An arm's names say their own types,** in a pack or as the whole pattern, the way a destructured name does:

  ```
  match (t) {
      [n :: peek mut, xs :: peek mut] -> { n <- 5; xs[0] <- 9; }
  }
  match (t) {
      [n :: mut, _] -> { n +<- 1; n -| }
  }
  ```

  A set-builder's name says its type the same way, `[x :: peek mut : x % 2 = 0]`. A bare name borrows what it matches, `:: peek` views it, `:: peek mut` writes through to the subject, and `:: mut` is a mutable copy. A copy of something that owns memory would share it with the subject, so it's S108: `cherimoya requires 'xs' to view what it matches to be mutable, please declare it as 'xs :: peek mut', since it holds memory the subject owns`.
- **Exhaustiveness is exact.** The compiler finds the first value no arm matches and asks for it, with a fix that adds the arm:

  ```
  cherimoya requires a match on 'arr[2, bool]' to cover every value, please add an arm for '[false, false]'
  cherimoya requires a match on 'i8u' to cover every value, please add an arm for '2'
  cherimoya requires a match on 'f64n' to cover every value, please add an arm for 'nan'
  cherimoya requires a match on '[tool, i64]' to cover every value, please add an arm for '[true, [..., -1]]'
  ```

  When the arms only name single values, the missing value is "everything else", and the old message, asking for `_`, stays. Tuples join numbers, characters, `fool`s and arrays as subjects that always have to be covered.
- **Every unreachable arm is warned about,** not just the ones after a catch-all. An arm the arms before it already cover gets its own warning and a fix that removes it: `cherimoya never reaches this arm, since the arms before it match every value it does`. After a complete match, the old single warning and fix stay. An arm whose pattern already has an error isn't warned about too.
- **A tuple's parts are as writable as the tuple,** all the way in, so a `mut` tuple's array can be written, through `t[0][1] <- 2` or a `peek mut` name. 5.2 kept one level of mutability for a tuple, so its array parts were never writable, and S038 suggested a type that didn't fix it. It now suggests `mut [arr[i64], i64]`.
- **Assigning to a name in a pattern** asks for `mut` in front of the type it already says: `please declare it as 'a :: mut i8' in its pattern`. 5.2's fix appended ` :: mut` after the whole name, giving `a :: i8 :: mut`, and an arm's names got the `let` suggestion, which doesn't fit a pattern.

## Why

- **Usefulness, not interval checks.** A pack is several columns, and `[true, _]` covers half of what `[_, [0, ...]]` covers. Asking whether a row matches some value no earlier row does is the one question that answers both exhaustiveness and reachability, through any nesting, and the value it finds is the witness. This is Maranget's algorithm, with each type's values split into cells every pattern covers all or none of.
- **A witness instead of `_`.** `_ -> { }` makes a match compile, but it hides the case that was forgotten. Naming `[false, false]` says which one, and the fix adds an arm for just that.
- **A strided range matches its members.** `[0, 2, ..., 254]` written as a range means the evens, as an expression and as a loop, so a pattern means the same. Coverage tracks residues, so evens and odds together are complete.
- **NaN needs its own arm.** A range never has NaN, since NaN isn't between anything, so a NaN-carrying float's ranges leave it out. Making it an arm of its own, `nan`, keeps the case visible, and a NaN-free float doesn't need it.
- **Arm names default to borrowing.** A match reads its subject far more often than it changes it, and a borrow can't move or free anything. Saying `peek mut` or `mut` is the same choice a `let` makes, written the same way.
- **An array on the heap matches by length only,** with no rest pattern like `[first, ...]`. That would be a range when the subject is a number and a rest pattern when it's an array, so a reader would need the subject's type to read the pattern. Asking whether an array contains something is a predicate, which a set-builder already writes. Packs earn their place in decision tables over tuples and fixed arrays, and a heap array's few uses, like splitting a line into words, are covered by lengths and a catch-all.
- **The tuple fix comes here,** since `peek mut` names in arms are the first thing to write a tuple's array part, and destructuring had the same bug.

## Implementation

### Parser

- `RangePattern` in `src/parser/pattern.hpp` holds the `RangeExpr` it was written as, so sema and codegen treat it like any range. `toPattern` moves the expression in.
- `SetBuilderPattern` holds its name as a `BinderPattern`, so it can say its type, `[x :: i8 : x > 0]`. `toPattern` takes an annotated name as a set-builder's head.
- `parsePattern(true)`, for an arm, reads `:: type` after a bare name. A `let` reads its own type after the whole pattern, so it doesn't.
- `nan` is `KwNan` in the lexer, and parses as a `FloatLiteralExpr` with `isNan`.

### Sema

- **`checkPattern`** in `src/sema/sema.hpp` handles every kind, given a `PartPlace`: the paths a view of the part views and how writable it is, level by level. `partOf` steps into a pack's part.
  - A pack checks its length against a tuple or a fixed array, or takes any length for an array on the heap.
  - A range is checked against `rangeType(subject)`.
  - A set-builder declares its name through `bindArm` and checks each predicate is a `bool`.
  - Variant patterns are still N012.
- **`bindArm`** declares an arm's name, or a set-builder's: S025 when its type isn't the part's, S015 for a view of something that isn't a place, S023 for `peek mut` of something not mutable, and S108 for `mut` of something that owns memory. A name without a type gets an inlay hint.
- **`checkMatch`** feeds each arm to `Coverage` and warns per arm, or once after the arms are complete. A missing value that's more than `_` goes into S033's message and `missingArm`'s fix, which was `catchAllArm`.
- **`tuplePart`** makes a tuple's part as writable as the tuple. `placeLevels`, `bindParts`, `partOf` and `checkElementPlace` use it, and `writableAt` suggests a `mut` tuple.
- **S040 for a name in a pattern,** in a destructuring or an arm, asks for `mut` in front of the type the name says, `x :: mut i64`, or after its `peek`, and the fix edits that type, from `patternTypes`. 5.2 appended ` :: mut` after the whole name, which gave `a :: i8 :: mut`.
- **`nan`** types as the expected NaN-carrying float, `f64n` with nothing expected, or S107. `constantOf` gives nothing for it.

### Coverage

`src/sema/coverage.hpp` is new. `Coverage` turns each arm's pattern into its own `Pat`: a catch-all, a value (`bool`, `tool`), a pack, an integer interval with a stride and residue, a float interval with each end open or closed, `nan`, or opaque.

- **Integers, characters and `fool`s** are biased into an unsigned 128-bit domain so order is unsigned order. A `rune`'s domain leaves out the surrogates, and a `fool`'s is its 256 steps.
- **Cells** split a column's domain at every pattern's ends. Integer cells are split again by residue modulo the least common multiple of the column's strides, when that's at most 64. A stride past that makes the pattern cover nothing. Float cells are points and the open gaps between them, from -inf to inf or ±448 for E4M3, plus a NaN cell for a NaN-carrying type. An array on the heap has a cell per length its patterns name and one for every other length.
- **`useful`** is Maranget's algorithm: it specializes the matrix by each cell, and when the asked row's head is a catch-all and some cell isn't named, it uses the default matrix instead. An opaque pattern, like a set-builder, covers nothing as an earlier arm, but counts as matching everything when it's the arm being asked about, so it's still unreachable after a complete match.
- **`witness`** walks the same way and writes the cell it finds back as a pattern: a value, a range like `[..., -1]` or `[>0.0, ..., <1.5]`, `nan`, or a pack. It's `_` when a column's arms name only single numbers.

### Flow

`match()` in `src/sema/cfg.hpp` visits what an arm's pattern evaluates, through `tested`: a guard, a range's ends, and a set-builder's predicates, in every part of a pack. Then it runs `bind` on the pattern, so an arm's views start where its body does.

### Codegen

- **`testPattern`** tests a value against a pattern and branches to the next arm the moment any part fails:
  - a literal compares, and `nan` is `fcmp uno`, on the widened value for FP8;
  - a range calls `emitRange` and `rangeHas`;
  - a set-builder binds its name, to the value or to its address when it's a view, and tests each predicate;
  - a pack checks an array on the heap's length, then tests each part.
- **`bindArm`** stores each name's part, or its address when it's a view, through struct GEPs, array GEPs, or a heap array's data.
- **`emitMatch`** takes the subject's address when any arm views part of it. `nan` is `ConstantFP::getNaN`, or `0x7F` in FP8.

### Language Server

`nan` is a keyword with hover help. An arm's names without a type get inlay hints.

### Tree-sitter

`nan` is a literal and a keyword. `matchArm` takes a `typedPattern` as its whole pattern, and so does a set-builder as its name, and Zed highlights `nan` as a number.

### Diagnostics

- **New:** S107 (`nan` is a NaN-carrying float) and S108 (a mutable copy in an arm owns nothing).
- **Changed:** S033 names the missing value when it's more than `_`. W003 is reported per arm, and its docs and title say so. S038 suggests a `mut` tuple. S040 keeps a pattern name's own type.
- **Retired:** N013 (pack patterns), N014 (range patterns), and N015 (set-builder patterns).

## Tests

- **`tests/unit/sema/test_sema.cpp`:** "Sema: patterns" checks coverage of packs, ranges, strides and `nan` and the witnesses they give, the catch-all message for single values, both unreachable warnings, patterns with errors staying quiet, set-builders and their typed names, every kind of arm name and its errors, S040's message and fix for names in patterns, and writing through a tuple's parts.
- **`tests/unit/parser/test_parser.cpp`** checks a typed arm name, a typed name in a pack and in a set-builder, and `nan`.
- **`tests/unit/lsp/test_lsp.cpp`** checks inlay hints for arm names.
- **`tests/features/patterns.toya`** (8 tests) runs packs, ranges, strides, characters and floats with `nan`, set-builders, typed set-builder names that write through, nested packs and arrays on the heap by length, and arm names that view, write through, and copy.
- **`tests/features/floats.toya` and `fp8.toya`** rename a binding called `nan`, which is a keyword now.
- **`tests/debug/patterns.moya`** prints names bound in a pack and in a set-builder in gdb.
- **The grammar corpus** gets "nan and typed arm patterns".
- **Totals:** 413 tests with 0 failures, which includes every feature test under valgrind at -O0 and -O3, 13 debug programs, and the grammar's corpus.

## Current Limitations

- **Variant patterns** are N012 until sums in 6.1, and their coverage comes with them.
- **Set-builders cover nothing** until Z3 decides them in 8, so a match with one needs another arm that covers what it would.
- **Strides** past a least common multiple of 64, and strided float ranges, cover nothing.
- **Refinements** don't narrow a subject's domain yet, which comes with them.
- **An array on the heap** always needs a catch-all, since no set of lengths covers every array, and there's no rest pattern on purpose.
- **Witnesses** are the first missing value, not all of them.
