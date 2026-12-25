# 6. Functions

## 6.1 Signatures

```
let [generics] (inputs) -> name -> (outputs) wit {obligations} { body }
```

- **Inputs** are `(name :: Type {refinement} <- default, ...)`, or `()` for none. Every input has a type.
- **Outputs** are named, `(name :: Type {refinement}, ...)`, or `()` for void. The names exist for contracts and documentation, and values are produced by yields. One output gives the function that output's type. A function's type is written `(i64, i64) : bool`.
- **Multiple outputs** are yielded as a pack, `[q, r] -|`, so the function yields a tuple of their types, `[i64, i64]` (which is `arr[2, i64]`), which a call's caller takes apart: `let [q, r] <- divmod(17, 5);`. A `peek` output among several isn't supported yet (N007).
- **`never` in place of the outputs,** `let (code :: i64) -> exit -> never`, says the function never comes back, so a call to it fits wherever a value is wanted and what comes after it never runs (W001). Its body can't reach its end or yield, so every path ends in something else that doesn't finish, a call to another such function or a `repeat` with no header (S165). `never` is a reserved word.
- **Qualifiers on output types** decide placement for what flows into them: `(e :: Maybe[unscoped ptr[Expr]])`.
- **The name slot** holds an identifier or any overloadable operator (5.3).
- **The optional `wit { }`** holds function-level obligations, and later termination measures.
- **The body** is the function's own scope. Its final yield is the result, and early exits are `-| name`.
- **Protocol members** have neither a body nor `;`, and **externs** have `;` instead of a body.

**Defaults.** An input's default comes after its type, `(lo :: i64 <- 0)`, and an input with one can be left out of a call wherever it is in the signature. Leaving out one that isn't last means naming the ones after it: with `(lo :: i64 <- 0, x :: i64)`, `f(x <- 5)` uses `lo`'s default. A default runs when the call leaves its input out, sees the inputs before it (`(a :: i64, b :: i64 <- a * 2)`), and sees nothing a yield could target. It compiles to a function of its own, so a default that calls its own function is ordinary recursion. A default on an output is `cherimoya requires defaults to be on a function's inputs, please remove '<- 1'`.

## 6.2 Inputs and the body

- Inputs are declared in the function's own scope, each refinement checked right after its input. Outputs get an inner scope that only output refinements and `wit` obligations see.
- Ownership of inputs and outputs is in 4.6.
- A `mut` input can be assigned in the body: `n :: mut i64`.

## 6.3 Order and nesting

A list of statements is checked in passes:

1. Each scope folds its constant `let`s, so an array size anywhere in the scope can use one, even one declared after it.
2. Every function's signature is declared, so functions can call each other in any order, including mutual recursion.
3. Every other statement is checked in order, so a `let` is only visible after it.
4. Every function's body is checked, so a body sees every name declared around it.

Functions defined inside bodies follow the same passes within their block and can't capture (2.12). Globals and functions are visible everywhere.

## 6.4 Programs and the top level

A `.moya` file is checked as a module, or as a program when it's built. A program defines its entry at the top of the file:

```
let () -> start -> (code :: i64) { 0 -| }
```

Its result is the exit code. It's called `start` so it never shares a name with the C `main` the runtime defines. A program without one is `cherimoya requires a program to have a 'start' function, please add 'let () -> start -> (code :: i64) { 0 -| }'`, with a fix. A `start` nested in a body or block doesn't count.

Bindings at the top of a file are globals. Everything at the top that isn't a function runs once, in order, before `start`, and top-level handles are freed after it. An immutable top-level binding whose initializer folds to a constant needs no code at run time.

## 6.5 Externs

```
@extern("c") let (fd :: i32, buf :: arr[i8u], n :: i64u) -> write -> (r :: i64);
```

---

## 6.6 Effects

- **An effect is what a function does to the world:** `io` when it reads or writes outside the program, and `alloc` when it makes memory on the heap, which a string with values in it does. Errors are never effects; they're a `Maybe[T, E]` (5).
- **They're worked out** from what a function does and everything it calls, its own drops and `output`s included, and the editor shows them on hover.
- **Written, they're checked:** `let (n :: i64) -> loud -> io & alloc () { printl(n); }` has to include every effect it uses (S163), and `pure` says it has none. The error says where each missing one comes from, once per source, like `since it uses alloc itself, and freeing an 'Order' calls its 'drop', which uses io`. Anything else is an error (S164).

> Planned: handlers, where an effect is a protocol and a hidden input, `greet(io <- captured)`, with a copy for each handler, once functions are values (7.1), and `div`, `trap`, and `rand`.
