# stdcheri

The standard library is the modules under `std`, which come with cheri.

| Module | What's there |
|---|---|
| `std.float` | `isNan`, and IEEE 754's comparisons, where a NaN equals nothing: `ieeeEq`, `ieeeNe`, `ieeeLt`, `ieeeLe`, `ieeeGt`, and `ieeeGe` |
| `std.text` | the digits and quoting that values in strings, `"x is {x}"`, are made with, and what `input` reads them with. A program that uses them gets it without importing it |
