# 14. Toolchain

## 14.1 Commands

| Command | Does |
|---|---|
| `cheri build <file>` | checks, optimizes, compiles, and links an executable |
| `cheri run <file>` | builds into a temporary directory, runs, and exits the way the program did (128 plus the signal when killed) |
| `cheri check <file>` | the front end only. `--fix` applies every preferred fix, re-checking until nothing is left |
| `cheri test <path> [name]` | runs tests (12) |
| `cheri lsp` | the language server |
| `cheri fmt <file>` | canonical formatting to stdout, `-w` in place |
| `cheri help` | every option |

**Build options:** `--emit` (object, assembly, IR, bitcode) with `-c`, `-S`, and `--emit-llvm`; `-O0` to `-O3`, `-Os`, `-Oz` (default `-O3`); `--target`, `--cpu` (`native`), `--features`; `--linker`, `--static`, `-L`, `-l`, `--link-arg`; `-g` and `-gline-tables-only`.

**`cheri fmt`** keeps comments, aligns columns gofmt-style, uses 4-space indentation, and has no configuration. It refuses to format a file with errors, since it can't know which reading of a spacing violation was meant.

**Planned tools:** `cheri doc` (documentation from doc comments), `cheri bench` (benchmarks, including against other languages), a REPL with a JIT (after modules), hot reload, and custard, the package manager.

**A project** has a `cheri.toml`, with its `name` and, when its modules aren't beside it, the `root` folder they're in (8).

## 14.2 Debug info

| Flag | A debugger gets |
|---|---|
| `-g` | every function by its source name, the line of every instruction, every binding and input with its type, and every scope |
| `-gline-tables-only` | function names and lines, for breakpoints and backtraces |

Either works at any optimization level. Names are the source's: `clamp`, `outer.inner`, `clamp.lo<-`, and `init` (artificial). Types are described under their cherimoya names, immutable bindings are `const`, and a `fool` is fixed-point scaled by 1/255. DWARF is version 5, and an MSVC target gets CodeView. On ELF, a `-g` binary embeds gdb pretty-printers that decode FP8, bfloat16, and `f128` exactly, print 1-byte integers as numbers, print a `rune` as `955 'λ'`, show arrays by their elements, `arr[i64] of 3 = {1, 2, 3}`, show ranges the way they're written, with their real last element, `range[i64] = [0, 2, ..., 8]`, show a tuple, a struct named like `[i64, f64, bool]`, by its elements, `{7, 2.5, true}`, and show a sum as the variant it holds, `Rect[w = 2, h = 3]`, `Some[5]`, `None[W]`, an enum by its variant, `E`, and a range of one by its variants, `range[Dir] = [E, ..., W]`. Sums, and the bools in tuples, records, and payloads, are shown at every optimization level: before the optimizer runs, a copy of an aggregate between stack slots becomes a memcpy, so splitting a variable keeps the parts that were written, and each part's debug value points at what was put there, so deleting the read it came from doesn't lose it. A variable the optimizer deletes outright, like the outputs of an inlined call nothing reads, still shows as optimized out.

## 14.3 Editors

The language server gives diagnostics with notes and quick fixes, semantic highlighting (immutable names marked readonly), hover, definition, references, rename (refusing clashes and changes of meaning), an outline, completion ranked by the expected type, signature help, inlay hints (inferred types, input names, pipe steps, the names of long scopes), documentation from comments, and a Run test lens on every test. A name's documentation is every `##` above its declaration at its level up to a blank line, then the run of `#` comments directly above it, reaching over its attributes, then the comment at the end of its line, rendered as markdown, and hovering an attribute like `@test` says what it does. Clients exist for VS Code, Emacs (eglot and lsp-mode), and Zed, and a tree-sitter grammar reads programs exactly as `cheri` does.

---
