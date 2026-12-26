# 5. Types

## 5.1 Definitions

Every type definition has the form `type Name[generics] <- RHS;`:

| Form | Example | Meaning |
|---|---|---|
| newtype | `type NodeId <- i64u;` | a distinct type, explicit conversion both ways, inheriting the underlying type's operators and protocol implementations, which it can override or delete. `NodeId + NodeId` is a `NodeId`, and a `NodeId` never mixes with an `i64u` |
| refinement | `type Percent <- i64 {p : 0 <= p <= 100};` | a subtype that substitutes into its base. Values flow in when the predicate is proven, or are checked per tier. Inherits protocol implementations, and its operators give its base's type, so `Percent + i64` is an `i64` |
| product | `type Point <- [x :: f64, y :: f64];` | a newtype over a record, which inherits like one, and only ever matches itself, optionally with an invariant `[...] {p : ...};` |
| sum | `type Shape <- Circle[r :: f64] \| Rect[w :: f64, h :: f64] \| Dot;` | tagged, two or more variants, each holding a payload of types, `Circle[f64]`, or of named values, `Circle[r :: f64]`, or nothing |
| enum | `type Dir <- N \| E \| S \| W;` | a payload-free sum, ordered and ranged over by its variants |
| protocol | `type Ordered[T] <- [let (a :: T, b :: T) -> cmp -> (o :: Order)];` | a pack of signatures, separated by commas, recognized by the leading `let` |
| generic | `type Maybe[T] <- Some[T] \| None;` | |

A single alternative is never a sum, so `type Wrapper <- Foo[i64];` is a newtype of `Foo[i64]`. Type aliases and unsafe unions don't exist.

- **Variants** are named in their sum's scope, so two sums can share a variant's name (2.4), and have to be distinct within one. A payload's values are all named or all unnamed (S114), with distinct names (S111).
- **`Maybe[T]` and `Maybe[T, E]`** are built in, `Some[T] | None` and `Some[T] | None[E]`. Either side can hold nothing, `[]`, which is what it holds when it isn't written, so `Maybe[[], E]` is whether something worked or why it didn't, `Some | None[E]`, made with a bare `Some` and matched with `Some ->`, and `Maybe` alone is `Some | None`. `Maybe` takes at most two types: `cherimoya expected at most 2 types in 'Maybe', 'Maybe[T]', or 'Maybe[T, E]', got 3 instead` (S123). A variant of any generic sum whose type parameters are all given `[]` holds nothing the same way, so `Box[[]]`'s `Full` is made and matched alone. A variant that holds nothing is matched alone (S127), but `_` ignores whatever's there, so `Some[_]` and `Full[_]` still fit one emptied this way, which is what lets a generic over `Maybe[T, E]` or `Box[T]` take a `T` that's `[]`, while a variant that never held anything, like `Dot`, is still S127 with `Dot[_]`. `Some[T]` is its own type, a `T` known to be there (2.4), which tells `Maybe[Maybe[T]]`'s layers apart. Another language's `Option[T]`, `Optional[T]`, `Nullable[T]`, OCaml's `option` and `result`, `Result[T, E]`, and `null` are `Maybe[T]`, `Maybe[T, E]`, and `None` (S129), with a fix, and a bare `Option` or `Result` names the types it takes, `Maybe[T]` or `Maybe[T, E]`.
- **Layout:** a sum is its tag, which variant it holds, as narrow as numbers them all, then room for its largest payload, aligned for its most aligned one. An enum is its tag alone, and a `Maybe[ptr[T]]` is the pointer, with `None` as null.
- **Holding itself** works the same way for a sum, through a handle: `type Expr <- Num[i64] | Add[ptr[Expr], ptr[Expr]];`. Freeing and copying a sum go through the variant it holds.

- **Where:** a type definition can go anywhere a function can, and is visible in its whole scope, like a function, so definitions can name each other in any order. Types and values are named apart, so a type and a value can share a name. A name no definition gives is `cherimoya requires a type to be defined to use it, please define 'Id' with 'type Id <- ...;'` (S116).
- **Holding itself:** a type can hold itself only through a handle, `type Tree <- [value :: i64, children :: arr[Tree]];`, since holding itself directly would never end (S109).
- **Literals and packs** written where a newtype or a product is expected take that type, so `let n :: NodeId <- 3;` and `let p :: Point <- [x <- 1.0, y <- 2.0];` need no conversion.
- **Predicates run where values become the type:** a refinement's and an invariant's predicate is checked wherever a value flows in, is converted, or is constructed, and again after every write into a value that has one, whether it's an assignment to a field, `p.x <- -1.0`, or a write through a view of part of it, in the function that has the view or in any function it's passed to, so the trap points at the line of the write: `trap at line 4: 'p' isn't a Pos, since it doesn't hold 'p.x >= 0.0'`. Since it runs wherever the type is made, a predicate can't read a local of the function the type is defined in (S112).

