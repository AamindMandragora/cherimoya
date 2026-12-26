# One of Several

Outline, not yet written.

## Covers

- An enum, `type Dir <- N | E | S | W;`, a value that's one of a few names, matched by each name
- A sum, `type Shape <- Circle[r :: f64] | Rect[w :: f64, h :: f64] | Dot;`, where each kind of value holds what it needs, made with `Circle <- [1.0]`
- Matching a sum, `Circle[r]` and `Rect[w -> a, ...]`, where the compiler checks every kind is handled and names the one that isn't
- Taking a variant apart into a name, `let r <- match (s) { Circle[t] -> { t -| } _ -> { 0.0 -| radius } };`, where the arms that don't match leave, and moving what a variant holds out of it, which takes the value along
- A literal on a `Maybe`, `0 -> { }`, which matches `Some[0]`
- Which sum a name means, picked by the type a value is expected to be, and `Dir.N` when nothing says
- A value that might be missing, `Maybe[i64]`, which is `Some` of it or `None`, and never a null to forget about
- A value that might have failed, `Maybe[i64, Why]`, whose `None` says why, and which has to be matched instead of ignored
- Passing a failure on to whoever asked, `let h <-| half(n);`, which keeps the `Some`'s value and hands back the `None`, a `fromError` that turns one kind of reason into another, and `start`, where a reason is written out and becomes the exit code
- Ranging over an enum, `[N, ..., W]`, and a loop that gives back what it found, `Some` of it, or `None` when it ran out

## Example

- finding an element and saying why it isn't there

## Leads To

- Types that hold any type, like `Maybe` does
- Functions as values, with closures
