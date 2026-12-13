# Commit 6.2: Sums, Enums, Maybe, and Variant Patterns

## The Feature

- **Sums and enums are built.** A variant holds a payload of types, of named values, or nothing:

  ```
  type Dir <- N | E | S | W;
  type Shape <- Circle[r :: f64] | Rect[w :: f64, h :: f64] | Dot;
  type Pair <- Two[i64, bool] | One[i8];
  type Expr <- Num[i64] | Add[ptr[Expr], ptr[Expr]];
  ```

- **Variants are made** alone, from their payload, by position or by name, or with their sum's name:

  ```
  let d :: Dir <- N;
  let c <- Circle <- [1.0];
  let r :: Shape <- Rect <- [w <- 2.0, h <- 3.0];
  let s <- Shape.Rect <- [2.0, 4.0];
  ```

- **Which variant a name is** comes from the type it's expected to be, so two sums can share a variant's name. With nothing expected, a name only one sum has is that sum's, and a name two share says its sum, `Dir.N`.
- **`Maybe[T]` and `Maybe[T, E]`** are built in, `Some[T] | None` and `Some[T] | None[E]`, where `None` says why there's no value. `Some[T]` is its own type, a `T` known to be there, which tells nested `Maybe`s apart.
- **Conversions:** a `T` flows into `Some[T]` and `Maybe[T]` where one is expected, and a `Some[T]` into `T`. A `Maybe[T]` never flows out, since it could be `None`. A literal takes the `T` of the `Maybe` it flows into, so `let m :: Maybe[i8] <- 5;` is an `i8` made a `Some`, and `m = 5` and `m = None` compare.
- **Variant patterns** take a payload apart by position or by name, nested, with any binder:

  ```
  match (s) {
      Circle[r]            -> { 3.0 * r * r -| }
      Rect[w -> a, ...]    -> { a -| }
      Dot                  -> { 0.0 -| }
  } -|
  match (m) { Some[Some[n]] -> { ... } Some[None] -> { ... } None -> { ... } }
  match (b) { Full[xs :: peek mut] -> { xs[0] <- 9; } Empty -> { } }
  ```

- **Taking a variant apart** is a match a let binds, whose other arms leave:

  ```
  let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| radius } };
  let xs <- match (makeBag()) { Full[ys] -> { ys -| } Empty -> { arr[i64]([0]) -| f } };
  ```

- **Moving out of a match:** moving a name an arm bound, like yielding `ys` above, moves the subject into that arm's names, which own their parts as a destructuring's do, on that arm's path alone.
- **Literals and ranges on a `Maybe`** match what its `Some` holds, through every `Maybe` around it, so `0 -> { }` on a `Maybe[i64]` is `Some[0]`, and `5` on a `Maybe[Maybe[i8]]` is `Some[Some[5]]`.

- **Coverage:** a match on a sum or a `Maybe` covers every variant, and the arm it asks for names the variant with its payload as `_`: `Rect[w -> _, h -> _]`, `Some[None]`, `None[_]`.
- **`None[_]`:** a variant that holds something is matched with its payload, so a bare `None` on a `Maybe[T, E]` asks for `None[_]`, and a bare `Circle` for `Circle[_]`.
- **Enums range** over their variants in order, as values, in loops, and as patterns:

  ```
  repeat (d) <- [W, S, ..., N] { ... }
  match (d) { [N, ..., E] -> { ... } _ -> { ... } }
  ```

- **Loops with a header give a `Maybe`** of what they yield, `None` when the header ends them:

  ```
  let found <- repeat (x) <- xs { match { (x > 10) -> { x -| repeat } } };
  ```

- **Errors can't be ignored:** `_ <-`, `let _ <-`, and a statement left alone refuse a `Maybe[T, E]`, which is matched instead, with a fix that writes the match. A `Maybe[T]` can still be discarded.
- **Habits from other languages** are caught with fixes: `Option[T]`, `Optional[T]`, `Nullable[T]`, `option[T]`, `Result[T, E]`, `null`, `nil`, `Some(x)`, `Ok(x)`, `Err(e)`, `Circle(1.0)`, `Some(n)` as a pattern, and a type's arguments in angle brackets, `Option<i64>` and `Vec<Vec<i64>>`.
- **gdb** shows a sum as the variant it holds, `Rect[w = 2, h = 3]`, `Some[5]`, `None[W]`, an enum by its name, and a range of an enum by its variants, at every optimization level.

## Why