## 5.2 Refinements

- **In type definitions,** the binder is named explicitly: `{p : 0 <= p <= 100}`.
- **On inputs, outputs, and bindings,** the predicate uses the binding's own name: `a :: i64 {a >= 0}`.
- **Input refinements are preconditions,** and output refinements are postconditions. Outputs may mention inputs, sibling outputs, and `old p`:

  ```
  let (a :: i64 {a >= 0}, b :: i64 {b > 0})
      -> divmod
      -> (q :: i64, r :: i64 {0 <= r < b && a = q * b + r}) { [a / b, a % b] -| }
  ```
- **Entry values:** inside an output refinement, `old p` means input `p` as it was on entry: `{nodeCount(g) = nodeCount(old g)}`.
- **Pure functions only.** Functions called inside refinements must be pure and terminating. Purity is inferred.
- **No recursion yet.** Until termination measures exist, a recursive function may not appear in a refinement. Non-recursive pure functions and folds are allowed.
- **Quantifiers** are folds: `(&&, true)[...]` and `(||, false)[...]`.
- **Flow sensitivity:** match subjects, patterns, and guards establish facts for Z3 inside their arms.
- **Bounds and placement:** a refinement that bounds a size decides stack placement (4.4).

## 5.3 Protocols

A protocol is a set of operations that any number of types can each provide.

- **Implementer parameter:** a protocol's first type parameter is the implementer. A bound fills it in implicitly: `T :: Ordered` means `Ordered[T]`, and `L :: Iterable[peek i64]` means `Iterable[L, peek i64]`.
- **Satisfaction is structural:** `T` follows `P` if functions matching every signature in `P` are visible, with `T` for the implementer and each input taken the same way, `peek`, `peek mut`, `scoped`, or `unscoped`. There's no declaration and no `impl` block. A written `==` or `cmp` matches however it takes its values, since its shape is checked where it's defined.
- **Defaults:** a member can have a body, `let (a :: T, b :: T) -> differs -> (r :: bool) { !a.same(b) -| }`, which every type following the rest of the protocol gets unless it defines its own. A default is checked once, over the implementer, where the protocol's members are what the implementer has, and each type that uses it gets its own copy, like a generic's (5.4). An operator can have one too, which a type uses only when nothing else defines that operator for it, never in place of a built-in one.
- **Methods:** each signature whose first input is the implementer is a method of every type that follows the protocol, called as `x.m()` or `m(x)` (2.2).
- **Small protocols:** each protocol is one capability. A call on a known type dispatches statically, so many small protocols cost nothing.
- **Bundles:** `type Numeric[T] <- Arithmetic & Ordered;` is a protocol with no members of its own, followed by every type that follows each one in it, so `[T :: Numeric]` stands for them all. One can be given types, `type Scales[V, K] <- Addable & Multipliable[K];`.
- **Literals for any type:** `IntExpressible` is followed by every type a whole number can be written for, and `FloatExpressible` by every type `1.5` can. Every number follows the first, since `2` can be an `f64`, and only floats follow the second. A type of your own follows one by having the function it names:

  ```
  let (n :: i128) -> fromInt -> (m :: Money) { [i64(n) * 100] -| }
  let (x :: f128) -> fromFloat -> (m :: Money) { [i64(x * 100.0)] -| }
  ```

  A literal is then given to it wherever a `Money` is expected, `let m :: Money <- 5` and `m + 1`. `m * 3` with a `*` that takes a `Money` and an `i64` uses that one. A generic writes literals for a type bounded by one, `[T :: Addable & IntExpressible]`, with no other number protocol. A type with only a `fromFloat` is made from whole numbers by it too, the same as a built-in float, so it follows both. A `Money` with only a `fromInt` given `1.5` is `cherimoya requires 'Money' to follow 'FloatExpressible', please define 'fromFloat' for it` (S148), the same as `fromFloat(1.5)`.
