# Commit 6.13: Passing a None On, with `<-|`

## The Feature

- **`<-|` binds a `Some`'s value, and passes a `None` on** to whoever called the function it's in:

  ```
  # before
  let bytes <- match (named(path)) { Some[b] -> { b -| } None[e] -> { (None <- [e]) -| open } };

  # after
  let bytes <-| named(path);
  ```

  It's `<-` and `-|` at once, and a value does exactly one of the two: a `Some` binds, and a `None` yields.
- **It works wherever `<-` does:**

  ```
  let h <-| half(n);              # a let
  let [a, b] <-| pair();          # with a pattern, or a type: let h :: i64 <-| half(n);
  t <-| half(h);                  # an assignment
  total +<-| parse(line);         # every compound, which adds the Some's value
  _ <-| close(fd);                # a Maybe[[], E], which `_ <-` refuses (S128)
  ```

- **A `None` always leaves the function,** wherever the `<-|` is: in a loop, in an arm, in a block.
- **The `None` has to fit the `Maybe` the function yields:**
  - one with no reason, from a `Maybe[T]`, passes on into a `Maybe[U]`
  - one with a reason, from a `Maybe[T, E]`, passes on into a `Maybe[U, E]` as it is
  - or into a `Maybe[U, F]`, made into an `F` by a `fromError`:

    ```
    let (e :: Errno) -> fromError -> (r :: IoError) {
        match (e) { NotFound -> { NotFound -| } Denied -> { Denied -| } _ -> { (Other <- [code <- errnoNumber(e)]) -| } } -|
    }
    let (path :: arr[i8u], mode :: Mode) -> open -> (f :: Maybe[File, IoError]) {
        ...
        let fd <-| open(path, flags);    # std.posix's, whose Errno becomes an IoError
        fileOf(fd) -|
    }
    ```

  - a reason is never lost, and one is never made up (S168)
- **`ErrorExpressible[T, E]`,** a new prelude protocol, is what a `fromError` follows, so a generic can ask for one: `let [E, T :: ErrorExpressible[E]] (e :: E) -> lift -> (r :: T) { fromError(e) -| }`.
- **In `start`,** a `None` writes its reason to stderr and ends the program with an exit code:

  ```
  let () -> start -> (code :: i64) {
      let f <-| open("/nope/x", Read);   # error: NotFound, exit 1
      ...
  }
  ```

  - The code is the reason's variant's place in its sum, counting from 1, since 0 is success. `NotFound`, `IoError`'s first variant, is 1, and `Big[n <- 1000]` in `Odd | Big[n]` is 2.
  - A `None` with no reason writes `error: None`, and a reason that isn't a sum writes its value. Both exit with 1.
- **The errors:**
  - S166: `cherimoya expected a Maybe after '<-|', got 'i64' instead`
  - S167: `cherimoya requires 'b' to yield a Maybe to pass a None on with '<-|', please match it instead, since 'b' yields 'i64'`, and, outside a function, `cherimoya requires '<-|' to be in a function, please match it instead, since a None here has nowhere to go`
  - S168, in two directions:
    - `cherimoya requires this None to have a reason to pass it on to 'c', please match it and give one, since 'c' yields 'Maybe[i64, Why]'`
    - `cherimoya requires 'd' to yield a Maybe with a reason to pass this None on, please match it instead, since its 'Why' would be lost`
  - S169: `cherimoya requires a 'fromError' that makes 'Other' from 'Why' to pass this None on, please define 'let (e :: Why) -> fromError -> (r :: Other)'`
- **Every match that only passed a None on is now a `<-|`:**
  - `std.posix`'s seven `named(path)` matches, and its seven `answer < 0` checks, through a new `answered`, which `done` and `counted` are built on
  - `std.io`'s `open`, which was a second copy of posix's `open` and is now posix's, through a `fromError`
  - the `posix_files` and `posix_processes` run tests, whose matches had made up values like `i64u(0)` for errors
- **`errnoNumber(e)`,** exported by `std.posix`, gives C's number for an `Errno`, the reverse of `errnoOf`, which `std.io`'s `fromError` uses for `Other[code]`.
- **A bare variant picks its overload:** `open("a", Write)` works where `open` has several functions, even when `Mode` isn't imported, since `Write` is tried against each function whose input is a sum that has it.

## Why

