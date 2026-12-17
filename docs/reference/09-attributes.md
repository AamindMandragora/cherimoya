# 9. Attributes

An attribute is `@name(args)` followed by what it applies to, and attributes stack, since the target is the next statement. Arguments can be named, as in calls.

| Attribute | Applies to | Meaning |
|---|---|---|
| `@tier(strict)` | a file (with `;`) or a block | safety tier (3.12) |
| `@extern("c")` | a function without a body | foreign declaration (11) |
| `@globalAllocator` | an allocator | replaces `Global`'s implementation (4.9) |
| `@test(traps <- "...", timeout <- 5)` | a function in a `.toya` file | a test (12) |

---
