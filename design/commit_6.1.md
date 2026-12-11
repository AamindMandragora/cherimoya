# Commit 6.1: Type Definitions, Records, and Construction

## The Feature

- **Three kinds of type definition are built:** newtypes, refinements, and products.

  ```
  type NodeId <- i64u;
  type Percent <- i64 {p : 0 <= p <= 100};
  type Point <- [x :: f64, y :: f64 <- 0.0];
  type Pos <- [x :: i64, y :: i64] {p : p.x >= 0 && p.y >= 0};
  type Tree <- [value :: i64, children :: arr[Tree]];
  ```

- **A newtype** keeps its base's operators, so `NodeId + NodeId` is a `NodeId`, but it never mixes with its base. `NodeId(3)` and `i64u(id)` convert both ways, at no cost. A literal where a `NodeId` is expected is one, `let n :: NodeId <- 3;`.
- **A refinement** flows into its base freely, and its operators give the base, so `Percent + i64` is an `i64`. A value flowing in is checked at run time, wherever it does: a binding, an argument, a yield, an assignment, a pack's element, and a conversion, `Percent(x)`. `p +<- 1` on a `mut Percent` is checked once it's written.
- **A product** is a newtype over a record, which only ever matches itself, with defaults for its fields and an optional invariant.
- **Records** are named packs, `[x <- 1.0, y <- 2.0]`, typed structurally as `[x :: f64, y :: f64]`, where field order counts. A record converts to and from a tuple, or an array, of the same types in the same order, where a type asks for it.
- **Fields** are read and written by name, `p.x` and `p.x <- 1.0`, or by position, `p[0]`, with the same `mut` rules as a tuple's parts.
- **Construction** names fields in any order, or none, and takes defaults for the ones it leaves out:

  ```
  let a <- Point <- [x <- 1.0];
  let b <- Point <- [3.0, 4.0];
  let c :: Point <- [y <- 5.0, x <- 6.0];
  ```

- **Record patterns** say what each field matches with `->`, and name every field, in any order, or end with `...`, in `match` and in `let`:

  ```
  match (p) {
      [x -> 0, y -> 0]   -> { 0 -| }
      [x -> 0, ...]      -> { 1 -| }
      [x -> px, y -> py] -> { px + py -| }
  } -|
  let [count -> n, ...] <- bag;
  ```

- **Predicates hold after every write.** A refinement's predicate and a product's invariant are checked where a value is made, and again after every write into a value that has one:
  - an assignment to a field, `p.x <- -1`;
  - a write through a view of part of it, from a `let`, a pattern, a loop, or a call that yields a view;
  - a write in a function the part is lent to, where the trap points at the line of that write: `trap at line 4: 'p' isn't a Pos, since it doesn't hold 'p.x >= 0 && p.y >= 0'`.
- **A type can hold itself** through a handle, `arr[Tree]` or `ptr[Tree]`, and is laid out, copied, freed, and shown in gdb all the way down.
- **Definitions go anywhere a function can,** and are hoisted the same way. Types and values are named apart.

## Why

- **Field order counts.** A record is laid out in the order its fields are written, so two orders are two layouts. Keeping them distinct is what lets a record and the tuple of its types be the same bytes, so converting between them costs nothing.
- **Newtypes inherit operators.** A `NodeId` is still a number, and making every newtype restate `+` would make them too costly to use. Without subtyping, inheriting can't leak a `NodeId` into an `i64u`, and protocols will let a newtype override or delete what it inherits.
- **Refinements give their base.** `Percent + Percent` can leave `[0, 100]`, so the result is an `i64`, which is checked again only if it flows back into a `Percent`.
- **Defaults only in definitions.** A record written anywhere else is only its shape, which two records with different defaults would share, so a pack leaving a field out wouldn't know which default to take.
- **Record patterns use `->`.** `<-` always flows a value into what's on its left, and `[x <- 0]` would read as giving `x` a value, when a pattern's field flows the other way, into what it matches. `->` already flows forward, from inputs into a body and from a pattern into its arm, so `[x -> px]` reads as `x`'s value going into `px`. Construction keeps `<-`, so a value and a pattern of the same record are told apart at a glance, and each is reported with a fix when written the other way.
- **Record patterns name every field, or say `...`.** Otherwise a field added to a type later would be matched with anything without anyone saying so.
- **Rechecking at the write, not later.** A predicate is only useful if it always holds, and the line that breaks it is the one worth reporting. Checking after the call returns would point at the call, not the write, so a view carries what it's inside of with it, into any function it's passed to.