- **Reasons for any type:** `ErrorExpressible[T, E]` is followed by every `T` that a reason of type `E` can be passed on as, by having `let (e :: E) -> fromError -> (r :: T)`, one for each `E`. `<-|` calls it when a `None[E]` leaves a function that yields a `Maybe[U, T]` (3.4), and a generic asks for it with `[T :: ErrorExpressible[E]]`.
- **`String`** is followed by the three kinds of string (5.8), on the heap or of a fixed length, and by nothing else. `let [S :: String] (s :: S) -> shout -> (t :: arr[i8u]) { "{s}!" -| }` takes any of them.
- **Number protocols** are followed only by built-in types, and are named for them:

  | Protocol | Types | Prefix `-` |
  |---|---|---|
  | `Int`, `IntU`, `IntW`, `IntUW` | `i8` to `i128`, and the same with `u`, `w`, or `uw` | all but `IntU` |
  | `Integer` | all of those | no |
  | `Float`, `FloatN` | the NaN-free floats, and the NaN-carrying ones | yes |
  | `Floating` | all of those | yes |
  | `Char` | `ascii` and `rune` | no |

  A width in the brackets takes only the type of that width, so only an `i32` is an `Int[32]`. A value of a type bounded by one copies, converts with `i64(a)` and `T(x)`, and counts in a range, where a float needs a stride as it always does. The length of a `range[T]` is an unsigned integer as wide as `T`, a type of its own inside the generic, `range[T].len()`, which takes literals and converts, `i64(r.len())`.
  - **Literals** can be any of them, so `a + 300` works with `[T :: Int]`. A literal nothing the protocol takes could hold is an error where it's written.
  - **The call picks the type:** the narrowest that holds every argument and every literal the generic uses, those of the generics it calls included, and an argument narrower than that converts to it. With `a + 300` in `f`, `f(x)` on an `i8` is an `i16`. Literals alone are an `i64` or `f64`, or an `i128` or `f128` when only that holds them.
  - **What's fixed stays:** a type that's written, `f[i8](x)`, expected, or part of another, like the `i8` of an `arr[i8]`, is never changed, and neither is a wrapping integer, so one that doesn't hold a literal is an error: `cherimoya requires 300 to fit in 'i8' to call 'f' with it, please use a wider type, since 'f' uses it`.
- **Assertion:** `wit {T :: P};` asserts satisfaction at the definition site, `wit {arr[i64] :: Holds[i64]};` giving the protocol's other type parameters in its brackets. What's missing is reported as the definition to write for `T`.
- **Ambiguity:** more than one visible candidate implementation is an error, resolved by module, protocol, or ascription (2.2).
- **Retrofitting** a protocol onto a type you didn't write is just defining the functions. Witness identity keeps this coherent.
- **Dispatch** is static when the type is known, and goes through a vtable for protocol values.

**Witnesses are part of type identity.** Satisfaction depends on what's visible, so two modules can see different implementations of the same protocol for the same type. The type system keeps them apart:

- **Which bounds count:** only bounds declared on a type itself. `type Map[K :: Ordered, V]` records a witness for `Ordered[K]`, and `type List[T]` records none. Function-level bounds never split types.
- **Resolution:** the witness is resolved where the type is instantiated, against the implementations visible there.
- **Identity:** the instantiation key is the head, the arguments, and the witness for each type-level bound. `Map[Key, i64]` built with module A's `cmp` and with module B's `cmp` are different types with different mangled names.
- **Witnesses flow from arguments into bounds.** A generic function receiving a `Map[K, V]` satisfies its own `K :: Ordered` with the witness that argument carries. A bound is resolved fresh only when no argument carries a witness for it, and two arguments carrying different witnesses for the same bound are an error.
- **Diagnostics** show witnesses only when they are the difference, with notes at both implementations and both instantiation sites:

  ```
  cherimoya expected Map[Key, i64] with Ordered[Key] from module desc, got Map[Key, i64] with Ordered[Key] from module asc instead
  ```

**Operator overloading:** the operator goes in the name slot of a definition, and arity tells unary from binary:

```
let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }
let (a :: Vec2) -> - -> (r :: Vec2) { [-a.x, -a.y] -| }
```

- **Overloadable:** the built-ins `+ - * / % & | ^ << >> ~ ! ==`, and every extra operator.
- **Comparisons** are derived from `PartiallyOrdered.partialCmp`, which keeps chained comparisons consistent, and for an ordered type that's `Some[cmp(a, b)]`. Two values that don't compare make each of `<`, `<=`, `>`, and `>=` false. Number comparisons are built in.
- **Equality and order are about `==`,** never `=`. `Equatable` is an equivalence: every value equals itself, so all NaNs are `==`. An `Ordered` type's `Same` means `==`, and IEEE's comparisons, where a NaN equals nothing, are `std.float`'s `ieeeEq`, `ieeeLt`, and the rest.
- **The logical operators** can't be overloaded, since an overload is a call that evaluates both sides.
- **Generic definitions:** an operator can have type parameters, `let [T :: Addable] (a :: Pair[T], b :: Pair[T]) -> + -> (r :: Pair[T]) { ... }`, as can `==`, `cmp`, and `partialCmp`. Its types are worked out from its operands alone, so a parameter they don't decide is S130, and its operands can't both be bare type parameters (S137).
- **Which definition is used:** one for exactly these types, then one the operands flow into, then a generic one, then a protocol's default. Two generic ones that both fit are S146.

