# Commit 2.5: Types Named by Size and Encoding, and `tool`

## The Feature

- **Every built-in type says what it is.** The aliases `int` and `float` are gone, and `char` and `boolf` are renamed:

  | Was | Is |
  |---|---|
  | `int` | `i64` |
  | `float` | `f64` |
  | `char` | `ascii` |
  | `boolf` | `fool` |

  A literal nothing decides is still an `i64` or an `f64`, and every message, hover, and gdb session names the type the way it's written, `i64` rather than `int`.
- **Names from other languages** get cherimoya's, with a fix that rewrites them, and the message shows the binding, input, output, or call around the name rewritten:

  ```
  cherimoya uses 'i64' for a 64-bit signed integer instead of 'int' as follows: 'let n :: i64 <- 5;'
  note: 'Int', for any integer, comes with protocols (N039)
  ```

  | Written | cherimoya |
  |---|---|
  | `int`, `long`, `isize`, `int64_t` | `i64` |
  | `short`, `int16_t` | `i16` |
  | `byte`, `u8`, `uint8_t` | `i8u` |
  | `unsigned` | `i32u` |
  | `u16` through `u128`, `uint16_t` through `uint64_t` | `i16u` through `i128u` |
  | `usize`, `size_t` | `i64u` |
  | `float`, `double` | `f64` |
  | `char` | `ascii` |
  | `boolean` | `bool` |
  | `string`, `str` | `arr[i8u]` |
  | `boolf` | `fool` |

  Calling one, `int(x)` or `double(n)`, is a conversion and gets the same fix. A name the program declares itself, like a function called `int`, is its own.
- **Protocols for kinds of values** are named, and say they're coming: `cherimoya doesn't support the 'Int' protocol yet, which will take any integer, please use a type like 'i64'`. The same goes for `Float`, `Char`, which will take `ascii` or `rune`, `String`, which will take `arr[i8u]`, `arr[ascii]`, or `arr[rune]`, `Signed`, and `Unsigned`.
- **`tool`** is `true`, `false`, or `indet`, a truth value that can say a question isn't decided, held in a byte and ordered `false < indet < true`:

  ```
  let known :: tool <- true;
  let open <- known && indet;          # indet
  let shut <- indet && false;          # false
  match (open) {
      true -> { ... }
      false -> { ... }
      indet -> { ... }
  }
  ```

  - `true` and `false` become a `tool` where one is expected, and `indet` is always one, so `false < indet` compares tools.
  - `&&` is the minimum and `||` the maximum, Kleene's rules, and they short-circuit at `false` and `true`. `!` swaps `true` and `false` and keeps `indet`, and `^^` is `indet` when either side is.
  - `tool(b)` converts a `bool`, and `tool(f)` a `fool`, which is `false` at 0, `true` at 1, and `indet` anywhere between. `fool(t)` makes `indet` 128/255. `bool(t)` traps on `indet`: `trap at line 4: 't' is indet, which a bool can't hold`.
  - A condition takes a `bool`, so a `tool` is matched first: `cherimoya requires a loop's condition to be a bool, please match the tool to decide what 'indet' does`. A match covers a `tool` with all three values.
  - gdb prints a `tool` as `true`, `false`, or `indet`.

## Why

- **Capitalized names are protocols, and lowercase names are types.** `Int`, `Float`, `Char`, and `String` will be protocols in 6.2, so a function taking `(n :: Int)` takes every width, compiled once for each, and says it doesn't care how big its integer is, while one taking `i64` says it needs exactly that. An alias `int` beside a protocol `Int` would be two names for different things that differ only by case, so the aliases go, and every concrete type names its size or encoding.
- **`ascii`** says what C's `char` doesn't: it only holds 0 to 7F, never any byte. `Char` will cover both `ascii` and `rune`.
- **`fool`** rhymes with `bool`, which is what it generalizes.
- **Habits get their own error,** since `int`, `u8`, `double`, and `string` are what people from other languages will write first, and an error that names the type they meant, and fixes it, teaches the naming at once.
- **`tool` is built in** rather than a `Maybe[bool]` with Kleene operators, since `indet` says what a `None` would only imply, and a checker that gave up isn't the same as a no. Its order puts `indet` between the two, so `&&` and `||` are the minimum and the maximum the way they are for a `fool`, and `!` is 2 - x, which keeps `indet` where it is. A `fool` can't hold it exactly, since with 255 steps no value is its own negation.
- **A `tool` is never a condition** for the same reason a `fool` isn't: deciding what `indet` does is the program's choice, and a match makes it write it down.

