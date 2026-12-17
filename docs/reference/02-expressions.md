# 2. Expressions

## 2.1 Precedence

Levels run from 1, the tightest, to 17:

| Level | Operators | Associativity |
|---|---|---|
| 1 | postfix: call `(args)`, `.member`, `[index / slice / generic args]`, `[]` deref, construction `T <- [pack]` | left |
| 2 | `**` `***` | right |
| 3 | prefix `-` `!` `~` `old` | prefix |
| 4 | `*` `/` `%` `//` `%%`, wrapped `*` `/` `%` (`<*>`, `\|*\|`, ...) | left |
| 5 | `+` `-` `++` `+++` `--`, wrapped `+` `-` | left |
| 6 | `<<` `>>` `<<<` `>>>` | left |
| 7 | `&`, wrapped `&` | left |
| 8 | `^`, wrapped `^` | left |
| 9 | `\|`, wrapped `\|` (`<\|>`, ...) | left |
| 10 | `<` `<=` `>` `>=` (chain); `<=>` and wrapped comparisons | chain; none |
| 11 | `=` `!=` `==` `!==`, wrapped `=` | none |
| 12 | `&&` `&&&` | left |
| 13 | `^^` `^^^` | left |
| 14 | `\|\|` `\|\|\|` | left |
| 15 | `>>=` `<$>` `<~>` `~>` `<~` (left); `=<<` `$` and wrapped `$` (right) | combinators |
| 16 | `\|>` | left |
| 17 | `<\|` | right |

- The Pratt parser keeps a single `parseExpr` with NUD/LED dispatch. A level becomes a binding power as `(18 - level) * 10`. Moving an extra operator is an edit to its table entry.
- `-` is level 5 as a binary operator and level 3 as a prefix, so `-a ** b` is `-(a ** b)`.
- Assignment, compound assignment, and yields are statements, so they have no level.

**Mixing rule.** Two operators on the same level next to each other need parentheses when their associativities differ or either one is non-associative: `a = b = c`, `a <=> b <= 0`, and `a >>= b =<< c` are errors. Inside the right side of a right-associative operator, each operator is also compared with that parent, so `a $ b + c >>= d` needs parentheses as well. The error offers both groupings as fixes: `(a $ b + c) >>= d` and `a $ (b + c >>= d)`.

**Chained comparisons.** `a < b <= c` means `a < b && b <= c`, with `b` evaluated once. Built-in comparisons chain only with each other.

## 2.2 Calls and methods

A call is `(` in LED position, at level 1, so it binds tighter than every prefix and infix operator: `f(g(x))` nests as written, `xs.len() - 1` subtracts from the result, `-f(x)` negates the call, and postfix forms chain onto results: `slot(xs, i)[]`, `get(l, i).name`, `f(a)(b)`.

**Named arguments.** An argument is named with `<-`: `clamp(x, hi <- 10)`. Unnamed arguments go to the inputs in order, then named ones go to the inputs they name, in any order. Every unnamed argument comes before every named one: `cherimoya requires unnamed arguments to come before named ones, please name this one too`. An input gets one argument, and a name that isn't an input lists the inputs there are. A name and `<-` in front of an argument always name it, so a construction as an argument goes in parentheses: `f((Point <- [0, 0]))`. Arguments run in the order they're written, not their inputs' order.

**Defaults** are covered with functions (6.1). A call that leaves out an input without a default says which: `cherimoya requires the call to 'f' to pass 'a', please add an argument for it`. A wrong count names the expected count, exactly or as a range: `cherimoya expected 2 arguments in the call to 'add', got 1 instead`.

**Methods** are what protocols give the types that implement them (5.3). A method is called on its object, `xs.len()`, piped into with its dot, `xs |> .len` or `.len <| xs`, or called like a function with its object first, `len(xs)`. The dot is for what a type owns (fields, methods) and for module paths, so a plain function is never called as `x.f()`. When a name could be either, the method wins: `len(xs)` calls the method even beside a function named `len`, as long as `xs` has the method. A method without its parentheses is `cherimoya requires a method to be called, please write 'xs.len()'`.