- **Maybe is the only error handling, and it can't be ignored, so passing an error on has to be short** (user, 2026-12-24). `std.posix` showed it: every function that takes a path started with the same 90-character match. The user turned down a `try` keyword and `x else { ... }` before this, and found a postfix `?` "less bad but bad".
- **`<-|` and not `<-?`.** It reuses the two arrows that already mean what it does, `<-` to bind and `-|` to yield. There's no ambiguity in doing both, since "no point in saving a variable and returning the value", as the user put it, so a value does one or the other.
- **It always leaves the function.** Plain `-|` yields from the innermost scope, but passing an error on means giving it to the caller, so that's what `<-|` always does. Naming a scope, `<-|(match) m`, was considered and judged "doing too much".
- **It's checked as the match it stands for** (the user: "<-| is syntax sugar anyways so may as well reuse the logic we have"). Everything that makes leaving a function safe is keyed by the `YieldStmt`: which bindings are freed on the way out (`sema.dropsAt(&yield)`), the temporaries, ownership's control-flow graph, and the jump to the function's exit. A `<-|` that's really a match with a real `-|` inside gets all of it, with no new path through ownership or codegen. The run test holds a heap string across two `<-|`s and leaves by each, under valgrind.
- **Conversion now, through a protocol** (user). A typed reason can only go to a caller with the same type of reason unless there's a way to convert, and `fromError` follows 6.10's `fromInt` and `fromFloat`: a function a type opts in with, named for what it makes the type from. Writing the conversion at each use, `<-|(toIoError)`, was "doing too much too". `from`, Rust's name, was set aside, since it's general enough to be defined for conversions that aren't errors, which `<-|` would then pick up.
- **A reason is never lost or made up** (user, for S168). Passing a `None[Why]` into a `Maybe[T]` would throw `Why` away without anything saying so, the one thing Maybe exists to prevent. Making a `None` with no reason into a `None[E]` with a `Default` was considered, and dropped, since it invents an error.
- **`start` exits with a code, and prints by default** (user: "since errors are part of an enum anyways they should have some ordering", and "we should default print"). A script that fails says why to whoever's reading, and says which failure to whatever ran it, which is how cherish will tell failures apart. 0 is success, so the first variant is 1.
- **The arms' names can't clash.** What the arms bind is named `<-|`, which no program can write, so it never shadows or is shadowed by a name of the program's.
- **A bare variant with overloads.** `std.io`'s `open` now calls `std.posix`'s, so its scope has both, and exports carry what a module imported along with what it declared (9.1). With two `open`s, nothing told `Write` which sum it was. A bare variant was already tried against each function when its name was in scope (`isVariantName`), and now it's tried when any function's input is a sum that has it.

## Implementation

### Lexer

- `<-|` is `TokenKind::PassOn`, a flow token like `-|` (`src/lexer/operators.hpp:58`).
- Every compound `X<-` gets an `X<-|`, `TokenKind::CompoundPassOn`, with the same base operator (`src/lexer/operators.hpp:132`).
  - That's 81 more, so the table holds 295 operators.
  - `<-|` was never a valid sequence before, since `|` can't start an expression, so nothing that lexed before lexes differently.

### Parser

- `LetStmt` and `AssignStmt` get `isPassing` (`src/parser/stmt.hpp`), set by `parseLet` (`src/parser/parse/stmts.hpp:69`) and the assignment branch of `parseStmt` (`src/parser/parse/stmts.hpp:315`).
- `Parser::passed` (`src/parser/parse/stmts.hpp:39`) wraps the value in a `MatchExpr` with no arms and `isPassing` set. Sema gives it its arms, since which arms it needs depends on types.
- The AST dump and the printer test print a passing statement's subject after `<-|`, so it round-trips.
- A construction yielded right after an assignment, `x <- [e] -|`, is P064's mistake, and isn't checked for after a `<-|`.

### Sema (`src/sema/check/passing.hpp`)

- **`passingOf`** (line 6), written by the user, decides how a `None` is passed on, as a `PassKind`:

  | the given Maybe | the function | `PassKind` |
  |---|---|---|
  | not a Maybe | | S166, `Invalid` |
  | | none around it | S167, `Invalid` |
  | | `start` | `Exit` |
  | | yields no Maybe | S167, `Invalid` |
  | no reason | no reason | `Bare` |
  | one has a reason, the other not | | S168, `Invalid` |
  | reason `E` | reason `E` | `Same` |
  | reason `E` | reason `F`, with a `fromError` from `E` to `F` | `Converted` |
  | reason `E` | reason `F`, with none | S169, `Invalid` |

  The function is the innermost `TargetKind::Function` on `targets`. A `fromError` matches when its one input, unviewed, is `E` and it yields `F`, among `scope->lookupFunctions("fromError")`.
- **`makePassingArms`** (line 57) builds the two arms once `checkMatch` knows the subject's type (`src/sema/check/matches.hpp:278`). It returns false where `passingOf` said `Invalid`, and the match is then poisoned, so nothing else reports on it.
  - `Some[<-|] -> { <-| -| }`, or `Some -> { }` for a `Maybe[[], E]`.
  - `None[<-|] -> { (None <- [<-|]) -| f }`, with `fromError(<-|)` for `Converted`, and `None -> { None -| f }` for `Bare`.
  - Each node is given a zero-length span at the end of the subject, so a cursor is never inside one, and anything reported about them points at what's passed on.
- **`exitBlock`** (line 108) builds `start`'s `None` arm:
  - `_ <- syscall("write", 2, "error: {<-|}\n");`
  - then `match (<-|) { V0[_] -> { 1 -| } V1 -> { 2 -| } ... } -| start`, one arm per variant with a `_` for each thing it holds, or `1 -| start`
  - The code's digits live in `exitCodes`, a deque, so the literals' `string_view`s stay valid.