- **`Maybe[T, E]` instead of a `Result`.** One type for "a value or not" and "a value or why not" means one set of patterns, conversions, and coverage, and a function that starts saying why later only changes its `None`. `Maybe[T]` is `Maybe[T, void]`, so the two never drift apart.
- **Bare variants picked by the expected type.** Writing `Dir.N` everywhere is noise, and an enum's names are short and often shared, like `N` and `S`. The expected type is already there for literals, so variants use it the same way, and when nothing says which, the error has a fix for each sum.
- **`Some[T]` is its own type.** Without it, `Maybe[Maybe[i64]]` couldn't tell `Some[None]` from `None`, and a `Some[x]` arm's binding couldn't say it's known to be there. It's the same bytes as the `T`, so it costs nothing.
- **`None[_]` on a `Maybe[T, E]`.** A bare `None` would match every failure without naming what it ignores, which is exactly what `_ <-` refusing an error is meant to stop. Asking for `None[_]` keeps ignoring the reason visible.
- **Wrong-sum variants are errors, not binders.** `N` in a match on a `Shape` would otherwise bind a new name and match everything, which is never what was meant.
- **A pattern that can fail stays in a match.** A let with arms, `let Circle[r] <- s match { ... };`, was tried and dropped: a pattern on a let's left reads as if it built something, while in a match it plainly asks what the value is, and `let r <- match (s) { ... };` already says the same, since an arm that leaves fits anywhere. What only the let could do was move an owning payload out, so a match does that instead.
- **Moving out takes the subject in that arm.** An arm's names borrow, which is all most arms need, and an arm that moves one out takes the whole subject, the way a let does, so the parts it leaves are freed and nothing is freed twice. Deciding per arm keeps the other arms borrowing, so the subject is still there for them.
- **No `?` yet.** Passing an error on is a match for now, since a shorthand for it belongs with effects in 6.3, where what a function can fail with becomes part of its type.
- **Enums count like integers.** Treating an enum's variants as its tag's values gives ranges, strides, markers, and their coverage for free, through the machinery integers already have.

## Implementation

### Types

- **`SumSemaType`** has its variants, each a name, its elements, their names, and its symbol, and for a `Maybe` its `some` and `none` types. `isMaybe`, `isEnum`, and `variant(name)` ask about it.
- **A defined sum** is a `NamedSemaType` of form `Sum` over a `SumSemaType` made for it. **`Some[T]`** is a `NamedSemaType` of form `Some` over `T`, interned by `someType`, and `unrefined` sees through it. `maybeType(T, E)` is interned.
- **Variants** are symbols of kind `Variant`, kept by name in each scope's `variants`. `lookupVariants` gives the innermost scope's, and a binding of the same name in a scope hides the ones outside it.

### Parser

- `parseVariant` reads a variant's payload of types or of named values, `Rect[w :: f64, h :: f64]`, and `isSumAhead` finds a sum by a `|` before the `;`.
- An index keeps the names its arguments are matched by with `->`, and whether it ends with `...`, which sema reports anywhere but a pattern (P050).
- **`VariantPattern`** has the variant's name, its sum's name when it's written, and a `PackPattern` for its payload, or none. `toPattern` reads `Circle[r]`, `Rect[w -> a, ...]`, `Dir.N`, and `Shape.Circle[r]`, and `Some(n)` as `Some[n]` with P065.
- A name given a pack at the start of a statement and then yielded, `None <- [e] -|`, is P064, and taken as the construction it meant.
- A named type's arguments in angle brackets are P066 and taken as its arguments. `angleDepth` lets a name inside them close them or open its own, and `isHalfClosed` splits a `>>` that closes two at once, so `Result<i64, Option<bool>>` is one error for each pair, each ending where its own `>` is.

### Sema

