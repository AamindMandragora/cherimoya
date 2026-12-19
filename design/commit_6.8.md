# Commit 6.8: Literals for Any Type

## The Feature

- **`IntExpressible`** is the protocol of every type a whole number can be written for, and **`FloatExpressible`** of every type a number with a point can. Every number follows the first, and every float the second.
- **A type of your own** follows one by having its function, and a literal is then given to it wherever that type is expected:

  ```
  type Money <- [cents :: i64];
  let (n :: i128) -> fromInt -> (m :: Money) { [i64(n) * 100] -| }
  let m :: Money <- 5;
  ```

- **`Floating`** is any float, NaN-carrying or not, as `Integer` is any integer.
- **Generics** can use literals without saying they're over numbers, `let [T :: Addable & IntExpressible] (x :: T) -> next -> (r :: T) { x + 1 -| }`. `next(m)` and `next(2.5)` both work.
- **Characters written together are a string,** past ASCII too, so `['a', 'é']` is an `arr[2, rune]`. Where a `[ascii, rune]` is expected, it's a tuple.

## Why

- **`Float` and `Int` differed only by a list in the compiler.** Everything `Float` asked for, an integer had. Now `Float` asks for `FloatExpressible`, which no integer follows.
- **A literal is its own ability,** separate from arithmetic, so a type can have either one.

The number protocols still take only built-in types, since `i64(x)` and ranges work on those alone, and trapping and wrapping integers have the same functions.

## Implementation

- **`src/sema/check/expressible.hpp`:** `makers` holds each type's `fromInt` and `fromFloat`, and `madeBy` the literals and calls each one makes. `literalTypes` is what a call can pick from for a parameter that's only bounded to be a literal.
- **`src/sema/check/numbers.hpp`:** such a parameter's literals are kept with the rest of what its function needs, so a call picks a type that holds them.
- **`src/codegen/emit/exprs.hpp`:** `emitMade` gives the literal to the function as an `i128` or an `f128`.