**Lang protocols** (in the prelude):

| Protocol | Used by |
|---|---|
| `Equatable[T]` (`let (a :: T, b :: T) -> == -> (r :: bool)`) | deep equality override, required for recursive types, followed by every value |
| `PartiallyOrdered[T]` (`let (a :: T, b :: T) -> partialCmp -> (o :: Maybe[Order])`) | `<` `<=` `>` `>=`, `None` for two values that don't compare. A type writes one when only some of its values compare, which leaves it with no `cmp` unless it writes that too, and what holds it is ordered partly by what it's made of |
| `Ordered[T :: Equatable & PartiallyOrdered]` (`let (a :: T, b :: T) -> cmp -> (o :: Order)`) | `cmp`, the total order, followed by every type whose values all compare, a float that can be NaN too, by the total order that puts every NaN first |
| `Addable`, `Subtractable`, `Multipliable`, `Divisible`, `Remaindable`, `BitAndable`, `BitOrable`, `BitXorable`, `LeftShiftable`, `RightShiftable`, each `[A, B <- A, R <- A]` (`let (a :: A, b :: B) -> + -> (r :: R)`) | `+` `-` `*` `/` `%` `&` `\|` `^` `<<` `>>`, followed by every type the operator is built in or defined for |
| `Negatable`, `BitInvertible`, `Invertible`, each `[A, R <- A]` (`let (a :: A) -> - -> (r :: R)`) | prefix `-` `~` `!` |
| `Sized[T]` (`len`) | `xs.len()`, lengths in refinements, slices |
| `Default[T]` (`default`) | `default()`, which makes the type expected of it, and `arr[n, T]()`. `0`, `0.0`, `false`, `'\0'`, a `Maybe[T]`'s `None`, and an empty `arr[T]` are built in, and a record, a tuple, or a fixed array has one when all its parts do, where a field's own default comes first. A sum, a refinement, and what holds a pointer have none unless one is written (S057, S148) |
| `Arithmetic` (`+` `-` `*` `/` `%`), `Numeric` (`Arithmetic & Ordered`), `Bitwise` (`&` `\|` `^` `~` `<<` `>>`) | bundles for bounds |
| `Clone[T]` (`clone`) | deep copies |
| `Drop[T]` (`drop`) | custom cleanup at the end of a scope |
| `Iterable[T, E]` (`at(s, i) -> Maybe[E]`, `E` may be a view type) | `repeat (x) <- xs`, membership clauses |
| `Allocator[A]` (`alloc`, `release`) | `unscoped` allocation, handles, `chunk` |
| `Fn[F, [Args], R]` | closures and functions as values |

Every built-in method a type has comes from a protocol it follows: arrays have `len` because they follow `Sized`.

## 5.4 Generics

```
let [T] (a :: unscoped T) -> id -> (r :: T) { a -| }
let [T, N :: i64u] (xs :: arr[N, T]) -> count -> (n :: i64u) { N -| }
type Pair[A, B] <- [first :: A, second :: B];
type List[T] <- Cons[T, ptr[List[T]]] | Nil;
type Vec[N :: i64u] <- arr[N, f64];
```