- **`chooseVariant`** picks the variant a name is: the expected sum's, then the built-in `Some` or `None` for a `Maybe` expected, then the only sum's with that name, with S124 and S125 otherwise. **`qualifiedVariant`** reads `Dir.N`. **`bareVariant`** and **`constructVariant`** check a variant made alone or from a pack, with S126, S127, and S121, and record it in `madeVariants`.
- **Wrapping:** `isCompatible` records each `Maybe` a value flows into as a `Some` in `maybeWraps`. A scope's expected type is the type wanted where it goes, which its yields convert into, so an arm can yield `None` and another an `i64` into a `Maybe[i64]`. Literals, packs, and ranges take the `T` of a `Maybe` or `Some` they're checked against.
- **Patterns:** a bare name that the subject's sum has as a variant is that variant, through `isVariantPattern`, and one of another sum is S032. **`checkVariantPattern`** checks the sum's name, the variant, and its payload, as a pack pattern against a tuple or record of its elements, with the payload one step further into the subject's paths. Both record the variant in `patternVariants` and the payload's type in `payloadTypes`.
- **Coverage** asks for each pattern's variant through a callback. A sum has one cell per variant, whose parts are its payload's, and renders a missing one with its payload as `_`. An enum is an integer domain over its variants' positions, so range patterns and strides work, and its values render as names. An arm with an error covers nothing.
- **Enum ranges:** `isRangeElement` takes an enum, `constantOf` gives a variant its position, `lengthType` is as wide as the tag, and a shared variant at one end waits for the other end to say which sum it's of.
- **Loop values:** a loop with a header records the values it yields, and once it's checked, wraps each in the `Maybe` it gives. A loop wanted as a `Maybe[T]` wants `T` from its yields. N011 is retired.
- **Discards:** `holdsError` finds a `Maybe[T, E]`, which `refuseDiscard` reports (S128) for `_ <-`, `let _ <-`, and a statement.
- **Habits:** `Option`, `Optional`, `Nullable`, `option`, `optional`, `Result`, and `result` resolve as `Maybe` after S129, and a bare one names the types it takes and gives an error type, so `Maybe`'s own S123 isn't reported too. `null` and the like are S129, and a variant, `Ok`, or `Err` called like a function is S129 with the construction it meant.
- **Moving out:** `checkMatch` records the names each arm binds, `armBinders` and `armNames`. When `consume` moves a borrowed name, `takeSubject` makes its arm take the subject: it checks the subject could be moved as a let's value, where a borrowed input, a global, or an element is reported the way a let's would be, makes the arm's names owners, drops them from `facts.views`, and records the arm in `facts.takingArms`. A value made for the match leaves the statement's temporaries and goes into `facts.takenTemporaries`. An arm that also views is N041. A let's pattern that can fail is S105, which shows the match form.
- **Borrowed names:** an arm's name that borrows memory its subject owns is recorded in `facts.views`, so the control-flow graph refuses to replace or move the subject while the name is still used (S086, "borrows from it"), the way it already did for `peek`. Before, `match (b) { [xs, _] -> { b <- ...; xs[0] -| } }` read freed memory.
- **Control flow:** `letMatch` puts the value's move, and the names, on the path where the pattern matches, and runs the arms as a match that's no target of its own on the other, so a `-| match` in an arm reaches the match around the let.
- **Literals on a `Maybe`:** `checkPattern` looks through each `Maybe` around a literal or a range pattern's subject, records how many in `somePatterns`, and checks the pattern against what's inside. Coverage reads a literal or a range on a `Maybe` as its `Some`, holding the literal.

### Codegen

- **Layout:** a sum is a struct of its tag, the narrowest integer that numbers its variants, and an array of integers as wide as its most aligned payload, sized by the DataLayout to fit its largest. An enum is its tag, and a `Maybe[ptr[T]]` is the pointer, null for `None`. The target machine is made before codegen, so the DataLayout is known.
- **Helpers:** `tagOf`, `makeVariant`, `payloadAddress`, `payloadOf`, and `forOwningVariants`, which drop and copy use to free and copy the payload of the variant a value holds.
- **Wrapping:** `emitExpr` wraps a value in each `Maybe` sema recorded. A variant or a wrapped value lent to a view input is put in a temporary sized for what was made.
- **Comparisons:** `compareSums` compares tags, then the payloads of the variant both hold.
- **Patterns:** a variant tests its tag, then its payload like a pack, and binds its payload's names from the payload's value and address. A literal or a range on a `Maybe` tests that each layer is a `Some`, and compares what the innermost holds.
- **Moving out:** a taking arm binds its names with `bindParts`, as a let does, which now goes through variants and frees what a literal, a range, `_`, or `...` leaves. When the subject is a value made for the match that an arm takes, each other arm holds it in a frame of temporaries of its own, so it's freed where the arm ends or leaves.
- **Payloads** are stored element by element, by `storeWhole`, with each bool as its whole byte, so a copy of the payload's words reads every byte as what was stored.
- **Enum ranges** reuse integer ranges, with the last variant as the largest key.
- **Loop values:** a loop with a header stores `None` in its result where its header ends it.

### Debug Info

An enum is a DWARF enumeration. Any other sum is a struct of its tag, an enumeration, and a union of each variant's payload, named by the variant, and a `Maybe[ptr[T]]` is a typedef of the pointer. The gdb printers show a sum by the tag's variant and that variant's payload, a nullable `Maybe` as `Some[0x...]` or `None`, and a range of an enum by its variants' names. A named type's size is looked up through its typedef, which fixes records and ranges that hold named types.

