# 4. Memory model

## 4.1 Modes

**Modes** (`unscoped`, `scoped`, `peek`, `wit`) say how a binding relates to its memory, and the **qualifier** `mut` says what can change.

**Scoped** (a binding's default, with no keyword) owns its memory, which is freed at the end of its scope unless the value was moved out first. An input with no mode borrows instead, so an input that owns what it's given this way says `scoped` (4.6), which is the only place the keyword goes: on a binding it's S133, since a binding already is, and so is an output, which its caller frees.

**`unscoped`** owns heap memory that must be discharged before its scope ends. The ways to discharge it:

- yield it
- move it into something that outlives the scope
- pass it to an `unscoped` input (4.6)
- capture it by move in a closure
- pass it to an extern input declared `unscoped`

Anything else is a compile error: `cherimoya requires 'xs' to be moved before 'grow' ends, please yield it or pass it to an unscoped input`.

**`peek`** is a non-owning view of a place. It never frees memory and can't escape, except as 4.7 allows.

**Across modes:**

- Stack memory is never `unscoped`, and nothing moves from the stack to the heap after the fact.
- Received heap values can change mode freely. Binding a received `unscoped` value as scoped means "I'll take it from here."

## 4.2 Qualifier positions

For arrays and handles, the position of `mut` decides what it applies to:

| Written | Means |
|---|---|
| `mut arr[T]`, `mut arr[N, T]`, `mut ptr[T]` | the binding can be rebound or replaced |
| `arr[mut T]`, `arr[N, mut T]` | the elements can be written |
| `ptr[mut T]` | the pointee can be written |
| `mut T` on a value type | a mutable binding |

Both positions can apply at once. Nested arrays take one per level, so `arr[2, mut arr[3, i64]]` can replace its rows but not their elements. A bare `mut` on a type left to inference, `let m :: mut <- [[1, 2], [3, 4]];`, allows everything at every level. The type is the same wherever `mut` sits, since `mut` says what a binding can do, not what the value is. A binding left to inference can write what the call that made its handle says, so `let b <- arr[n, mut i64](0);` can write `b[0]`.

**Fields** carry no `mut` of their own. Their mutability comes from the container: through a `peek mut S`, every field is writable.

## 4.3 Arrays and handles

| Type | What it is |
|---|---|
| `arr[N, T]` | an inline fixed-size array, `N` a comptime integer, the same thing as a homogeneous pack. A value, copied when bound, passed, or returned |
| `arr[T]` | a handle: the elements' address and their run-time length (and an allocator instance pointer when the allocator is stateful) |
| `arr[A, T]` | a handle whose memory came from allocator type `A`. A bare `arr[T]` is `arr[Global, T]` |
| `ptr[T]` | a single-object owning handle, never null |
| `Maybe[ptr[T]]` | a nullable pointer, `None` stored as null, with the size and ABI of a C pointer. There is no `nullptr` |
| `Raw[T]` (`std.unsafe`) | a non-owning raw pointer, no drop glue, unsafe tier |

Arrays and handles nest, `arr[arr[i64]]`, and a fixed array can hold handles, `arr[3, ptr[i64]]`.

**`arr[A]` versus `arr[N]`:** the argument's kind decides. A type argument is an allocator, and a comptime integer is a size: an integer literal or an immutable binding that folds to one, as in `let N <- 2 + 1;`. Anything else, including a size below zero, is `cherimoya requires an array's size to be known when the program compiles, please use an integer literal or an immutable binding of one`.

**`Maybe` is built into the compiler,** ahead of user generics, so handles, iteration, and loop values can use it from the start. It is still written and behaves as an ordinary generic sum, `Some[T] | None`.

**Handle size** is two words for zero-sized allocators (`Global`, `Chunk`). A stateful allocator adds a third word pointing at its instance. **Moving** a handle costs O(1) and copies no elements.

**Making arrays and handles.** Elements are always initialized unless `_` is written:

| Written | Makes |
|---|---|
| `[1, 2, 3]` | a fixed array. Bound immutably, it lives in read-only data, and bound as `mut`, it's copied into the scope |
| `arr[n, mut T]()` | `n` elements of `T`'s default (`Default`): `0`, `0.0`, `false`, `'\0'`, an empty array for an array element, and a record's fields' own defaults, where an enum, a refinement, or what holds a pointer needs one written (S057) |
| `arr[n, mut T](fill)` | `n` deep copies of `fill`, which is borrowed, so `p` still holds its value after `arr[n, mut ptr[i64]](p)` |
| `arr[n, mut T](_)` | `n` uninitialized elements (4.8) |
| `arr[T](seq)` | the elements of a fixed array, range, or comprehension, materialized |
| `ptr[T](v)` | `v`, in its own allocation |

An array's length goes in brackets, where a fixed array's size does, and the size alone decides what's made: a length known when the program compiles makes a fixed array, `arr[3, i64](0)` is `[0, 0, 0]`, and a run-time length makes an `arr[T]` on the heap, which is any unsigned integer: `cherimoya requires an array's length to be unsigned, please convert it, like 'i64u(n)'`. A type never holds a run-time length. Brackets read a value the way they read a size, so `arr[xs.len() + 1, i64](0)` works, since a type is never called there. `arr[T](xs)` and `ptr[T](v)` move what they're given when it owns anything. Allocation failure, or a length whose size overflows, traps:

```
trap at line 4: out of memory making 'arr[n, mut i64]()'
```

**Length** is `xs.len()`, an `i64u`, from the `Sized` protocol, which every array implements.

**Growable lists** are the stdlib type `List[T, A :: Allocator <- Global]`.

## 4.4 Placement

Everything goes on the stack unless its size is truly variable, and only that goes on the heap. Placement is decided at the allocation site and never changes afterward.

| Value | Placement | Freed |
|---|---|---|
| size bounded by its type: `arr[N, T]`, scalars, records of them | inline, wherever its binding lives | with its binding |
| size bounded by a refinement, including growth up to a stated bound | the bound is reserved on the stack | at the end of its scope |
| size truly variable (no bound) | heap | when its owner is done with it |
| `peek` | wherever the original lives | never by the view |

A list declared to hold at most 64 elements reserves 64 on the stack. There is no run-time split between stack and heap: placement never depends on a value seen while running.

A handle whose size the program knows when it compiles, and that never leaves its function, is placed on the stack too: one that's never moved or replaced, or a temporary, up to 4 KiB each. That's an optimization a program can't observe, since the handle behaves the same either way.

**Why type-based.** Placement depends on types, including their refinement bounds, never on what Z3 happens to prove, so it stays stable across compiler versions and unrelated edits.

**Moving out.** Moving a value that lives on the stack out of its scope is a compile error, and `unscoped` is how a value is made to outlive it.

**Unbound constructions** take their placement from the expected type: a construction flowing into an output declared `Maybe[unscoped ptr[Expr]]` is allocated on the heap.

**Fields:** owning `ptr` fields always point to the heap, and unbounded array fields are always on the heap.

> Open: how stack placement of a refinement-bounded `arr[T]` meets `unscoped` and outputs: whether `unscoped` (and every `ptr[T]`) always means the heap, and what happens when a function yields a bounded `arr[T]` it made.

> Open: whether a flag forbids implicit heap use (a size with no bound that the program didn't mark), now that there is no run-time split for one to report.

## 4.5 Ownership and moves

A binding owns the handle it holds. **Moving:** an owned handle has one owner, so binding it, `let b <- a;`, assigning it, `b <- a;`, yielding it, and putting it in a pack, a `ptr`, or `arr[T](xs)` all move it, and the place it came from holds nothing:

```
cherimoya requires 'a' to hold a value to use it, please assign it again after moving it on line 4
```

- Assigning to a moved binding makes it hold a value again, and assigning to one that still holds a value frees that value first.
- A handle made and never bound, like `arr[n, i64]().len()` or the argument in `total(arr[n, i64]())`, is freed at the end of its statement.
- **Destructuring** moves the whole into its parts, and frees any part bound to `_` (3.2).
- **Elements:** moving out of an element, `let p <- ps[0];`, is an error, since it would leave a hole the array frees. `take(ps[0])` does it (3.11).
- **Top-level bindings** can't be moved, since any function can use them at any time: `cherimoya requires 'table' to be owned by a function to move it, please use it in place, since every function can use it`.
- **Binders** borrow the subject they match, like an input, and the subject stays where it is while one is still used: `cherimoya requires 'b' to stay where it is while 'xs' borrows from it, please use 'xs' for the last time before this` (S086).
- **Moving out of a match:** moving a binder, like yielding the array `Full[xs] -> { xs -| }` matched, moves the subject into that arm's names, which then own their parts as a destructuring's do, so the parts no name holds are freed as the arm starts, and the names it doesn't move are freed as it ends. The subject moves on that arm's path alone, so `let xs <- match (b) { Full[ys] -> { ys -| } Empty -> { arr[i64]([0]) -| } };` leaves `b` moved only where it was `Full`. The subject has to be something a `let` could move: a binding the function owns, or a value made for the match, which the arms that don't take it free. A borrowed input is `cherimoya requires 'b' to be owned to move 'ys' out of it, please declare it 'scoped' to take it over`, an element waits for `take`, and an arm that also views the subject is N041.
- **Matches and loops:** see 3.6 and 3.8.
- Ownership violations are errors.

## 4.6 Inputs and outputs

**An input borrows.** `total(xs)` lends `xs` for the call, so the caller still owns and frees it, and the callee works on it in place: it can read it, write its elements when they're `mut`, and pass it on to another call. It can't keep it, so moving, rebinding, or yielding it is an error: `cherimoya requires 'xs' to be owned to move it, please declare it 'scoped' to take it over`. A borrowed input follows the peek rules (4.7).

**An `unscoped` input takes ownership.** `(xs :: unscoped arr[mut i64])` owns what it's given, so a call moves the caller's argument in, without saying so, the way a binding moves, and the caller can't use it until it's assigned again. The callee must discharge it (4.1), and binding it is one way, so `let given <- xs;` makes the callee's own binding the owner, which frees it at the end of its scope. One moved in only some arms of a match is an error on the others, since freeing it there would be letting it go. That is how a function hands an array back changed: `xs <- grow(xs);`.

**A call takes a value over once.** A call can give one value to any number of inputs that borrow it, `views(b, b)`, or to one input that takes it over, but never both, so `merged(b, b)` with an `unscoped` first input is an error (S141), as is giving it a part too, `merged(b, b.items)`, since the callee could free what it still has.

**A `scoped` input takes ownership and frees what it doesn't keep.** `(xs :: scoped arr[i64])` owns what it's given, so the caller's argument moves in as it does for `unscoped`, but the callee frees it wherever it isn't moved, the way a binding is freed at the end of its scope. It's for an input the function keeps on some paths and not others, like a `Maybe` it takes apart, keeping one variant's payload, or a value it stores only when it's new:

```
let [T] (m :: scoped Maybe[T], fallback :: scoped T) -> orElse -> (r :: T) {
    match (m) {
        Some[x] -> { x -| }
        None -> { fallback -| }
    } -|
}
```

From the caller's side the two are the same, since the value is gone either way. `unscoped` adds a check inside the function that it's handed on, which is for a function whose job is to give it back, like `grow`, where freeing it would be a mistake. Moving a borrowed input suggests `scoped`, which never asks for more than the move. Only an input holding an array or a pointer can be either (S005), but a type parameter can be both, since it could be one.

**Outputs move out.** A function can yield a handle it owns, one it made or took over, and the caller owns it from then on.

## 4.7 Peek rules

- **A view is transparent.** It reads and writes as the place it views, `peek T` for a place of any type, and holds that place's address, so `let v :: peek mut <- x; v <- 5;` writes `x`. It never owns or frees what it views, can't be rebound, and is made from a place, or from a call that yields a view of places. What it can write has to be writable where it comes from.
- **Paths.** A view remembers exactly what it views: the binding at its base and every index and pointer after it, `grid[2][0]` or `p[]`. Two paths overlap when one runs into the other, an index known when the program compiles tells elements apart, and one known only at run time might be any element, until Z3 can prove two indices differ.
- **Only memory going away matters.** Any number of views can read and write the same place, so aliasing writes are allowed. While a view is live, from where it's made to its last use, nothing it points into can be freed or moved: its root can't be moved, nothing its path runs through can be replaced, and nothing past where it points can be written over where what's written owns memory, including by an input that could do any of those. A view of a place itself survives that place being replaced, since it points at the place, which holds the new value. Each conflict is an error where it happens: `cherimoya requires 'grid' to stay where it is while 'e' views it, please use 'e' for the last time before this`.
- **Return elision:** a function may yield a view, alone or inside a type such as `Maybe[peek T]` or `[peek A, peek B]`, when every view in it is of one of its inputs that are views. There are no lifetime annotations. At the call site, the result views every argument passed to an input that's a view, and a view of a value that isn't a place, which is gone once its statement ends, is an error.
- **Inputs.** An input of an owning type is a view without saying so, and `peek` makes any input one, so `(n :: peek mut i64)` writes its caller's `i64`.
- **Peek-like types:** a type with a peek field is itself peek-like, and so are packs containing views or addresses and closures with implicit captures. Values of peek-like types follow the same rules, so a record holding a view lives in bindings and inputs, is yielded only when its views are of the function's inputs, and is never put on the heap or inside a type that isn't peek-like.
- **Views are second-class.** Nothing but a peek-like type holds a view, so a view never needs a name for how long it lives, and cherimoya never has lifetime annotations. Data that points at other data, like a graph, holds indices into what owns it.
- **Only in functions.** A top-level binding lives as long as the program, while any function can free what it would view, so a view or an address is only made in a function: `cherimoya requires 'v' to be in a function to be a view, please view it where it's used, since a top-level binding lives as long as the program`.

## 4.8 Uninitialized storage

Arrays may be created uninitialized, with `<- _` or `arr[n, mut T](_)`. Until Z3 can prove the elements are written before they're dropped, only elements that own nothing can start out uninitialized, and a binding that owns something can't: `cherimoya requires an uninitialized binding to own nothing, please give it a value`.

**Reads need proof.** Every read of an element requires proof that it was written. Z3 proves this using invariants, for example `wit {written(a) == [0, ..., <i]}`. When it can't, the tier decides:

- **strict:** compile error
- **debug:** run-time bitmap check, one bit per element, set on write and checked on read
- **unsafe:** trusted

**Drops need a known initialized range,** which only matters for element types that need dropping:

- **Trivial element types** (numbers, characters, records with no owning fields) have nothing to drop.
- **Owning element types:** the containing type states the initialized range in its invariant, with the verifier intrinsic `written(a)`. Z3 checks that every operation keeps it true, and drop glue evaluates that range at run time and drops exactly those elements:

  ```
  type List[T, A :: Allocator <- Global] <- [data :: arr[A, mut T], count :: i64u]
      {l : l.count <= l.data.len() && written(l.data) == [0, ..., <l.count]};
  ```
- **Without a stated range,** the array must be proven fully initialized at every exit from its scope.

**`take` on an element** marks it unwritten, so `take` doesn't require `Default`.

**Staging:** until Z3 can check `written`, uninitialized arrays are allowed only for trivial element types and in the unsafe tier.

## 4.9 Allocators

- **`Allocator[A]`** is a lang protocol: `alloc[E]` gives `Maybe[unscoped arr[A, mut E]]` (uninitialized), and `release` takes memory back.
- **`Global`** is zero-sized and the program-wide default. Its methods are compiler-provided, and use the system's allocator, or whatever a kernel registers with `@globalAllocator`. Running out of memory traps.
- **The allocator is part of the handle type,** so drop glue always releases memory to the right allocator.
- **Generic defaults** use `<-`: `A :: Allocator <- Global`.

## 4.10 Drops and copies

- **A type's own `drop`,** `let (f :: File) -> drop -> () { ... }`, runs wherever one of its values is freed, before what it holds is, and is written in the module the type's defined in. It borrows the value and yields nothing (S160). A type with one owns its values, so they move rather than copy, even when what they hold doesn't own memory, and they're never copied into a fill (S161).
- **Order:** at the end of a scope, at its `}` or wherever a yield leaves it early, owned values are dropped, last-declared first. A custom `Drop` runs first, then the field drop glue, which recurses, so an array that owns its elements frees them first.
- **Moved-from and unwritten** places are skipped.
- **Overwriting an owning place,** including writing an element or a pointee that owns something, frees the old value first.
- **Top-level bindings** are freed when the program ends, after `start` returns (and after each test), so a run under valgrind ends with nothing leaked.
- **A trap frees nothing,** since the process is ending.
- **Copies:** trivial types copy implicitly, and owning types move. A deep copy uses the `Clone` protocol. The compiler deep-copies its own handles (arrays and pointers all the way down) where it needs to, as in `arr[n, mut T](fill)`.
- **`Raw[T]`** is trivial: it copies and is never dropped.
- There is no `defer`.

---
