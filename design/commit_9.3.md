# Commit 9.3: std.posix, and Functions That Never Finish

## The Feature

- **`std.posix`** gives a program files, folders, and processes by the names POSIX gives them, asking Linux for each directly, on x86-64 and ARM64. No libc is in between:

  ```
  import [open, write, close, Fd] <- std.posix;

  let () -> start -> (code :: i64) {
      let fd <- match (open("notes.txt", [write <- true, create <- true, truncate <- true])) {
          Some[f] -> { f -| }
          None[NotFound] -> { 1 -| start }
          None[_] -> { 2 -| start }
      };
      _ <- match (write(fd, "hello")) { Some[n] -> { 0 -| } None[_] -> { 0 -| } };
      0 -|
  }
  ```

- **Files:**
  - an **`Fd`** is a number the system gave the program, `[number, isClosing <- true]`, closed once nothing owns it
  - `open(path, flags, mode <- 420)` takes an **`Open`** record of booleans, all false by default: `read`, `write`, `append`, `create`, `truncate`, `exclusive`, `isInherited`. `[]` opens a file only to read it.
  - `read(fd, bytes)` reads into a `mut` array, and `write(fd, bytes)` writes. Both give how many bytes moved.
  - `seek(fd, offset, from)` moves where the file is read, `from` being a **`Whence`**, `Start | Current | End`
  - `close(fd)` closes now and says whether it could. It takes the `Fd` as `scoped`, so it can't be used or closed again.
  - `dup2(from, onto)` makes `onto` another number for what `from` has open, as in `dup2(ends.write, stdout)`
  - `pipe()` gives `[read :: Fd, write :: Fd]`
  - `stdin`, `stdout`, and `stderr` are `Fd`s that never close
- **Folders:** `mkdir(path, mode <- 493)`, `rmdir`, `unlink`, `rename(from, to)`, `chdir`, and `getcwd`.
- **Processes:**
  - `fork()` gives a **`Fork`**, `Child | Parent[pid]`:

    ```
    match (fork()) {
        Some[Child] -> { let why <- exec("/bin/echo", arr[arr[i8u]]([arr[i8u]("echo"), arr[i8u]("hi")])); exit(99); }
        Some[Parent[pid]] -> {
            match (wait(pid)) {
                Some[[_, Exited[code]]] -> { printl("exited {code}"); }
                Some[[_, Signaled[signal]]] -> { printl("killed by {signal}"); }
                None[e] -> { printl("couldn't wait: {e}"); }
            }
        }
        None[e] -> { printl("couldn't fork: {e}"); }
    }
    ```

  - `exec(path, args)` runs another program in this one's place, with this one's environment. It gives an `Errno`, since it only comes back when it fails.
  - `wait(pid <- -1)` gives `[pid, status]`, where a **`Status`** is `Exited[code] | Signaled[signal]`
  - `kill(pid, signal)`, `getpid()`, `getppid()`, and `sleep(nanos)`
  - `exit(code)` ends the process now, without anything after it running, drops included
- **Errors by name:**
  - What fails gives a `Maybe` whose `None` holds an **`Errno`**: `NotPermitted`, `NotFound`, `Exists`, `NotEmpty`, `Interrupted`, and the other 16 common ones, by C's names in their docs, or `Other[code]`.
  - Functions that give nothing back, like `close` and `mkdir`, give a `Maybe[[], Errno]`, which 6.12 made possible: `Some` means it worked, and `None[e]` means it didn't.
  - **`Signal`** names 14 signals, like `Kill`, `Terminate`, `Interrupt`, and `Abort`, or `OtherSignal[number]`.
- **`never`:**
  - A function can yield `never` in place of its outputs, `let (code :: i64) -> exit -> io never`, saying it never comes back.
  - A call to one fits anywhere a value is wanted, and what follows it never runs (W001).
  - Its body can't reach its end, and can't yield (S165).
- **std.io's `File` holds an `Fd`,** so a file is closed by `Fd`'s `drop`, the one place that rule lives.
- **The syscall table** (`src/sema/check/system.hpp`) grows from `read`, `write`, `openat`, and `close` to 20 calls. Its new kinds of input include arrays the system writes into, a list of strings, and libc's environment.
- **The std modules check in an editor:** a file that's one of cheri's own std modules, in `src/std/` or the copies in `~/.cache/cheri/std`, is given its `std.X` name, so `syscall` works there.

## Why