**Overloading** follows from protocols and calls:

- Any function's name can be defined again for other inputs, and the same inputs twice is an error. A nullary function can be defined again for another output.
- Ordinary calls resolve by the first input's type, then the remaining inputs, among the functions an argument count and names fit. A function taking each argument as its type is beats one an argument flows into, and a function that isn't generic beats a generic, so a type's own function beats a protocol's default.
- Nullary functions resolve by the expected type, so `default()` resolves against it.
- No candidate is `cherimoya expected arguments one of the functions named 'area' takes, got [i64] instead`, with a note at each candidate.
- More than one viable candidate is a compile error, which suggests one of three explicit selections:
  - **by module:** `geo.cmp(a, b)`
  - **by protocol:** `Ordered.cmp(a, b)` calls `cmp` as `Ordered`'s member
  - **by ascription:** `(p :: Ordered)` treats `p` as a value of protocol `Ordered`, which forces dynamic dispatch through it.

**Closures are ordinary callees,** including at statement level: `check(5);`.

**Operators as values.** `(op)`, an operator alone in parentheses, is the operator as a function value. Folds and a match's operator slot take bare operators and don't need it.

## 2.3 Pipes

- **`x |> f`** is `f(x)`. It is left-associative at level 16, so `xs |> f |> g` is `g(f(xs))`.
- **`f <| expr`** is `f(expr)`, where the argument is the entire expression to its right. It is right-associative and the loosest operator, so `print <| format(a + b)` and `double <| inc <| 2 + 3` need no parentheses.
- **Into a call:** the right side can be a call that gives every argument but the piped one. `x |> clamp(hi <- 10)` is `clamp(x, hi <- 10)`, and so is `clamp(hi <- 10) <| x`. The piped value is the first unnamed argument.
- **Into a method:** `xs |> .len` is `xs.len()`.
- Mixing `|>` and `<|` in one expression without parentheses is an error. Parentheses, brackets, and arguments start fresh, so `f <| (x |> g)` is fine.

## 2.4 Construction, conversion, and annotation

**Construction from a pack** builds aggregate values, at the postfix level:

- `Point <- [1.0, 2.0]` is positional.
- `Point <- [y <- 2.0, x <- 1.0]` uses named fields, in any order, and a field it leaves out takes its default, `Point <- [x <- 1.0]` with `type Point <- [x :: f64, y :: f64 <- 0.0];`. A field with no default has to be given: `cherimoya requires every field of 'Point' to have a value, please give 'y' one, like 'y <- ...'` (S115).
- `Circle <- [1.0]` and `Rect <- [w <- 2.0, h <- 3.0]` build a sum's variant from its payload, by position or by its values' names, and `Some <- [x]` builds a `Some[T]`. A variant that holds nothing is a bare name, `Dot` or `None`, so `Dot <- []` is `cherimoya requires a variant that holds nothing to be written alone, please write 'Dot'` (S127), and a variant that holds something can't be bare: `cherimoya requires 'Circle' to have what it holds, please write 'Circle <- [...]' with a 'f64'` (S126). Another language's `Some(x)`, `Ok(x)`, and `Err(e)` are `cherimoya uses 'Some <- [x]' for making a variant instead of 'Some(x)' as follows: Some <- [x]` (S129), where `Ok` is a `Some` and `Err` a `None`, with a fix.
- **Which variant a name is.** A variant is named alone, and the type it's expected to be picks the sum it's of, so with `type Dir <- N | E | S | W;` and `type Pole <- N | S;`, `let d :: Dir <- N;` is `Dir`'s `N`. With nothing expected, a name only one sum has is that sum's, and a name two sums share says its sum, `Dir.N`: `cherimoya requires 'N' to say which sum it's a variant of, please write 'Dir.N' or 'Pole.N'` (S124), with a fix for each. `None` needs a `Maybe` expected: `cherimoya requires a type for 'None', please say which Maybe it is, like '(None :: Maybe[i64])'` (S125). A binding named like a variant hides it in its scope, and a binding and a variant in one scope is S082.
- `Vec2 <- [1.0, 2.0] <+> Vec2 <- [3.0, 4.0]` needs no parentheses.

