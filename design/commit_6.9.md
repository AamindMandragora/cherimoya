# Commit 6.9: Reading Values from Text, and String

## The Feature

- **`input` reads a value from a text,** the other way around from `output`. The type expected says what's read, and it's `None` when the text, all of it, isn't one:

  ```
  let n :: Maybe[i64] <- input("42");
  ```

- **`Scannable`** is its protocol. Integers, floats, `bool`, `tool`, characters, and strings follow it, and a type of your own does by having an `input`:

  ```
  let (s :: arr[i8u]) -> input -> (p :: Maybe[Point]) { ... }
  ```

- **Nothing is cut or rounded past the type.** `300` isn't an `i8`, and `1e400` isn't an `f64`. A float is the closest one to what's written.
- **`String`** is any kind of string, so `[S :: String]` takes an `arr[ascii]`, an `arr[i8u]`, or an `arr[rune]`, of a fixed length or not. `s.output()` is its bytes.

## Why

- **A `Maybe`, not a trap,** since text comes from outside the program, where a mistake is ordinary.
- **Two protocols,** since many types can be shown and not read, like a range or an address.

## Implementation

- **`src/sema/check/input.hpp`:** `inputs` holds each type's `input`. A built-in type's is a function in `std.text`, where a number's is a copy made for its width.
- **`src/std/text.moya`:** `readInteger`, `readFloat`, and the rest. A float is read with whole numbers of any size, a bit at a time, then rounded, a tie going to the even one.
- **`tools/cheri/main.cpp`:** `widenCopysigns` works around LLVM 21 losing the sign of an `f16e8m7`'s `-0.0`.
- **A default that owns memory,** going to an input that borrows it, is freed by the call, and one that's another input stays that input's.

## Tests

`tests/features/input.toya`, and `String` in `tests/features/text.toya`. Reading was also compared with C's `strtod` and `strtof` on 248,764 values, which included ties and every `f16` and `f16e8m7`.
