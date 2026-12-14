# Cherimoya Language Reference

What every construct means and the rules it follows. To learn the language from the start, read [the book](book/); to see how the compiler implements it, read [the design docs](../design/).

## 0. Identity and context

Cherimoya is a compiled systems language aimed at the gap between C++ and Rust, and general purpose enough to reach past it, into scripting and the web. It is the language where you have options. Its organizing principle is **progressive disclosure of safety**: plain code is as easy to write as C, and stronger guarantees (ownership tracking, refinement contracts, verified arithmetic, exhaustive matching) layer on top without changing the base language. The programmer chooses how much verification they want, per function, per module, per project. Ownership is the default way memory is managed; reference counting and garbage collection exist only as opt-in options.

The surface syntax is built on a **data-flow metaphor**, carried by the **flow tokens**:

- **`<-` (values flow backward)** into whatever receives them: bindings, assignment, named arguments and defaults, construction from a pack, membership clauses, generic defaults, and imports.
- **`->` (definitions flow forward):** inputs, then a body. It appears only in function definitions, closures, match arms, and record patterns, `[x -> px, ...]`, where a field's value flows forward into what it matches.
- **`-|`** yields: it leaves a scope, optionally with a value.

The pipes **`|>` and `<|`** feed a value into a function, forward or backward.

**Brackets have fixed roles:**

- `{ }` segments code into scopes: function bodies, blocks, match arm bodies and arm lists, loop bodies, chunks, and the predicates of refinements and `wit`.
- `[ ]` packs data together: arrays, tuples, records, sum payloads, ranges, comprehensions, indexing, slicing, dereference, generic arguments, capture lists, and export and import lists.
- `( )` is for execution and math: calls, input and output lists, conditions, assertions, grouping, annotations, fold reducers, and a match's operator slot.

No operator token contains a bracket. The language keeps keywords to a minimum.

| | |
|---|---|
| Toolchain binary | `cheri` |
| Source files | `.moya` (modules and programs), `.toya` (tests) |
| Comments | `#` to the end of the line |
| Entry point | `let () -> start -> (code :: i64) { ... }` |
| Formatter | `cheri fmt`, canonical, with no configuration (gofmt-style) |
| Verification | Z3 through its C API |
| Standard library | stdcheri, with modules under `std` |

---

## 1. Lexical structure

**Source and tokens:**

- Source is UTF-8. A byte-order mark is an error.
- A non-ASCII character outside a literal is an error, and so is any character no token starts with, and reading carries on past each one.

**Comments** start with `#` and run to the end of the line, and a `##` comment documents every declaration below it at its level, up to a blank line. There are no block comments. Comments are kept for the formatter and for documentation (14.3).

**Every operator** has a spelling, a category (flow, arithmetic, bitwise, logical, comparison, equality, pipe, compound, extra), whether it can be overloaded, its binary level, its prefix level, its associativity (none, left, right, or chain), and, for a compound, its base operator.

**Maximal munch** applies everywhere, as a longest match over the operator table, trying every length from the longest spelling down: `<<<-` before `<<<` before `<<` before `<-` before `<`.

- `a<-b` always lexes as `a`, `<-`, `b`.
- Unary minus is not a separate token. `-5` is `-` and a literal, which reads as a negative literal where one fits.
- Anything the table doesn't know falls through to punctuation: `( ) [ ] { } , ; . ... : :: @`. There is no `..`: ranges are packs with `...` in them, so `..` is two dots, which is an error.

**Compounds** are generated, not listed by hand. Every overloadable binary operator that takes two `T`s and gives a `T` gets `X<-`: the arithmetic and bitwise built-ins, the named doubles and triples, and wrapped tokens whose inside is arithmetic or bitwise. The logical operators get `&&<-`, `||<-`, and `^^<-` too, since they give back their operands' type even though they can't be overloaded. Comparisons and equality give `bool`, so there is no `==<-` or `<=><-`, and the combinators don't fit the shape.

**Spacing rule.** When two operator tokens touch and either one is a flow token, a pipe, a compound, or an extra operator, that is a compile error, spanning both tokens: `a**-b` is rejected, `a ** -b` is fine. Letters, digits, brackets, commas, dots, and colons can't merge into an operator, so they never need a space: `x<-1` is an assignment, `(<+>, 0)[xs]` is a fold, and `[x<-1.0]` is a record. An exclusivity marker on a negative range end is written with a space, `< -1`, since `<-1` lexes as a flow token.

**Punctuation and operators:**

| Group | Tokens |
|---|---|
| Punctuation | `(` `)` `[` `]` `{` `}` `,` `;` `.` `...` `:` `::` `_` `@` |
| Flow | `<-` `->` `-\|` |
| Pipes | `\|>` `<\|` |
| Arithmetic | `+` `-` `*` `/` `%` |
| Bitwise | `&` `\|` `^` `~` `<<` `>>` |
| Logical | `&&` `\|\|` `^^` `!` |
| Comparison | `<` `<=` `>` `>=` |
| Equality | `=` `!=` (shallow), `==` `!==` (deep) |
| Extra, named | `**` `***` `//` `%%` `++` `+++` `--` `<<<` `>>>` `&&&` `^^^` `\|\|\|` `<=>` `>>=` `=<<` `$` `<$>` `<~>` `~>` `<~` |
| Extra, wrapped | every single-symbol binary operator inside `<>`, `<<`, `>>`, `\|\|`, `\|>`, `<\|`, `\|<`, or `>\|`, such as `<+>`, `\|*\|`, `<\|>`, `\|$\|` |
| Compound | generated, as above |

**Extra operators** are a fixed set with no built-in meaning, for programs to define (2.13). A wrapped token takes the level and associativity of the operator inside it, except that a wrapped comparison never chains. Generation skips any spelling that contains `<-`, `->`, or `-|`, and any spelling already named. No extra operator is longer than three symbols. A lexer test splits every extra operator into built-ins and checks whether the split could be a valid fragment (a binary operator followed only by prefix operators). Exactly two have one: `a--b` could mean `a - -b`, and `a<~b` could mean `a < ~b`. Maximal munch picks the extra operator, the other reading is a space away, and the test pins the list.

**Literals:**

- **Integers:** decimal, plus `0x`, `0o`, and `0b`, with `_` separators anywhere in a digit run (`1_000_000`). A lone `_` is its own token. A letter or digit the base doesn't have makes the rest of the word one error: `0o78` gets `cherimoya expected an octal digit (0 to 7), got '8' instead`, and `123abc` is one error.
- **Floats:** a fractional part in any base (`3.14`, `0x1.8`, `0b10.1`). The `.` is consumed only when a digit of the base follows it, so `1.foo` is a member access and `1...` is an integer before `...`. Leading-dot floats like `.5` are not supported.
- **Characters:** `'a'`, exactly one character (5.7).
- **Strings:** `"..."` (5.8).
- **Booleans:** `true`, `false`, and `indet`, keywords at the token level and literals in the AST, where `indet` is only ever a `tool`.

Every number, character, and boolean literal is untyped and adapts to the type its context expects (5.5–5.9).

> Open: whether float literals get an exponent (`1e9`); none is defined.

**Quoted literals.** A string or character literal holds every character between its quotes. A character is written as itself, in UTF-8, or as an escape:

| Escape | Means |
|---|---|
| `\n` `\t` `\r` `\0` | newline, tab, carriage return, the zero character |
| `\\` `\'` `\"` | the character itself |
| `\xHH` | the code point HH, two hex digits |
| `\u{H...}` | the code point H..., 1 to 6 hex digits, any Unicode scalar value |

