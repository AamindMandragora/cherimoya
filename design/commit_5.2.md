# Commit 5.2: Tuples, Destructuring and Several Outputs

## The Feature

- **A pack whose elements have different types is a tuple.** `[1, true]` is a `[i64, bool]`, and a tuple type is written the same way. A pack whose elements share a type is still an array, since `arr[n, T]` is `[T, T, ...]`, n times, and `[]` is `()`:

  ```
  let t <- [7, 2.5, true];             # [i64, f64, bool]
  let mixed <- [1, 2.5];               # [i64, f64], nothing converted
  let floats :: arr[2, f64] <- [1, 2.5];
  let both :: [i64, i64] <- [1, 2];    # arr[2, i64]
  let small :: [i8, f32] <- [1, 2];    # each element its own type
  let x <- t[1];                       # 2.5
  ```

  - **Element types** come from where the pack goes. An array type expected there converts every element to its element type, and a tuple type gives each its own. With nothing expected, nothing converts, so each element keeps its own type: `[1, 2.5]` is `[i64, f64]`, and `[1, x]` with an `i8` `x` is `[i64, i8]`. This replaces the old rule, which picked one type for the whole pack the way an operator picks its operands, so `[1, 2.5]` was floats.
  - **An index into a tuple** is known when the program compiles, since it decides the type of what it reads: `cherimoya requires a tuple's index to be known when the program compiles, please write a number, like 't[0]', since its elements have different types` (S103). One past the end is S075, as for a fixed array.
  - **Equality:** `=`, `!=`, `==`, and `!==` compare element by element, stopping at the first pair that differs. Ordering waits for `Ord` in 6.2.
  - **Ownership:** a tuple owns what its elements own, so `[make(3), true]` moves like the array it holds and is freed element by element.
- **A function can have several outputs,** yielded together as a pack, and the caller gets a tuple:

  ```
  let (a :: i64, b :: i64) -> divmod -> (q :: i64, r :: i64) { [a / b, a % b] -| }
  let (n :: i64) -> half -> (h :: i64, isOdd :: bool) { [n / 2, n % 2 = 1] -| }
  ```

  Each output name has its own type in contracts.
- **Destructuring** takes a tuple or a fixed array apart, in a `let` or a loop's binder:

  ```
  let [q, r] <- divmod(17, 5);
  let [q :: mut, _] <- divmod(17, 5);
  let [[a, b], c] <- [[1, 'b'], 2.5];
  let [xs :: peek, n :: peek mut] <- pair;
  let [ys :: peek, m] <- pair;
  repeat ([n, isOn]) <- [[1, true], [2, false]] { ... }
  ```

  - **The whole moves into its parts,** so it can't be used afterwards, and a part bound to `_` is freed right there.
  - **A name that says `peek` views its part,** following the peek rules, so `n :: peek mut` writes through to `pair[1]` when `pair` is `mut`. When any name views, the whole stays where it is, so the others copy their parts, which they can only do for parts that own nothing: copying an `arr[T]` out would be moving one element out, N033 until `take`. A loop's names over an array view their part of each element, and over a range, they're values.
  - **Each name says its own type** in the pattern. A type after the whole pattern is S106, whose fix rewrites the pattern from the user's own names:

    ```
    cherimoya requires each destructured name to say its own type, please write it in the pattern, like '[g :: mut, h :: mut]'
    ```

    A `peek` on the whole goes onto each name, keeping what a name already says, so `[a :: mut, b] :: peek` becomes `[a :: peek mut, b :: peek]`. After reporting it, sema gives the misplaced `mut` or `peek` to each name, so nothing after it cascades.
  - **A pattern's types guide a pack written right there,** so in `let [r :: i8, b] <- [1, true];` the `1` is an `i8`, the way `let r :: i8 <- 1;` makes it one.
  - **Assigning to a name that isn't `mut`** is S040, with a fix that adds `:: mut` in the pattern: `cherimoya requires 'q' to be mutable to assign to it, please declare it as 'q :: mut' in its pattern`.
  - **Shape:** `cherimoya expected 2 names to take apart '[i64, bool]', got 3 instead` (S104). A literal in a binding's pattern is S105, since a binding always binds, and `match` is what checks a pattern that might not match.
- **gdb** prints a tuple by its elements, `{7, 2.5, true}`, and each destructured name is a variable of its own.
- **The language server** shows each destructured name's inferred type as an inlay hint, `[q :: i64, r :: i64]`, and lists each one in the outline.

## Why

- **`[T, T]` and `arr[2, T]` are one type.** They have the same layout and the same operations, and a homogeneous pack was already both. Two names for one type that didn't convert into each other would make `divmod`'s result something no `arr[2, i64]` input could take.
- **A tuple's index is known while compiling,** since the type of `t[i]` depends on `i`. An array's elements share a type, which is why an array's index can be anything.
- **Destructuring moves.** A value has one owner, and taking it apart gives its parts new ones. Freeing a part bound to `_` right there is what a binding that's never used does too. Views are the way to take a value apart and keep it.
- **Types go on the names, `peek` included.** A destructuring binds several names, each its own binding, and `mut` or `peek` on one says nothing about another. Writing them on each name keeps one place where a name's type is written, the same as `let q :: mut <- ...;`, and lets one name view a large part while another copies a small one.
- **Nothing converts without a type saying so.** A pack with no expected type is whatever its elements are, the way any value is, so `[1, 2.5]` doesn't quietly make the `1` a float. Writing the array type, `arr[2, f64]`, says the conversion is wanted.
- **Several outputs come here rather than with records,** since a tuple is all they need, and returning a quotient and a remainder together is one of the first things a program wants.
- **Only equality** for now: ordering a tuple is lexicographic, which `Ord` will say once, for every type, in 6.2.

## Implementation

