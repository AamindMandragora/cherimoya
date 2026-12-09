# Commit 5.1: Ranges, For-Each Loops, and Slices

## The Feature

- **Ranges are values.** `[0, ..., <n]` is a `range[int]`, a sequence worked out from its first element, its stride, and its end instead of stored, so it's the same size whatever its length, is copied like an `int`, and owns nothing. Its elements are integers, characters, floats, or `boolf`s, of one type, where a literal takes the other end's type, so `[0, ..., <xs.len()]` is a `range[i64u]`:

  ```
  let evens <- [0, 2, ..., <10];        # 0, 2, 4, 6, 8
  let down <- [n, n - 3, ..., >0];      # counts down, staying above 0
  let letters <- ['a', ..., 'z'];
  let halves <- [0.0, 0.5, ..., 2.0];
  ```

  - `[a, ..., b]` includes both ends, and a marker on an end is a comparison: `<b` stays below `b`, `>a` above `a`. A marker has to agree with the way the range counts: `cherimoya expected '>' to end a range that counts down, got '<' instead`.
  - The stride is the difference of the first two elements, and is one step without a second, the next code point for a character and the next of 256 steps for a `boolf`. Equal first and second elements are `cherimoya requires a range's first two elements to differ, please make the second the next element, like '[0, 2, ..., 10]'`, or a trap when they're known only at run time.
  - With no second element and no marker, a range counts whichever way its ends lie when it's made, so `[5, ..., 0]` counts down. `[0, ..., <0]` is empty, not an error.
  - `[0, ...]` ends at the type's largest value, and `[..., b]` starts at its smallest, so every range has an end, a length, and indices. `range[T]` is the one range type.
  - Its ends are evaluated once, when it's made, and iterating never overflows, since a range knows the index of its last element when it's made: `[(255 :: i8u), 128, ..., 0]` is 255, 128, and 1.
  - Runes skip the surrogates, so `['\u{D7FE}', ..., '\u{E001}']` holds 4 elements.
- **Ranges of floats.** The `i`th element is `first + i * stride`, so `[0.0, 0.1, ..., 1.0]` doesn't drift. Without a stride, `[0.0, ..., 1.0]` is an interval, which can say what it holds, `has` as `0.0 <= x <= 1.0`, and compare, but asks for a stride to be counted, indexed, or looped over: `cherimoya requires a range of floats to have a stride to count it, please give it a second element, like '[0.0, 0.5, ..., 2.0]'`. `[0.0, ...]` ends at infinity, or E4M3's largest finite value, 448.
- **What a range does.** `r.len()` counts it, as the unsigned integer as wide as its elements, `i8u` for a `range[i8]` and a `char`, `i32u` for a rune, `i64u` for an `f64`, and traps when the count is one more than that type holds, as `[(0 :: i8u), ...]` is. `r[i]` is its `i`th element, checked like an array's index. `r.has(x)` is exact, so `[0, 2, ..., 10].has(3)` is false. `=` compares two ranges' elements bit for bit and `==` by value, where every empty range equals every other, and `[0, ..., 4] = [0, 1, ..., <5]`.
- **Assigning a range's element** is an error, since there's nothing stored to assign:

  ```
  cherimoya requires an array to assign to an element, since an array is a collection that stores its elements while a range is one that lazily calculates them from how it was made, please make an array from the range
  ```

- **For-each loops.** `repeat (x) <- source { ... }` runs its body once for each element of a range or an array, fixed, on the heap, or a slice, in order. The source is evaluated once:

  ```
  let total :: mut <- 0;
  repeat (x) <- xs { total +<- x; }
  repeat (x :: mut) <- ys { x *<- 2; }                 # doubles every element of ys
  repeat (i) <- [0, 2, ..., <ys.len()] { ys[i] <- 0; }
  ```

  - Over an array, the binder is a view of each element, so nothing is copied, and `(x :: mut)` writes through it, which needs `arr[mut T]`: `cherimoya requires the elements of 'xs' to be mutable to write them through 'x', please declare it as 'arr[mut int]'`. Writing `x <- v` without `mut` is `... please declare it as '(x :: mut)'`, with a fix.
  - Over a range, the binder is each element's value, so `(x :: mut)` is `cherimoya requires 'x' to be a view of an array's element to be 'mut', please remove 'mut', since a range's elements are values`, with a fix.
  - The looped array stays the same array: replacing it in the body is `cherimoya requires 'xs' to stay the same array while looping over it, please assign it after the loop`, while writing its elements is fine.
  - Any other source is `cherimoya expected an array or a range to loop over, got 'int' instead` until `Iterable` arrives.
  - A loop over `[(0 :: i8u), ...]` runs 256 times, since the loop checks for the last index before stepping.