In an expression, an infix `<-` is only ever construction, so it must be followed by `[`. Its left side has to be a type or a variant: a value there is S117, and a type nothing defines is S116. A type that isn't made of parts, like a newtype of an integer, is made by calling it instead: `cherimoya uses a call for making a 'NodeId' from one value instead of construction as follows: NodeId(3)` (S118). A product with an invariant checks it once the value is made. At the top of a statement or a comprehension clause, `<-` ends the expression instead (3.3, 2.7), so a construction yielded there goes in parentheses, `(None <- [e]) -|`: `cherimoya requires a yielded construction to be in parentheses, please write '(None <- [e]) -|', since a name and '<-' at the start of a statement assign to it` (P064), and so does one passed as an argument (S121).

**Calling a type** converts or makes a value:

- `i32(x)`, `f16(n)`, `ascii(r)`, `fool(t)`: a conversion between numbers, characters, and fuzzy booleans, with the rules in 5.5–5.9. Widening is free, and anything that can lose a value traps unless it's proven safe, or wraps or saturates into a wrapping type.
- `NodeId(3)` and `i64u(id)`: a newtype conversion, both ways, which costs nothing, since a newtype is laid out like what it's made of. `Percent(x)` makes a refinement from its base, checking the predicate, and `Point([1.0, 2.0])` a product from its record.
- `arr[n, mut T]()`, `arr[n, mut T](fill)`, `arr[n, mut T](_)`, `arr[T](seq)`, and `ptr[T](v)` make arrays and handles (4.3).
- A conversion takes one unnamed value, and `x |> i8` converts too.

**Implicit conversions** happen only where there's an expected type, an input, an output, an index, a yield to a typed scope, a binding's declared type, or an annotation, that isn't the value's type and that the value's type can convert to without losing anything. Inference never converts, so `let y <- x` gives `y` the type of `x`, and an exact match always wins over one that converts:

- **`Some[T]` is a `T` known to be there.** It's the same value as the `T` with nothing added, so it does everything a `T` does, ordering included, and it's the variant of `Maybe[T]` that isn't `None`. A `T` converts to `Some[T]` and to `Maybe[T]`, `let m :: Maybe[i64] <- 5;`, a `Some[T]` converts to `T` and to `Maybe[T]`, and a `Maybe[T]` never converts to `T` or to `Some[T]`, since it could be `None`. A `Some[x]` arm's binding is a `Some[T]`.
- **Nesting never collapses.** `None` and `Some[None]` never convert into each other. A `Maybe[T]` converts to `Maybe[Maybe[T]]` as a `Some`, so a `None` held in a `Maybe[i64]` becomes `Some[None]`, while a bare `None` where a `Maybe[Maybe[T]]` is expected is the outer one. Wrapping a handle moves it, as passing it would.
- **Widening** an integer or a float to a type that holds every value of its own, `i32` to `i64`, or `i8u` to `i16`, always converts.
- **Narrowing** an integer, including signed to unsigned, `i64` to `i64u`, converts only where Z3 proves the value fits (10), and otherwise is an error with a fix that writes the conversion, `i64u(i)`, and points at the fact the proof needed. Z3 runs with a resource limit rather than a time limit, so a proof succeeds or fails the same way on every machine, and each proof is given only the facts it needs, and cached, so only an edit that changes one of them can change the result.
- **Never implicit:** to or from a wrapping type, since it changes what overflow does, and between integers and floats, characters, or `fool`s.
- **Comparison:** `=` and `==` work on `Maybe[T]`, `m = None` and `m = 5`, where `5` converts to `Maybe[i64]`, and a `Maybe` orders with `None` first, as nothing comes before everything, then each `Some` like the `T` it holds, and in a `Maybe[T, E]`, `None`s by their `E`.