- **POSIX names, not new ones.** Whoever has written C, or read a man page, already knows `fork`, `dup2`, and `unlink`. The names only change where C's are cryptic: `Errno`'s variants are words (`NotFound`, not `ENOENT`), with C's name in each one's doc, so a match reads as English, and hovering still finds the man page.
- **No libc.** cherimoya already printed without C (9.2). Every call here is one `syscall`, so what a program does is what its source says, and nothing hides in a library. The one exception is the environment `exec` passes on, which comes from libc's `environ` until 9.4 gives `start` its environment as a value.
- **`Fd` closes itself.**
  - A forgotten close is a leak, which is an error cherimoya catches (4.6), so the file is closed by ownership, like any heap memory.
  - `close` is still there, because a close can fail (on a network file system, a write can fail only then), and a program that cares has to be able to see that.
  - `close` takes `scoped mut`, so it sets `isClosing <- false` before the drop runs, which keeps it from closing a number twice. A number that's been closed can be handed out again by the next `open`, so a double close would close someone else's file.
- **`Open` is a record of booleans, not bit flags.** `[write <- true, create <- true]` says what it does. `O_WRONLY | O_CREAT` is a number that's easy to get wrong, like `O_RDONLY` being 0, so `O_RDONLY | O_WRONLY` isn't `O_RDWR`. The record is turned into flags in one place, `open`'s body.
- **`isInherited` defaults to false.** Every `Fd` is opened with `O_CLOEXEC`, so a program `exec` runs doesn't inherit files it never knew about. A shell's pipe end left open in a child is the classic way a pipeline hangs forever. Asking for inheritance is the rare case, so it's the one that's written.
- **`fork` gives a sum, not a number.** C's `fork` gives 0 in the child, the child's id in the parent, and -1 on failure, and mixing those up is a classic bug. `Some[Child]`, `Some[Parent[pid]]`, and `None[e]` can't be mixed up, and the match has to handle all three.
- **`Status` is decoded.** C's `wait` gives a packed number read with macros (`WIFEXITED`, `WEXITSTATUS`, `WTERMSIG`). `statusOf` unpacks it once:
  - the low 7 bits are the signal, or 0 when it exited
  - bits 8 to 15 are the exit code
- **`exec` yields an `Errno`, not a `Maybe`.** It never comes back when it works, so there's nothing to put in a `Some`.
- **`exit` yields `never`.** Without it, `exit(1)` in a match arm needed a made-up value after it, like `exit(1); 0 -|`. With it, the call is the arm's value, and the checker knows the path ends.
  - `never` was already the type of `-|` and a `repeat { }` with no header. This only lets a function say it.
  - S165 makes the promise real: a body that could finish would make the `unreachable` codegen puts after each call undefined behavior.
- **Fixed arrays for what the system writes.** `pipe`'s two numbers, `wait`'s status, and `sleep`'s time are a fixed size. Making them heap arrays only to hand the system an address would be an allocation for nothing, so the `m`, `n`, and `t` inputs take fixed arrays too (the user: "we only need heap arrays for like resizable stuff").
- **Writable inputs need `mut` elements** (S077), since the system writing an array the program thinks can't change would break what the checker knows about it.

## Implementation

### Lexer and parser

- `never` is a keyword (`TokenKind::KwNever`, `src/lexer/keywords.hpp`), so it can't be a name. Two feature tests that named a function `never` now call it `nope`.
- `parseFunction` (`src/parser/parse/declarations.hpp:95`) takes `never` in place of the outputs' `(…)`, setting `FunctionDecl::isNever` (`src/parser/decl.hpp`).
- The tree-sitter grammar takes `never` there too, with a corpus test.

### Sema

- `outputType` (`src/sema/check/types.hpp:431`) gives `semaNever` for a function that yields `never`.
- **S165** is checked in two places:
  - `checkFunction` (`src/sema/check/functions.hpp:261`): a body whose end can be reached.
  - `-|` (`src/sema/check/stmts.hpp:149`): a yield that targets the function.
- The syscall table (`src/sema/check/system.hpp`) is `{name, inputs, x86, arm64, isNever}`, one letter per input:

  | letter | the input | passed as |
  |---|---|---|
  | `i` | an integer | itself |
  | `b` | bytes the system reads | address, length |
  | `m` | bytes the system writes | address, length |
  | `p` | a path, ending in 0 | address |
  | `n` | C ints (`i32`) the system writes | address |
  | `t` | integers (`i64`) the system reads | address |
  | `l` | a list of strings | address of a null-ended list of addresses |
  | `e` | libc's `environ` | not an argument: loaded from the global |

  The numbers come from `asm/unistd_64.h` (x86-64) and `asm-generic/unistd.h` (ARM64), which differ for every call. ARM64 has no `fork`, `pipe`, `dup2`, `mkdir`, `rmdir`, `unlink`, or `rename`, only the newer calls they're built from (`clone`, `pipe2`, `dup3`, `mkdirat`, `unlinkat`, `renameat2`), so `std.posix` uses those on both.
- `checkSyscall`:
  - strips the `e` letters before counting arguments
  - checks each argument against `systemInputType(letter)`, where fixed arrays are accepted for `m`, `n`, and `t`
  - gives S077 when an `m` or `n` argument's elements aren't `mut`
  - yields `semaNever` for `exit_group`
