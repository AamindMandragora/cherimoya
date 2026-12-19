# Commit 4.6: A Type's Own Drop

## The Feature

- **A type can say what happens when one of its values is freed,** with a `drop`, which runs before what the value holds is freed:

  ```
  type File <- [number :: i64];
  let (f :: File) -> drop -> () { _ <- syscall("close", f.number); }
  ```

- **It runs wherever the value is freed:** at the end of its scope, in a field, an array, a `Maybe`, or a newtype made from it, and never where it was moved away.
- **A type with a drop has one owner,** so its values move instead of copying, and they're never copied into a fill.
- **A newtype conversion moves what it's made from,** `B(a)`, which used to leave both owning it.

## Why

- **Files, and anything else the system has to be told about,** are cleaned up once, at a place the program can see.

## Implementation

- **`src/sema/check/functions.hpp`:** before any signature is worked out, `hoist` marks each type with a drop, since whether it owns decides how every input passes it.
- **`src/sema/type.hpp`:** `owns` is true for a type with a drop.
- **`src/codegen/emit/memory.hpp`:** `drop` calls it first.

## Tests

`tests/unit/sema/test_modules.cpp`, and `tests/features/io.toya`, whose files close once.