- **Leaving and skipping.** `-| repeat` leaves the innermost loop, `-| x` skips to the binder's next element, and `-| ()` yields to the loop's header, the next pass of a for-each or the next check of a while loop's condition, while `-| outer ()` does it for a loop named `outer`. A skip has no value: `cherimoya requires a yield to '()' to have no value, please remove it, since it only goes on to the loop's next pass`. A for-each or while loop is `void`, and yielding a value out of one is `cherimoya doesn't support yielding a value out of a loop with a header yet, which will make the loop a 'Maybe[int]'`.
- **Slices.** `xs[a, ..., <b]` is a view of the elements of `xs` from `a` up to `b`, an `arr[T]` pointing into `xs`, so nothing is copied and `s[0] <- 20` writes `xs[a]` when its elements are `mut`. Every marker works, open ends are the array's, `xs[2, ...]` running to the end and `xs[..., <3]` starting at 0, and a stride of 1 is allowed. Its ends are unsigned indices, so `xs[i, ...]` with a signed `i` gets a fix to `i64u(i)`, and they're checked once, when it's made:

  ```
  trap at line 6: the slice from 2 to 7 is past the end of 'xs', which holds 5
  trap at line 9: the slice counts down from 5 to 2, which needs a strided slice
  ```

  - Binding a view without `peek`, a slice or a call yielding a view, makes the binding a view, so `let s <- xs[1, ..., <3];` can't outlive `xs`, and replacing `xs` while `s` is used is an error.
  - Slicing a slice works, as do `len`, `=`, and passing a slice to an input that borrows an `arr[T]`.
  - Moving a slice is `cherimoya requires an array of its own to move, please pass the slice where a view is taken instead, since a slice views elements another array owns`, and assigning a whole one is `... please assign to the slice's elements one at a time`.
  - Strided slices, `xs[0, 2, ..., <n]`, and ones that count down are `cherimoya doesn't support strided slices yet, please loop over a strided range and index the array, like 'repeat (i) <- [0, 2, ..., <xs.len()] { ... }'`, slicing a range is `cherimoya doesn't support slicing a range yet, please make a range with the ends you want`, and yielding a slice out of a function is `cherimoya doesn't support yielding a slice out of a function yet`.
- **Other languages' habits** get their own codes and fixes:

  | Written | Fixed to |
  |---|---|
  | `len(xs)` | `xs.len()` |
  | `range(n)`, `range(a, b)` | `[0, ..., <n]`, `[a, ..., <b]` |
  | `for x in xs { ... }`, `for (x : xs) { ... }` | `repeat (x) <- xs { ... }` |
  | `for (i = 0; i < n; i++) { ... }` | `repeat (i) <- [0, ..., <n] { ... }` |
  | `while (c) { ... }` | `repeat (c) { ... }` |
  | `repeat (x in xs)`, `repeat (x : xs)` | `repeat (x) <- xs` |
  | `break;` | `-\| repeat` |
  | `continue;` | `-\| x` in a for-each, `-\| ()` in a while loop |
  | `xs[1:3]`, `xs[1:]`, `xs[:3]` | `xs[1, ..., <3]`, `xs[1, ...]`, `xs[..., <3]` |
  | `xs[-1]` | `xs[xs.len() - 1]` |

- **gdb** shows a range the way it's written, with its real last element, and a slice the way any `arr[T]` is:

  ```
  $1 = range[int] = [0, 2, ..., 8]
  $2 = range[rune] = ['\u{D7FE}', ..., '\u{E001}']
  $3 = range[float] = [>0.0, ..., <1.0]
  ```