## Implementation

### Types

- **`NamedSemaType`** in `src/sema/type.hpp` has a name, a form (newtype, product, or refinement), a base, its declaration, the binder and predicate of a refinement or invariant, and its symbol. It's never interned, so each definition is its own type.
- **`structural`** follows named types to what they're made of, and `unrefined` strips only refinements. `asInt`, `asTuple`, `asHandle` and the other casts see through named types, while identity, `==` and `isWidening`, keeps them distinct.
- **A record** is a `TupleSemaType` with `names`, interned by `recordType(elements, names)`, so a one-field record is still a record.
- **`holdsAddress`** stops at a named type it has already visited, so it ends on a type that holds itself.

### Parser

- `p.x` without a call is an `IndexExpr` with a `field`, so a field is a place wherever an index is. A `MemberExpr` with an object is always a method call.
- A record field takes `<- default`. A pack whose named elements end with a bare `...` sets `hasRest`, on `PackExpr` and on `PackPattern`.
- A pack element's name can be followed by `->`, which sets the element's `isMatched`. `toPattern` reports a record pattern's field named with `<-` (P063), and `checkPack` reports a value's named with `->` (S122), and each still takes it the way it was meant.
- `toPattern` never reads a field as a variant.

### Sema

- **`hoistTypes`** declares every type name in a scope first, as a symbol of kind `Type`, then resolves each base, then reports a type that holds itself without a handle (S109) before assigning any base, so `structural` always ends.
- **`checkTypeDecl`** checks a predicate, and a product's defaults, as their own function, which can read only what's outside every function (S112).
- **`isWidening` and `isCompatible`:** a refinement flows into its base, a newtype or product only matches itself, and records convert to and from tuples and arrays of the same elements, but to other records only with the same names. A base flowing into a refinement records the check in `refinementChecks`, keyed by the expression that flows.
- **`adopted`** gives a literal or a pack checked against a newtype or a product that type, and records the invariant of a product that has one.
- **`checkNamedConversion`** checks `NodeId(3)`, `Percent(x)` and `Point([...])`. **`checkConstruct`** checks `T <- [...]`, with S116, S117 and S118 for what isn't a type made of parts.
- **`checkNamedPack`** places each named value in the record expected, records the defaults for the fields it leaves out in a `PackLayout`, and reports S113, S114 and S115. With no record expected, a named pack makes its own.
- **`checkField`** reads a record's field, and a method named without its call is S068, as before.
- **`recordParts`** gives the field each element of a record pattern takes apart, for `let` and `match`, with S111, S113 and S119. Coverage reads the positions through a callback and treats the fields a pattern leaves out as `_`.
- **`invariantObjects`** lists what a place is inside of whose type has a predicate. An assignment records those, and the place itself for `op<-` on a refinement, which `p +<- 1` now allows.
- **S121:** a type's name and a pack after it, given as a named argument, were meant as a construction, which is reported once and passed on as the argument it was meant to be.
- **S033** is no longer reported for a match whose patterns already have errors.

### Codegen

- **Layout:** a named type is laid out like its structure. A record, or tuple, whose parts share a type is an array of them, so it's the same as `arr[N, T]`. `partAt` takes a part's address either way.
- **Fields** are `partAt` on the record's address. **Named packs** run their values in the order they're written and put each in its field, with defaults filling the rest. A construction is its pack, and a conversion into a named type is its value.
- **Predicates** are each a function, `Name.holds`, defined after every other function, which takes the value's address. `checkRefinement` calls it and traps.
- **Guards:** a guard is a record of an object's address, its `holds` function, the trap's message, the next guard out, and another chain to join. `guardedPlace` finds a place and builds the chain for what it's inside of, from addresses `placeAddress` keeps while it finds the place. Then:
  - every view keeps its chain in a slot beside its own;
  - every view input of a function with a body takes one more hidden argument, after the rest, with its argument's chain;
  - a call that yields a view joins its view arguments' chains, each with the argument itself;
  - after a write, `cheri.guards` walks the chain from the place's root and traps at the write's line.

  An extern keeps the C ABI and has its arguments' chains checked when it returns.
