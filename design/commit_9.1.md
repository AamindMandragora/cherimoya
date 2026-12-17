# Commit 9.1: Modules

## The Feature

- **A file is a module,** named by its path from the project's root, `shapes.vec` for `shapes/vec.moya`. It says what others can use at its top, and everything else is its own:

  ```
  export [Vec[x, y], Temp, warm, +];
  ```

  ```
  import [Vec, warm] <- shapes.vec;
  ```

- **Fields are private** unless they're listed with their type, so a type whose fields aren't listed is made and read only by its module's functions.
- **What a type brings with it:** its exported fields, its variants, its exported operators, and its `==`, `cmp`, `partialCmp`, and `default`.
- **The root** is the folder of the nearest `cheri.toml`, or the folder its `root` names. With no `cheri.toml`, it's the file's own folder.

  ```toml
  name = "shapes"
  root = "src"
  ```

- **stdcheri** is the modules under `std`, which come inside cheri. `std.float` is the first, with `isNan` and IEEE 754's comparisons.
- **Diagnostics and traps** in another file say which: `error[S025] at line 1 of src/q.moya`, `trap at line 14 of src/shapes/vec.moya: ...`.

## Why

- **The nearest project file sets the root,** so a module has the same name whichever file is built, and a file on its own still needs nothing.
- **Operators come with their type.** `a + b` has no name to import, and the same two values are equal, and ordered the same way, in every module.
- **No circles.** Top-level bindings are made in the order modules need them, which a circle doesn't have.
- **stdcheri is built in,** so cheri is one file to install, and its library always matches it.

## Implementation

- **`src/source/source.hpp`:** every module's text is in one buffer, with the file being built first, so a span is still two offsets and says which file it's in. Lines are counted from each file's start.
- **`src/modules/program.hpp`:** `Program` reads the project file, follows imports, and puts each module after the ones it imports. `src/std/*.moya` is embedded in cheri when it's built.
- **`src/sema/check/modules.hpp`:** each module has a scope of its own. What it imports is declared there, where its own functions can overload it, except an imported sum's variants, which go in a scope around it so a name of its own hides them. A symbol says which module it's from, and `exported` and `exportedFields` say what others can use.
- **Copies of generics** are checked in the generic's module. `witnesses` holds the modules that asked for one, where the functions its bounds need are found, and a copy that can't be finished until a later module is declared waits for it.
- **Codegen** names another module's functions with its name in front, and puts `cheri_files`, the files' names, in every program. A trap's line carries its file's number in its high half. Debug info has each file.
- **The language server** loads what a document imports, taking the text of a file that's open from the editor, and checks the open files that import one when it changes. Definitions open in the file they're in, where stdcheri's is written to the cache like the prelude.
- **Diagnostics:** S153 to S158 are new, and N020 is narrowed to a module named where a type is used.

## Tests

- **`tests/unit/sema/test_modules.cpp`** has exports, fields, project files, circles, and generics across modules.
- **`tests/features/modules.toya`** runs a program of several files, under valgrind at -O0 and -O3.
- **`tests/features/std_float.toya`** has `std.float`.
- **`tests/unit/lsp/test_lsp.cpp`** has definitions, hover, completion, and rename across files.
- **Error pages** can have several files, with `# in shapes.moya` over each.

## Current Limitations

- **`shapes.Vec`** as a type isn't supported yet (N020).
- **Renaming** works in the file a name is declared in, and doesn't change the files that import it.
- **A type with no `cmp`** can be given one by any module, and a generic type's identity doesn't say which it was made with.
- **`cheri.toml`** holds only `name` and `root`. Dependencies wait for custard.