**Annotation.** `(value :: T)` checks the value with `T` as its expected type, so it converts the way any expected type does: a literal takes `T`'s type, `(5 :: i8)` is an `i8` and `(300 :: i8)` doesn't fit, `(x :: i64)` widens an `i32`, `(x :: i8)` on an `i64` needs a proof that it fits, and `(5 :: Maybe[i64])` is a `Some`. It is the way to type a literal where nothing else would, as in `(1 :: i8u) < 2`. Annotating with a protocol is ascription (2.2).

**Bit reinterpretation** is a stdlib intrinsic in the unsafe tier. **Size** is `size[T]()`, an intrinsic written as a function.

## 2.5 Equality

- **`=` and `!=` are shallow.** `=` is the weaker check, what's held, bit for bit: floats compare bitwise, sums compare by tag plus shallow payload, arrays, fixed or on the heap, compare by length and then element by element with `=`, and a pointer compares its pointee with `=`. Whether two handles are the same memory is a comparison of their addresses, `addr xs = addr ys` (2.9).
- **`==` and `!==` are deep.** `==` is the stronger check, what a value means. It dereferences recursively until no addresses remain, compare packs and records element by element, and compare arrays by length and then element by element, each element with `==`. Floats compare by value: IEEE equality for NaN-free floats, and the total order for NaN-carrying ones, so all NaNs are deep-equal to each other and `-0.0 == +0.0`.
- **The orderings** `<` `<=` `>` `>=` compare values, so the "or equal" in `<=` is deep equality: `a <= b` is exactly `a < b || a == b`. Nothing orders arrays.
- **Arrays across lengths:** an `arr[T]` on the heap compares with a fixed `arr[N, T]` of the same elements by length and then each element, with the same operator, so `cmd == "go"` works on any `arr[i8u]`. Two fixed arrays of different lengths are different types, which don't compare.
- **Characters and integers:** a value's bits are its value, so `==` agrees with `=`.
- **Recursive types** (recursive through a pointer) don't get automatic deep equality. They define `-> == ->`, which is the `Equatable` protocol.
- **Shallow implies deep.** Equal bits always compare deep-equal. The reverse doesn't hold: `-0.0` and `+0.0` are deep-equal with different bits. There is no `===`.
- **IEEE comparisons** for NaN-carrying floats are `std.float`'s `ieeeEq`, `ieeeNe`, `ieeeLt`, `ieeeLe`, `ieeeGt`, and `ieeeGe`, where every one but `ieeeNe` is false when either side is NaN.

## 2.6 Ranges

Ranges are lazy values of type `range[T]`, written as packs containing `...`, whose elements are integers, characters, floats, or `fool`s of one type, worked out from the first element, the stride, and the end rather than stored. A range is copied like an `i64` and owns nothing, and its ends are evaluated once, when it's made:

- `[0, ..., n]` is inclusive, and `[0, ..., <n]` stops below `n`.
- `[>0, ..., n]` starts above 0, and `[>0, ..., <n]` excludes both ends.

An **exclusivity marker** is a comparison on the bound, not a fixed start or end symbol: `>0` means "stay above 0", so a countdown ends with `>0`: `[n, n - 1, ..., >0]`. The marker has to agree with the stride's direction.

**Strides** come from the first two elements: `[0, 2, ..., <n]` steps by 2, and `[n, n - 1, ..., >0]` counts down.

- A stride is stored as a direction bit plus an unsigned magnitude of the endpoint type's width. The direction bit shares a flags byte with the endpoint inclusivity bits. Comptime strides are stored for now, and won't be once comptime arrives.
- Without a second element, the stride is one step, the next code point for a character and the next of 256 steps for a `fool`, and the range counts the way its markers say, or whichever way its ends lie when it's made, so `[5, ..., 0]` counts down. A range with nothing in it, `[0, ..., <0]`, is empty, not an error.
- The magnitude is `second - first` ascending or `first - second` descending, so descending unsigned ranges never compute a negative value.
- Equal first and second elements are an error.
- **Iteration never overflows:** it stops by comparing the remaining distance to the end against the magnitude, never by adding the stride first. `[0, 2^63 + 1, ..., 2^64 - 1]` in `i64u` yields exactly two elements, and `[255, 128, ..., 0]` in `i8u` yields 255, 128, 1.