- **Parameters** go in brackets after `let` or a type's name. A bare name is a type parameter, and `N :: i64u` is a comptime integer, an integer of that type known when the program compiles. Any integer type works, but only an unsigned one can size an array (S134).
- **Checked where it's written.** A generic's body is checked once, with each type parameter standing for a type it knows nothing about, so a mistake is reported in the generic, not in some call of it. A type parameter behaves like an owning type: it moves rather than copies, an input of it borrows, `(a :: unscoped T)` takes it over, and `(a :: scoped T)` takes it over and frees what it doesn't move on (4.6).
- **Bounds** say what a type parameter can do, `[T :: Ordered]`, with `&` for several, `[T :: Ordered & Shape]`, and a protocol's other type parameters in brackets, `[C :: Holds[i64]]`. A bound is a protocol (S149). In the body, a bounded parameter has its protocols' members, as functions, operators, and methods, `a < b`, `cmp(a, b)`, `s.area()`, their defaults, and what each protocol requires of its own parameters, so `[T :: Ordered]` is `Equatable` and `PartiallyOrdered` too. Without a bound, a parameter is unordered (S142) and has no methods, though `==` holds for every type, bounded or not. Each call gives a bounded parameter a type that follows its bounds (S148), with a note at the bound, where a built-in operator follows an operator's member, `sum(2, 3)` for `[T :: Add]`, and a caller's own parameter follows by its bounds, so `[U]` calling `least[T :: Ordered]` is told to bound `U`. `wit {T :: P};` on a parameter checks its bounds.
- **A generic type's bounds**, `type Tree[K :: Ordered, V]`, hold for every type it's given, `Tree[range[i64], bool]` being S148, so a generic using `Tree[K, V]` bounds its own `K` the same way. Its witness, which `cmp` it was made with, isn't part of its identity until modules arrive (5.3).
- **A comptime integer reads as a value** in the body, `N`, which is a constant in each copy. `arr[N, T]` is a fixed array sized by it, as an input, an output, or made with `arr[N, T](fill)`. A length that only uses `N`, like `N + 1`, makes an `arr[T]` on the heap, in the generic and its copies alike. An index into an `arr[N, T]` is checked when the program runs.
- **Arguments are worked out** from what a generic is given, then from the type its value is expected to be: `id(5)`, `count([1, 2, 3])`, `let n :: List[bool] <- Nil;`, `Pair <- [first <- 4, second <- true]`. They can also be written, `id[i64](5)`, `count[bool, 2](bs)`, and a generic type is always written with them where it's a type, `List[i64]`, `Vec[3]`. One nothing decides is S130, with how to write it.
- **Comptime integers written in brackets** are values the program knows when it compiles, `filled[i64, 4](0)`, `shifted[-3]()`, or an immutable binding of one (S135), checked as the parameter's type.
- **A generic type** can hold itself through a handle with its own parameters, `List[T]` inside `List[T]`, but not with other ones, `Nest[arr[T]]`, which would need copies without end (N040).
- **Refinements, invariants, and field defaults over type parameters,** `type Small[T :: Int] <- T {s : s < 10};`, `type Span[T :: Ordered] <- [lo :: T, hi :: T] {s : s.lo <= s.hi};`, are checked once over the parameters, so a predicate uses only what their bounds give it, and each copy runs its own. A literal one uses has to fit the type it's given, so `Small[i8]` with `s < 300` is S151.
- **Copies:** every combination of arguments a program uses gets its own copy, `id[i64]`, `count[bool, 2]`, `List[i64]`, which is what gdb shows.
- **Brackets, not angles:** another language's angle brackets, `Option<i64>`, are `cherimoya uses '[...]' for a type's arguments instead of '<...>' as follows: Option[i64]` (P066), with a fix for each pair.
- **Defaults:** `type Pair[A, B <- A]` is what a parameter is when nothing else decides it, so `Pair[i64]` is `Pair[i64, i64]` and `[T :: Addable]` is `Addable[T, T]`. A default can only use the parameters before it (S132).
- **Bounds decide types too:** in `let [A :: Multipliable[B, R], B, R] (a :: A, b :: B) -> times -> (r :: R)`, `R` is what the one `*` taking an `A` and a `B` gives.
- **Later:** A type as a value, `(T :: type)`, waits for the comptime evaluator in 6.5.

### The Prelude

`src/prelude/prelude.moya` holds what every program can use without importing it, written in cherimoya. Today that's `Maybe`:

```
type Maybe[T <- [], E <- []] <- Some[T] | None[E];
```

The compiler gives `Maybe` what no other sum has: a `T` flows into a `Maybe[T]` as its `Some`, a match narrows a `Maybe` to `Some[T]`, a `Maybe[ptr[T]]` is the pointer with `None` as null, and `Maybe[T]` is `Maybe[T, []]`, whose `None` holds nothing. The editor shows `Maybe`, `Some`, and `None` as the prelude declares them, with what it says about them, and opens the prelude on going to their definition.

## 5.5 Integers

An integer type is three facts, spelled in its name: width (8 to 128), signed or unsigned (`u`), and trapping or wrapping (`w`). An integer literal nothing decides is an `i64`. `Int`, `IntU`, `IntW`, and `IntUW` are the protocols of each kind, and `Integer` of them all (5.3).

- **Integers of different types never mix.** `x + y` with an `i8` and an `i16` is `cherimoya requires both sides of '+' to have the same type, please convert one of them`, with notes on each side's type. Conversions are explicit.
- **Operators:** arithmetic and comparisons take any number, and bitwise operators take any integer. Prefix `-` takes a signed or wrapping integer. Negating a trapping unsigned value is a compile error that suggests the signed or wrapping type.
- **Trapping integers** trap on overflow unless it's proven not to happen: `trap at line 3: 'x * 2' overflowed i8`.
- **Wrapping integers** are two's complement.
- **Division:** dividing by zero traps for every integer, wrapping ones included. A signed minimum divided by -1 traps for a trapping type, and gives the minimum for `/` and zero for `%` for a wrapping one.
- **Shifts:** an amount outside 0 to the width minus one traps for a trapping type, and is taken modulo the width for a wrapping one. A right shift is arithmetic for signed types and logical for unsigned ones.

  > Open: whether a trapping left shift traps when it shifts set bits out of the top.

**Literals** take the type their context expects, and are `i64` otherwise. The expected type flows from a binding's annotation, an assignment's place, an input, a function's output, the other side of an operator (whichever side the literal is on, with a chain taking its first typed operand's), a match's subject, and an annotation. A literal that doesn't fit is a compile error, for wrapping types too: `cherimoya requires 300 to fit in 'i8', please use a wider type or convert it explicitly`. A negated literal is checked whole, so `-128` fits in an `i8`. Literals are read with 128 bits of headroom.

> Open: whether a literal takes its type from a scope it's yielded to, as in `let x :: i8 <- { 5 -| };`.

**Conversions** between integers: into a trapping type, the value must survive the round trip and keep its sign, or it traps. Into a wrapping type, the low bits are kept, so `i8w(300)` is `44`, which is the explicit way to ask for modular arithmetic.

## 5.6 Floats

A float type is an encoding and whether it's NaN-free. The plain name is NaN-free and an `n` makes it NaN-carrying.

| Types | Encoding | Notes |
|---|---|---|
| `f8` = `f8e4m3`, `f8e4m3n` | OCP E4M3FN, bias 7 | no infinity, max finite 448. Overflow traps in `f8` and gives NaN in `f8e4m3n` |
| `f8e5m2`, `f8e5m2n` | OCP E5M2, bias 15 | IEEE-shaped, has infinity, max finite 57344 |
| `f16`, `f16n` | IEEE binary16 | |
| `f16e8m7`, `f16e8m7n` | bfloat16 | f32's exponent range |
| `f32` `f64` `f128` (and `n` forms) | IEEE binary32/64/128 | |

`f8e4m3n` is never shortened to `f8n`, which would hide its encoding. AMD's FNUZ FP8 variants are not supported. Saturating FP8 conversion is a stdlib intrinsic.

- **Floats of different types never mix,** and a NaN-free float and its NaN-carrying twin are different types. Arithmetic and comparisons take any float, and bitwise operators take none.
- **NaN-free floats** trap on any operation that would make a NaN (0/0, inf - inf, 0 * inf, square root of a negative): `trap at line 2: 'x / x' made a NaN, which f64 can't hold`. Infinities are numbers, so `1.0 / 0.0` is +inf. The check is one `fcmp uno` plus a never-taken branch, elided where Z3 proves it can't fire and absent in the unsafe tier. NaN-free floats get no fast-math flags, so the checks survive optimization. Negation flips the sign bit and isn't checked.
- **NaN-carrying floats** use IEEE arithmetic, and their deep equality and orderings use the total order: every NaN sits below every number (including -inf), all NaNs are equal, and `-0.0 == +0.0`. `a < b` is "a is NaN and b isn't, or a is less", `a <= b` is "a is NaN, or b isn't and a is at most b", and `a == b` is "both are NaN, or they're equal". Where Z3 proves an operand non-NaN, the comparison is a plain `fcmp`.
- **Shallow equality** compares bits for every float.

