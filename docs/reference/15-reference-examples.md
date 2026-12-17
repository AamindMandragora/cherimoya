# 15. Reference examples

```
type Percent <- i64 {p : 0 <= p <= 100};
type Shape   <- Circle[f64] | Rect[f64, f64];
type Vec2    <- [x :: f64, y :: f64];

let (a :: Vec2, b :: Vec2) -> + -> (r :: Vec2) { [a.x + b.x, a.y + b.y] -| }
let (a :: Vec2, b :: Vec2) -> <+> -> (r :: Vec2) { a + b -| }

let (n :: i64) -> clamp -> (p :: Percent) {
    match (n) {
        [..., <0]     -> { 0 -| }
        [0, ..., 100] -> { n -| }        # Z3 proves 0 <= n <= 100: no cast needed
        [>100, ...]   -> { 100 -| }
    } -|
}

let (s :: Shape) -> area -> (a :: f64) {
    match (s) {
        Circle[r]  -> { 3.14159 * r * r -| }
        Rect[w, h] -> { w * h -| }
    } -|
}

let (a :: i64 {a >= 0}, b :: i64 {b > 0})
    -> divmod
    -> (q :: i64, r :: i64 {0 <= r < b && a = q * b + r}) {
    [a / b, a % b] -|
}

# counts the pairs of non-negative elements that add up to target, stopping at 1000
let (xs :: arr[i64], target :: i64) -> countPairs -> (c :: i64u) {
    let count :: mut i64u <- 0;
    let n <- xs.len();
    repeat outer (i) <- [0, ..., <n] {
        match { (xs[i] < 0) -> { -| i } }                     # continue outer
        repeat (j) <- [>i, ..., <n] {
            match { (xs[j] < 0) -> { -| j } }                 # continue inner
            match { (xs[i] + xs[j] = target) -> { count +<- 1; } }
            match { (count = 1000) -> { -| outer } }          # break outer
        }
    }
    count -|
}

let (x :: bool, y :: bool) -> describe -> (code :: i64) {
    match ([x, y]) {
        [true,  true ] -> { 3 -| }
        [true,  false] -> { 2 -| }
        [false, _    ] -> { 0 -| }
    } -|
}

# 1 for multiples of 3, plus 2 for multiples of 5
let (n :: i64) -> fizzBuzzCode -> (c :: i64) {
    match (+) {
        (n % 3 = 0) -> { 1 -| }
        (n % 5 = 0) -> { 2 -| }
        _           -> { 0 -| }
    } -|
}

# takes the array over and hands it back with every element doubled
let (xs :: unscoped arr[mut i64]) -> doubled -> (r :: arr[mut i64]) {
    repeat (i) <- [0, ..., <xs.len()] { xs[i] *<- 2; }
    xs -|
}

let (x :: i64) -> inc -> (r :: i64) { x + 1 -| }
let (x :: i64) -> double -> (r :: i64) { x * 2 -| }
let (x :: i64, lo :: i64 <- 0, hi :: i64 <- 100) -> bound -> (r :: i64) {
    match { (x < lo) -> { lo -| bound } (x > hi) -> { hi -| bound } }
    x -|
}

let () -> start -> (code :: i64) {
    let rate    <- 2;
    let xs      <- [1, 2, 3, 4];
    let ys      <- [10, 20, 30];
    let total   <- (+, 0)[x * x : x <- [1, ..., 10] && x % 2 = 0];
    let pairs   <- countPairs(arr[i64]([3, -1, 4, 1, 5]), 5);
    let [q, r]  <- divmod(17, 5);
    let v       <- Vec2 <- [x <- 1.0, y <- 2.0] <+> Vec2 <- [3.0, 4.0];
    let folded  <- ((acc, x) -> { acc + x * rate -| }, 0)[[1, 2, 3]];
    let sums    <- (+, 0)[x + y : [x, y] <- zip(xs, ys)];
    let product <- (+, 0)[1 : x <- xs && y <- ys];
    let mixed   <- (+, 0)[match (i % 2) { 0 -> { x * 2 -| } _ -> { x -| } } : [i, x] <- enumerate(xs)];
    let piped   <- 3 |> inc |> double;
    let back    <- double <| inc <| 2 + 3;
    let capped  <- 250 |> bound(hi <- 200);
    let heap    :: mut <- arr[mut i64](3, 7);
    heap <- doubled(heap);
    assert (total = 220);
    assert (q = 3 && r = 2);
    assert (folded = 12);
    assert (sums = 66);
    assert (product = 12);
    assert (mixed = 14);
    assert (piped = 8 && back = 12);
    assert (capped = 200 && fizzBuzzCode(15) = 3);
    assert (heap[0] = 14 && heap.len() = 3);
    match { (pairs = 1 && v.x = 4.0) -> { 0 -| } _ -> { 1 -| } } -|
}
```