Anything else after a `\` is an error that lists the escapes. A `\u{...}` naming a surrogate or anything past 10FFFF is an error, and so are bytes that aren't UTF-8: a stray continuation byte, a cut-short sequence, an overlong encoding, and an encoded surrogate. An unclosed literal is reported at its opening quote.

**Keywords (the complete list):**

| Group | Keywords |
|---|---|
| Declarations | `let` `type` `export` `import` |
| Scopes | `match` `repeat` `chunk` |
| Modes, qualifiers, handles, addresses | `unscoped` `scoped` `peek` `mut` `ptr` `arr` `addr` |
| Place intrinsics | `take` `swap` `replace` |
| Verification | `wit` `assert` `old` |
| Literals | `true` `false` `indet` |

There is no `if` and no `Self`. `if` lexes as an identifier, and `if (` gets a dedicated diagnostic pointing at `match`. `and`, `or`, and `not` are ordinary names. A keyword where a name is expected is named as a keyword: `cherimoya expected a function name (an identifier or an overloadable operator) in '...', got the keyword 'wit' instead`.

**Built-in type names** lex as `TypeName` through the keyword table:

| Family | Types |
|---|---|
| Signed trapping | `i8` `i16` `i32` `i64` `i128` |
| Unsigned trapping | `i8u` `i16u` `i32u` `i64u` `i128u` |
| Signed wrapping | `i8w` `i16w` `i32w` `i64w` `i128w` |
| Unsigned wrapping | `i8uw` `i16uw` `i32uw` `i64uw` `i128uw` |
| Floats, NaN-free | `f8` (= `f8e4m3`) `f8e5m2` `f16` `f16e8m7` `f32` `f64` `f128` |
| Floats, NaN-carrying | `f8e4m3n` `f8e5m2n` `f16n` `f16e8m7n` `f32n` `f64n` `f128n` |
| Aliases | `f8` = `f8e4m3` |
| Other | `bool`, `tool` (true, false, or indet), `ascii` (ASCII), `rune` (Unicode scalar), `fool` (fuzzy boolean) |

Misspellings such as `i64wu` or `f8n` lex as identifiers and are caught at name resolution. Names other languages use, like `int`, `float`, `char`, `u64`, `double`, and `string`, are identifiers too, and get `cherimoya uses 'i64' for a 64-bit signed integer instead of 'int' as follows: 'let n :: i64 <- 5;'`, with a fix. `Int`, `Float`, `Char`, `String`, `Signed`, and `Unsigned` will be protocols (5.3).

---

## 2. Expressions

### 2.1 Precedence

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

### 2.2 Calls and methods

A call is `(` in LED position, at level 1, so it binds tighter than every prefix and infix operator: `f(g(x))` nests as written, `xs.len() - 1` subtracts from the result, `-f(x)` negates the call, and postfix forms chain onto results: `slot(xs, i)[]`, `get(l, i).name`, `f(a)(b)`.

**Named arguments.** An argument is named with `<-`: `clamp(x, hi <- 10)`. Unnamed arguments go to the inputs in order, then named ones go to the inputs they name, in any order. Every unnamed argument comes before every named one: `cherimoya requires unnamed arguments to come before named ones, please name this one too`. An input gets one argument, and a name that isn't an input lists the inputs there are. A name and `<-` in front of an argument always name it, so a construction as an argument goes in parentheses: `f((Point <- [0, 0]))`. Arguments run in the order they're written, not their inputs' order.

**Defaults** are covered with functions (6.1). A call that leaves out an input without a default says which: `cherimoya requires the call to 'f' to pass 'a', please add an argument for it`. A wrong count names the expected count, exactly or as a range: `cherimoya expected 2 arguments in the call to 'add', got 1 instead`.

**Methods** are what protocols give the types that implement them (5.3). A method is called on its object, `xs.len()`, piped into with its dot, `xs |> .len` or `.len <| xs`, or called like a function with its object first, `len(xs)`. The dot is for what a type owns (fields, methods) and for module paths, so a plain function is never called as `x.f()`. When a name could be either, the method wins: `len(xs)` calls the method even beside a function named `len`, as long as `xs` has the method. A method without its parentheses is `cherimoya requires a method to be called, please write 'xs.len()'`.

**Overloading** follows from protocols and calls:

- Ordinary calls resolve by the first input's type, then the remaining inputs.
- Nullary functions resolve by the expected type, so `default()` resolves against it.
- More than one viable candidate is a compile error, which suggests one of three explicit selections:
  - **by module:** `geo.cmp(a, b)`
  - **by protocol:** `Ord.cmp(a, b)` calls `cmp` as `Ord`'s member
  - **by ascription:** `(p :: Ord)` treats `p` as a value of protocol `Ord`, which forces dynamic dispatch through it.

**Closures are ordinary callees,** including at statement level: `check(5);`.

**Operators as values.** `(op)`, an operator alone in parentheses, is the operator as a function value. Folds and a match's operator slot take bare operators and don't need it.

### 2.3 Pipes

- **`x |> f`** is `f(x)`. It is left-associative at level 16, so `xs |> f |> g` is `g(f(xs))`.
- **`f <| expr`** is `f(expr)`, where the argument is the entire expression to its right. It is right-associative and the loosest operator, so `print <| format(a + b)` and `double <| inc <| 2 + 3` need no parentheses.
- **Into a call:** the right side can be a call that gives every argument but the piped one. `x |> clamp(hi <- 10)` is `clamp(x, hi <- 10)`, and so is `clamp(hi <- 10) <| x`. The piped value is the first unnamed argument.
- **Into a method:** `xs |> .len` is `xs.len()`.
- Mixing `|>` and `<|` in one expression without parentheses is an error. Parentheses, brackets, and arguments start fresh, so `f <| (x |> g)` is fine.

### 2.4 Construction, conversion, and annotation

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
- **Comparison:** `=` and `==` work on `Maybe[T]`, `m = None` and `m = 5`, where `5` converts to `Maybe[i64]`, while only a `Some[T]` orders, like the `T` it is.

**Annotation.** `(value :: T)` checks the value with `T` as its expected type, so it converts the way any expected type does: a literal takes `T`'s type, `(5 :: i8)` is an `i8` and `(300 :: i8)` doesn't fit, `(x :: i64)` widens an `i32`, `(x :: i8)` on an `i64` needs a proof that it fits, and `(5 :: Maybe[i64])` is a `Some`. It is the way to type a literal where nothing else would, as in `(1 :: i8u) < 2`. Annotating with a protocol is ascription (2.2).

**Bit reinterpretation** is a stdlib intrinsic in the unsafe tier. **Size** is `size[T]()`, an intrinsic written as a function.

### 2.5 Equality

- **`=` and `!=` are shallow.** `=` is the weaker check, what's held, bit for bit: floats compare bitwise, sums compare by tag plus shallow payload, arrays, fixed or on the heap, compare by length and then element by element with `=`, and a pointer compares its pointee with `=`. Whether two handles are the same memory is a comparison of their addresses, `addr xs = addr ys` (2.9).
- **`==` and `!==` are deep.** `==` is the stronger check, what a value means. It dereferences recursively until no addresses remain, compare packs and records element by element, and compare arrays by length and then element by element, each element with `==`. Floats compare by value: IEEE equality for NaN-free floats, and the total order for NaN-carrying ones, so all NaNs are deep-equal to each other and `-0.0 == +0.0`.
- **The orderings** `<` `<=` `>` `>=` compare values, so the "or equal" in `<=` is deep equality: `a <= b` is exactly `a < b || a == b`. Nothing orders arrays.
- **Arrays across lengths:** an `arr[T]` on the heap compares with a fixed `arr[N, T]` of the same elements by length and then each element, with the same operator, so `cmd == "go"` works on any `arr[i8u]`. Two fixed arrays of different lengths are different types, which don't compare.
- **Characters and integers:** a value's bits are its value, so `==` agrees with `=`.
- **Recursive types** (recursive through a pointer) don't get automatic deep equality. They define `-> == ->`, which is the `Eq` protocol.
- **Shallow implies deep.** Equal bits always compare deep-equal. The reverse doesn't hold: `-0.0` and `+0.0` are deep-equal with different bits. There is no `===`.
- **IEEE comparisons** for NaN-carrying floats are `std.float` intrinsics (`ieeeEq`, `ieeeLt`, and the rest), which lower to a raw `fcmp`.

### 2.6 Ranges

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
- **Methods.** `r.len()` is the unsigned integer as wide as the elements, `i8u` for `range[i8]` or `range[ascii]`, `i32u` for runes, and traps when the count is one more than that type holds. `r[i]` is the `i`th element, checked like an array's index, and `r.has(x)` is exact membership. `=` compares two ranges' elements bit for bit and `==` by value, and every empty range equals every other.
- **No stored elements.** `r[i] <- v` is `cherimoya requires an array to assign to an element, since an array is a collection that stores its elements while a range is one that lazily calculates them from how it was made, please make an array from the range`. Counting is a range, so `range(n)` is fixed to `[0, ..., <n]`.
- **Enums range over their variants** in the order they're defined, so `[N, ..., W]` is every `Dir`, `[W, S, ..., N]` counts down, `[E, ...]` ends at the last variant, and every marker works. Its length is counted like an integer as wide as its tag. When the first end is a variant two sums share, the other end can say which, so `[N, ..., W]` is `Dir`'s when only `Dir` has `W`. Cycling will use the prelude's `succ` and `pred`, which wrap modulo the number of variants, and ordering variants with `<` and `>` waits for `Ord` (5.3).
- **Parsing:** `...` is a pack element, not an operator. A range has exactly one `...`, at most two values before it, and one after.

### 2.7 Comprehensions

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

### 2.8 Folds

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

### 2.9 Indexing, slicing, dereference, views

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

### 2.10 Packs, tuples, and records

- **A pack is `[a, b, c]`.** A homogeneous pack is an `arr[N, T]`, and `[T, T, ...]` is the same type spelled as a tuple, so `[i64, i64]` is `arr[2, i64]`. A heterogeneous pack like `[1, true]` is a tuple, `[i64, bool]`, laid out as a struct of its elements in order.
- **Element types** come from where the pack goes. An array expected there gives every element its type, converting literals, so `let xs :: arr[3, i8] <- [1, 2, 3];` makes three `i8`s and `let ys :: arr[2, f64] <- [1, 2.5];` two floats. A tuple expected there gives each element its own: `let t :: [i8, f32] <- [1, 2];`. With nothing expected, nothing converts: each element has its own type, so `[1, 2.5]` is `[i64, f64]`, `[1, x]` with an `i8` `x` is `[i64, i8]`, and `[1, 2]` is `arr[2, i64]`. An empty pack takes its type from where it goes: `([] :: arr[0, i64])`.
- **Element access** is `t[i]`. For a tuple the index must be known when the program compiles, a literal or a constant, so the element type is known: `cherimoya requires a tuple's index to be known when the program compiles, please write a number, like 't[0]', since its elements have different types` (S103). An index past the end is S075, as for a fixed array.
- **Tuple types** are written `[i64, f64]`, and `[]` is the same type as `()`.
- **Equality:** tuples compare with `=`, `!=`, `==`, and `!==`, element by element. Nothing orders them until `Ord` arrives with protocols.
- **Ownership:** a tuple owns what its elements own, so one holding an `arr[T]` moves, and is freed element by element.
- **A named pack** `[x <- 1.0, y <- 2.0]` is an anonymous record, typed structurally, with type `[x :: f64, y :: f64]`. `::` only ever introduces a type, so record values always use `<-`. Fields are accessed with `.x` and by position with `[0]`, and a field a value doesn't have lists the ones it does (S113). A field is a place like a tuple's element, so `p.x <- 1.0` writes it when `p` is `mut`. Inside a pack, `name <- value` is always a named element, even when the value is a pack which is a construction when `name` is a type. A pack's elements are all named or all unnamed (S114), and a name can't be given twice (S111).
- **Field order counts:** `[x :: f64, y :: f64]` and `[y :: f64, x :: f64]` are different types. Where a record is expected, a named pack can name its fields in any order, and they go where the record has them.
- **Records and tuples convert both ways** where a type asks for it, when they have the same types in the same order: a `[x :: f64, y :: f64]` is a `[f64, f64]`, which is an `arr[2, f64]`, and back. A record is laid out exactly like the tuple of its types, so converting costs nothing. Two records convert only when their names match too.
- **Record fields** can have defaults, the way inputs do, in a type definition's own record, `type Point <- [x :: f64, y :: f64 <- 0.0];`, which a named pack or a construction leaving the field out takes. A record written anywhere else is only its shape, so it can't have them: `cherimoya requires a field's default to be in a type definition, please define the record with 'type Name <- [...];', since a record written anywhere else is only its shape` (S110). A default can't read a local of the function the type is defined in (S112).
- **A pack containing views** (such as `[peek A, peek B]`) is peek-like (4.7).
- **Void** is written `()` in signatures. `()` and `(a, b)` in an expression are errors in the uses form that points at packs, with a fix that turns the parentheses into brackets.

### 2.11 Dictionaries

A dictionary literal is a pack of pairs, converted through the expected type:

```
let ages :: Map[string, i64] <- [["ada", 36], ["alan", 41]];
```

`->` is never a key/value separator. Writing one inside a pack gets a uses-form diagnostic pointing at the pair form, or, after a name, at `<-`, since `[x -> 1]` is how a record pattern is written (S122).

### 2.12 Closures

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

### 2.13 Extra operators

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

## 3. Statements and scopes

### 3.1 General

- Statements end with `;`.
- Scopes (blocks, `match`, `repeat`, `chunk`) are expressions. At the start of a statement, a scope is a statement of its own and takes no `;`. If `-|` follows it, the statement yields the scope's value: `match (n) { ... } -|`.
- Yield statements end at their target and take no `;`.
- A program, and every body, is a list of statements. Declarations are statements too, so functions can be defined inside bodies and `let LIMIT <- 4096;` and `wit {Vec2 :: Ord};` work at the top of a file.

### 3.2 Bindings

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

### 3.3 Assignment and expression statements

A statement starts with an expression, which `<-` ends, and what follows it decides what the statement is:

- `<-` or a compound token: an assignment, and the expression must be a place.
- `-|`: a yield of that value.
- otherwise: an expression statement, ending with `;`.

**Places:** names, fields (`a.b`), indexes (`a[i]`), dereferences (`p[]`), and `_` (discard).

**Rules:**

- The right side is a full expression, and a construction on it needs no parentheses: `p <- Point <- [1, 2];`.
- No chained assignment.
- **Mutability:** only a `mut` binding can be assigned, and only `mut` elements written. The error says how to declare it, with a fix: `cherimoya requires 'x' to be mutable to assign to it, please declare it with 'let x :: mut <- ...;'`.
- **Compound assignment:** `place +<- expr;` and the rest of the generated set, with the place evaluated once: `counts[hash(k) % n] +<- 1;`. `&&<-` and `||<-` short-circuit: the place is read first, and the right side only runs when the place doesn't already decide the answer.
- **Overwriting an owning place** frees the old value first (4.10).
- **Discards.** A value can't be dropped. An expression statement whose type isn't `void` or `never` has to be discarded explicitly, with a fix: `cherimoya requires a value to be used or discarded, please write '_ <- add(1, 2);'`. `_ <-` refuses a value that could be an error, a `Maybe[T, E]`, whose `None` holds why there's no value, which must be handled with a match instead, so every error is non-ignorable: `cherimoya requires a 'Maybe[i64, Why]' to be matched instead of discarded, please match its 'None[e]', since it holds why there's no value` (S128), with a fix that writes the match. The same goes for `let _ <-` and for leaving one as a statement. A `Maybe[T]` holds no reason, so it can be discarded. Passing an error on to the caller is a match for now, and a shorthand for it comes with effects.

### 3.4 Yields (`-|`)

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
- **No implicit exits.** There is no propagation operator. A function's body is the function's own scope, so a bare `-|` at its top level gives its result, but a bare `-|` in a nested scope yields only to that scope. An early exit is written `-| funname`, which makes `-| name` a reliable grep for a function's early exits.
- **Yields have the `never` type,** and so does anything that doesn't come back: a scope nothing leaves normally, and an operator or call with a `never` operand. `never` fits anywhere, so arms that yield elsewhere still typecheck.
- **For the CFG,** every yield is an edge to a statically known target.

**How scopes get their types.** A function's type is declared, so each yield to it is checked there. Every other scope's type comes from what reaches it: the first yield sets it, every later one must agree (with a note at the first), and when the scope closes:

| Yields to it | Can fall off the end | Type |
|---|---|---|
| none | no | `never` |
| none | yes | `void` |
| some | no | their type |
| some | yes | an error unless their type is `void` |

The last row is the every-path rule: `cherimoya requires every path through this block to yield 'i64', please end it with a yield`. A non-void function that can fall off its end is the same error.

**Unreachable statements** after one that never continues get a warning on the first of the run, with a fix that removes them (keeping functions, which are hoisted).

### 3.5 Conditionals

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

### 3.6 `match`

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

### 3.7 Every-arm match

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

### 3.8 `repeat`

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

### 3.9 `chunk`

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

### 3.10 Verification statements

- **`wit {p};`** is a verification obligation. When it's unproven, the tier decides: a compile error in strict, a run-time check in default, trusted in unsafe.
- **`assert (p);`** is always enforced. It's elided when proven, and otherwise stays a run-time trap in every tier, never a compile error:

  ```
  trap at line 3: assert (n % 2 = 0);
  ```
- **`wit {T :: P};`** is a compile-time assertion that `T` follows protocol `P`.

Rule of thumb: `assert` when the check must happen, `wit` when the proof must happen. Refinements, `wit`, and assertions are always type-checked: their names resolve and they're `bool`s.

### 3.11 Place intrinsics

These are keywords written like calls, but they take **places, not values**, so their arguments are never moved:

- **`swap(a, b);`** exchanges the values in two places.
- **`replace(slot, new)`** stores `new` in `slot` and gives back the old value.
- **`take(slot)`** moves the value out of `slot` and gives it back. On an array element, the slot becomes unwritten (4.8), which is how a value moves out of an element. On any other place, the place becomes moved-from: it must be assigned again before it's used, and drop glue skips it.

### 3.12 Safety tiers

- `@tier(strict) { ... }` sets the tier for a region.
- `@tier(strict);` at the top of a file sets it for the whole module.
- The tiers are `strict`, `default`, `debug`, and `unsafe`, and section 10 says what each one does with an unproven obligation.

---

## 4. Memory model

### 4.1 Modes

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

### 4.2 Qualifier positions

For arrays and handles, the position of `mut` decides what it applies to:

| Written | Means |
|---|---|
| `mut arr[T]`, `mut arr[N, T]`, `mut ptr[T]` | the binding can be rebound or replaced |
| `arr[mut T]`, `arr[N, mut T]` | the elements can be written |
| `ptr[mut T]` | the pointee can be written |
| `mut T` on a value type | a mutable binding |

Both positions can apply at once. Nested arrays take one per level, so `arr[2, mut arr[3, i64]]` can replace its rows but not their elements. A bare `mut` on a type left to inference, `let m :: mut <- [[1, 2], [3, 4]];`, allows everything at every level. The type is the same wherever `mut` sits, since `mut` says what a binding can do, not what the value is. A binding left to inference can write what the call that made its handle says, so `let b <- arr[n, mut i64](0);` can write `b[0]`.

**Fields** carry no `mut` of their own. Their mutability comes from the container: through a `peek mut S`, every field is writable.

### 4.3 Arrays and handles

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
| `arr[n, mut T]()` | `n` elements of `T`'s default (`Default`): `0`, `0.0`, `false`, `'\0'`, and an empty array for an array element |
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

### 4.4 Placement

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

### 4.5 Ownership and moves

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

### 4.6 Inputs and outputs

**An input borrows.** `total(xs)` lends `xs` for the call, so the caller still owns and frees it, and the callee works on it in place: it can read it, write its elements when they're `mut`, and pass it on to another call. It can't keep it, so moving, rebinding, or yielding it is an error: `cherimoya requires 'xs' to be owned to move it, please declare it 'scoped' to take it over`. A borrowed input follows the peek rules (4.7).

**An `unscoped` input takes ownership.** `(xs :: unscoped arr[mut i64])` owns what it's given, so a call moves the caller's argument in, without saying so, the way a binding moves, and the caller can't use it until it's assigned again. The callee must discharge it (4.1), and binding it is one way, so `let given <- xs;` makes the callee's own binding the owner, which frees it at the end of its scope. One moved in only some arms of a match is an error on the others, since freeing it there would be letting it go. That is how a function hands an array back changed: `xs <- grow(xs);`.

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

### 4.7 Peek rules

- **A view is transparent.** It reads and writes as the place it views, `peek T` for a place of any type, and holds that place's address, so `let v :: peek mut <- x; v <- 5;` writes `x`. It never owns or frees what it views, can't be rebound, and is made from a place, or from a call that yields a view of places. What it can write has to be writable where it comes from.
- **Paths.** A view remembers exactly what it views: the binding at its base and every index and pointer after it, `grid[2][0]` or `p[]`. Two paths overlap when one runs into the other, an index known when the program compiles tells elements apart, and one known only at run time might be any element, until Z3 can prove two indices differ.
- **Only memory going away matters.** Any number of views can read and write the same place, so aliasing writes are allowed. While a view is live, from where it's made to its last use, nothing it points into can be freed or moved: its root can't be moved, nothing its path runs through can be replaced, and nothing past where it points can be written over where what's written owns memory, including by an input that could do any of those. A view of a place itself survives that place being replaced, since it points at the place, which holds the new value. Each conflict is an error where it happens: `cherimoya requires 'grid' to stay where it is while 'e' views it, please use 'e' for the last time before this`.
- **Return elision:** a function may yield a view, alone or inside a type such as `Maybe[peek T]` or `[peek A, peek B]`, when every view in it is of one of its inputs that are views. There are no lifetime annotations. At the call site, the result views every argument passed to an input that's a view, and a view of a value that isn't a place, which is gone once its statement ends, is an error.
- **Inputs.** An input of an owning type is a view without saying so, and `peek` makes any input one, so `(n :: peek mut i64)` writes its caller's `i64`.
- **Peek-like types:** a type with a peek field is itself peek-like, and so are packs containing views or addresses and closures with implicit captures. Values of peek-like types follow the same rules, so a record holding a view lives in bindings and inputs, is yielded only when its views are of the function's inputs, and is never put on the heap or inside a type that isn't peek-like.
- **Views are second-class.** Nothing but a peek-like type holds a view, so a view never needs a name for how long it lives, and cherimoya never has lifetime annotations. Data that points at other data, like a graph, holds indices into what owns it.
- **Only in functions.** A top-level binding lives as long as the program, while any function can free what it would view, so a view or an address is only made in a function: `cherimoya requires 'v' to be in a function to be a view, please view it where it's used, since a top-level binding lives as long as the program`.

### 4.8 Uninitialized storage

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

### 4.9 Allocators

- **`Allocator[A]`** is a lang protocol: `alloc[E]` gives `Maybe[unscoped arr[A, mut E]]` (uninitialized), and `release` takes memory back.
- **`Global`** is zero-sized and the program-wide default. Its methods are compiler-provided, and use the system's allocator, or whatever a kernel registers with `@globalAllocator`. Running out of memory traps.
- **The allocator is part of the handle type,** so drop glue always releases memory to the right allocator.
- **Generic defaults** use `<-`: `A :: Allocator <- Global`.

### 4.10 Drops and copies

- **Order:** at the end of a scope, at its `}` or wherever a yield leaves it early, owned values are dropped, last-declared first. A custom `Drop` runs first, then the field drop glue, which recurses, so an array that owns its elements frees them first.
- **Moved-from and unwritten** places are skipped.
- **Overwriting an owning place,** including writing an element or a pointee that owns something, frees the old value first.
- **Top-level bindings** are freed when the program ends, after `start` returns (and after each test), so a run under valgrind ends with nothing leaked.
- **A trap frees nothing,** since the process is ending.
- **Copies:** trivial types copy implicitly, and owning types move. A deep copy uses the `Clone` protocol. The compiler deep-copies its own handles (arrays and pointers all the way down) where it needs to, as in `arr[n, mut T](fill)`.
- **`Raw[T]`** is trivial: it copies and is never dropped.
- There is no `defer`.

---

## 5. Types

### 5.1 Definitions

Every type definition has the form `type Name[generics] <- RHS;`:

| Form | Example | Meaning |
|---|---|---|
| newtype | `type NodeId <- i64u;` | a distinct type, explicit conversion both ways, inheriting the underlying type's operators and protocol implementations, which it can override or delete. `NodeId + NodeId` is a `NodeId`, and a `NodeId` never mixes with an `i64u` |
| refinement | `type Percent <- i64 {p : 0 <= p <= 100};` | a subtype that substitutes into its base. Values flow in when the predicate is proven, or are checked per tier. Inherits protocol implementations, and its operators give its base's type, so `Percent + i64` is an `i64` |
| product | `type Point <- [x :: f64, y :: f64];` | a newtype over a record, which inherits like one, and only ever matches itself, optionally with an invariant `[...] {p : ...};` |
| sum | `type Shape <- Circle[r :: f64] \| Rect[w :: f64, h :: f64] \| Dot;` | tagged, two or more variants, each holding a payload of types, `Circle[f64]`, or of named values, `Circle[r :: f64]`, or nothing |
| enum | `type Dir <- N \| E \| S \| W;` | a payload-free sum, ordered and ranged over by its variants |
| protocol | `type Ord[T] <- [let (a :: peek T, b :: peek T) -> cmp -> (r :: i64)];` | a pack of signatures, separated by commas, recognized by the leading `let` |
| generic | `type Maybe[T] <- Some[T] \| None;` | |

A single alternative is never a sum, so `type Wrapper <- Foo[i64];` is a newtype of `Foo[i64]`. Type aliases and unsafe unions don't exist.

- **Variants** are named in their sum's scope, so two sums can share a variant's name (2.4), and have to be distinct within one. A payload's values are all named or all unnamed (S114), with distinct names (S111).
- **`Maybe[T]` and `Maybe[T, E]`** are built in, `Some[T] | None` and `Some[T] | None[E]`, and `Maybe` takes one or two types: `cherimoya expected 1 or 2 types in 'Maybe[T]' or 'Maybe[T, E]', got 3 instead` (S123). `Some[T]` is its own type, a `T` known to be there (2.4), which tells `Maybe[Maybe[T]]`'s layers apart. Another language's `Option[T]`, `Optional[T]`, `Nullable[T]`, OCaml's `option` and `result`, `Result[T, E]`, and `null` are `Maybe[T]`, `Maybe[T, E]`, and `None` (S129), with a fix, and a bare `Option` or `Result` names the types it takes, `Maybe[T]` or `Maybe[T, E]`. User generic sums wait for generics (N040).
- **Layout:** a sum is its tag, which variant it holds, as narrow as numbers them all, then room for its largest payload, aligned for its most aligned one. An enum is its tag alone, and a `Maybe[ptr[T]]` is the pointer, with `None` as null.
- **Holding itself** works the same way for a sum, through a handle: `type Expr <- Num[i64] | Add[ptr[Expr], ptr[Expr]];`. Freeing and copying a sum go through the variant it holds.

- **Where:** a type definition can go anywhere a function can, and is visible in its whole scope, like a function, so definitions can name each other in any order. Types and values are named apart, so a type and a value can share a name. A name no definition gives is `cherimoya requires a type to be defined to use it, please define 'Id' with 'type Id <- ...;'` (S116).
- **Holding itself:** a type can hold itself only through a handle, `type Tree <- [value :: i64, children :: arr[Tree]];`, since holding itself directly would never end (S109).
- **Literals and packs** written where a newtype or a product is expected take that type, so `let n :: NodeId <- 3;` and `let p :: Point <- [x <- 1.0, y <- 2.0];` need no conversion.
- **Predicates run where values become the type:** a refinement's and an invariant's predicate is checked wherever a value flows in, is converted, or is constructed, and again after every write into a value that has one, whether it's an assignment to a field, `p.x <- -1.0`, or a write through a view of part of it, in the function that has the view or in any function it's passed to, so the trap points at the line of the write: `trap at line 4: 'p' isn't a Pos, since it doesn't hold 'p.x >= 0.0'`. Since it runs wherever the type is made, a predicate can't read a local of the function the type is defined in (S112).

### 5.2 Refinements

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

### 5.3 Protocols

A protocol is a set of operations that any number of types can each provide.

- **Implementer parameter:** a protocol's first type parameter is the implementer. A bound fills it in implicitly: `T :: Ord` means `Ord[T]`, and `L :: Iterable[peek i64]` means `Iterable[L, peek i64]`.
- **Satisfaction is structural:** `T` follows `P` if functions matching every signature in `P` are visible. There's no declaration and no `impl` block.
- **Methods:** each signature whose first input is the implementer is a method of every type that follows the protocol, called as `x.m()` or `m(x)` (2.2).
- **Small protocols:** each protocol is one capability. A call on a known type dispatches statically, so many small protocols cost nothing.
- **Assertion:** `wit {T :: P};` asserts satisfaction at the definition site.
- **Ambiguity:** more than one visible candidate implementation is an error, resolved by module, protocol, or ascription (2.2).
- **Retrofitting** a protocol onto a type you didn't write is just defining the functions. Witness identity keeps this coherent.
- **Dispatch** is static when the type is known, and goes through a vtable for protocol values.

**Witnesses are part of type identity.** Satisfaction depends on what's visible, so two modules can see different implementations of the same protocol for the same type. The type system keeps them apart:

- **Which bounds count:** only bounds declared on a type itself. `type Map[K :: Ord, V]` records a witness for `Ord[K]`, and `type List[T]` records none. Function-level bounds never split types.
- **Resolution:** the witness is resolved where the type is instantiated, against the implementations visible there.
- **Identity:** the instantiation key is the head, the arguments, and the witness for each type-level bound. `Map[Key, i64]` built with module A's `cmp` and with module B's `cmp` are different types with different mangled names.
- **Witnesses flow from arguments into bounds.** A generic function receiving a `Map[K, V]` satisfies its own `K :: Ord` with the witness that argument carries. A bound is resolved fresh only when no argument carries a witness for it, and two arguments carrying different witnesses for the same bound are an error.
- **Diagnostics** show witnesses only when they are the difference, with notes at both implementations and both instantiation sites:

  ```
  cherimoya expected Map[Key, i64] with Ord[Key] from module desc, got Map[Key, i64] with Ord[Key] from module asc instead
  ```

**Operator overloading:** the operator goes in the name slot of a definition, and arity tells unary from binary:

```
let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }
let (a :: Vec2) -> - -> (r :: Vec2) { [-a.x, -a.y] -| }
```

- **Overloadable:** the built-ins `+ - * / % & | ^ << >> ~ ! ==`, and every extra operator.
- **Comparisons** are derived from `Ord.cmp`, which keeps chained comparisons consistent. Number comparisons are built in.
- **The logical operators** can't be overloaded, since an overload is a call that evaluates both sides.

**Lang protocols** (in the prelude):

| Protocol | Used by |
|---|---|
| `Ord[T]` (`cmp`) | `<` `<=` `>` `>=` |
| `Eq[T]` (`-> == ->`) | deep equality override, required for recursive types |
| `Add`, `Sub`, `Mul`, `Div`, `Rem`, `BitAnd`, `BitOr`, `BitXor`, `Shl`, `Shr`, `Neg`, `BitNot`, `Not` | operators, each defined as `-> op ->` |
| `Sized[T]` (`len`) | `xs.len()`, lengths in refinements, slices |
| `Default[T]` (`default`) | filled constructors, generic defaults |
| `Clone[T]` (`clone`) | deep copies |
| `Drop[T]` (`drop`) | custom cleanup at the end of a scope |
| `Iterable[T, E]` (`at(s, i) -> Maybe[E]`, `E` may be a view type) | `repeat (x) <- xs`, membership clauses |
| `Allocator[A]` (`alloc`, `release`) | `unscoped` allocation, handles, `chunk` |
| `Fn[F, [Args], R]` | closures and functions as values |

Every built-in method a type has comes from a protocol it follows: arrays have `len` because they follow `Sized`.

### 5.4 Generics

```
let [T] (a :: unscoped T) -> id -> (r :: T) { a -| }
let [T, N :: i64u] (xs :: arr[N, T]) -> count -> (n :: i64u) { N -| }
type Pair[A, B] <- [first :: A, second :: B];
type List[T] <- Cons[T, ptr[List[T]]] | Nil;
type Vec[N :: i64u] <- arr[N, f64];
```

- **Parameters** go in brackets after `let` or a type's name. A bare name is a type parameter, and `N :: i64u` is a comptime integer, an integer of that type known when the program compiles. Any integer type works, but only an unsigned one can size an array (S134).
- **Checked where it's written.** A generic's body is checked once, with each type parameter standing for a type it knows nothing about, so a mistake is reported in the generic, not in some call of it. A type parameter behaves like an owning type: it moves rather than copies, an input of it borrows, `(a :: unscoped T)` takes it over, and `(a :: scoped T)` takes it over and frees what it doesn't move on (4.6).
- **A comptime integer reads as a value** in the body, `N`, which is a constant in each copy. `arr[N, T]` is a fixed array sized by it, as an input, an output, or made with `arr[N, T](fill)`. A length that only uses `N`, like `N + 1`, makes an `arr[T]` on the heap, in the generic and its copies alike. An index into an `arr[N, T]` is checked when the program runs.
- **Arguments are worked out** from what a generic is given, then from the type its value is expected to be: `id(5)`, `count([1, 2, 3])`, `let n :: List[bool] <- Nil;`, `Pair <- [first <- 4, second <- true]`. They can also be written, `id[i64](5)`, `count[bool, 2](bs)`, and a generic type is always written with them where it's a type, `List[i64]`, `Vec[3]`. One nothing decides is S130, with how to write it.
- **Comptime integers written in brackets** are values the program knows when it compiles, `filled[i64, 4](0)`, `shifted[-3]()`, or an immutable binding of one (S135), checked as the parameter's type.
- **A generic type** can hold itself through a handle with its own parameters, `List[T]` inside `List[T]`, but not with other ones, `Nest[arr[T]]`, which would need copies without end (N040). A refinement over a type parameter waits for bounds (N040).
- **Copies:** every combination of arguments a program uses gets its own copy, `id[i64]`, `count[bool, 2]`, `List[i64]`, which is what gdb shows.
- **Brackets, not angles:** another language's angle brackets, `Option<i64>`, are `cherimoya uses '[...]' for a type's arguments instead of '<...>' as follows: Option[i64]` (P066), with a fix for each pair.
- **Later:** bounds, `[T :: Ord]`, with `&` for several, arrive with protocols in 6.4, and defaults, `[A :: Allocator <- Global]`, with them (N043). A type as a value, `(T :: type)`, waits for the comptime evaluator in 6.5.

#### The Prelude

`src/prelude/prelude.moya` holds what every program can use without importing it, written in cherimoya. Today that's `Maybe`:

```
type Maybe[T, E <- void] <- Some[T] | None[E];
```

The compiler gives `Maybe` what no other sum has: a `T` flows into a `Maybe[T]` as its `Some`, a match narrows a `Maybe` to `Some[T]`, a `Maybe[ptr[T]]` is the pointer with `None` as null, and `Maybe[T]` is `Maybe[T, void]`, whose `None` holds nothing. The editor shows `Maybe`, `Some`, and `None` as the prelude declares them, with what it says about them, and opens the prelude on going to their definition.

### 5.5 Integers

An integer type is three facts, spelled in its name: width (8 to 128), signed or unsigned (`u`), and trapping or wrapping (`w`). An integer literal nothing decides is an `i64`. `Int`, `Signed`, and `Unsigned` will be the protocols any integer, signed one, or unsigned one satisfies, so `(n :: Int)` takes every width, compiled once for each it's called with (5.3).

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

### 5.6 Floats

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

**`nan`** is the float that isn't a number. It takes the expected float type, which has to be NaN-carrying, and is `f64n` otherwise: `cherimoya requires 'nan' to be a NaN-carrying float, please use 'f64n' instead of 'f64', since 'f64' never holds NaN`. As a pattern, it matches every NaN.

**Literals** take the expected float type, and are `f64` otherwise. A value past the type's largest finite value is an error: `cherimoya requires 65536.0 to fit in 'f16', please use a wider type`. An integer literal stands for a float when the float holds it exactly: `cherimoya requires 2049 to be exact in 'f16', please write it as a float literal or use a wider type`. When the two sides of an operator are literals of different kinds, the float side decides, so `1 + 2.5` is an `f64`. Constants are built in their type's own encoding, rounding to nearest even.

**Conversions:**

| From → to | Rule |
|---|---|
| integer → float | round to nearest even, past the range to infinity. Never fails |
| float → integer | truncate toward zero. A trapping target traps on NaN or out of range, and a wrapping target saturates, with NaN becoming 0, so `i8w(1000.0)` is 127 |
| float → float | round to nearest even. NaN-carrying into NaN-free traps on NaN: `'f64(x / x)' is a NaN, which f64 can't hold`. NaN-free into NaN-carrying is free |

**FP8** values are stored as bytes, widened to `f32` for arithmetic and comparison, and narrowed back with round-to-nearest-even, which rounds exactly as FP8 arithmetic would. Narrowing takes a double, so a conversion from `f64` rounds once. Shallow equality compares the bytes, and negation flips the top bit.

### 5.7 Characters

| Type | Holds | Size |
|---|---|---|
| `ascii` | one ASCII character, 0 to 7F | 1 byte |
| `rune` | one Unicode scalar value: 0 to 10FFFF, minus the surrogates D800 to DFFF | 4 bytes |

An `ascii` is always a whole character: a byte above 7F is part of a longer UTF-8 sequence, so it's never an `ascii`. An `ascii` and a `rune` never mix without a conversion.

- **Literals** adapt: a rune where a rune is expected, an `ascii` where an `ascii` is expected, and with no context an `ascii` unless the value isn't ASCII, then a rune. So `'a'` is an `ascii` and `'é'` a rune. A non-ASCII literal where an `ascii` is expected is `cherimoya requires 'é' to fit in 'ascii', which is ASCII, please use a 'rune'`. A literal holds exactly one character, so `''` and `'ab'` are errors.
- **Comparisons:** `= != < <= > >=`, by code point, and `==` and `!==` agree with `=` and `!=`.
- **No arithmetic.** Stepping is a conversion: `ascii(i64('a') + 1)`.
- **Conversions:** to and from any integer, and between `ascii` and `rune`, never to or from a float or a bool. A character converts as the unsigned integer holding its code point (`i8u` for an `ascii`, `i32u` for a rune), and a conversion into a character always checks, even from a wrapping integer: an `ascii` traps above 7F, and a rune traps above 10FFFF or on a surrogate: `trap at line 4: 'ascii(n)' doesn't fit in ascii`.

### 5.8 Strings

A string is an array of characters, of one of three kinds: `arr[ascii]`, ASCII, a byte each, `arr[i8u]`, UTF-8 bytes, which files, terminals, and C use, and `arr[rune]`, a whole character each. A literal is the kind its context wants, and otherwise chars when it's all ASCII and UTF-8 bytes when it isn't, and like any constant fixed array, an immutable one lives in read-only data. A string of chars widens into a string of bytes wherever bytes are wanted, without being written, since it already is one, except into something that could write bytes that aren't ASCII. Every other change of kind makes a new array, so it's written: `arr[rune](s)` decodes, trapping on bytes that aren't valid UTF-8, `arr[i8u](s)` encodes, and `arr[ascii](s)` traps on a character past ASCII. String literals hold the same escapes as character literals and are checked the same way, so `\xHH` is at most `7F` and every literal is valid UTF-8. A string matches a literal pattern of the same bytes, whatever its length (3.6). The stdlib provides `string` (text with string functions) and `cstring` (null-terminated, for C interop).

> Open: how `string` and `cstring` are defined.

> Open: how strings concatenate. `+` on arrays is elementwise in stdcheri (8), which would make `"Fizz" + "Buzz"` elementwise addition rather than concatenation, and the concatenation operator's spelling is chosen with array math.

### 5.9 `fool` and `tool`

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

### 5.10 Units

Units are distinct subtypes of number types: `ms` of `f64`, `radian` of `f64`. Values of different units don't mix by accident, and stdcheri carries the ISO and SI conversions, so the compiler converts between units, and to SI, automatically.

> Open: how a unit is declared (a refinement, a newtype, or a new form) and how its conversions are stated in stdcheri.

---

## 6. Functions

### 6.1 Signatures

```
let [generics] (inputs) -> name -> (outputs) wit {obligations} { body }
```

- **Inputs** are `(name :: Type {refinement} <- default, ...)`, or `()` for none. Every input has a type.
- **Outputs** are named, `(name :: Type {refinement}, ...)`, or `()` for void. The names exist for contracts and documentation, and values are produced by yields. One output gives the function that output's type. A function's type is written `(i64, i64) : bool`.
- **Multiple outputs** are yielded as a pack, `[q, r] -|`, so the function yields a tuple of their types, `[i64, i64]` (which is `arr[2, i64]`), which a call's caller takes apart: `let [q, r] <- divmod(17, 5);`. A `peek` output among several isn't supported yet (N007).
- **Qualifiers on output types** decide placement for what flows into them: `(e :: Maybe[unscoped ptr[Expr]])`.
- **The name slot** holds an identifier or any overloadable operator (5.3).
- **The optional `wit { }`** holds function-level obligations, and later termination measures.
- **The body** is the function's own scope. Its final yield is the result, and early exits are `-| name`.
- **Protocol members** have neither a body nor `;`, and **externs** have `;` instead of a body.

**Defaults.** An input's default comes after its type, `(lo :: i64 <- 0)`, and an input with one can be left out of a call wherever it is in the signature. Leaving out one that isn't last means naming the ones after it: with `(lo :: i64 <- 0, x :: i64)`, `f(x <- 5)` uses `lo`'s default. A default runs when the call leaves its input out, sees the inputs before it (`(a :: i64, b :: i64 <- a * 2)`), and sees nothing a yield could target. It compiles to a function of its own, so a default that calls its own function is ordinary recursion. A default on an output is `cherimoya requires defaults to be on a function's inputs, please remove '<- 1'`.

### 6.2 Inputs and the body

- Inputs are declared in the function's own scope, each refinement checked right after its input. Outputs get an inner scope that only output refinements and `wit` obligations see.
- Ownership of inputs and outputs is in 4.6.
- A `mut` input can be assigned in the body: `n :: mut i64`.

### 6.3 Order and nesting

A list of statements is checked in passes:

1. Each scope folds its constant `let`s, so an array size anywhere in the scope can use one, even one declared after it.
2. Every function's signature is declared, so functions can call each other in any order, including mutual recursion.
3. Every other statement is checked in order, so a `let` is only visible after it.
4. Every function's body is checked, so a body sees every name declared around it.

Functions defined inside bodies follow the same passes within their block and can't capture (2.12). Globals and functions are visible everywhere.

### 6.4 Programs and the top level

A `.moya` file is checked as a module, or as a program when it's built. A program defines its entry at the top of the file:

```
let () -> start -> (code :: i64) { 0 -| }
```

Its result is the exit code. It's called `start` so it never shares a name with the C `main` the runtime defines. A program without one is `cherimoya requires a program to have a 'start' function, please add 'let () -> start -> (code :: i64) { 0 -| }'`, with a fix. A `start` nested in a body or block doesn't count.

Bindings at the top of a file are globals. Everything at the top that isn't a function runs once, in order, before `start`, and top-level handles are freed after it. An immutable top-level binding whose initializer folds to a constant needs no code at run time.

### 6.5 Externs

```
@extern("c") let (fd :: i32, buf :: arr[i8u], n :: i64u) -> write -> (r :: i64);
```

---

## 7. Comptime

Cherimoya has no macros. Compile-time evaluation, in the manner of Zig, does what macros are for:

- **Types are values** known while compiling, so generics are ordinary functions the compiler runs (5.4).
- **Embedded languages** are checked by functions that take a string and parse it while compiling. `regex("a+b")` checks its pattern and reports a mistake on the right line, with no new syntax and none of text replacement's pitfalls.
- **Generated code:** stdcheri generates JSON stringify and parse for a type at comptime.
- **Comptime `let`s** (3.2): an immutable binding whose initializer can be evaluated while compiling is comptime-eligible. Constant folding over integer literals through `+ - * / %` gives array sizes, and the full evaluator extends it to any pure code.

> Open: how a program asks for comptime evaluation explicitly (outside the contexts that demand it), and how the evaluator's limits are reported.

---

## 8. Modules and the standard library

- **One file is one module,** named by its path relative to the source root, with `.` separating directories.
- **The export list** goes at the top of the file, and everything unlisted is private:

  ```
  export [List, listNew, push, Result[dist, prev], <+>];
  ```

  Exporting a type doesn't export its fields. List the fields explicitly, as in `Result[dist, prev]`. An item can be an operator, which exports the overload.
- **Imports:**

  ```
  import [List, push] <- list;
  import [Allocator] <- std.mem;
  import [Raw] <- std.unsafe;
  ```
- **The prelude** (`core`) is imported everywhere. It holds `Maybe` and the lang protocols, `Global`, `max`, `min`, `succ`, `pred`, `zip` (a lazy lockstep sequence over two iterables, yielding `[peek A, peek B]` and stopping at the shorter one), and `enumerate` (a lazy sequence yielding `[i, peek E]`).

**stdcheri** is the standard library:

| Module or area | Holds |
|---|---|
| `std.float` | `isNan`, square roots and the other float functions, and the IEEE comparison intrinsics |
| `std.unsafe` | `Raw[T]`, bit reinterpretation, pointer/address conversions |
| `std.mem` | allocators |
| collections | `List`, `Map` |
| text | `string`, `cstring` |
| array math | below |
| big integers | arbitrary-precision integers |
| units | ISO and SI units and their conversions (5.10) |
| JSON | stringify and parse, generated at comptime |

**Array math** is library code built on overloading, protocols, and generics, not built in:

- `+ - * /` on same-shape arrays are elementwise, with scalars broadcast (`xs * 2`, `2 * xs`), nested arrays recursing, and each element trapping like a scalar.
- An operation shaped `T × T → T` (where `T` can itself be an array: matrix add and multiply, concatenation, cross product) or `coll[T] × coll[T] → T` (like dot product) is an operator. Everything else (transpose, norms, reductions, reshaping) is a named function.
- Also provided: elementwise comparisons giving `arr[N, bool]`, norms (length, distance, normalize), reshaping (reverse, rotate, flatten, fill), and reductions (sum, product, min, max, any, all).

> Open: the spellings of the array-math operators and functions.

---

## 9. Attributes

An attribute is `@name(args)` followed by what it applies to, and attributes stack, since the target is the next statement. Arguments can be named, as in calls.

| Attribute | Applies to | Meaning |
|---|---|---|
| `@tier(strict)` | a file (with `;`) or a block | safety tier (3.12) |
| `@extern("c")` | a function without a body | foreign declaration (11) |
| `@globalAllocator` | an allocator | replaces `Global`'s implementation (4.9) |
| `@test(traps <- "...", timeout <- 5)` | a function in a `.toya` file | a test (12) |

---

## 10. Verification

- **Engine:** Z3 through its C API, which proves the weakest preconditions of refinements, `wit`, `assert`, invariants, and entry values over the CFG. UNSAT means proven. SAT means a counterexample, which maps back to source as the diagnostic, for example "violated when `n = -1`."
- **Integer encoding:** trapping integers become Z3 Ints with range constraints, and wrapping integers become bitvectors. Conversions between the two theories are a known Z3 performance cliff, so kernel code may need a bitvectors-everywhere mode.
- **Float encoding:** Z3's floating-point theory, with `!isNaN` as a standing fact for NaN-free types. E4M3FN reuses IEEE infinity patterns as finite values, so it is modeled as a wider float with a range constraint, or at the bitvector level. E5M2 maps directly.
- **Quantifiers:** folds over `&&` and `||`.
- **Safety tiers** decide what unproven obligations become: compile errors in `strict`, run-time checks in `default`, run-time checks plus bitmap initialization tracking in `debug`, and nothing in `unsafe`. Tiers apply per project, file, or braced region.
- **Contracts optimize.** Bounds, overflow, narrowing, division, NaN, and initialization checks are removed wherever they're proven, so a contract makes code faster as well as safer.
- **Expectation:** strict-tier algorithmic code needs real invariants. The default tier turns those obligations into run-time checks, by design.
- **Fuzzing:** a test with inputs is fuzzed against its contracts, and Z3's counterexamples become test cases (12).

---

## 11. FFI

- **`@extern("c")`** declares a foreign function. The FFI is universal: C is the first target, not the only one.
- **ABI mapping:**
  - Handles lower to their data pointer at C boundaries.
  - `Maybe[ptr[T]]` has the ABI of a nullable C pointer.
  - `Raw[T]` has the ABI of a C pointer.
  - `ptr[void]` is an untyped pointer for foreign code.
  - An `unscoped` handle passed to an extern input declared `unscoped` is discharged.
- **Strings** cross as `cstring` (5.8).

---

## 12. Tests

Tests go in `.toya` files, so they never ship in a program. A `.toya` file holds tests and the helpers they share, and has no `start`, since `cheri test` runs its tests instead: `cherimoya requires a .toya file to have no 'start', since cheri test runs its tests instead, please rename it`. `@test` anywhere else is `cherimoya requires tests to be in a .toya file, please move it to one`. A `.toya` file with no tests gets a warning. Once modules exist, a `.toya` file imports the code it tests.

A test is a function marked `@test`:

```
@test(traps <- "overflowed i64", timeout <- 5)
let () -> overflows -> () {
    _ <- square(4294967296);
}
```

- **`traps`** (optional) is text the trap's message must hold, for a test that passes by trapping.
- **`timeout`** (optional) is a whole number of seconds above 0, after which the test fails.
- Anything else is an error: an unnamed argument, another name, the same name twice, or a value of the wrong kind.
- **A test with no inputs** runs once. **A test with inputs** is fuzzed against its contracts, with Z3 counterexamples as cases.
- **Nested tests** are named the way a debugger names them, `outer.inner`. Tests are reported in the order they're written.

**Running.** `cheri test file.toya` runs one file, `cheri test dir/` every `.toya` file under a directory in path order, and a name after the path picks the tests whose names hold it, or exactly that one with `--exact`, and `--runner` runs each test binary under a command, like valgrind or qemu. Each test runs in its own process, as many at once as there are cores, so a trap, a crash, or a hang only fails itself:

- **passes** by finishing, or, with `traps`, by trapping with that text
- **fails** by trapping or crashing, or, with `traps`, by finishing or trapping for another reason
- **times out** past its `timeout`, and is killed

```
tests/test/outcomes.toya
  ok       addsNegatives
  ok       overflows (trapped as expected)
  FAIL     wrong
           trap at line 17: assert (add(2, 2) = 5);
  TIMEOUT  stuck (after 1s)

2 passed, 2 failed
```

`cheri test` exits with 1 when any test failed or any file didn't build. `cheri build` and `cheri run` refuse a `.toya` file, and `cheri check` checks one as tests.

---

## 13. Diagnostics

Every diagnostic uses one of five forms:

| Form | For | Example |
|---|---|---|
| `cherimoya expected <what> <where>, got <other> instead` | the wrong thing in a place, naming the construct's shape where it helps | `cherimoya expected ')' after the arguments in 'f(a, b)', got ';' instead` |
| `cherimoya uses <x> for <y> instead of <z> as follows: <example>` | habits from other languages (`if`, tuples in parentheses, map arrows, nested functions capturing) | `cherimoya uses closures to capture 'n' instead of nested functions as follows: let f <- [n] (...) -> { ... };` |
| `cherimoya requires <rule>, please <fix>` | broken rules | `cherimoya requires whitespace between the operators '**' and '-', please write '** -'` |
| `cherimoya doesn't support <x> yet[, which <what will bring it>][, please <workaround>]` | features that are planned but not built | `cherimoya doesn't support closures yet` |
| `cherimoya never <does x>, since <why>[, please <fix>]` | warnings, code that runs but does nothing useful | `cherimoya never runs this statement, since every path before it yields` |

**Codes.** Every rule has a stable code, a letter and a number: `L` for the lexer, `P` the parser, `S` sema, `W` a warning, `N` a feature not built yet. Codes are never reused. The terminal shows one in the label, `error[S001] at line 3:`, the language server sends it as the diagnostic's code, and `cheri guide <code>` explains the rule with a program that breaks it and the same program fixed.

**Severity.** A diagnostic is an error if and only if the problem is, or can cause, real harm: a leak, an unhandled error, a segfault, an out-of-bounds access, a value used before it's set, an ownership violation, a dropped value, an incomplete match. It's a warning if and only if it's just bad code that runs correctly: unreachable statements and arms, unused bindings, shadowing, a `.toya` file without tests. Warnings never stop a build.

**Structure.** A diagnostic has a primary span, notes (each a message and span, such as "declared here" or "moved here"), and fixes. A fix is a title and a list of edits, built by the stage that reports the mistake, from the same spans. A diagnostic whose fix would be a guess has none, and one with a real choice has several (the two groupings of a mixed-operator error). Diagnostics render with caret underlines:

```
error at line 1:
let x <- 1 + 2.5;
         ^^^^^^^
cherimoya requires both sides of '+' to have the same type, please convert one of them
note at line 1:
let x <- 1 + 2.5;
         ^
this side is 'i64'
```

**Recovery.** Every stage keeps going after an error, so one run reports every independent mistake, and one mistake is one diagnostic: the error type poisons silently, recovery never consumes `;`, `)`, `]`, or `}`, and a failed binding is still declared.

**Traps** are the run-time half: `trap at line N: <what went wrong in the program's own words>`, then the process aborts.

