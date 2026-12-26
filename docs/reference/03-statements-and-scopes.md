# 3. Statements and scopes

## 3.1 General

- Statements end with `;`.
- Scopes (blocks, `match`, `repeat`, `chunk`) are expressions. At the start of a statement, a scope is a statement of its own and takes no `;`. If `-|` follows it, the statement yields the scope's value: `match (n) { ... } -|`.
- Yield statements end at their target and take no `;`.
- A program, and every body, is a list of statements. Declarations are statements too, so functions can be defined inside bodies and `let LIMIT <- 4096;` and `wit {Vec2 :: Ordered};` work at the top of a file.

## 3.2 Bindings

```
let x <- 5;                                  # type inferred
let x :: i64 <- 5;                           # annotated
let x :: mut i64 <- 5;                       # mutable binding
let x :: mut <- 5;                           # qualifier only, type inferred
let v :: arr[16, mut i64] <- _;               # uninitialized (4.8)
let [q, r] <- divmod(17, 5);                 # destructuring a pack
let [q :: mut, r :: i64] <- divmod(17, 5);   # each name says its own type
let [[a, b], _] <- nested;                   # nested, with a part discarded
let [xs :: peek, n] <- pair;                 # a view of one part, a copy of the other
```

- **Every binding needs an initializer,** and `_` explicitly means uninitialized, which needs an annotation, since there's nothing to infer from, and `mut` (on the elements, for an array), since assigning later is the only way it gets a value. A missing initializer gets a fix that adds `<- _`.
- **Bindings are immutable** unless declared `mut`.
- **A binding can't hold `void`:** `cherimoya requires a binding to have a value, please write it as its own statement instead`.
- **The initializer is checked before the name is declared,** so `let x <- x + 1;` sees an outer `x` or nothing.
- **Comptime is folded into `let`.** A `let` without `mut` whose initializer can be evaluated while compiling is comptime-eligible. Contexts that need comptime values (array sizes, generic value arguments) demand eligibility, and diagnostics explain why a binding isn't. Section 7 covers what comptime can evaluate.
- **Shadowing:** an inner scope may shadow an outer name, with a warning. Redeclaring a name in the same scope is an error, with a note at the first declaration.
- **`wit` bindings:** `let n0 :: wit <- nodeCount(g);` creates a verifier-only value. It may appear only in `wit`, `assert`, and refinement contexts, never flows into runtime values, and costs nothing at run time.
- **Top-level bindings** are globals (6.4).

**Destructuring.** A pack pattern takes a tuple or a fixed array apart, binding each of its values to a name, and a record pattern takes a record apart by its fields' names, `let [y -> b, x -> a] <- p;` or `let [count -> n, ...] <- bag;`, where the fields `...` leaves out are freed right there, like a part bound to `_`.
- **Shape:** the pattern has a name or `_` for every value, and packs nest: `cherimoya expected 2 names to take apart '[i64, bool]', got 3 instead` (S104). Only names, `_`, and packs of them can be bound, since a binding always binds; a pattern that can fail, like a literal or a variant, is `cherimoya requires a binding's pattern to match every value, please match the value instead, like 'let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| f } };', since a binding's pattern is names, '_', and packs of them` (S105). A match yields the parts, and an arm that doesn't match leaves the function, which fits anywhere, so the let only ever gets the part.
- **Types:** each name says its own type, whether it's `mut`, and whether it's a view, in the pattern, `[q :: mut, r :: i8, s :: peek]`. A type after the whole pattern is S106, with a fix that rewrites the pattern, `[g, h] :: mut` into `[g :: mut, h :: mut]` and `[a :: mut, b] :: peek` into `[a :: peek mut, b :: peek]`. The types a pattern says guide a pack written right there, so in `let [r :: i8, b] <- [1, true];` the `1` is an `i8`. Assigning to a name that isn't `mut` is S040, with a fix that adds `:: mut` in the pattern.
- **Ownership:** the whole moves into its parts, so it can't be used afterwards, and a part bound to `_` is freed right there.
- **Views:** `xs :: peek` makes a name a view of its part, which follows the peek rules (4.7), and `n :: peek mut` writes through to the part when the whole is `mut`. When any name views its part, the whole stays where it is, so the other names copy theirs, which they can only do for parts that own nothing (N033 otherwise, until `take`).

## 3.3 Assignment and expression statements

