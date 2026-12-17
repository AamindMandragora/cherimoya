# 0. Identity and context

Cherimoya is a compiled systems language aimed at the gap between C++ and Rust, and general purpose enough to reach past it, into scripting and the web. It is the language where you have options. Its organizing principle is **progressive disclosure of safety**: plain code is as easy to write as C, and stronger guarantees (ownership tracking, refinement contracts, verified arithmetic, exhaustive matching) layer on top without changing the base language. The programmer chooses how much verification they want, per function, per module, per project. Ownership is the default way memory is managed; reference counting and garbage collection exist only as opt-in options.

The surface syntax is built on a **data-flow metaphor**, carried by the **flow tokens**:

- **`<-` (values flow backward)** into whatever receives them: bindings, assignment, named arguments and defaults, construction from a pack, membership clauses, generic defaults, and imports.
- **`->` (definitions flow forward):** inputs, then a body. It appears only in function definitions, closures, match arms, and record patterns, `[x -> px, ...]`, where a field's value flows forward into what it matches.
- **`-|`** yields: it leaves a scope, optionally with a value.

The pipes **`|>` and `<|`** feed a value into a function, forward or backward.

**Brackets have fixed roles:**

- `{ }` segments code into scopes: function bodies, blocks, match arm bodies and arm lists, loop bodies, chunks, and the predicates of refinements and `wit`.
- `[ ]` packs data together: arrays, tuples, records, sum payloads, ranges, comprehensions, indexing, slicing, dereference, generic arguments, capture lists, and export and import lists.
- `( )` is for execution and math: calls, input and output lists, conditions, assertions, grouping, annotations, fold reducers, and a match's operator slot.

No operator token contains a bracket. The language keeps keywords to a minimum.

| | |
|---|---|
| Toolchain binary | `cheri` |
| Source files | `.moya` (modules and programs), `.toya` (tests) |
| Comments | `#` to the end of the line |
| Entry point | `let () -> start -> (code :: i64) { ... }` |
| Formatter | `cheri fmt`, canonical, with no configuration (gofmt-style) |
| Verification | Z3 through its C API |
| Standard library | stdcheri, with modules under `std` |

---
