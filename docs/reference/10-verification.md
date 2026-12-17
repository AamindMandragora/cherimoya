# 10. Verification

- **Engine:** Z3 through its C API, which proves the weakest preconditions of refinements, `wit`, `assert`, invariants, and entry values over the CFG. UNSAT means proven. SAT means a counterexample, which maps back to source as the diagnostic, for example "violated when `n = -1`."
- **Integer encoding:** trapping integers become Z3 Ints with range constraints, and wrapping integers become bitvectors. Conversions between the two theories are a known Z3 performance cliff, so kernel code may need a bitvectors-everywhere mode.
- **Float encoding:** Z3's floating-point theory, with `!isNaN` as a standing fact for NaN-free types. E4M3FN reuses IEEE infinity patterns as finite values, so it is modeled as a wider float with a range constraint, or at the bitvector level. E5M2 maps directly.
- **Quantifiers:** folds over `&&` and `||`.
- **Safety tiers** decide what unproven obligations become: compile errors in `strict`, run-time checks in `default`, run-time checks plus bitmap initialization tracking in `debug`, and nothing in `unsafe`. Tiers apply per project, file, or braced region.
- **Contracts optimize.** Bounds, overflow, narrowing, division, NaN, and initialization checks are removed wherever they're proven, so a contract makes code faster as well as safer.
- **Expectation:** strict-tier algorithmic code needs real invariants. The default tier turns those obligations into run-time checks, by design.
- **Fuzzing:** a test with inputs is fuzzed against its contracts, and Z3's counterexamples become test cases (12).

---
