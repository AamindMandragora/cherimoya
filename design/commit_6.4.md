# Commit 6.4: Protocols, Operators, and Order

## The Feature

- **Protocols** are packs of signatures. A type follows one by having functions that match, with no `impl` block:

  ```
  type Shape[T] <- [let (s :: T) -> area -> (a :: f64)];

  let (c :: Circle) -> area -> (a :: f64) { 3.14 * c.r * c.r -| }
  wit {Circle :: Shape};
  c.area();
  ```

  A member can have a default body, operators included. `type Numeric[T] <- Arithmetic & Ordered;` bundles protocols.
- **Bounds** say what a generic's parameters can do, `[T :: Ordered & Shape]`, `[C :: Holds[i64]]`, on functions and types. The body has the members its bounds give it, and every use is checked against them.
- **Overloading:** functions can share a name when their inputs differ. A call picks the one its arguments fit.
- **Operators** are defined by a function with the operator as its name, extra operators included, and can be generic:

  ```
  let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }
  let [T :: Addable] (a :: Pair[T], b :: Pair[T]) -> + -> (r :: Pair[T]) { ... }
  ```

- **Order:** `cmp` gives an `Order`, `Less | Same | More`, and `partialCmp` a `Maybe[Order]`. Enums, sums, records, tuples, and arrays get theirs from what they're made of, unless one is written.
- **Parameter defaults:** `Addable[A, B <- A, R <- A]`, so `[T :: Addable]` is `Addable[T, T, T]`.
- **`Default` and `Sized`:** `default()` makes the type expected of it, and `xs.len()` comes from a protocol.
- **Number protocols:** `Int`, `IntU`, `IntW`, `IntUW`, `Integer`, `Float`, `FloatN`, and `Char`, with `Int[32]` for one width. Any literal can be one, and a call picks the narrowest type that holds its arguments and the literals the generic uses.
- **Refinements, invariants, and field defaults over type parameters:** `type Small[T :: Int] <- T {s : s < 10};`.
- **Compound assignment through a defined operator,** `b +<- c`, works on types that own memory, freeing what `b` held.
- **An empty pack,** `P <- []`, is a record whose fields all take their defaults.

## Why

- **Structural.** A type follows a protocol by what it can do, so one written later, or somewhere else, is followed without touching the type.
- **Adjectives.** `Equatable`, `Ordered`, and `Addable` say what a type is, and leave `Order` for what `cmp` gives.
- **Three protocols for comparing.** `Equatable` is an equivalence, `PartiallyOrdered` allows values that don't compare, and `Ordered` is total and requires both. All are about `==`, never `=`, which compares bits.
- **Nothing comes first.** `None`, NaN, and an empty range are before everything else, so there's one rule to remember. NaN being ordered is what lets a float be sorted, and IEEE's comparisons are left to `std.float`.
- **Built-in operators can't be redefined,** so `i64 + i64` reads the same in every program, and a default never replaces one either.
- **Numbers pick a type at compile time.** A literal limited to what every `Int` holds would stop at 127, so the types in use decide instead. A type that's written is never changed.
- **A predicate is checked once.** Like a generic's body, it can only use what its bounds give, so its mistakes are reported in the definition.

## Implementation

### Layout

Sema, codegen, and the parser are split by topic into `src/sema/check/`, `src/codegen/emit/`, and `src/parser/parse/`, each with a `core.hpp` declaring the class. Unit tests are split the same way, and the reference is one file per chapter in `docs/reference/`.

### Parser

- **`TypeDecl`** keeps its tokens and where it starts, like `FnDecl`, and `Parser::reparse` reads either again. `bundled` is the protocols one bundles.

### Sema

- **`overloads.hpp`** declares functions by name and input types, and picks one for a call.
- **`lang.hpp`** finds the prelude's `Order` and its comparison protocols.
- **`protocols.hpp`** declares protocols, decides whether a type follows one (`follows`, `missingMembers`), and resolves bounds, which give a parameter its members while its generic is checked.
- **`derived.hpp`** finds a generic operator or a protocol's default for an operator. The order is an exact definition, one the operands flow into, a generic one, then a default. `deriving` stops two defaults that need each other.
- **`numbers.hpp`** has the number protocols. `scanLiterals` finds the literals a generic uses by checking a copy of it muted, and `chooseNumbers` picks the narrowest type that holds them and the arguments. `lengthParam` is the type of a `range[T]`'s length.
- **`definitions.hpp`:** `resolveCopy` parses a type's definition again for a copy that has a predicate or field defaults and whose types are known, so each copy's tree has its own types. `checkTypeCopies` checks those, muted, with the parameters naming what the copy was given, when the copies of functions are.

### Codegen

- **Comparisons** get a function for each type, made from its parts or calling the one written for it.
- **Widened arguments** and `T(x)` are converted where they're emitted.
- **Compound assignment** finds its place once, in `foundPlace`, calls the operator on it like any call, frees what the place held unless the operator took it over, and then checks the invariants around it.
- **Predicates** need nothing new: each copy has its own, with its own function.

### Diagnostics

- **New:** S136 to S152 and W006.
- **Retired:** N008 (what operator definitions couldn't do), N017 (extra operators), N018 and N019 (protocols), N043 (parameter defaults), N045 (operator defaults), and W005 (a NaN has no order).
- **Narrowed:** N040 to types that hold themselves or each other with other arguments, and a protocol's generic members.
- `muted` restores the count it found, so a check inside another muted check isn't counted by it.

## Tests

- **`tests/unit/sema/test_protocols.cpp`** covers each part of the feature.
- **Feature tests:** `protocols`, `bounds`, `operators`, `ordering`, `defaults`, `derived`, `numbers`, and `refined`, under valgrind at -O0 and -O3 like the rest.

## Current Limitations

- **A protocol isn't a type** (N044), so `arr[Int]` and `(n :: Int)` wait for 6.7, and a value that could be any type following a protocol comes later.
- **Functions** are to be `Equatable` by identity, once they're values in 7.1.
- **A generic type's identity** doesn't include which `cmp` it was made with until modules arrive.
- **Literals alone** are an `i64` or an `f64`. Choosing something smaller waits for Z3 to prove nothing grows past it.
- **Predicates run when the program does.** Proving them waits for Z3 too.