**`nan`** is the float that isn't a number. It takes the expected float type, which has to be NaN-carrying, and is `f64n` otherwise: `cherimoya requires 'nan' to be a NaN-carrying float, please use 'f64n' instead of 'f64', since 'f64' never holds NaN`. As a pattern, it matches every NaN. `=` compares bits, and which bits a computed NaN has depends on the machine and the optimization level, so `q / q = nan` can be either. Use `==` or a `nan` pattern to test for one.

**Literals** take the expected float type, and are `f64` otherwise. A value past the type's largest finite value is an error: `cherimoya requires 65536.0 to fit in 'f16', please use a wider type`. An integer literal stands for a float when the float holds it exactly: `cherimoya requires 2049 to be exact in 'f16', please write it as a float literal or use a wider type`. When the two sides of an operator are literals of different kinds, the float side decides, so `1 + 2.5` is an `f64`. Constants are built in their type's own encoding, rounding to nearest even.

**Conversions:**

| From → to | Rule |
|---|---|
| integer → float | round to nearest even, past the range to infinity. Never fails |
| float → integer | truncate toward zero. A trapping target traps on NaN or out of range, and a wrapping target saturates, with NaN becoming 0, so `i8w(1000.0)` is 127 |
| float → float | round to nearest even. NaN-carrying into NaN-free traps on NaN: `'f64(x / x)' is a NaN, which f64 can't hold`. NaN-free into NaN-carrying is free |

