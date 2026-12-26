# 8. Modules and the standard library

- **One file is one module,** named by its path relative to the source root, with `.` separating directories. One that isn't there is S153.
- **The source root** is the folder of the nearest `cheri.toml`, in the file's folder or one around it, or the folder its `root` names. A file with no `cheri.toml` around it finds modules from its own folder:

  ```toml
  name = "shapes"
  root = "src"
  ```
- **The export list** goes at the top of the file, and everything unlisted is private:

  ```
  export [List, listNew, push, Result[dist, prev], <+>];
  ```

  Exporting a type doesn't export its fields. List the fields explicitly, as in `Result[dist, prev]`. An item can be an operator, which exports the overload.

  An item is a name declared at the top of the file (S155), or one the file imports, which passes it on. Outside its module, a name or field that isn't listed can't be used (S154), so a type whose fields aren't listed is made and read only by its module's functions.
- **What comes with a type:** its exported fields, a sum's variants, its exported operators, and its `==`, `cmp`, `partialCmp`, and `default`, which always do, so a type is equal and ordered the same way everywhere. A variant that came along is hidden by a name of the module's own.
- **Imports and exports go at the top of a file** (S157), and an import names a type without its fields (S158). Importing a function brings every overload of it that's exported, and a function of the module's own can overload it further.
- **No circles:** a module is checked, and its top-level bindings made, after every module it imports, so modules can't import each other in a circle (S156).
- **Generics across modules:** a copy finds what its types have, `area` for a `[S :: Shape]`, in the module that asked for it, so a library's generic works on a type it's never seen.
- **Imports:**

  ```
  import [List, push] <- list;
  import [Allocator] <- std.mem;
  import [Raw] <- std.unsafe;
  ```
- **Later:** naming a module where a type is used, `shapes.Circle` (N020).
- **The prelude** (`core`) is imported everywhere. It holds `Maybe` and the lang protocols, `Global`, `max`, `min`, `succ`, `pred`, `zip` (a lazy lockstep sequence over two iterables, yielding `[peek A, peek B]` and stopping at the shorter one), and `enumerate` (a lazy sequence yielding `[i, peek E]`). It's in a scope around every module's own, so anything a module declares or imports by one of its names, a `Maybe`, an `Order`, or a `cmp` that takes something else, is the one the module means, and the compiler keeps using the prelude's wherever it gives one, like the `Order` that `cmp` yields.

**stdcheri** is the standard library:

| Module or area | Holds |
|---|---|
| `std.float` | `isNan`, square roots and the other float functions, and the IEEE comparisons |
| `std.io` | `print`, `printl`, `scan`, `scanl`, files with `open`, `fprint`, `fprintl`, `fscan`, and `fscanl`, and `stdin`, `stdout`, and `stderr` |
| `std.posix` | `Fd`, `open`, `read`, `write`, `seek`, `close`, `dup2`, `pipe`, folders with `mkdir`, `rmdir`, `unlink`, `rename`, `chdir`, and `getcwd`, processes with `fork`, `exec`, `wait`, `kill`, `exit`, `getpid`, `getppid`, and `sleep`, and `Errno`, `errnoNumber`, `Signal`, `Fork`, and `Status` |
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