---

## 14. Toolchain

### 14.1 Commands

| Command | Does |
|---|---|
| `cheri build <file>` | checks, optimizes, compiles, and links an executable |
| `cheri run <file>` | builds into a temporary directory, runs, and exits the way the program did (128 plus the signal when killed) |
| `cheri check <file>` | the front end only. `--fix` applies every preferred fix, re-checking until nothing is left |
| `cheri test <path> [name]` | runs tests (12) |
| `cheri lsp` | the language server |
| `cheri fmt <file>` | canonical formatting to stdout, `-w` in place |
| `cheri help` | every option |

**Build options:** `--emit` (object, assembly, IR, bitcode) with `-c`, `-S`, and `--emit-llvm`; `-O0` to `-O3`, `-Os`, `-Oz` (default `-O3`); `--target`, `--cpu` (`native`), `--features`; `--linker`, `--static`, `-L`, `-l`, `--link-arg`; `-g` and `-gline-tables-only`.

**`cheri fmt`** keeps comments, aligns columns gofmt-style, uses 4-space indentation, and has no configuration. It refuses to format a file with errors, since it can't know which reading of a spacing violation was meant.

**Planned tools:** `cheri doc` (documentation from doc comments), `cheri bench` (benchmarks, including against other languages), a REPL with a JIT (after modules), hot reload, and custard, the package manager.

