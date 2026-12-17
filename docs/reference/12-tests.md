# 12. Tests

Tests go in `.toya` files, so they never ship in a program. A `.toya` file holds tests and the helpers they share, and has no `start`, since `cheri test` runs its tests instead: `cherimoya requires a .toya file to have no 'start', since cheri test runs its tests instead, please rename it`. `@test` anywhere else is `cherimoya requires tests to be in a .toya file, please move it to one`. A `.toya` file with no tests gets a warning. Once modules exist, a `.toya` file imports the code it tests.

A test is a function marked `@test`:

```
@test(traps <- "overflowed i64", timeout <- 5)
let () -> overflows -> () {
    _ <- square(4294967296);
}
```

- **`traps`** (optional) is text the trap's message must hold, for a test that passes by trapping.
- **`timeout`** (optional) is a whole number of seconds above 0, after which the test fails.
- Anything else is an error: an unnamed argument, another name, the same name twice, or a value of the wrong kind.
- **A test with no inputs** runs once. **A test with inputs** is fuzzed against its contracts, with Z3 counterexamples as cases.
- **Nested tests** are named the way a debugger names them, `outer.inner`. Tests are reported in the order they're written.

**Running.** `cheri test file.toya` runs one file, `cheri test dir/` every `.toya` file under a directory in path order, and a name after the path picks the tests whose names hold it, or exactly that one with `--exact`, and `--runner` runs each test binary under a command, like valgrind or qemu. Each test runs in its own process, as many at once as there are cores, so a trap, a crash, or a hang only fails itself:

- **passes** by finishing, or, with `traps`, by trapping with that text
- **fails** by trapping or crashing, or, with `traps`, by finishing or trapping for another reason
- **times out** past its `timeout`, and is killed

```
tests/test/outcomes.toya
  ok       addsNegatives
  ok       overflows (trapped as expected)
  FAIL     wrong
           trap at line 17: assert (add(2, 2) = 5);
  TIMEOUT  stuck (after 1s)

2 passed, 2 failed
```

`cheri test` exits with 1 when any test failed or any file didn't build. `cheri build` and `cheri run` refuse a `.toya` file, and `cheri check` checks one as tests.

---