**Other forms:**

- **One-sided ranges.** `[0, ...]` ends at the type's largest value, and `[..., b]` starts at its smallest, so every range has a length and indices. `[..., <0]` and `[>100, ...]` are also valid as patterns.
- **Character and `fool` ranges** work too: `['a', ..., 'z']`, `[0.5, ..., 1]`. A range of runes skips the surrogates, D800 to DFFF.
- **Float ranges** compute their `i`th element as `first + i * stride`, so they don't drift. Without a stride, `[0.0, ..., 1.0]` is an interval: `has` is `0.0 <= x <= 1.0` and it compares, but it needs a stride to be counted, indexed, or looped over. `[0.0, ...]` ends at infinity, or at 448 for E4M3, which has none.
- **Methods.** `r.len()` is the unsigned integer as wide as the elements, `i8u` for `range[i8]` or `range[ascii]`, `i32u` for runes, and traps when the count is one more than that type holds. `r[i]` is the `i`th element, checked like an array's index, and `r.has(x)` is exact membership. `=` compares two ranges' elements bit for bit and `==` by value, and every empty range equals every other. Ranges are ordered only partly, by their elements: an empty range comes before every other, one comes before another whose elements all come after its own, past an end an interval leaves out, `[0.0, ..., <1.0] < [1.0, ..., 2.0]`, one is the same as one it's `==` to, and two that overlap or interleave, like `[0, 2, ..., 8]` and `[1, 3, ..., 9]`, don't compare, so `partialCmp` gives `None` and `<` is false. A range counting down isn't `==` to the same elements counting up, so the two don't compare either.
- **No stored elements.** `r[i] <- v` is `cherimoya requires an array to assign to an element, since an array is a collection that stores its elements while a range is one that lazily calculates them from how it was made, please make an array from the range`. Counting is a range, so `range(n)` is fixed to `[0, ..., <n]`.
- **Enums range over their variants** in the order they're defined, so `[N, ..., W]` is every `Dir`, `[W, S, ..., N]` counts down, `[E, ...]` ends at the last variant, and every marker works. Its length is counted like an integer as wide as its tag. When the first end is a variant two sums share, the other end can say which, so `[N, ..., W]` is `Dir`'s when only `Dir` has `W`. Cycling will use the prelude's `succ` and `pred`, which wrap modulo the number of variants, and ordering variants with `<` and `>` waits for `Ordered` (5.3).
- **Parsing:** `...` is a pack element, not an operator. A range has exactly one `...`, at most two values before it, and one after.

## 2.7 Comprehensions

`[head : clauses]`, for example `[x * x : x <- xs && x % 2 = 0]`. Clauses are joined with `&&` and come in two kinds:

- **Membership clauses:** `x <- xs`. The left side is a pattern, so `Some[d] <- xs` keeps only the elements that match and binds the payload, and `[x, y] <- zip(xs, ys)` and `[i, x] <- enumerate(xs)` destructure.
- **Filter clauses:** every other clause. Its expression is the predicate. A filter clause that is an interval on a binder, `0 <= x < n`, also bounds that binder.

**Rules:**

- Every binder must be bounded by a top-level clause.
- Clauses nest in the order they're written, so later ones can depend on earlier binders.
- `||` between membership clauses and negated membership are rejected. Clauses are parsed just above `&&`'s level, so a `||` inside a filter clause needs parentheses.
- Binders are untyped. Their types come from their sources.
- A comprehension can reference local variables directly, since it's syntax, not a function.
- **The head is any expression,** including `match`, so elements can be transformed without being filtered out:

  ```
  [match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)]
  ```

**Products and zips:**

- **Cartesian product:** `[[x, y] : x <- xs && y <- ys]`.
- **Zip by index:** `[[xs[i], ys[i]] : 0 <= i < min(xs.len(), ys.len())]`, where the interval makes both bounds checks provable.
- **Zip with the prelude:** `[x + y : [x, y] <- zip(xs, ys)]`.