- `standardNameOf` (`src/modules/program.hpp`) names a file `std.X` when its stem is one of `stdModules` and its folder is `src/std` (`stdSource`, from `src/std/stdlib.hpp.in`) or `~/.cache/cheri/std` (`builtinPath`, moved here from `src/lsp/features.hpp`).

### Codegen

- A function that yields `never` is marked `noreturn` (`setDoesNotReturn`, `src/codegen/emit/functions.hpp:40`).
- After each call to one, `neverAfter` (`src/codegen/emit/calls.hpp:160`) puts an `unreachable` and goes on in a fresh block nothing reaches, so the rest of the expression the call is in still has somewhere to emit to.
- `emitSyscall` (`src/codegen/emit/system.hpp`) walks the letters with a cursor over the arguments:
  - `e` loads `environ`
  - a fixed array passes its address, from `guardedPlace`, and for `m` its constant length
  - `l` calls **`addressList`**, written by the user: it allocates room for each string's address plus a null on the stack, and stores each string's data pointer with `forEach`
  - `exit_group` is followed by `neverAfter`

### std.posix (`src/std/posix.moya`)

- `errnoOf`, written by the user, matches the negative answer against the 21 numbers from `asm-generic/errno-base.h` and `errno.h`, with `Other[code]` for the rest.
- `statusOf`, written by the user, splits `wait`'s status with `& 127` and `(>> 8) & 255`, and names the signal with `signalOf`.
- The helpers `done` and `counted` turn an answer into a `Maybe[[], Errno]` or a `Maybe[i64u, Errno]`.
- `named(path)` adds the 0 a path ends in, and gives `Invalid` for a path with a 0 inside it, which C would quietly cut short.
- Paths are relative to the current folder: every `*at` call is given `atHere`, which is `AT_FDCWD`, -100.
- **The numbers the calls take are named,** private to the module, prefixed by the call that takes them (`openCreate`, `atRemoveFolder`, `cloneSignal`), with C's name in the comment above each, and written in the base Linux's headers use, octal for `O_` flags and modes, hex for `AT_` ones, so each can be checked against the header by eye.
- `fork` is `clone(SIGCHLD, 0, 0, 0, 0)`, which is what `fork` is on Linux.
- `pipe` and `wait` hand the system an `arr[2, mut i32]` and an `arr[1, mut i32]`. `sleep` passes a timespec as an `arr[2, i64]`.

### std.io

- `File` is `[fd :: Fd, held, start, end]`, and `fileOf` takes the `Fd` as `scoped`. `File`'s own `drop` is gone.

## Diagnostics

| code | when |
|---|---|
| S165 | a function that yields `never` can reach its end, or yields |
| S077 | an argument the system writes into (`m`, `n`) has elements that aren't `mut` |

## Tests

- **Parser:** `never` in place of outputs, and as a reserved word, in `test_declarations.cpp`, with the printer round trip.
- **Sema:** `test_functions.cpp`:
  - a `never` function in a match arm and as a body's last call checks clean
  - an empty body, or a yield, is S165
  - `never` isn't a name
- **Run:**
  - `tests/run/posix_files.moya`:
    - writes, seeks, and reads a file
    - makes, moves into, and removes a folder
    - errors by name: `Exists`, `NotEmpty`, and `NotFound`
    - `chdir` and `getcwd`
  - `tests/run/posix_processes.moya`:
    - a child moves its stdout into a pipe with `dup2` and `exec`s `/bin/echo`, and the parent closes its own write end, reads, and waits
    - children that exit with 7, are killed with `Kill`, and abort themselves come back as `exited 7, killed, aborted`
    - `sleep` and `getppid`

  Both run at `-O0` and `-O3` under valgrind.
- **Errors:** `docs/errors/S165.md`'s two examples.
- **Totals:** 552 tests, all passing.

## Current Limitations

- **Linux only,** x86-64 and ARM64. macOS and the BSDs number their calls differently and change them between releases, so they'd go through libc, behind `std.sys`.
- **`exec` passes on libc's environment.** There's no way to give a program a different one until 9.4 makes the environment a value.
- **No `PATH` lookup:** `exec` needs a full path, like `/bin/echo`.
- **`wait` never asks for stopped children,** so a `Status` is never "stopped". Job control will need `WUNTRACED`.
- **Passing an error on is long.** Every path starts with a whole match on `named(path)`. `<-|` (planned) would make it `let bytes <-| named(path);`.
- **A list of strings has to be written `arr[arr[i8u]]([arr[i8u]("echo"), …])`,** since a pack of string literals doesn't become one yet (a papercut).
- **`std.io` and `std.posix` both export `stdin`, `stdout`, and `stderr`,** as `File`s and `Fd`s. A program can only import one set until imports can be renamed.
- **Signals can be sent, but not caught** (after 7.1).
