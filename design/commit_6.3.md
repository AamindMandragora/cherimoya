# Commit 6.3: Generics, Scoped Inputs, and the Prelude

## The Feature

- **Generic functions** take type parameters in brackets after `let`, and are called with their types worked out or written:

  ```
  let [T] (a :: unscoped T) -> id -> (r :: T) { a -| }
  let [T] (m :: scoped Maybe[T], fallback :: unscoped T) -> orElse -> (r :: T) { ... }

  let x <- id(5);
  let s <- id(arr[i64]([1, 2]));
  let k :: i8 <- orElse(None, 4);
  let n <- id[i64](2);
  ```

- **Checked where they're written.** A generic's body is checked once, with each type parameter a type it knows nothing about, so its mistakes are reported in it, never in a call of it. A type parameter behaves like an owning type: it moves, an input of it borrows, and `unscoped` or `scoped` takes it over.
- **Types are worked out** from the arguments, then from the type the call is expected to be, then from literals and packs, then from bare variants, so `orElse(None, xs)` learns `T` from `xs` before it checks `None`. A type nothing decides is S130, with how to write it.
- **Scoped inputs:** `(a :: scoped T)` takes over what it's given, like `unscoped`, and frees whatever it doesn't move on, the way a binding frees what it holds at the end of its scope. An input with no mode still borrows, and an `unscoped` one has to move what it holds on every path. Only an input can be scoped (S133). A borrowed input that's moved now suggests `scoped`.
- **Comptime integers** are parameters of an integer type, `[T, N :: i64u]`, known when the program compiles:

  ```
  let [N :: i64u] (xs :: arr[N, i64]) -> sum -> (s :: i64) {
      let total :: mut <- 0;
      repeat (i) <- [0, ..., <N] { total +<- xs[i]; }
      total -|
  }
  let [T, N :: i64u] (fill :: T) -> filled -> (r :: arr[N, T]) { arr[N, T](fill) -| }
  let [K :: i8] () -> shifted -> (r :: i8) { K * 2 -| }

  sum([1, 2, 3]); filled[i64, 4](2); shifted[-3]();
  ```

  `N` reads as a value in the body and is a constant in each copy. `arr[N, T]` is a fixed array sized by it, which only an unsigned one can be (S134). A length that only uses it, `arr[N + 1, T](0)`, is on the heap, in the generic and its copies alike. `N` is worked out from an array's size, including another generic's own `N`, or written in brackets as a value the program knows when it compiles (S135).
- **Generic types** take parameters the same way, and each combination of arguments is its own type:

  ```
  type Pair[A, B] <- [first :: A, second :: B];
  type List[T] <- Cons[T, ptr[List[T]]] | Nil;
  type Vec[N :: i64u] <- arr[N, f64];

  let p <- Pair <- [first <- 4, second <- true];
  let l <- Cons <- [1, ptr[List[i64]](Nil)];
  let n :: List[bool] <- Nil;
  let [T] (l :: List[T]) -> length -> (n :: i64) { ... }
  ```

  A value's arguments are worked out from what it holds, then from what it's expected to be. Where it's a type, a generic type is written with every argument, `List[i64]`. It can hold itself through a handle with its own parameters, `List[T]` in `List[T]`, but not with others (N040), and a refinement over its parameters waits for bounds (N040).
- **The prelude,** `src/prelude/prelude.moya`, declares `type Maybe[T, E <- void] <- Some[T] | None[E];` with its documentation, which the editor shows on hover and opens on going to a definition. The compiler gives that declaration what no other sum has, as before: a `T` flowing into a `Maybe[T]` as its `Some`, a match narrowing to `Some[T]`, a `Maybe[ptr[T]]` as a nullable pointer, and `Maybe[T]` as `Maybe[T, void]`.

## Why

