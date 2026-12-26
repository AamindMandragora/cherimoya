# stdcheri

The standard library is the modules under `std`, which come with cheri.

| Module | What's there |
|---|---|
| `std.float` | `isNan`, and IEEE 754's comparisons, where a NaN equals nothing: `ieeeEq`, `ieeeNe`, `ieeeLt`, `ieeeLe`, `ieeeGt`, and `ieeeGe` |
| `std.io` | `print`, which prints any value's text, then `end`, as in `print(x, end <- ", ")`, and `printl`, which prints it on a line of its own. `scan("{x :: i64}, {y :: i64}")` reads values in a format, as a `Maybe` of a record of them, and `scanl` a whole line. `open("notes.txt", Write)` gives a `Maybe[File, IoError]`, which `std.posix`'s `open` opens, its `Errno` made an `IoError` by a `fromError`, written with `fprint` and `fprintl`, read with `fscan` and `fscanl`, and closed once nothing owns it. `stdin`, `stdout`, and `stderr` are `File`s. On Linux only so far |
| `std.posix` | files, folders, and processes by their POSIX names, asking Linux directly. `open("x", [write <- true, create <- true])`, `read`, `write`, `seek`, `close`, `dup2`, and `pipe` work on an `Fd`, which closes once nothing owns it. `mkdir`, `rmdir`, `unlink`, `rename`, `chdir`, and `getcwd` work on folders. `fork` gives `Child` or `Parent[pid]`, `exec` runs another program, `wait` gives `Exited[code]` or `Signaled[signal]`, and `kill`, `exit`, `getpid`, `getppid`, and `sleep` round it out. What fails gives a `Maybe` whose `None` names an `Errno`, like `NotFound` or `Exists`, which `errnoNumber` gives C's number for. On Linux, x86-64 and ARM64 |
| `std.text` | the digits and quoting that values in strings, `"x is {x}"`, are made with, and what `input` reads them with. A program that uses them gets it without importing it |
