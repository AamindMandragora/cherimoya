# Types of Your Own

Outline, not yet written.

## Covers

- A newtype, `type NodeId <- i64u;`, a number that can't be mixed up with other numbers, which keeps its arithmetic
- A refinement, `type Percent <- i64 {p : 0 <= p <= 100};`, a number with a rule, checked wherever a value becomes one
- A product, `type Point <- [x :: f64, y :: f64 <- 0.0];`, a record of your own, with defaults, made with `Point <- [x <- 1.0]`
- An invariant, `{p : p.x >= 0.0}`, a rule a product keeps, checked again after every change, even one made through a view in another function
- Taking a product apart by its fields, `[x -> 0.0, ...]`, where each field flows into what it matches
- A type that holds itself, `type Tree <- [value :: i64, children :: arr[Tree]];`, and walking it with recursion

## Example

- a tree of numbers and its total

## Leads To

- [Choosing between kinds of values](12-one-of-several.md), with sums and enums