- **Checked at definition.** A template checked only in each copy reports its own mistakes at whichever call reaches them first, in terms of types the caller never wrote. Checking once with opaque parameters makes a generic's errors its own, and keeps it honest about what it assumes, which bounds will make explicit in 6.4.
- **A type parameter owns.** Treating `T` as possibly holding heap memory is the only choice that's safe for every type, and a copy for an `i64` loses nothing, since moving an `i64` copies it.
- **`scoped`.** Before, an input either borrowed or had to move what it held on every path, so a function that keeps a `Maybe`'s value on one path and drops it on another couldn't be written without a dummy move. `scoped` gives an input a binding's ending: what's left is freed.
- **Comptime integers before an evaluator.** Array sizes already fold, so integers known when compiling are what's needed for generic arrays, and a full evaluator, with types as values, is its own commit (6.5).
- **Copies, not boxes.** One copy per combination of arguments keeps values unboxed and laid out as they are, which is what the language promises about memory, and gdb shows each by its arguments.
- **Only regular recursion.** `List[arr[T]]` inside `List[T]` would need a copy for every depth, so it's refused where it's written. Types that build such a cycle between them are caught by a depth limit.
- **The prelude declares `Maybe`, the compiler builds it in.** Its implicit wrapping, narrowing, and nullable pointers can't be written in cherimoya yet, and making it an ordinary generic sum would touch about 80 sites for no change in behavior. Declaring it in the prelude puts its documentation and definition where a user looks for them, like Rust's lang items.

## Implementation

### Types

- **`ParamSemaType`** (`SemaTypeKind::Param`) is a type parameter, or what stands for a comptime integer in a type, never interned. `owns` is true for it.
- **`ArraySemaType::sizeParam`** is an array sized by a comptime integer, interned by `sizedArrayType`.
- **`NamedSemaType`** has `origin`, the generic it's a copy of, and `args`, a `TypeArg` for each parameter: a type, a value, or the parameter standing for one. A generic type's own arguments are its parameters, so `isGeneric` is `origin` being null with arguments, and its `toString` shows them, `List[T]`.

### Parser

- **`FnDecl`** keeps its tokens and where it starts, and `Parser::reparse` reads a copy of it again.
- **`scoped`** is a keyword and a mode, wherever `unscoped` is.

### Sema

- **Declaring:** `declareParams` makes a type symbol for each type parameter and a binding for each comptime integer, with its `ParamSemaType` in `sizeParams`, and reports bounds and defaults as N043. `declareGeneric` keeps a function's in `genericParams`, and `hoistTypes` keeps a type's in `typeParams`, resolving its definition inside `withTypeParams`.
- **Working out arguments:** `unify` matches an input's type against an argument's, part by part, into a `Given` of types and `Size`s, through arrays, handles, tuples, functions, `Maybe`s, and copies of the same generic type. `fits` says whether an argument could be what decides one at all, so a `bool` given to an `arr[N, T]` is a mismatch, not S130. `specialize` checks a generic call's arguments in tiers and asks `instantiate` for its copy, and `comptimeValue` checks and folds a comptime integer written in brackets.
- **Function copies** are keyed by the generic and what it was given, and named by it, `sum[3]`. Each copy is reparsed and checked muted, at the end of the statements its generic is declared in, with its type parameters naming what it was given and its comptime integers as constants (`copyValues`). A copy that fails is N042 at the call that asked for it. While a copy is checked, what the editor reads is cut back afterwards, so references and hover see only what's written.
- **Type copies:** `resolveTypeCopy` reads `List[i64]` where it's written, with S131 and S132, and `typeCopy` makes a copy once, before what it's made of, so a type that holds itself finds its copy. `resolveCopy` substitutes what it was given into its generic's definition, and copies asked for while definitions are still being resolved wait in `pendingTypes`. `substitute` and `holdsParam` go through copies and sums, and `holdsParam` can look for only one generic's parameters.
- **Values of generic types:** `chooseVariant` takes the copy expected, `List[i64]`, for a generic sum's variant. Otherwise `constructVariant` and `checkConstruct` check the pack with an `Inferring` that `checkPack` and `checkNamedPack` learn from: each element whose type is known is checked against it, and each that isn't teaches `unify` what it is. `copyFrom` asks for the copy, with S130 for a parameter still unknown. `bareVariant` asks with nothing learned, so `Nil` needs its copy expected.
- **Scoped inputs:** `Symbol::isScoped`, and `isTaking` for an input that's scoped or unscoped. The control-flow graph adds a scoped input as an owner, so what it doesn't move is dropped.
- **Comptime integers in a generic:** a length that's exactly `N` makes an `arr[N, T]`, and one that uses it otherwise, `usesSize`, an `arr[T]`. A constant index into an `arr[N, T]` is checked when the program runs.

