# Commit 9.2: Printing, Files, and Scanning

## The Feature

- **`std.io`** has `print`, which prints anything `Printable`, and `printl`, which prints it on a line of its own:

  ```
  import [print, printl] <- std.io;
  printl("x is {x}");
  print(x, end <- ", ");
  ```

- **Files:** `open("notes.txt", Write)` gives a `Maybe[File, IoError]`, which is `NotFound`, `Denied`, `IsFolder`, `Full`, or `Other[code]`. A file is written with `fprint` and `fprintl`, and closed once nothing owns it (4.6). `stdin`, `stdout`, and `stderr` are files too, which never close.
- **`scan` reads values in a format,** where each value says its type and the record they fill is what it gives:

  ```
  match (scanl("{x :: i64}, {y :: i64}")) {
      Some[[x, y]] -> { printl(x + y); }
      None[e] -> { printl("that wasn't two numbers: {e}"); }
  }
  ```

  A space matches any whitespace. A value that isn't a string skips the spaces around it, and a string is a word, or the rest of the line when it's last in a `scanl`. `scanl` reads a whole line, and skips the rest of one that doesn't match. `fscan` and `fscanl` read a file. Each value is read by its type's `input` (6.9), so a type of your own can be in a format.
- **A variant goes where its sum is expected** without its type imported, so `open("x", Write)` needs only `open`.
- **`syscall`** asks the system for something. Only the modules under `std` have it.
- **A name a standard module has** is an error that says what to import when it isn't, and `println`, `printf`, `puts`, `echo`, `scanf`, and `fopen` say which name is meant.

## Why

- **No C in between.** `print` is cherimoya down to one instruction.
- **What a file holds is read a chunk at a time,** and kept in the `File` until a scan uses it.
- **Output that can't be written traps,** as on a full disk, since a program that loses what it printed shouldn't finish as if it hadn't.

Each call is one write, with nothing kept for later, so what's printed is there even when the program traps right after.

## Implementation

- **`src/sema/check/system.hpp`:** the calls it knows, with their inputs and their numbers on each machine. Bytes go as their address and how many there are, so the two always agree.
- **`src/sema/check/scan.hpp`:** works out the record a format reads and the `input` reading each value.
- **`src/codegen/emit/scan.hpp`:** matches each piece and reads each value with `std.io`'s `matchPiece` and `word`, freeing what was read before a value that doesn't match.
- **`src/codegen/emit/system.hpp`:** the instruction, on Linux on x86-64 and ARM64. A build for any other system says it isn't supported yet.

## Tests

`tests/run/printing.moya` and `tests/run/scanning.moya`, where a `# prints:` line is one the program has to print and an `# input:` line one it's given, and `tests/features/io.toya`, which writes a file and reads it back.
