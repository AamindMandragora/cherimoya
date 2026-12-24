# Any Type

Outline, not yet written.

## Covers

- A function that works for any type, `let [T] (a :: unscoped T) -> id -> (r :: T)`, written once and checked once, where `T` is a type it knows nothing about
- Why `T` behaves like something that owns memory: it moves instead of copying, an input of it borrows, and `unscoped` or `scoped` takes it over, so a generic is safe for an `i64` and an `arr[i64]` alike
- Leaving the types out, `id(5)`, since the compiler works them out from what's given and what's expected, and writing them, `id[i64](5)`, when nothing says
- A count known when the program compiles, `[N :: i64u]`, which sizes a fixed array, `arr[N, T]`, and reads as a value, so `count([1, 2, 3])` is 3
- A type of your own that holds any type, `type Pair[A, B] <- [first :: A, second :: B];`, and a list that holds itself through a pointer, `type List[T] <- Cons[T, ptr[List[T]]] | Nil;`
- Copies: each type a generic is used with gets its own, `id[i64]` and `List[bool]`, which is what a debugger shows
- `Maybe` itself, which the prelude declares this way, `type Maybe[T <- [], E <- []] <- Some[T] | None[E];`, with a few things only the compiler gives it

## Example

- a list that can be built up, counted, and taken apart, for numbers and for arrays

## Leads To

- Protocols, which say what a `T` can do, like being compared
