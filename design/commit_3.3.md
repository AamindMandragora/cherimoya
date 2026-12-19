# Commit 3.3: Values in Strings

## The Feature

- **A string holds values in braces,** `"x is {x}"`. Any expression goes there, strings with values of their own included, and it ends on the line it starts on. A brace that's only a character is `\{`.
- **`output` gives a value's text,** `output(x)`, `x.output()`, or `x |> .output`, as an `arr[i8u]`. `Printable` is the protocol.
- **Every type made of things with a text has one:** `[x <- 1, y <- 2.5]`, `[1, 2, 3]`, `Circle[r <- 1.5]`, `Some[3]`, `None`. A string or a character inside one keeps its quotes and escapes. A newtype shows as what it's made from, and a pointer as what it points at.
- **`s.outputArr()`** shows a string by its characters, `['a', 'b']`.
- **A type can write its own,** which is then used wherever that type is shown:

  ```
  let (p :: Point) -> output -> (s :: arr[i8u]) { "({p.x}, {p.y})" -| }
  ```

- **A float is the fewest digits that read back as the same float,** `0.1`, `1.0`, `1.5e300`. It has a power of ten below 0.00001, and from 16 digits before the point.
- **A range shows the elements it has,** so `[0, ..., <5]` is `[0, ..., 4]`, and an address is `0x7ffe12345678`. A function has no text until functions are values (7.1).

## Why

- **Braces in the string** put each value where it's read, with no list of arguments to keep in step with a format.
- **`output` returns text** instead of printing it, so it works for files, messages, and other strings alike.
- **The digits are written in cherimoya,** in `std.text`, so showing a value needs nothing from C.

## Implementation

- **`src/lexer/lexer.hpp`:** a string with values is a `TextStart`, each value's own tokens, a `TextMiddle` between values, and a `TextEnd`. `values` counts the braces open in each value, so the right `}` goes back to the string.
- **`src/parser/parse/packs.hpp`:** `parseText` makes a `TextExpr`, the pieces and the values between them.
- **`src/sema/check/text.hpp`:** finds what can be shown, and the `output` written for a type, which is kept the way a `cmp` is.
- **`src/codegen/emit/text.hpp`:** each string is made in one growing buffer, with one function per type that's shown by its parts.
- **`src/std/text.moya`:** an integer's digits, a float's by Steele and White's algorithm, and quoting. `Program` adds it to any program with a value in a string, or with `output`.