- **Copies and drops** of a named type that owns something are functions of their own, `Name.copy` and `Name.drop`, so a type that holds itself is a function that calls itself.
- **Comparisons** compare a refinement as its base.

### Debug Info

A named type is a typedef of its structure, declared first as a replaceable type, so a type that holds itself can name itself. Record members have their fields' names, and the gdb printers show a record as `{x = 1.5, y = 2.5}`.

### Language Server

A type definition is a symbol of kind `Type`, with a use wherever the type is named, constructed, or called. Hover shows the definition, and definition, references, and the outline work for types. Rename keeps types and values apart, completion lists types as structs, and semantic tokens color them as types.

### Tree-sitter

`recordField` takes a default, `packPattern` takes named patterns ending in `...`, and a named pattern is written with `->` and can be a typed name. With `<-` no longer starting a named pattern, `let [x <-` reads as a generic parameter's default or an expression, and the conflicts that told it from a named pattern were no longer needed, so the generator's list is shorter by twelve. Zed highlights a construction's target as a type.

### Diagnostics

- **New:**
  - S109: a type holds itself only through a handle
  - S110: a field's default is in a type definition
  - S111: a record's fields have distinct names
  - S112: a type's predicate and defaults read only what's outside every function
  - S113: a field is one the record has
  - S114: a pack's values are all named or all unnamed
  - S115: every field of a record has a value
  - S116: a type is defined to use it
  - S117: a construction's target is a type
  - S118: a type that isn't made of parts is made by calling it
  - S119: a record pattern names every field or ends with `...`
  - S120: `...` after named values is a record pattern's
  - S121: a construction in an argument goes in parentheses
  - S122: a field's value is given with `<-`
  - P063: a record pattern names a field with `->`
  - N040: generic types
- **Narrowed:** N019 to sums, enums, and protocols, and N027 to constructing a variant.
- **Retired:** N001 (types that aren't built in), N006 (record types), N022 (fields), and N023 (named packs).
- **Changed:** S038 says "fields" for a record, and N033 says "a field". P009 is reported only for a key that isn't a name.

## Tests

- **`tests/unit/sema/test_sema.cpp`:**
  - "Sema: type definitions" checks newtypes, refinements, records, conversions, the codes for fields and definitions, and writing a field.
  - "Sema: construction and record patterns" checks construction, S116 to S122, record patterns in `let` and `match`, and their coverage, with a witness written with `->`.
  - "Sema: unsupported forms" uses a sum and a generic definition.
- **`tests/unit/parser/test_parser.cpp`** checks record patterns with `->` and `...`, P063 for one written with `<-`, a value written with `->`, and that a field in a pattern is an error rather than a variant.
- **`tests/unit/lsp/test_lsp.cpp`:** "LSP: type definitions" checks hover, definition, references, rename, and the outline for types.
- **`tests/features/records.toya`** (18 tests) runs:
  - newtypes and refinements, and records with their conversions;
  - construction with defaults, and a product that owns memory;
  - invariants, with traps for a value made broken, a nested write, an outer invariant, a lent field, a viewed field, a yielded view, and a matched name;
  - record patterns, and a tree.
- **`tests/debug/records.moya`** prints a record, a tree, a newtype, and a refinement in gdb.
- **The grammar corpus** gets "Field defaults" and "Record patterns".
- **Totals:** 434 tests with 0 failures, which includes:
  - every feature test, 277 of them, under valgrind at -O0 and -O3;
  - 14 debug programs;
  - the grammar's corpus.

## Current Limitations

- **Sums, enums, and protocols** are N019, and generic definitions are N040, until 6.2 and 6.3. Variants can't be constructed yet (N027).
- **Overriding or deleting** what a newtype inherits waits for protocols.
- **Predicates are checked at run time** until Z3 proves them in 8, so a check runs even where it can't fail.
- **Guards cost a hidden argument** for every view input, and a null check on every write through a view, even where nothing has a predicate.
- **Moving an owning field out** of a record is N033 until `take`.
- **Fields** have no hover or go to definition of their own in the language server.
- **A record orders** only once `Ord` arrives with protocols. It compares with `=` and `==`, element by element.
