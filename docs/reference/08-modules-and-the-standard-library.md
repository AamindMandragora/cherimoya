# 8. Modules and the standard library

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
- **The prelude** (`core`) is imported everywhere. It holds `Maybe` and the lang protocols, `Global`, `max`, `min`, `succ`, `pred`, `zip` (a lazy lockstep sequence over two iterables, yielding `[peek A, peek B]` and stopping at the shorter one), and `enumerate` (a lazy sequence yielding `[i, peek E]`). It's in a scope around every module's own, so anything a module declares or imports by one of its names, a `Maybe`, an `Order`, or a `cmp` that takes something else, is the one the module means, and the compiler keeps using the prelude's wherever it gives one, like the `Order` that `cmp` yields.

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