**Optimized code:** before LLVM's pipeline, `optimize` in `tools/cheri/main.cpp` runs three steps on each function, so gdb shows sums and bools at -O2 and above:
- `copyAggregatesInMemory` turns an aggregate loaded from a stack slot and stored right away into a memcpy, so SROA splits where it goes into the parts written to the slot, rather than the slot's whole words, whose padding hides a part beside it;
- SROA splits every variable into its parts;
- `keepDebugParts` points each debug value read out of an aggregate with `extractvalue` at what was inserted into it, since the read is dead once nothing else uses it, and LLVM can't carry a debug value past an `extractvalue` it deletes. `widenBoolPart` gives a bool's one-bit part its whole byte, which gdb otherwise shows as optimized out, in tuples and records too.

### Language Server

A variant is a symbol with a use wherever it's made, matched, or named with its sum. Hover shows it as `Shape.Rect[w :: f64, h :: f64]`, completion lists variants as enum members, semantic tokens color them as `enumMember`, and references and definition find them.

### Tree-sitter

A variant's payload can have named values, `namedPayload`, and a variant pattern can say its sum, `Dir.N` and `Shape.Circle[r]`, and take named, typed, and `...` payloads. Zed highlights a variant pattern's sum as a type and a payload's names as properties, and colors `enumMember` tokens as constructors.

### Diagnostics

- **New:**
  - S123: `Maybe` takes one or two types
  - S124: a variant two sums share needs its sum's name
  - S125: `None` needs to know which `Maybe` it is
  - S126: a variant that holds something is made and matched with it
  - S127: a variant that holds nothing is written alone
  - S128: a `Maybe[T, E]` is matched, not discarded
  - S129: a missing value is a `Maybe`
  - P064: a yielded construction goes in parentheses
  - P065: a variant's payload is matched in brackets
  - P066: a type's arguments go in brackets
  - N041: moving out of a match whose arm views its subject
- **Narrowed:** N019 to protocols, and N027 to constructing from anything but a name.
- **Retired:** N011 (a value out of a loop with a header) and N012 (variant patterns).
- **Changed:** P050 for a name matched with `->` is reported by sema, since only a pattern can have one. S121 covers variants. S105 shows a let binding a match, S003 on a name moved out of a match names its subject, and S086 covers an arm's name that borrows from its subject.

## Tests

- **`tests/unit/sema/test_sema.cpp`:** "Sema: sums and Maybe" checks S123 to S129, choosing a variant, wrapping, coverage and its witnesses, `None[_]`, variants of the wrong sum, enum ranges, loop values, discards, habits, P066 nested and with `>>`, and literals and ranges on a `Maybe`. It also checks moving out of a match, where the subject moves, N041, and S105. "Sema: ownership" checks that moving an arm's name out takes the subject on that arm's path alone. "Sema: repeat" and "Sema: for-each" check loops that give a `Maybe`, and "Sema: slices" checks that an arm's borrowed name keeps its subject in place.
- **`tests/unit/parser/test_parser.cpp`** and **`test_printer.cpp`** check sums with named payloads, `Rect[w -> a, ...]`, `Dir.N`, `Shape.Circle[r]`, and `Some(n)` read as `Some[n]` with an error.
- **`tests/unit/lsp/test_lsp.cpp`** checks hover and references for variants.
- **`tests/features/sums.toya`** (11 tests) runs making, comparing, `Maybe`s, nested and viewing patterns, errors, a sum that holds itself, enum ranges, loop values, literals and ranges on a `Maybe`, taking variants apart into a let, and moving out of a match, from a binding or a made value, through `...`, `_`, and a `Some`, and in a loop.
- **`tests/debug/sums.moya`** prints every kind of sum, `Maybe`, and an enum range in gdb, and **`tests/debug/optimized_sums.moya`** prints sums, a `Maybe` of a sum, and bools in a payload and a tuple at -O2.
- **The grammar corpus** gets `sums.txt`.
- **Totals:** 449 tests with 0 failures, which includes:
  - every feature test, 288 of them, under valgrind at -O0 and -O3;
  - 16 debug programs;
  - the grammar's corpus.

## Current Limitations

- **Generic sums** of a user's own are N040 until generics, so `Maybe` is the only generic one.
- **Ordering variants,** `<`, `succ`, and `pred`, wait for `Ord` and the prelude.
- **No shorthand** passes an error on to the caller, until effects.
- **Moving out of a match** can't take an element or a borrowed input, until `take`, and an arm that moves out can't also view (N041).
- **gdb at -O2 and above** still shows a variable optimized out when the optimizer deletes it after inlining, like the outputs of an inlined call nothing reads, since `keepDebugParts` runs only before the pipeline.