**Laziness.** A comprehension is a recipe, not a list. Creating one computes and allocates nothing. Elements are produced one at a time, only when consumed by a `repeat` loop, a fold, or a materializing constructor, `arr[T]([...])`.

**Fusion.** A source may be any lazy sequence, including another comprehension. Nested comprehensions fuse into a single loop with no intermediate storage:

```
let revenue <- (+, 0)[v.qty * v.price : v <- [o : o <- orders && o.status = Paid]];
```

A comprehension whose predicate is a pure interval on its binder costs no more than a plain range.

## 2.8 Folds

`(reducer, seed)[sequence or comprehension]`:

```
(+, 0)[x * x : x <- xs && x % 2 = 0]         # sum
(*, 1)[1, ..., n]                            # n!
(max, MIN_INT)[scores]                       # function reducer
(&&, true)[x > 0 : x <- xs]                  # for all
(||, false)[x < 0 : x <- xs]                 # exists
((acc, x) -> { acc + x * rate -| }, 0)[xs]   # closure reducer
```

- **The reducer** is an operator token (built-in or extra), a function, or a closure, of type `(S, T) -> S`.
- **The result** has type `S`, and an empty sequence gives the seed.
- **Parsing:** a `(` in prefix position whose contents have a top-level comma and which is immediately followed by `[` is a fold. A one-element pack in the brackets is unwrapped, so `(+, 0)[[1, 2, 3]]` folds over the inner pack. Calls are postfix, so `inc((+, 0)[xs])` is unambiguous.
- **Lowering:** a comprehension and its fold fuse into one loop.
- **In refinements,** folds with `&&` and `||` are quantifiers, which Z3 encodes as real quantifiers.

A multi-stage reduction with a pack accumulator:

```
let (acc :: [f64, f64, f64], x :: f64) -> moments -> (r :: [f64, f64, f64]) {
    [acc[0] + 1.0, acc[1] + x, acc[2] + x * x] -|
}
let m        <- (moments, [0.0, 0.0, 0.0])[x : x <- samples];
let mean     <- m[1] / m[0];
let variance <- m[2] / m[0] - mean * mean;
```

## 2.9 Indexing, slicing, dereference, views

`[...]` after a value does four jobs: `xs[i]` indexes, `xs[a, ..., <b]` slices, `p[]` dereferences, and `Map[K, V]` or `alloc[T](n)` instantiates.

- **Indexing:** `xs[i]` takes any unsigned integer, wrapping or not, and a literal index is an `i64u`. A signed index is `cherimoya requires an index to be unsigned, please convert it, like 'i64u(i)'`, with a fix. An index known while compiling has to be in range: `cherimoya expected an index below 3 into 'xs', got 5 instead`. Any other index is checked at run time, and the check is elided when it's proven in range:

  ```
  trap at line 6: index 7 is past the end of 'xs', which holds 3
  ```
- **Nested arrays:** `m[i][j]`. An element's index runs before a value assigned to it.
- **Slicing:** `xs[a, ..., <b]` costs O(1): one bounds check at creation, and the result is an `arr[T]` pointing into `xs`, a view of its elements, which writes them when they're `mut`. Every marker works, open ends are the array's, `xs[2, ...]` and `xs[..., <3]`, and its ends are unsigned like an index. A slice whose ends count down at run time traps, and so does one past the end:

  ```
  trap at line 6: the slice from 2 to 7 is past the end of 'xs', which holds 5
  ```

  A slice is never moved, a binding of one is a view without `peek`, and a function can't yield one yet. Strided slices will produce a separate strided-view type. `xs[1:3]` is fixed to `xs[1, ..., <3]`, and `xs[-1]` to `xs[xs.len() - 1]`.
