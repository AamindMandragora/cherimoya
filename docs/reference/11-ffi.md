# 11. FFI

- **`@extern("c")`** declares a foreign function. The FFI is universal: C is the first target, not the only one.
- **ABI mapping:**
  - Handles lower to their data pointer at C boundaries.
  - `Maybe[ptr[T]]` has the ABI of a nullable C pointer.
  - `Raw[T]` has the ABI of a C pointer.
  - `ptr[void]` is an untyped pointer for foreign code.
  - An `unscoped` handle passed to an extern input declared `unscoped` is discharged.
- **Strings** cross as `cstring` (5.8).

---