### Parser

- `parseElem` in `src/parser/parser.hpp` reads `:: type` after a pack element as an annotation.
- `toPattern` turns an annotated name into a `BinderPattern` with a `type`, a new field in `src/parser/pattern.hpp`.

### Sema

- **Types.** `TupleSemaType` in `src/sema/type.hpp` holds its elements. `owns` and `holdsAddress` look inside it. `TypeContext::tupleType` interns one, and gives an `arr[N, T]` when every element is the same type.
- **Tuple types.** `resolveType` resolves `[i64, f64]`, and `[]` to `void`, the same as `()`.
- **Several outputs.** `outputType` gives a tuple of the outputs' types. Only a `peek` among them is N007. Each output's symbol in contracts gets its element's type.
- **Packs.** `checkPack` checks a pack against an expected tuple element by element, or an expected array with every element converted to its element type. With nothing expected, it checks each element on its own, or against the type its pattern says when the pack is in `packHints`, and makes a tuple, which `tupleType` turns into an array when they agree. The old element-picking rule and N035 are gone.
- **Indexing.** `checkIndex` folds an index into a tuple, reports S103 when it can't, and records it in `tupleIndices` for codegen. `isWidening` reaches into tuples, so a tuple of `ascii` goes where one of `i8u` is wanted.
- **Destructuring.**
  - `destructure` handles a `let` whose pattern is a pack. It reports a misplaced type with `misplacedType`, which builds S106's rewritten pattern and fix. When `hasViews` finds a name that says `peek`, it finds the place the parts are viewed in. Otherwise it moves the value.
  - `bindParts` declares each name recursively, with S104 for a shape that doesn't fit and S105 for a pattern that might not match. It extends each view's paths by the part's index and takes away a level of mutability for an array's elements. A name beside views that doesn't say `peek` copies its part, which is N033 when the part owns something.
  - `bindElement` sends a loop's pack binder there too.
  - `hintPack` gives a pack bound right there the types its names say. They're resolved once, through `binderType`, as a binding's type so `peek` is allowed, and an error in one is reported once.
  - A misplaced bare `mut` or `peek` is given to every name after S106, so nothing cascades.
  - `destructured` remembers each name, so S040 points at the pattern.

### Flow

`bind` in `src/sema/cfg.hpp` replaces the `let`'s single-name case and the loop binder's view step. It walks a pattern, starting each view and joining each owner to its scope, so moves, drops, and peek rules see every destructured name.

### Codegen

- A tuple lowers to a struct of its elements.
- A pack of constants is a constant struct.
- `elementAddress` takes a struct GEP at the index sema folded, which never traps.
- `drop` and `copy` go element by element.
- `compareTuples` compares element by element with a phi over the blocks that decided.
- `bindParts` binds a pattern from a value, extracting each part, or from an address, taking each part's address, which is how views and a loop over an array bind. With an address, a view keeps its part's address and any other name loads its part. It frees a part bound to `_` when it has the value, and stores top-level names into globals. A `let` binds from an address when `bindsView` finds a view among its names.

### Debug Info

`typeOf` in `src/codegen/debug.hpp` describes a tuple as a struct named the way it's written, with fields at the offsets their natural alignment gives, the way LLVM lays out the struct on x86-64. `TuplePrinter` in `src/codegen/printers.py` prints its elements.

### Language Server

`inferred` holds every destructured name without a type, so each gets an inlay hint. `outlineOf` lists every name a `let`'s pattern binds.

### Tree-sitter

`typedPattern` is a name with its type in a pack pattern. Two new conflicts let `let [T :: Ord]` start a generic function and `let [q :: i8, r]` a destructuring until what follows settles which one it is.

### Diagnostics

- **New:** S103 (a tuple's index is known while compiling), S104 (a name for every value), S105 (a binding's pattern matches every value), and S106 (a destructured name says its own type).
- **Narrowed:** N007 now means only a `peek` among several outputs.
- **Retired:** N005 (tuple types), N010 (destructuring), and N035 (packs of different types).

## Tests

- **`tests/unit/sema/test_sema.cpp`:**
  - "Sema: tuples" checks tuple types and their interning as arrays, literals in tuples, expected tuples, indices, equality, and several outputs.
  - "Sema: destructuring" checks types, `mut`, nesting, shapes, S104 through S106 and S106's fix, S040's message and fix, moves, views, pattern types guiding packs, and loop binders.
  - The array test's mixed packs are tuples now, and the unsupported-forms test drops the old N010 case.
- **`tests/unit/parser/test_parser.cpp`** checks typed names in patterns and nested pack patterns.
- **`tests/unit/lsp/test_lsp.cpp`** checks the outline and inlay hints for destructured names.
- **`tests/features/tuples.toya`** (9 tests) runs reading, several outputs, patterns, equality, owning tuples and `_` freeing, views writing through, copies beside a view, packs with their own types, and loop binders.
- **`tests/features/arrays.toya`** writes the array type on the float array that relied on the old rule.
- **`tests/debug/tuples.moya`** prints tuples, a nested tuple, destructured outputs, and a tuple holding a string in gdb.
- **The grammar corpus** gets "destructured names with their own types".
- **Totals:** 408 tests with 0 failures, which includes every feature test under valgrind at -O0 and -O3, 12 debug programs, and the grammar's corpus.

## Current Limitations

- **A `peek` output** among several outputs is N007, since a tuple can't hold a view yet.
- **Ordering tuples** waits for `Ord` in 6.2.
- **Moving one element out of a tuple,** `let xs <- t[0];`, is N033 like any element, until `take`. Destructuring is how a tuple's parts get new owners.
- **Named elements,** `[x <- 1, y <- 2]`, are records, which come in 6.1.
- **A destructuring view at the top level** is an error, like any top-level view.