- **Dereference:** `p[]` reads the pointee, and `p[] <- v;` writes through the pointer, which needs `ptr[mut T]`. `p <- q;` rebinds the pointer itself, which needs `mut ptr[T]`.
- **Field access through pointers** auto-dereferences: `p.x`.
- **Address-of is type-directed.** Where a `peek T` is expected and a `T` place is supplied, a view is taken automatically, and a `ptr[T]` passed where a `peek T` is expected becomes a view. An `arr[N, T]` converts to a `peek arr[T]` view for free, and is lent the same way to an input that borrows an `arr[T]`, so `(s :: arr[i8u])` takes a string of any length. Taking a view never needs an address-of operator, and `addr` is for identity, not for reaching a place.
- **Addresses:** `addr x` is the address of a place, an `addr[T]`, which says whether two places are the same one and orders them, `addr xs = addr ys`, `addr a < addr b`. A handle's address is what it holds, an array's elements and how many there are, `addr[arr[T]]`, or what a pointer points at, through every pointer, so an address never names a pointer. It can't be read or written through, has no arithmetic, and doesn't convert to an integer outside `std.unsafe`. It's checked like a view (4.7): it can't outlive what it names, so two equal addresses always name the same memory, it's never `mut`, and a function yields one only of its inputs. `==` on addresses is `=`, and an array's compares and orders by address and then length.
- **Raw pointers:** `Raw[T]` in `std.unsafe` is a non-owning pointer with no drop glue. The unsafe-tier intrinsics that convert between pointers and integer addresses (for MMIO and page tables) produce and consume `Raw[T]`, never an owning `ptr[T]`.

  > Open: how `Raw[T]` relates to `ptr[void]`, in FFI (11).
- **In-place strided updates:** `repeat (i) <- [0, 2, ..., <xs.len()] { xs[i] *<- 2; }`.

## 2.10 Packs, tuples, and records

- **A pack is `[a, b, c]`.** A homogeneous pack is an `arr[N, T]`, and `[T, T, ...]` is the same type spelled as a tuple, so `[i64, i64]` is `arr[2, i64]`. A heterogeneous pack like `[1, true]` is a tuple, `[i64, bool]`, laid out as a struct of its elements in order.
- **Element types** come from where the pack goes. An array expected there gives every element its type, converting literals, so `let xs :: arr[3, i8] <- [1, 2, 3];` makes three `i8`s and `let ys :: arr[2, f64] <- [1, 2.5];` two floats. A tuple expected there gives each element its own: `let t :: [i8, f32] <- [1, 2];`. With nothing expected, nothing converts: each element has its own type, so `[1, 2.5]` is `[i64, f64]`, `[1, x]` with an `i8` `x` is `[i64, i8]`, and `[1, 2]` is `arr[2, i64]`. An empty pack takes its type from where it goes: `([] :: arr[0, i64])`.
- **Element access** is `t[i]`. For a tuple the index must be known when the program compiles, a literal or a constant, so the element type is known: `cherimoya requires a tuple's index to be known when the program compiles, please write a number, like 't[0]', since its elements have different types` (S103). An index past the end is S075, as for a fixed array.
- **Tuple types** are written `[i64, f64]`, and `[]` is the same type as `()`.
- **Equality:** tuples compare with `=`, `!=`, `==`, and `!==`, element by element. They're ordered element by element, by `Ordered` (5.3).
- **Ownership:** a tuple owns what its elements own, so one holding an `arr[T]` moves, and is freed element by element.
- **A named pack** `[x <- 1.0, y <- 2.0]` is an anonymous record, typed structurally, with type `[x :: f64, y :: f64]`. `::` only ever introduces a type, so record values always use `<-`. Fields are accessed with `.x` and by position with `[0]`, and a field a value doesn't have lists the ones it does (S113). A field is a place like a tuple's element, so `p.x <- 1.0` writes it when `p` is `mut`. Inside a pack, `name <- value` is always a named element, even when the value is a pack which is a construction when `name` is a type. A pack's elements are all named or all unnamed (S114), and a name can't be given twice (S111).
- **Field order counts:** `[x :: f64, y :: f64]` and `[y :: f64, x :: f64]` are different types. Where a record is expected, a named pack can name its fields in any order, and they go where the record has them.
- **Records and tuples convert both ways** where a type asks for it, when they have the same types in the same order: a `[x :: f64, y :: f64]` is a `[f64, f64]`, which is an `arr[2, f64]`, and back. A record is laid out exactly like the tuple of its types, so converting costs nothing. Two records convert only when their names match too.
- **Record fields** can have defaults, the way inputs do, in a type definition's own record, `type Point <- [x :: f64, y :: f64 <- 0.0];`, which a named pack or a construction leaving the field out takes. A record written anywhere else is only its shape, so it can't have them: `cherimoya requires a field's default to be in a type definition, please define the record with 'type Name <- [...];', since a record written anywhere else is only its shape` (S110). A default can't read a local of the function the type is defined in (S112).
- **A pack containing views** (such as `[peek A, peek B]`) is peek-like (4.7).
- **Void** is written `()` in signatures. `()` and `(a, b)` in an expression are errors in the uses form that points at packs, with a fix that turns the parentheses into brackets.