A statement starts with an expression, which `<-` ends, and what follows it decides what the statement is:

- `<-` or a compound token: an assignment, and the expression must be a place.
- `<-|` or a compound `+<-|`: an assignment of a `Some`'s value, which passes a `None` on (3.4).
- `-|`: a yield of that value.
- otherwise: an expression statement, ending with `;`.

**Places:** names, fields (`a.b`), indexes (`a[i]`), dereferences (`p[]`), and `_` (discard).

**Rules:**

- The right side is a full expression, and a construction on it needs no parentheses: `p <- Point <- [1, 2];`.
- No chained assignment.
- **Mutability:** only a `mut` binding can be assigned, and only `mut` elements written. The error says how to declare it, with a fix: `cherimoya requires 'x' to be mutable to assign to it, please declare it with 'let x :: mut <- ...;'`.
- **Compound assignment:** `place +<- expr;` and the rest of the generated set, with the place evaluated once: `counts[hash(k) % n] +<- 1;`. `&&<-` and `||<-` short-circuit: the place is read first, and the right side only runs when the place doesn't already decide the answer. A defined operator works too, `b +<- c` calling the `+` for `b` and `c`, and what `b` held is freed once the new value is made (5.3).
- **Overwriting an owning place** frees the old value first (4.10).
- **Discards.** A value can't be dropped. An expression statement whose type isn't `void` or `never` has to be discarded explicitly, with a fix: `cherimoya requires a value to be used or discarded, please write '_ <- add(1, 2);'`. `_ <-` refuses a value that could be an error, a `Maybe[T, E]`, whose `None` holds why there's no value, which must be handled with a match instead, so every error is non-ignorable: `cherimoya requires a 'Maybe[i64, Why]' to be matched instead of discarded, please match its 'None[e]', since it holds why there's no value` (S128), with a fix that writes the match. The same goes for `let _ <-` and for leaving one as a statement. A `Maybe[T]` holds no reason, so it can be discarded. Passing an error on to the caller is `_ <-| close(fd);` (3.4).

## 3.4 Yields (`-|`)

- `expr -|` yields a value to the innermost scope.
- `expr -| target` yields to a specific target.
- `-| target` leaves the target without a value.

**Targets**, resolved statically by walking outward, innermost first:

| Target | Meaning |
|---|---|
| bare `-\|` | the innermost scope (block, match arm, loop body, function or closure body) |
| `-\| match` | the innermost `match` |
| `-\| repeat` | leave the innermost loop (break) |
| `-\| binder` | finish the current iteration of the loop binding `binder` (continue) |
| `-\| ()` | go back to the innermost loop's header, its next element or its condition (continue) |
| `-\| name ()` | go back to the header of the loop named `name` |
| `-\| name` | the function or scope explicitly named `name` |

A function's label is its name. After `-|`, an identifier, `repeat`, or `match` is always the target.

**Explicit names** go right after the keyword, or before the brace for plain blocks:

- `repeat outer (i) <- ...`
- `match name (x) { }`
- `chunk name { }`
- `name { ... }` for a named block, only at the start of a statement. In an expression, `xs {` is the end of the expression followed by a block, which is what `repeat (x) <- xs { }` needs.

**Rules:**

- **Labels live on the target stack, not in scopes,** so ordinary variables never capture them.
- **The search stops at the nearest function,** so a yield can't reach into an enclosing one. A yield with no target is `cherimoya expected a function or scope named 'outer' around this yield, got none instead`.
- **Shadowed binders:** when nested loops bind the same name, the innermost wins, and an outer one needs an explicit name.
- **No implicit exits.** The one way a function leaves without a `-|` is `<-|`, which is written where it happens (below). A function's body is the function's own scope, so a bare `-|` at its top level gives its result, but a bare `-|` in a nested scope yields only to that scope. An early exit is written `-| funname`, which makes `-| name` a reliable grep for a function's early exits.
- **Yields have the `never` type,** and so does anything that doesn't come back: a scope nothing leaves normally, and an operator or call with a `never` operand. `never` fits anywhere, so arms that yield elsewhere still typecheck.
- **For the CFG,** every yield is an edge to a statically known target.

**Passing a None on (`<-|`).** `let x <-| m;` binds the value of a `Some`, and for a `None` leaves the function, with that `None`, so an error goes to the caller in one line:

```
let (path :: arr[i8u]) -> unlink -> (r :: Maybe[[], Errno]) {
    let bytes <-| named(path);
    done(syscall("unlinkat", atHere, bytes, 0)) -|
}
```

- It stands for the match it saves writing, `let x <- match (m) { Some[v] -> { v -| } None[e] -> { (None <- [e]) -| f } };`, which is how it's checked, so everything a match does, freeing what's held on the way out included, it does too.
- It works wherever `<-` does: `let`, with a pattern or a type, `x <-| m;`, `_ <-| m;`, which is how a `Maybe[[], E]` like `close`'s is passed on, since `_ <-` refuses it (S128), and every compound, `total +<-| parse(line);`.
- **What comes after it is a `Maybe`** (S166), and **the function it's in yields one** (S167), wherever in the function it's written, inside a loop or an arm included.
- **The `None` has to fit.** One with no reason, from a `Maybe[T]`, passes on into a `Maybe` with no reason, and one with a reason into a `Maybe` whose reason is the same type, or one a `fromError` makes from it: `let (e :: Errno) -> fromError -> (r :: IoError) { ... }`, which follows `ErrorExpressible[IoError, Errno]`, so a generic can ask for it as `[T :: ErrorExpressible[E]]`. A reason can't be lost, and one can't be made up (S168), and one with no `fromError` names the one to write (S169).
- **In `start`,** which yields an exit code, a `None` writes its reason to stderr, `error: NotFound`, and ends the program with its variant's place in its sum counting from 1, so `NotFound`, `IoError`'s first, is 1. A `None` with no reason, or a reason that isn't a sum, writes `error: None` or its value and exits with 1.

**How scopes get their types.** A function's type is declared, so each yield to it is checked there. Every other scope's type comes from what reaches it: the first yield sets it, every later one must agree (with a note at the first), and when the scope closes:

| Yields to it | Can fall off the end | Type |
|---|---|---|
| none | no | `never` |
| none | yes | `void` |
| some | no | their type |
| some | yes | an error unless their type is `void` |

The last row is the every-path rule: `cherimoya requires every path through this block to yield 'i64', please end it with a yield`. A non-void function that can fall off its end is the same error.

**Unreachable statements** after one that never continues get a warning on the first of the run, with a fix that removes them (keeping functions, which are hoisted).

## 3.5 Conditionals

There is no `if`. Every conditional is a `match`, with a subject or subjectless (3.6). A one-arm subjectless match is the guard form:

```
match { (xs[i] < 0) -> { -| i } }                 # continue
match { (n > 100) -> { 100 -| early } }           # early function exit
```

**For several conditions,** use a decision table:

```
match ([x, y]) {
    [true,  true ] -> { ... }
    [true,  false] -> { ... }
    [false, _    ] -> { ... }
}
```

There is no else branch, so a block `{ ... }` directly after a match is always its own statement.

## 3.6 `match`

**Subject form:**

```
match (n) {
    [..., <0]     -> { 0 -| }
    [0, ..., 100] -> { n -| }
    [>100, ...]   -> { 100 -| }
} -|
```

**Subjectless (guard) form:**

```
match {
    (a < b && ready) -> { ... }
    _                -> { ... }
}
```

- `match` is an expression whose value is what its arms yield. The subject is evaluated once.
- **Arms** are `pattern -> { body }`, with nothing between them. They're tried in order, and the first that matches runs.
- **Guards** must be `bool`. A `fool` is never a condition: `cherimoya requires a guard to be a bool, please compare the fool with a cutoff, like 'x > 0.5'`, with a fix that writes the cutoff.
- **The equality slot:** patterns compare with deep equality by default. `match (=, x)` compares shallowly, and `match (==, x)` spells the default. For floats, deep equality lets a `0.0` arm catch `-0.0`, and shallow compares bits. For strings and handles, both compare contents, deep with `==` on each element and shallow with `=`.

**Patterns** (every one is written like an expression):

- literals, including negated numbers, and `_`. `nan` matches every NaN, and only a NaN-carrying float's match takes it.
- binders, visible only in their own arm. A bare name is a binder unless the subject's sum has a variant of that name, which it matches instead, like `None` or `N`. A variant of another sum never matches, so it's `cherimoya expected a pattern of type 'Shape', got the variant 'N' instead` (S032).
- variants, with patterns for their payloads in brackets, by position, `Circle[r]` and `Two[n, true]`, or by name with `->`, like a record's, `Rect[w -> a, h -> b]` or `Rect[w -> a, ...]`, nested to any depth, `Some[Some[n]]` and `Some[['0', ..., '9']]`, and with their sum's name, `Dir.N` or `Shape.Circle[r]`, which has to be the subject's. A variant that holds something is matched with its payload, `Circle[_]`, so a bare `Circle` is S126, and on a `Maybe[T, E]` that's `None` too, whose `E` is matched with `None[e]` or `None[_]`. A variant that holds nothing is matched alone (S127). A variant matched like a call, `Some(n)`, is `cherimoya uses 'Some[n]' for matching a variant instead of 'Some(n)' as follows: Some[n]` (P065), with a fix. A binder in a payload is like any other, so `Full[xs :: peek mut]` writes through to the array the subject holds.
- literals and ranges on a `Maybe`, which match the value its `Some` holds, through every `Maybe` around it, so on a `Maybe[i64]`, `0` is `Some[0]` and `[1, ..., 9]` is `Some[[1, ..., 9]]`, and on a `Maybe[Maybe[i8]]`, `5` is `Some[Some[5]]`. They cover only those values, so a match still needs a `Some[_]` or a catch-all and a `None`.
- packs: `[true, _]`, `[a, [b, 'x']]`, which match a tuple's or a fixed array's elements one by one, and an array on the heap with as many elements as the pack has, `[]`, `[a]`, `[a, b]`. A pack of the wrong length for a tuple or a fixed array is an error.
- records: `[x -> 0, y -> py]`, where each field flows forward into the pattern it has to match, the way `->` always flows, so a field is never written like it's being given a value: `cherimoya uses '->' for a record pattern's field instead of '<-' as follows: [x -> 0, ...]` (P063), with a fix. A record pattern names every field, in any order, or ends with `...` to match the rest with anything, `[x -> 0, ...]`: `cherimoya requires a record pattern to name every field of 'Point', please name 'y' or end it with '...'` (S119), with a fix for each. `...` after named values is only ever a record pattern's, so a value written with it is S120. A field a record doesn't have is S113, and coverage counts the fields a pattern leaves out as `_`.
- ranges, which match the values the range has: inclusive, exclusive, and one-sided, of the subject's type, which can be an enum, `[N, ..., E]`. A strided range matches only its members, so `[0, 2, ..., 254]` matches the even bytes. A float range never has NaN.
- set-builder predicates such as `[x : x % 2 = 0 && x > 0]`, which name the subject for their predicates, each a `bool`, and match when every one holds. They subsume guard clauses.

**A binder's type** goes after its name, like a destructured name's, in a pack, as the whole pattern, or as a set-builder's name, `[x :: mut : x > 0]`:

- a bare name borrows what it matches, and can't be written, until it's moved out, which makes the arm take the subject (4.5).
- `n :: peek` views its part of the subject, and `n :: peek mut` writes through to it, which needs the subject to be a mutable place. A view of a value that isn't a place is an error, as in a `let`.
- `n :: mut` is a mutable copy, which can't copy something that owns memory, since the copy would share it with the subject: `cherimoya requires 'xs' to view what it matches to be mutable, please declare it as 'xs :: peek mut', since it holds memory the subject owns`.
- `n :: i64` says the part's type, which has to be the type the part has.
- assigning to a name that isn't `mut` asks for `mut` where the name is, in front of the type it says: `cherimoya requires 'x' to be mutable to assign to it, please declare it as 'x :: mut i64' in its pattern`.

A tuple's parts are as writable as the tuple all the way in, so a `mut` tuple's array can be written, through `t[0][1] <- 2` or a `peek mut` binder.

Integers, floats, characters, runes, `fool`s, sums, and `Maybe`s are all valid subjects, with literal patterns that adapt to the subject's type. An array of bytes is too, with string patterns, which match an array of the same length and bytes, whatever the subject's length, and need a catch-all like a number does. A string that can never match a fixed subject, since their lengths differ, is a warning.

**Exhaustiveness.** An incomplete match is an error (a case goes unhandled). The compiler finds the first value no arm matches and asks for an arm for it, with a fix that adds it: `cherimoya requires a match on 'arr[2, bool]' to cover every value, please add an arm for '[false, false]'`. When the arms only name single values, or nothing, the missing value is just "everything else", so it asks for `_ -> { }`: `cherimoya requires a match on 'i64' to cover every value, please add a '_ -> { ... }' arm`.

- **When it applies:** a match must be complete whenever a missing case would matter: a match on a number, character, `fool`, array, tuple, sum, or `Maybe` always needs a catch-all (`_` or a binder) or patterns that cover its domain, and any match whose value is used must be complete. A subjectless match whose value is void, like the guard form, needs no `_`.
- **How:** usefulness over the arms, column by column, through packs nested to any depth. Each type's values are split into pieces every pattern covers all or none of.
- **Booleans:** `true` and `false` together cover a `bool`, and with `indet` a `tool`.
- **Integers, characters, and `fool`s:** intervals over the subject's domain, which for a `rune` leaves out the surrogates and for a `fool` is its 256 steps. Strided ranges cover by residue, so evens and odds together cover every integer, for strides whose least common multiple is at most 64.
- **Floats:** intervals from -inf to inf, or to ±448 for E4M3, with each end in or out. A NaN-carrying float also needs `nan` or a catch-all. A strided float range covers nothing.
- **Arrays on the heap** need a catch-all, since no set of lengths covers every array.
- **Sums:** one piece per variant, each with its payload's pieces inside, so a missing one is asked for with its payload as `_`, `Rect[w -> _, h -> _]`, `Some[None]`, or `None[_]`. An enum's variants are pieces in order, like an integer's values, so its range patterns cover the way an integer's do, and the arm it asks for can be one, `[S, ...]`. Refinements narrow the domain, so a `Percent` only needs 0 through 100 covered.
- **Set-builder patterns:** need Z3, and until Z3 can decide them they need `_`.
- A pattern the compiler can't reason about covers nothing.
- **Unreachable arms** are a warning. An arm the arms before it already cover is warned about on its own, with a fix that removes it: `cherimoya never reaches this arm, since the arms before it match every value it does`. Once the arms cover everything, the arms after are warned about once, with a note at a catch-all that covers it and a fix that removes them all. A pattern that has an error of its own isn't warned about too.

**Payload ownership:** matching a temporary moves its payloads into the arm, and matching a place views them as `peek`. A handle moved in some arms is moved after the match, and each arm that didn't move it frees it at its end.

## 3.7 Every-arm match

A match whose operator slot holds a combining operator instead of an equality runs **every** arm whose pattern holds, in order, and folds the arms' values with that operator. The operator's category tells a comparator from a combiner. A lone operator in the header is the combiner, and a subject can follow it:

```
match (+) {
    (n % 3 = 0) -> { 1 -| }
    (n % 5 = 0) -> { 2 -| }
    _           -> { 0 -| }
}

match (+, n) { patterns }
```

`match (;)` is the void form: every true arm runs, for its side effects only.

- **A bare `-|`** in an arm gives that arm's value, and the match goes on to the next arm.
- **`-| match`** gives the arm's value and stops the match (break). Its value is combined with what came before, not substituted for it, so an arm that must be the whole answer goes first: when it runs, nothing before it ran and nothing after it will.
- **`_`** means no other arm ran.
- **A binder arm** (`m -> { }`) always runs.
- **Completeness:** a value-yielding every-arm match must be complete, so no seed is needed.
- **Guards can't observe each other:** an arm can't assign anything a later arm's guard reads, checked by name, so when guards are tested is unobservable.
- There is no exclusive form and no attribute for one. "Only one runs" is written per arm with `-| match`.

## 3.8 `repeat`

```
repeat (x) <- source { }               # for-each over a range, array, or Iterable
repeat (cond) { }                      # while
repeat { }                             # infinite
repeat (step) <- [0, ...] { }          # counter
repeat outer (i) <- [0, ..., <n] { }   # explicitly named
repeat (i) <- xs wit {inv} { }         # invariant before the body
repeat (cond) wit {inv} { }
repeat ([i, x]) <- enumerate(xs) { }   # pack pattern binder
```

- **For-each versus while:** `(binder) <-` is for-each, and a parenthesized expression without `<-` is a while condition, which must be a `bool`.
- **Sources:** a range or an array, fixed, on the heap, or a slice, until `Iterable` arrives, evaluated once. Over a range, the binder is each element's value. Over an array, it's a view of each element, and `(x :: mut)` writes through it, which needs `arr[mut T]`. Replacing the looped array in the body is an error, while writing its elements is fine.
- **Habits:** `for x in xs`, C's `for`, `while`, `break;`, and `continue;` are errors with fixes to `repeat`, `-| repeat`, `-| x`, and `-| ()`.
- **Pack-pattern binders** destructure each element: over a range, each name is its part's value, and over an array, each name views its part of the element, so `([n :: mut, _])` writes through it. Each name says its own type, as in a `let` (3.2).
- **A bare `-|` in the body** leaves the loop, the same as `-| repeat`.
- **Counters cost nothing extra:** a counter binder used only as a yield target or in `wit` invariants costs nothing at run time.

**Loop values:**

- An infinite `repeat { }` can only be left by a yield, so its type is the yielded type, or `never` if nothing leaves it.
- A loop with a header (for-each or while) that yields a value has type `Maybe[T]`, where each yield leaves it as a `Some`, and its header ending it gives `None`. A loop wanted as a `Maybe[T]` wants `T` from its yields, so `let v :: Maybe[i8] <- repeat (x) <- xs { 1 -| };` yields an `i8`.
- A loop that never yields a value is `void`.

**A handle declared outside a loop** can be moved inside it only if it's assigned again before the iteration ends: `cherimoya requires 'xs' to hold a value at the end of every iteration, please assign it again after moving it on line 7`. So `repeat (...) { xs <- grow(xs); }` works.

**Iteration** desugars to `at(source, i)` for i = 0, 1, 2, ... until it gives `None`, through the `Iterable` protocol:

- `at` gives `Maybe[E]`, where the element type `E` may itself be a view type.
- `List[T]` iterates with `E = peek T`.
- `zip` iterates with `E = [peek A, peek B]`, a pack of views returned by value, which is peek-like and can't escape.
- There are no iterator objects.

## 3.9 `chunk`

```
chunk {
    let scratch :: mut <- listNew[i64u]();
    ...
}
```

- A `chunk` yields like a block and can be named.
- **Lexical default.** Allocations written inside the block whose allocator would default to `Global` default to a `Chunk` allocator type that exists only within that block, giving types like `arr[Chunk, T]`. Code in called functions is unaffected.
- **Escaping** the block is a type error.
- At `}`, the bump region resets in one step.
- Nested chunks each get their own type.
- **No reentrancy.** A chunk type is zero-sized, so it can't tell two live instances of the same chunk apart:
  - A function containing a `chunk` may not be part of a recursive cycle in the direct-call graph. This is a compile error.
  - Cycles through indirect calls (closures, protocol values) are caught at run time by a one-byte active flag per chunk type, which traps on re-entry in the default and debug tiers. With concurrency, the flag is thread-local.
- **Revertible chunks.** A chunk can be revertible, like a transaction: its writes are kept only if its postcondition holds.

  > Open: the syntax for a revertible chunk and its postcondition.

## 3.10 Verification statements

- **`wit {p};`** is a verification obligation. When it's unproven, the tier decides: a compile error in strict, a run-time check in default, trusted in unsafe.
- **`assert (p);`** is always enforced. It's elided when proven, and otherwise stays a run-time trap in every tier, never a compile error:

  ```
  trap at line 3: assert (n % 2 = 0);
  ```
- **`wit {T :: P};`** is a compile-time assertion that `T` follows protocol `P`.

Rule of thumb: `assert` when the check must happen, `wit` when the proof must happen. Refinements, `wit`, and assertions are always type-checked: their names resolve and they're `bool`s.

## 3.11 Place intrinsics

These are keywords written like calls, but they take **places, not values**, so their arguments are never moved:

- **`swap(a, b);`** exchanges the values in two places.
- **`replace(slot, new)`** stores `new` in `slot` and gives back the old value.
- **`take(slot)`** moves the value out of `slot` and gives it back. On an array element, the slot becomes unwritten (4.8), which is how a value moves out of an element. On any other place, the place becomes moved-from: it must be assigned again before it's used, and drop glue skips it.

## 3.12 Safety tiers

- `@tier(strict) { ... }` sets the tier for a region.
- `@tier(strict);` at the top of a file sets it for the whole module.
- The tiers are `strict`, `default`, `debug`, and `unsafe`, and section 10 says what each one does with an unproven obligation.

---
