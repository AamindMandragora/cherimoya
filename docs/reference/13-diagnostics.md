# 13. Diagnostics

Every diagnostic uses one of five forms:

| Form | For | Example |
|---|---|---|
| `cherimoya expected <what> <where>, got <other> instead` | the wrong thing in a place, naming the construct's shape where it helps | `cherimoya expected ')' after the arguments in 'f(a, b)', got ';' instead` |
| `cherimoya uses <x> for <y> instead of <z> as follows: <example>` | habits from other languages (`if`, tuples in parentheses, map arrows, nested functions capturing) | `cherimoya uses closures to capture 'n' instead of nested functions as follows: let f <- [n] (...) -> { ... };` |
| `cherimoya requires <rule>, please <fix>` | broken rules | `cherimoya requires whitespace between the operators '**' and '-', please write '** -'` |
| `cherimoya doesn't support <x> yet[, which <what will bring it>][, please <workaround>]` | features that are planned but not built | `cherimoya doesn't support closures yet` |
| `cherimoya never <does x>, since <why>[, please <fix>]` | warnings, code that runs but does nothing useful | `cherimoya never runs this statement, since every path before it yields` |

**Codes.** Every rule has a stable code, a letter and a number: `L` for the lexer, `P` the parser, `S` sema, `W` a warning, `N` a feature not built yet. Codes are never reused. The terminal shows one in the label, `error[S001] at line 3:`, the language server sends it as the diagnostic's code, and `cheri guide <code>` explains the rule with a program that breaks it and the same program fixed.

**Severity.** A diagnostic is an error if and only if the problem is, or can cause, real harm: a leak, an unhandled error, a segfault, an out-of-bounds access, a value used before it's set, an ownership violation, a dropped value, an incomplete match. It's a warning if and only if it's just bad code that runs correctly: unreachable statements and arms, unused bindings, shadowing, a `.toya` file without tests. Warnings never stop a build.

**Structure.** A diagnostic has a primary span, notes (each a message and span, such as "declared here" or "moved here"), and fixes. A fix is a title and a list of edits, built by the stage that reports the mistake, from the same spans. A diagnostic whose fix would be a guess has none, and one with a real choice has several (the two groupings of a mixed-operator error). Diagnostics render with caret underlines:

```
error at line 1:
let x <- 1 + 2.5;
         ^^^^^^^
cherimoya requires both sides of '+' to have the same type, please convert one of them
note at line 1:
let x <- 1 + 2.5;
         ^
this side is 'i64'
```

**Recovery.** Every stage keeps going after an error, so one run reports every independent mistake, and one mistake is one diagnostic: the error type poisons silently, recovery never consumes `;`, `)`, `]`, or `}`, and a failed binding is still declared.

**Traps** are the run-time half: `trap at line N: <what went wrong in the program's own words>`, then the process aborts.

---