## 2.11 Dictionaries

A dictionary literal is a pack of pairs, converted through the expected type:

```
let ages :: Map[string, i64] <- [["ada", 36], ["alan", 41]];
```

`->` is never a key/value separator. Writing one inside a pack gets a uses-form diagnostic pointing at the pair form, or, after a name, at `<-`, since `[x -> 1]` is how a record pattern is written (S122).

## 2.12 Closures

**An unnamed function** is the definition form without a name. In prefix position, a parenthesized list followed by `->` is always a closure, since `->` has no other expression meaning. `(inputs) -> {` is an inferred closure, and `(inputs) -> (outputs) {` an annotated one:

```
let step <- (acc, x) -> { acc + x * rate -| };                  # types inferred from context
let f    <- (a :: i64, b :: i64) -> (r :: i64) { a * b -| };    # fully annotated
let r    <- f(6, 7);
```

Closures need no parentheses inside packs or as fold reducers: `[(x :: i64) -> (r :: i64) { x + 1 -| }, g]`. Inside a pattern, `( ... ) ->` is a parenthesized pattern before its arm, never a closure.

**Implicit captures are views.** A closure that mentions a local captures it as a `peek`. Such a closure is peek-like: it can be passed down into calls but can't escape the scope. It costs nothing and allocates nothing.

**Owning captures are explicit,** listed in a capture pack before the inputs. They copy or move values into the closure:

```
let scale <- [factor] (x) -> { x * factor -| };
```

A pack followed by a parenthesized list and `->` is a capture closure, since calling a pack is never valid. A closure with only owning captures is an ordinary value, so it can be returned or stored. Moving a captured `unscoped` value into a closure discharges it.

**Nested functions don't capture.** A named function inside a body can't use the enclosing function's locals: `cherimoya uses closures to capture 'n' instead of nested functions as follows: let f <- [n] (...) -> { ... };`.

**Types:**

- Each closure has its own unique type.
- The lang protocol `Fn[F, [Args], R]` is satisfied by closures and ordinary functions alike.
- Generic code takes `[F :: Fn[[S, T], S]]` and stays monomorphized.
- Storing different closures in one place goes through a protocol value, `unscoped ptr[Fn[...]]`, with dynamic dispatch. This boxing is the only cost.

**Yields.** A closure body is the closure's own scope, so a bare `-|` at its top level leaves it. To leave from deeper inside, name a block around the body.

**Verification.** Monomorphization inlines closure bodies, so the verification-condition generator sees concrete code. A closure used inside a refinement must be pure.

## 2.13 Extra operators

The extra operators (section 1) have no built-in meaning. Programs give them meaning by definition, exactly like the overloadable built-ins (5.3).

- **Binary only.** Extra operators have no prefix form.
- **Placement** comes from the operator table. Programs can't introduce tokens outside it or change a token's level.
- **Compound assignment** comes for free where the shape fits: `p **<- 2;` means `p <- p ** 2;`, with the place evaluated once.
- **`$`** is right-associative at level 15, so `f $ g $ x` is `f $ (g $ x)`, which is how application reads in the languages it comes from.
- **Generic code** bounds on extra operators through ordinary protocols:

  ```
  type Spaceship[T] <- [let (a :: peek T, b :: peek T) -> <=> -> (r :: i64)];
  ```

---
