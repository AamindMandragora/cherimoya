# Many Values

Outline, not yet written.

## Covers

- Fixed-width arrays, `arr[3, i64]`, literals and indexing
- Indexes start at 0, and indexing past the end traps
- Arrays whose length is only known at run time live on the heap, `arr[i64](n)`
- Looping over an array's elements, `repeat (x) <- xs`, and changing them with `(x :: mut)`
- Slices, `xs[1, ..., <3]`, a view of part of an array
- Pointers, `ptr[T]`, one value on the heap
- Tuples, `[1, true]`, values of different types side by side, and functions with several outputs, `[q, r] -|`
- Taking a tuple or an array apart, `let [q, r] <- divmod(17, 5);`
- Records, `[x <- 1.0, y <- 2.0]`, values side by side with names, read and written as `p.x`

## Example

- a table of squares

## Leads To

- Who Owns What
