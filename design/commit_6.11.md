# Commit 6.11: Where Each Missing Effect Comes From

## The Feature

- **S163 says where each missing effect comes from,** once per source, instead of one reason for all of them:

  ```
  let (n :: i64) -> both -> pure (r :: i64) { let o <- make(n); let t <- "{n}"; n -| }
  ```

  ```
  cherimoya requires 'both' to say it uses io & alloc, please write 'io & alloc' after its name's '->', since it uses alloc itself, and freeing an 'Order' calls its 'drop', which uses io
  ```

  It said `since it does that itself` before, which was wrong for `io`.
- **A drop or an output that runs without being written is named by what runs it,** `freeing an 'Order' calls its 'drop'` and `showing a 'P' calls its 'output'`, since `both` never calls `drop` by name.

## Why

- **An error should point at where the problem actually is.** Two effects can come from two places, and the fix for each is different: writing the effect, or not freeing an `Order` there.

## Implementation

- **`src/sema/check/effects.hpp`:** `inferEffects` keeps the missing effects not yet explained in `left`. What the function does itself explains its share first, then each function it calls explains what it has of what's left, until nothing is. `calledText` says how a function it calls is called, where a type's `dropper` or `shows` entry is called by freeing or showing one.