**FP8** values are stored as bytes, widened to `f32` for arithmetic and comparison, and narrowed back with round-to-nearest-even, which rounds exactly as FP8 arithmetic would. Narrowing takes a double, so a conversion from `f64` rounds once. Shallow equality compares the bytes, and negation flips the top bit.

## 5.7 Characters

| Type | Holds | Size |
|---|---|---|
| `ascii` | one ASCII character, 0 to 7F | 1 byte |
| `rune` | one Unicode scalar value: 0 to 10FFFF, minus the surrogates D800 to DFFF | 4 bytes |

An `ascii` is always a whole character: a byte above 7F is part of a longer UTF-8 sequence, so it's never an `ascii`. An `ascii` and a `rune` never mix without a conversion.

- **Literals** adapt: a rune where a rune is expected, an `ascii` where an `ascii` is expected, and with no context an `ascii` unless the value isn't ASCII, then a rune. So `'a'` is an `ascii` and `'é'` a rune. A non-ASCII literal where an `ascii` is expected is `cherimoya requires 'é' to fit in 'ascii', which is ASCII, please use a 'rune'`. A literal holds exactly one character, so `''` and `'ab'` are errors.
- **Comparisons:** `= != < <= > >=`, by code point, and `==` and `!==` agree with `=` and `!=`.
- **No arithmetic.** Stepping is a conversion: `ascii(i64('a') + 1)`.
- **Conversions:** to and from any integer, and between `ascii` and `rune`, never to or from a float or a bool. A character converts as the unsigned integer holding its code point (`i8u` for an `ascii`, `i32u` for a rune), and a conversion into a character always checks, even from a wrapping integer: an `ascii` traps above 7F, and a rune traps above 10FFFF or on a surrogate: `trap at line 4: 'ascii(n)' doesn't fit in ascii`.

## 5.8 Strings

A string is an array of characters, of one of three kinds: `arr[ascii]`, ASCII, a byte each, `arr[i8u]`, UTF-8 bytes, which files, terminals, and C use, and `arr[rune]`, a whole character each. A literal is the kind its context wants, and otherwise chars when it's all ASCII and UTF-8 bytes when it isn't, and like any constant fixed array, an immutable one lives in read-only data. Characters written together, `['a', 'é']`, are a string too, of runes when one is past ASCII, unless a tuple is expected, `(['a', 'é'] :: [ascii, rune])`. A string of chars widens into a string of bytes wherever bytes are wanted, without being written, since it already is one, except into something that could write bytes that aren't ASCII. Every other change of kind makes a new array, so it's written: `arr[rune](s)` decodes, trapping on bytes that aren't valid UTF-8, `arr[i8u](s)` encodes, and `arr[ascii](s)` traps on a character past ASCII. String literals hold the same escapes as character literals and are checked the same way, so `\xHH` is at most `7F` and every literal is valid UTF-8. A string matches a literal pattern of the same bytes, whatever its length (3.6). The stdlib provides `string` (text with string functions) and `cstring` (null-terminated, for C interop).

**Values in strings.** `"x is {x}"` holds the text of `x`. Any expression goes in the braces, and it ends on the line it starts on. A brace that's only a character is `\{`. The result is a new `arr[i8u]`, freed like any other value.

**`output`.** `output(x)`, or `x.output()`, is a value's text, which is what goes in the string. `Printable` is its protocol.

| Value | Its text |
|---|---|
| integers, `bool`, `tool` | as they're written, `42`, `true` |
| floats | the fewest digits that read back as the same float, `0.1`, `1.0`; `1.5e300` below 0.00001 and from 16 digits before the point; `nan`, `inf`, `-inf` |
| strings and characters | themselves, or in quotes with their escapes inside something else |
| arrays and tuples | `[1, 2, 3]` |
| records | `[x <- 1, y <- 2.5]` |
| sums | `Circle[r <- 1.5]`, `Some[3]`, `None` |
| ranges | the elements they have, so `[0, ..., <5]` is `[0, ..., 4]`, `[0, 2, ..., 9]` is `[0, 2, ..., 8]`, and an empty one is `[]` |
| addresses | `0x7ffe12345678` |
| newtypes, refinements, pointers | the value they hold |

`s.outputArr()` shows any array by its elements, so a string is `['a', 'b']`.