## Why

A loop over an array had to be a `repeat (cond)` with a counter declared outside it and bumped by hand, where forgetting the bump loops forever and an off-by-one reads past the end. The parser has read ranges and for-each loops since commit 1.4, and 4.3's views made slices possible, so this commit gives all three meaning.

- **One range type.** An endless range would need a type of its own with no length or indexing, but every integer, character, and float type has a largest value, so `[0, ...]` ends there, and `range[T]` mirrors `arr[T]`, its length not part of its type.
- **A length as wide as the elements** is the only type that holds every count without wasting bits, so a range of bytes is counted by a byte. The one range it can't count, every value of its type, traps rather than wrapping to 0.
- **Computing the `i`th element** instead of adding the stride over and over keeps floats from drifting and integers from overflowing past the end.
- **An interval without a stride** is what `[0.0, ..., 1.0]` means to someone checking whether a value is in it, and a float has no next value to count by.
- **A binder over an array is a view** so nothing is copied and `(x :: mut)` can write back, the way `let x :: peek <- xs[i];` does. A range has no elements in memory, so its binder is a value.
- **Replacing the looped array would free what the binder views**, while writing an element of it leaves the array where it is.
- **`-| ()` names the header** because a yield goes somewhere: leaving the loop is `-| repeat`, and going on to the next pass is going back to the header, which works the same in a for-each and a while loop, where there's no binder to name.
- **A slice is a handle into its array** rather than a new type, so everything that takes an `arr[T]` takes one, and since it can't free what it views, a binding of one is a view whatever it's written as. That also fixed a double free when a view-yielding call's result was bound without `peek`.
- **A slice that counts down at run time traps** instead of being empty, since a slice `xs[a, ..., b]` where `a > b` is almost always a bug, and an empty slice is written with `<`.
- **Yielding a slice out of a function** would leave its handle in the frame that made it, so it waits for the handle to be returned by value.

## Implementation

### Parser

- `src/parser/expr.hpp` gives `RepeatExpr` a `binderType`, for `(x :: mut)`, and adds `isSlice`, an index whose one argument is a range.
- `src/parser/stmt.hpp` gives `YieldStmt` `isHeader`, for `-| ()` and `-| outer ()`, and `skipped`, the loop sema finds it skips.
- `src/parser/parser.hpp`:
  - `parseYield` reads `()` after an optional target.
  - `parseRepeat` reads a type after the binder, and `x in`, `x of`, and `x :` in a header, through `parseLoopIn`.
  - `parseLoopBody` keeps a stack of `loops`, their binders and whether they're for-each loops, which `parseLoopExit` reads to fix `break;` and `continue;`.
  - `parseWhile`, `parseFor`, and `parseCStyleFor` catch `while`, `for x in xs`, `for (x : xs)`, and C's `for`, fixing the simple shapes and recovering into a `RepeatExpr`.
  - `parseColonSlice` catches `xs[a:b]`, with a fix, and `xs[::2]` as a strided slice.

### Sema

- **Types.** `src/sema/type.hpp` and `src/sema/context.hpp` add `RangeSemaType`, interned by element, and resolve `range[T]`.
- **Ranges.** `checkRange` works out the element type, checks that it's a range element, that its ends have one type, that the stride isn't 0 and its markers agree with it when the ends are constants, through `constantOf`, and that a range of floats has a stride where it's counted. `lengthType` gives `len`'s type. `len(xs)` and `range(n)` are caught before a call is resolved, with fixes, and `xs.length`, `xs.size`, and `xs.count` suggest `len`.
- **Loops.** `checkRepeat` checks the source through `checkLoopSource`, binds the element inside the loop's scope through `bindElement`, as a value in `rangeBinders` or a view of the source's paths in `elementBinders`, and records the looped array's paths in `looped`, which `checkLooped` reads to reject replacing it. `resolveTarget` resolves `-| ()` and binder names, `isSkip` tells a skip from a leave, and `checkYield` records the loop a skip goes back to.
- **Slices.** `checkIndex` reports a negative literal index, then sends a slice to `checkSlice`, which checks its range against `range[i64u]` with `isSliceEnds` set, so a signed end gets the index's fix, rejects strides, ends that count down, and slicing a range, and gives `arr[T]`. `checkLet` makes a binding of a slice or a view-yielding call a view and records views of slices in `sliceViews`, which `checkYield` reads. `consume` rejects moving a slice, `placeLevels` makes a slice's mutability its array's elements', and `checkElementPlace` rejects assigning a whole slice and names the viewed array when its elements aren't `mut`.