### Codegen

- **Copies:** codegen skips a generic function and declares and emits each copy, through `isGenericFn` and `copiesOf`, and `calledName` strips a written `f[i64]` callee. A copy's comptime integer is emitted as its constant, `copyValueOf`.
- **Generic types** need nothing new: a copy is a named type over its substituted definition, laid out like any other, and a generic itself is never lowered.

### Debug Info

A copy is named by what it was given, `id[i64]`, `sum[3]`, `List[i64]`, and its values print the way any sum, record, or array does.

### Language Server

- A generic shows with its parameters, `let [T] (a :: unscoped T) -> id -> (r :: T)`, a type parameter as its name, and a generic type as its definition. A copy adds no uses, so references find what's written.
- **The prelude** is a document of its own, `preludeDocument`, embedded at build time like the gdb printers. Hover on `Maybe`, `Some`, or `None` shows the prelude's declaration and documentation, and going to the definition writes a copy of it to `$XDG_CACHE_HOME/cheri/prelude.moya` and opens it there. A binding of the same name is the user's own.
- A type's definition written across lines shows joined onto one, without its comments, when it's short enough.
- `scoped` has keyword help, and hover shows an input's `scoped` or `unscoped`.

### Tree-sitter

`scoped` is a mode. Generic parameters, comptime integers, and generic types already parsed.

### Diagnostics

- **New:**
  - S130: a generic's types have to be known where it's used
  - S131: a generic is given the types it takes
  - S132: a generic's brackets hold its types and comptime integers
  - S133: only an input can be scoped
  - S134: an array's size parameter is unsigned
  - S135: a generic's comptime integer is known when the program compiles
  - N042: a generic's copy failed its check
  - N043: bounds and defaults on a generic's parameters
- **Narrowed:** N040 to a refinement over a generic's parameters and a generic type holding itself, or another, with other arguments.
- **Retired:** N009 (generic functions).
- **Changed:** S003 suggests `scoped`, S005 covers it, and S109 names a generic type with its parameters.

## Tests

- **`tests/unit/sema/test_sema.cpp`:** "Sema: generic functions" checks calling, inference in tiers, S130 to S132, and owning type parameters. "Sema: scoped inputs" checks freeing, moving, and S133. "Sema: comptime integers" checks N043, S134, inference from arrays, values in brackets, S135, and lengths using `N`. "Sema: generic types" checks writing them, S131 and S132, holding themselves, N040, inferring a value's arguments, S130, and generic functions over them.
- **`tests/unit/lsp/test_lsp.cpp`** checks hover and references for generics, scoped inputs, and generic types, and "LSP: the prelude" checks that its `Maybe` is the one the compiler builds in, opens there, and that a binding of a prelude name hovers as itself.
- **`tests/features/generics.toya`** (11 tests) runs generic functions over plain and owning types, scoped inputs, comptime integers, a trapping index, and generic products, sums, and sized types. **`tests/features/handles.toya`** gets scoped inputs.
- **`tests/debug/generics.moya`** shows copies of functions and of a generic type in gdb.
- **The grammar corpus** gets a scoped input.
- **Totals:** 465 tests with 0 failures, which includes every feature test under valgrind at -O0 and -O3.

## Current Limitations

- **Bounds** on a generic's parameters wait for protocols in 6.4, so a type parameter can only be moved, passed, stored, and matched.
- **Defaults** for a generic's parameters wait for 6.4 too, though the prelude's `Maybe` has one built in.
- **Types as values,** `(T :: type)`, and comptime code beyond folding integers wait for the evaluator in 6.5.
- **A refinement over a type parameter,** and generic types that hold themselves with other arguments, are N040.
- **`Maybe` stays built in.** The prelude declares it, but it isn't an ordinary generic sum, and the prelude is the editor's alone until modules let a program read a second file.
- **A field of a type parameter** can't move out of a borrowed value, N033, until `take`.