An `output` written for a type, `let (p :: Point) -> output -> (s :: arr[i8u]) { "({p.x}, {p.y})" -| }`, replaces the one it has, wherever the type is shown. A function has none until functions are values (6).

**`input`.** `input(s)` reads a value from a text, as a `Maybe` of the type expected, `let n :: Maybe[i64] <- input(s);`. It's `None` when the text, all of it, isn't one, or when the type can't hold it. `Scannable` is its protocol.

| Type | What's read |
|---|---|
| integers | digits after an optional `+` or `-` |
| floats | digits with an optional point and power of ten, `1.5e-7`, or `inf`, as the closest float, and `nan` for one that can be NaN |
| `bool`, `tool` | `true`, `false`, and for a `tool` `indet` |
| `ascii`, `rune` | one character |
| strings | the whole text, when it's all that kind's characters |

A type of your own is read by `let (s :: arr[i8u]) -> input -> (p :: Maybe[Point]) { ... }`.

> Open: how `string` and `cstring` are defined.

> Open: how strings concatenate. `+` on arrays is elementwise in stdcheri (8), which would make `"Fizz" + "Buzz"` elementwise addition rather than concatenation, and the concatenation operator's spelling is chosen with array math.

## 5.9 `fool` and `tool`

A `fool` is a fuzzy truth value from 0 to 1 in 256 even steps, held in one byte, where the byte k stands for k / 255.

- **Literals:** a number literal from 0 to 1, and `true` and `false` (1 and 0), become a `fool` where one is expected, rounding to the nearest step, halves going up, so `0.7` is 179/255. Anything outside 0 to 1 is `cherimoya requires 1.5 to be from 0 to 1 to be a 'fool', please use a value in that range`. Logical operators pass their expected type into their operands, so `let x :: fool <- 0.2 && 0.9;` makes both literals `fool`s.

| Operator | Means |
|---|---|
| `a && b` | the minimum |
| `a \|\| b` | the maximum |
| `!a` | 1 - a |
| `a ^^ b` | `max(min(a, !b), min(!a, b))`, how much exactly one side holds |
| `a * b` | the product, rounded to the nearest step, `(a·b + 127) / 255` |

- `&&` and `||` short-circuit at 0 and 1, the way they do on bools. `*` is the only arithmetic a `fool` takes, since `+` and `-` can leave 0 to 1.
- **Comparisons** work like numbers' and give a `bool`.
- **Compounds:** `&&<-`, `||<-`, and `^^<-`, on bools and `fool`s alike.
- **Conversions:** to and from any float (`fool(t)` rounds to the nearest step and traps on a value outside 0 to 1 or NaN: `trap at line 4: 'fool(t)' doesn't fit in fool`), to and from the raw byte with `i8u` and `i8uw` (never trapping), and from a `bool` with `fool(b)`.
- **The cutoff.** A `fool` never becomes a `bool` by a conversion and is never a condition. Turning 0.7 into a yes or a no is a choice, so the program writes it: `x > 0.5`, or whatever cutoff it means. A `fool` can still be a match subject, with literal patterns and a required catch-all.

A `tool` is `true`, `false`, or `indet`, a truth value that can say a question isn't decided, like a solver that ran out of time, held in one byte and ordered `false < indet < true`.

- **Literals:** `true` and `false` become a `tool` where one is expected, and `indet` is always one.
- **Operators** are Kleene's: `&&` is the minimum and `||` the maximum, so `indet && false` is `false` and `indet && true` is `indet`, `!` swaps `true` and `false` and keeps `indet`, and `^^` is `indet` when either side is. `&&` and `||` short-circuit at `false` and `true`.
- **Comparisons** use the order and give a `bool`.
- **Conversions:** `tool(b)` from a `bool`, `tool(f)` from a `fool`, which is `false` at 0, `true` at 1, and `indet` anywhere between, `fool(t)`, where `indet` is 128/255, and `bool(t)`, which traps on `indet`: `trap at line 4: 't' is indet, which a bool can't hold`.
- **Never a condition.** A condition takes a `bool`, so a `tool` is matched, which makes the program decide what `indet` does: `cherimoya requires a condition to be a bool, please match the tool to decide what 'indet' does`. A match on a `tool` covers it with all three values.

## 5.10 Units

Units are distinct subtypes of number types: `ms` of `f64`, `radian` of `f64`. Values of different units don't mix by accident, and stdcheri carries the ISO and SI conversions, so the compiler converts between units, and to SI, automatically.

> Open: how a unit is declared (a refinement, a newtype, or a new form) and how its conversions are stated in stdcheri.

---