### 14.2 Debug info

| Flag | A debugger gets |
|---|---|
| `-g` | every function by its source name, the line of every instruction, every binding and input with its type, and every scope |
| `-gline-tables-only` | function names and lines, for breakpoints and backtraces |

Either works at any optimization level. Names are the source's: `clamp`, `outer.inner`, `clamp.lo<-`, and `init` (artificial). Types are described under their cherimoya names, immutable bindings are `const`, and a `fool` is fixed-point scaled by 1/255. DWARF is version 5, and an MSVC target gets CodeView. On ELF, a `-g` binary embeds gdb pretty-printers that decode FP8, bfloat16, and `f128` exactly, print 1-byte integers as numbers, print a `rune` as `955 'λ'`, show arrays by their elements, `arr[i64] of 3 = {1, 2, 3}`, show ranges the way they're written, with their real last element, `range[i64] = [0, 2, ..., 8]`, show a tuple, a struct named like `[i64, f64, bool]`, by its elements, `{7, 2.5, true}`, and show a sum as the variant it holds, `Rect[w = 2, h = 3]`, `Some[5]`, `None[W]`, an enum by its variant, `E`, and a range of one by its variants, `range[Dir] = [E, ..., W]`. Sums, and the bools in tuples, records, and payloads, are shown at every optimization level: before the optimizer runs, a copy of an aggregate between stack slots becomes a memcpy, so splitting a variable keeps the parts that were written, and each part's debug value points at what was put there, so deleting the read it came from doesn't lose it. A variable the optimizer deletes outright, like the outputs of an inlined call nothing reads, still shows as optimized out.

