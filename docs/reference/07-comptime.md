# 7. Comptime

Cherimoya has no macros. Compile-time evaluation, in the manner of Zig, does what macros are for:

- **Types are values** known while compiling, so generics are ordinary functions the compiler runs (5.4).
- **Embedded languages** are checked by functions that take a string and parse it while compiling. `regex("a+b")` checks its pattern and reports a mistake on the right line, with no new syntax and none of text replacement's pitfalls.
- **Generated code:** stdcheri generates JSON stringify and parse for a type at comptime.
- **Comptime `let`s** (3.2): an immutable binding whose initializer can be evaluated while compiling is comptime-eligible. Constant folding over integer literals through `+ - * / %` gives array sizes, and the full evaluator extends it to any pure code.

> Open: how a program asks for comptime evaluation explicitly (outside the contexts that demand it), and how the evaluator's limits are reported.

---