- **The `syscall`** is allowed outside std when it's one `exitBlock` made, which `madeSyscalls` records (`src/sema/check/system.hpp:39`).
- **`std.text` comes along** with a `<-|`, since the reason is shown in a string. `importedBy` counts `PassOn` and `CompoundPassOn` among the tokens that show something (`src/modules/program.hpp:167`).
- **`ErrorExpressible`** is in the prelude (`src/prelude/prelude.moya:120`), and a lang item (`src/sema/check/lang.hpp:10`), so a program can bound by it.
- **`chooseOverload`** tries a bare variant against each function whose input is a sum that has it, through `isTheirVariant` (`src/sema/check/calls.hpp:588`).

### Codegen

- Nothing new. A passing match is a match, and its `-|`s are yields.

### Language server

- What the arms bind isn't written, so it gets no type hint (`src/lsp/features.hpp:767`). The `fromError` call they make gets no argument hint either, since its argument's span is empty (`src/lsp/features.hpp:780`).

### Tree-sitter

- `<-|` is an arrow of `letStatement` and `assignmentStatement`, and every `X<-|` is a compound (`tree-sitter/grammar.js`).
- `src/scanner.c` builds the same table as the lexer, so it adds `<-|` and each `X<-|` in the same order, and `MAX_OPERATORS` goes from 256 to 512.
- A corpus test parses all five forms.

### std

- **`std.posix`:**
  - `answered(answer)` gives a syscall's number, or the `Errno` for it
  - `done` and `counted` are each a `<-|` of it
  - every `named(path)` and `answer < 0` match is a `<-|`
  - `errnoNumber` is the reverse of `errnoOf`, made from its table
  - `exec` keeps its two matches, since it yields an `Errno` and not a `Maybe`
- **`std.io`:**
  - `open` makes an `Open` from the `Mode`, `<-|`s `std.posix`'s `open`, and gives `fileOf(fd)`
  - its `fromError` names `NotFound`, `Denied`, `IsFolder`, and `Full`, and gives `Other[code]` for the rest
  - a path with a 0 inside is now `Other[code <- 22]`, `Invalid`, where it was `NotFound`, which `tests/features/io.toya` now says

## Diagnostics

| code | when |
|---|---|
| S166 | what's after `<-|` isn't a `Maybe` |
| S167 | the function a `<-|` is in doesn't yield a `Maybe`, or it isn't in one |
| S168 | a `None` with no reason passed on where one's needed, or one with a reason where it would be lost |
| S169 | the reasons differ, and no `fromError` makes one from the other |

## Tests

- **Lexer:**
  - `<-|`, `+<-|`, and `<<<-|` each lex as one token
  - every generated compound is an `X<-` or an `X<-|` pointing at its base
- **Parser:** a `let`, a `let` with a pattern and a type, an assignment, `_ <-|`, and `+<-|`, in `test_statements.cpp`, and three of them round-trip in `test_printer.cpp`.
- **Sema:**
  - `test_functions.cpp`, "passing a None on with <-|":
    - every form
    - a written type that fits and one that doesn't
    - `Bare`, `Converted`, and `start`
    - a `<-|` in a loop's arm
    - S166, S167 for both its cases, S168 for both directions, and S169
    - a generic bounded by `ErrorExpressible`
  - `test_modules.cpp`: `open("a", Write)` with `open` overloaded and `Mode` not imported, and a misspelled variant still reported.
- **Language server:** `let h <-| half(n)` gets only `:: i64`, in `test_lsp.cpp`.
- **Run:**
  - `tests/run/passing.moya` exits with 2. It checks:
    - the same reason through a `let` and `+<-|`
    - `_ <-|` of a `Maybe[[], E]`
    - a `fromError` conversion
    - a heap string held across two `<-|`s and freed on each way out
    - `start`'s exit code for a sum's second variant
  - `posix_files` and `posix_processes` are rewritten with `<-|`. In `posix_processes`, `ended` yields a `Maybe[Status, Errno]`, and the child's two calls still ignore their errors, since passing one on from a child would go on running the parent's code.
- **Errors:** S166 to S169's docs, each wrong example reporting exactly its code.
- **Totals:** 559 tests, all passing.

## Current Limitations

- **A generic's reason doesn't convert.** In `[E, T :: ErrorExpressible[E]]`, a `<-|` of a `Maybe[U, E]` in a function yielding a `Maybe[V, T]` is S169, since `passingOf` looks for a `fromError` written for those types, not one a bound promises.
- **`start`'s printing can't be turned off.**
- **Exit codes past 255** wrap, since only the low 8 bits reach the parent. A sum with 255 variants or more gives codes that collide.
- **A `None` from the child of a `fork`** is passed on like any other, which goes on running the parent's code in the child. Nothing warns about it.
- **S128's fix** still writes a match for `_ <- close(fd);`, where `_ <-| close(fd);` would often be what's meant.
- **Zed doesn't color `<-|` yet,** since its grammar is pinned to 9.3's commit (`editors/zed/extension.toml`), which doesn't have the token. The pin moves once this is committed.