### 14.3 Editors

The language server gives diagnostics with notes and quick fixes, semantic highlighting (immutable names marked readonly), hover, definition, references, rename (refusing clashes and changes of meaning), an outline, completion ranked by the expected type, signature help, inlay hints (inferred types, input names, pipe steps, the names of long scopes), documentation from comments, and a Run test lens on every test. A name's documentation is every `##` above its declaration at its level up to a blank line, then the run of `#` comments directly above it, reaching over its attributes, then the comment at the end of its line, rendered as markdown, and hovering an attribute like `@test` says what it does. Clients exist for VS Code, Emacs (eglot and lsp-mode), and Zed, and a tree-sitter grammar reads programs exactly as `cheri` does.

---

## 15. Reference examples

```
type Percent <- i64 {p : 0 <= p <= 100};
type Shape   <- Circle[f64] | Rect[f64, f64];
type Vec2    <- [x :: f64, y :: f64];

let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }
let (a :: Vec2, b :: Vec2) -> <+> -> (r :: Vec2) { a + b -| }

let (n :: i64) -> clamp -> (p :: Percent) {
    match (n) {
        [..., <0]     -> { 0 -| }
        [0, ..., 100] -> { n -| }        # Z3 proves 0 <= n <= 100: no cast needed
        [>100, ...]   -> { 100 -| }
    } -|
}

let (s :: Shape) -> area -> (a :: f64) {
    match (s) {
        Circle[r]  -> { 3.14159 * r * r -| }
        Rect[w, h] -> { w * h -| }
    } -|
}

let (a :: i64 {a >= 0}, b :: i64 {b > 0})
    -> divmod
    -> (q :: i64, r :: i64 {0 <= r < b && a = q * b + r}) {
    [a / b, a % b] -|
}

# counts the pairs of non-negative elements that add up to target, stopping at 1000
let (xs :: arr[i64], target :: i64) -> countPairs -> (c :: i64u) {
    let count :: mut i64u <- 0;
    let n <- xs.len();
    repeat outer (i) <- [0, ..., <n] {
        match { (xs[i] < 0) -> { -| i } }                     # continue outer
        repeat (j) <- [>i, ..., <n] {
            match { (xs[j] < 0) -> { -| j } }                 # continue inner
            match { (xs[i] + xs[j] = target) -> { count +<- 1; } }
            match { (count = 1000) -> { -| outer } }          # break outer
        }
    }
    count -|
}

let (x :: bool, y :: bool) -> describe -> (code :: i64) {
    match ([x, y]) {
        [true,  true ] -> { 3 -| }
        [true,  false] -> { 2 -| }
        [false, _    ] -> { 0 -| }
    } -|
}

# 1 for multiples of 3, plus 2 for multiples of 5
let (n :: i64) -> fizzBuzzCode -> (c :: i64) {
    match (+) {
        (n % 3 = 0) -> { 1 -| }
        (n % 5 = 0) -> { 2 -| }
        _           -> { 0 -| }
    } -|
}

# takes the array over and hands it back with every element doubled
let (xs :: unscoped arr[mut i64]) -> doubled -> (r :: arr[mut i64]) {
    repeat (i) <- [0, ..., <xs.len()] { xs[i] *<- 2; }
    xs -|
}

let (x :: i64) -> inc -> (r :: i64) { x + 1 -| }
let (x :: i64) -> double -> (r :: i64) { x * 2 -| }
let (x :: i64, lo :: i64 <- 0, hi :: i64 <- 100) -> bound -> (r :: i64) {
    match { (x < lo) -> { lo -| bound } (x > hi) -> { hi -| bound } }
    x -|
}

let () -> start -> (code :: i64) {
    let rate    <- 2;
    let xs      <- [1, 2, 3, 4];
    let ys      <- [10, 20, 30];
    let total   <- (+, 0)[x * x : x <- [1, ..., 10] && x % 2 = 0];
    let pairs   <- countPairs(arr[i64]([3, -1, 4, 1, 5]), 5);
    let [q, r]  <- divmod(17, 5);
    let v       <- Vec2 <- [x <- 1.0, y <- 2.0] <+> Vec2 <- [3.0, 4.0];
    let folded  <- ((acc, x) -> { acc + x * rate -| }, 0)[[1, 2, 3]];
    let sums    <- (+, 0)[x + y : [x, y] <- zip(xs, ys)];
    let product <- (+, 0)[1 : x <- xs && y <- ys];
    let mixed   <- (+, 0)[match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)];
    let piped   <- 3 |> inc |> double;
    let back    <- double <| inc <| 2 + 3;
    let capped  <- 250 |> bound(hi <- 200);
    let heap    :: mut <- arr[mut i64](3, 7);
    heap <- doubled(heap);
    assert (total = 220);
    assert (q = 3 && r = 2);
    assert (folded = 12);
    assert (sums = 66);
    assert (product = 12);
    assert (mixed = 14);
    assert (piped = 8 && back = 12);
    assert (capped = 200 && fizzBuzzCode(15) = 3);
    assert (heap[0] = 14 && heap.len() = 3);
    match { (pairs = 1 && v.x = 4.0) -> { 0 -| } _ -> { 1 -| } } -|
}
```
