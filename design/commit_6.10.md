# Commit 6.10: Whole Numbers through fromFloat, and a Missing fromFloat Named

## The Feature

- **A type with only a `fromFloat` is made from whole numbers by it too,** the same as a built-in float, so it follows `IntExpressible` as well as `FloatExpressible`:

  ```
  let (x :: f128) -> fromFloat -> (p :: Price) { [i64(x * 100.0)] -| }
  let a :: Price <- 2;
  let b :: Price <- fromInt(4);
  ```

- **A float given to a type with only a `fromInt` says what's missing,** the same as `fromFloat(1.5)` does, instead of that the type is wrong:

  ```
  cherimoya requires 'Money' to follow 'FloatExpressible', please define 'fromFloat' for it, like 'let (x :: f128) -> fromFloat -> (r :: Money) { ... }'
  ```

  A type with neither is still `cherimoya expected a value of type 'P', got 'f64' instead`, since there the type is what's likely wrong.

## Why

- **Every whole number is a float,** so a type made from floats has nothing to lose from one. The other way around cuts, so it stays an error.
- **The message points at the fix.** `Money` was the right type and only a function was missing.

## Implementation

- **`src/sema/check/expressible.hpp`:** `makerOf` gives the `fromFloat` where a whole number has no `fromInt`, so literals, calls, `wit`, and generics all take it. `makerInput` is what a maker takes, which a literal is checked against, and an explicit `fromInt(x)` that goes to a `fromFloat` widens `x` to an `f128`. `requireMaker` reports a missing one, for both literals and calls.
- **`src/codegen/emit/exprs.hpp`:** `emitMade` negates a literal as what its maker takes, since `-1` going to a `fromFloat` is a float.