## Implementation

### Lexer

`src/lexer/keywords.hpp` drops `int`, `float`, `char`, and `boolf` as type names, adds `ascii`, `fool`, and `tool`, and adds `indet` as `TokenKind::KwIndet`, after `KwFalse`, so the language server colors it as a keyword. A character literal's message says "character literal".

### Parser

`BoolLiteralExpr` in `src/parser/expr.hpp` gains `isIndet`, which `parsePrimary` sets for `indet`.

### Sema

- **Types.** `src/sema/type.hpp` renames `PrimitiveKind::Char` to `Ascii` and `Boolf` to `Fool`, and adds `Tool` and `isTool`. `src/sema/context.hpp` names `i64` and `f64` as themselves, and its defaults are `semaI64` and `semaF64`, with `semaTool` beside them.
- **Habits.** `typeHabit` maps every other language's name to cherimoya's, what it is, and the protocol that will take its kind. `habitType` reports it, rewriting `habitSpan`, the binding, input, output, or call around it, or the outermost type when there's none or it's long, and gives the type it meant, so nothing after it cascades. `resolveType` sends unknown names there, and `checkCall` sends a call by one, when the program hasn't declared that name. `protocolTakes` names what each protocol will take, for N039.
- **`tool`.** A bool literal takes `tool` where one is expected, and `indet` is always one, so `isLiteral` leaves it out and it decides a comparison's type. `!`, the logical operators, and the comparisons take it, a match on it is covered by all three values, conversions take it to and from `bool` and `fool`, and `expectBool` gives a condition of one its own advice.

### Codegen

A `tool` lowers to a byte, `false` 0, `indet` 1, and `true` 2. `!` is `2 - x`, `shortCircuit` decides at 0 and 2 and takes the minimum or maximum, `foolXor` takes a flip for either type, comparisons are unsigned, and `convertTool` converts, trapping on `indet` into a `bool`.

### Debug Info

`typeOf` in `src/codegen/debug.hpp` describes a `tool` as an unsigned byte named `tool`, which `ToolPrinter` in `src/codegen/printers.py` prints as its value. The printers know strings of `ascii`.

### Language Server

`typeHelp` describes `ascii` and `tool`, and `keywordHelp` describes `indet`, with `true` and `false` mentioning `tool` and `fool`.

### Tree-sitter

`tree-sitter/grammar.js` swaps the type names and adds `indet` to the keywords and to `boolean`.

## Tests

- `tests/unit/sema/test_sema.cpp` checks `tool`'s literals, operators, conversions, matches, and conditions, every kind of habit, their messages and fixes, and N039.
- `tests/features/tool.toya` (9 tests) runs `tool`'s tables, short-circuiting, order, matches, conversions, and its trap, and `tests/debug/tool.moya` prints it in gdb. `tests/features/boolf.toya` is now `fool.toya`.
- Every test, doc, and example is rewritten with the new names. 15016 unit assertions, every feature test under valgrind at -O0 and -O3, 11 debug programs, and the grammar's corpus, 399 tests in all, 0 failures.

## Current Limitations

- **The protocols** `Int`, `Float`, `Char`, `String`, `Signed`, and `Unsigned` wait for 6.2.
- **A `bool` doesn't become a `tool` implicitly** where one is expected until implicit widening arrives in 8.1, so it's written `tool(b)`.
- **Old design docs** keep the names they were written with.
