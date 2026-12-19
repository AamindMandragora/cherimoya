# 1. Lexical structure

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
| `\\` `\'` `\"` `\{` `\}` | the character itself |
| `\xHH` | the code point HH, two hex digits |
| `\u{H...}` | the code point H..., 1 to 6 hex digits, any Unicode scalar value |

Anything else after a `\` is an error that lists the escapes. A `\u{...}` naming a surrogate or anything past 10FFFF is an error, and so are bytes that aren't UTF-8: a stray continuation byte, a cut-short sequence, an overlong encoding, and an encoded surrogate. An unclosed literal is reported at its opening quote. In a string, a `{` written as itself starts a value (5.8).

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