### Control-Flow Graph

`repeat` in `src/sema/cfg.hpp` visits the source before the loop, adds a view step for an array's binder at the top of every pass, so 4.3's dataflow checks it with nothing new, and links a for-each to what's after it, since it can run no passes. A skip leaves the scopes it's in and links back to the loop's header.

### Codegen

- **Ranges** lower to a structure of their first element, their stride, their end, the index of their last element, and a byte of flags: whether they count down, whether they're empty, whether a range of floats has more elements than its index counts, whether it's an interval, and whether an interval leaves out either end. Making one works out its direction, first element, and last index, trapping on a stride of 0, and `len`, indexing, `has`, and `=` read them. Floats are computed in `f32` for FP8, and a range of runes counts the surrogates it skips.
- **For-each loops.** `emitRepeat` uses `beginForEach`, which counts an index from 0 and checks it against the last before stepping, `next: if index == last leave else index + 1`. Over an array, the binder is the element's address. A skip drops what its scopes own and branches to the loop's `next`.
- **Slices.** `emitSlice` works out the start and the stop in 128 bits, so no end overflows, traps when they count down or pass the length, and gives the element's address and `stop - start`.

### Runtime

`runtime/runtime.c` adds `cheri_trap_slice` and `cheri_trap_slice_down`, which print the slice traps.

### Debug Info

`typeOf` in `src/codegen/debug.hpp` describes a range as a structure named `range[T]` of its five fields. `RangePrinter` in `src/codegen/printers.py` prints it the way it's written, `[first, second, ..., last]`, with its real last element, leaving out a stride of 1 between integers, showing an interval with its markers, and skipping the surrogates in a range of runes.

### Language Server

`builtinHelp` in `src/lsp/features.hpp` describes `range`, which is a name sema resolves rather than a keyword, so a binding named `range` still hovers as itself, and the `repeat` hover covers for-each loops, `(x :: mut)`, `-| repeat`, `-| x`, and `-| ()`.

### Tree-sitter and Editors

`tree-sitter/grammar.js` reads a type after a loop's binder and `-| ()` as a `loopHeader`, a single token so a name after `-|` is still its target. `editors/zed/languages/cherimoya/highlights.scm` colors `()` after `-|` as a bracket, and `editors/zed/extension.toml` has to point at this commit's grammar, which it can't name from inside it, so the bump to its hash follows it.

## Tests

- `tests/unit/sema/test_sema.cpp` checks ranges, their types, strides, markers, lengths, and methods, loops over each kind of source, binders, skips, slices, and every habit's fix, and the parser's unit tests read loops, headers, and slices.
- `tests/features/ranges.toya` (18 tests), `tests/features/loops.toya` (10), and `tests/features/slices.toya` (6) run them, with their traps.
- `tests/debug/ranges.moya` prints ranges in gdb, and the grammar's corpus reads `(x :: mut)` and `-| ()`.
- 14982 unit assertions, every feature test under valgrind at -O0 and -O3, 10 debug programs, and the grammar's corpus, 393 tests in all, 0 failures.

## Current Limitations

- **Strided slices** and slices that count down wait for a strided view type, and slicing a range waits for a use.
- **Yielding a slice** out of a function waits for its handle to be returned by value.
- **A loop with a header** can't yield a value until `Maybe[T]` arrives with sum types.
- **Other sources,** like a string's characters or a list, wait for the `Iterable` protocol, and destructuring binders, `([i, x]) <- enumerate(xs)`, wait for tuples and patterns in 5.2 and 5.3.
- **A slice keeps every element** of what it slices in place while it's used, until the Z3 commit can tell indices apart.
- **Comptime strides** are stored like any other.
