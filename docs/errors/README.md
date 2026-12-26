# Error Codes

Every rule cherimoya checks has a code, and `cheri guide <code>` explains it. A code is a letter for where it's reported and a number. Codes are given in order and never reused.

| Letter | Reported by |
|---|---|
| `L` | the lexer |
| `P` | the parser |
| `S` | sema |
| `W` | a warning, from any stage |
| `N` | a feature that isn't built yet |

| Code | Rule |
|---|---|
| [L001](L001.md) | A number's digits have to be digits of its base |
| [L002](L002.md) | A string or character literal has to be closed |
| [L003](L003.md) | An escape has to be one of the escapes a literal holds |
| [L004](L004.md) | A \u{...} escape has to name a Unicode scalar value |
| [L005](L005.md) | A literal's characters have to be UTF-8 |
| [L006](L006.md) | A character literal holds exactly one character |
| [L007](L007.md) | Every character outside a literal has to start a token |
| [L008](L008.md) | Touching operators need whitespace when one is a flow token, a pipe, a compound, or an extra operator |
| [L009](L009.md) | A value in a string goes between one pair of braces, on one line |
| [P001](P001.md) | An argument list is written 'f(a, b)' |
| [P002](P002.md) | An empty pack is written '[]', not '()' |
| [P003](P003.md) | A bare operator in parentheses is only a fold's reducer |
| [P004](P004.md) | A tuple is a pack in brackets, not a list in parentheses |
| [P005](P005.md) | An annotation is written '(value :: Type)' |
| [P006](P006.md) | A parenthesized expression is closed with ')' |
| [P007](P007.md) | A fold is written '(reducer, seed)[xs]' |
| [P008](P008.md) | An exclusivity marker on a negative bound is written '< -1', not '<-1' |
| [P009](P009.md) | A map is a pack of pairs, not 'key -> value' |
| [P010](P010.md) | A comprehension's clauses are joined with '&&' |
| [P011](P011.md) | A comprehension's head is a plain expression |
| [P012](P012.md) | A comprehension is written '[head : clauses]' |
| [P013](P013.md) | A pack is written '[a, b]' |
| [P014](P014.md) | A range has one '...', at most two values before it and one after, and a bound |
| [P015](P015.md) | A range's elements are unnamed |
| [P016](P016.md) | An exclusivity marker goes only on a range's endpoints |
| [P017](P017.md) | Generic arguments are written 'Name[A, B]' |
| [P018](P018.md) | A refinement is written 'T {predicate}' |
| [P019](P019.md) | A parameter list is written '(name :: Type, name :: Type)' |
| [P020](P020.md) | A closure is written '(params) -> (outputs) { body }' |
| [P021](P021.md) | A pattern is a literal, a name, _, a variant, a pack, a range, or a set-builder |
| [P022](P022.md) | A statement ends with ';' |
| [P023](P023.md) | A binding has an initializer |
| [P024](P024.md) | A wit statement is written 'wit {predicate};' |
| [P025](P025.md) | An assert is written 'assert (condition);' |
| [P026](P026.md) | A match's equality is '=' or '==' |
| [P027](P027.md) | A match is written 'match (subject) { arms }' |
| [P028](P028.md) | A match arm is written 'pattern -> { body }' |
| [P029](P029.md) | A subjectless match's arms are '(condition)' or '_' |
| [P030](P030.md) | A loop is written 'repeat (binder) <- source wit {invariant} { body }' |
| [P031](P031.md) | Generic parameters are written '[T :: Bound <- Fallback]' |
| [P032](P032.md) | A function is written 'let (inputs) -> name -> (outputs) { body }' |
| [P033](P033.md) | A sum's variant is a name with an optional payload |
| [P034](P034.md) | A type definition is written 'type Name <- definition;' |
| [P035](P035.md) | A protocol is written 'type Name <- [let ..., let ...];' |
| [P036](P036.md) | An export or import list is written '[Name, Name[field]]' |
| [P037](P037.md) | An import names its module as 'import [items] <- module.path;' |
| [P038](P038.md) | An attribute is written '@name(args)' |
| [P039](P039.md) | A handle is written 'arr[T]', 'arr[size, T]', or 'ptr[T]', with a type for what it holds |
| [P040](P040.md) | An address type takes only the type it names, 'addr[T]' |
| [P041](P041.md) | A record type is written '[name :: Type, name :: Type]' |
| [P042](P042.md) | A tuple type is written '[A, B]' |
| [P043](P043.md) | A type goes where a type is expected |
| [P044](P044.md) | A block is written '{ statements }' |
| [P045](P045.md) | The left side of an assignment is a place |
| [P046](P046.md) | Conditional flow is a match, since there is no 'if' |
| [P047](P047.md) | A piped method is written 'x |> .method' |
| [P048](P048.md) | An expression goes where an expression is expected |
| [P049](P049.md) | A closure's captures are unnamed |
| [P050](P050.md) | Index arguments are unnamed |
| [P051](P051.md) | A field access is written 'value.field' |
| [P052](P052.md) | Construction builds from a pack, 'T <- [...]' |
| [P053](P053.md) | Operators on one level with different or no associativity need parentheses to mix |
| [P054](P054.md) | '|>' and '<|' need parentheses to mix |
| [P055](P055.md) | A range is written in brackets |
| [P056](P056.md) | A for-each loop is written 'repeat (x) <- xs' |
| [P057](P057.md) | A counting loop goes over a range |
| [P058](P058.md) | A while loop is written 'repeat (condition)' |
| [P059](P059.md) | A loop's binder and its source are joined by '<-' |
| [P060](P060.md) | A loop is left with '-| repeat' |
| [P061](P061.md) | A loop goes on to its next pass with a yield to its binder or its header |
| [P062](P062.md) | A slice is written 'xs[a, ..., <b]' |
| [P063](P063.md) | A record pattern names a field with `->` |
| [P064](P064.md) | A yielded construction goes in parentheses |
| [P065](P065.md) | A variant's payload is matched in brackets |
| [P066](P066.md) | A type's arguments go in brackets |
| [P067](P067.md) | A value in a string is one expression |
| [S001](S001.md) | An index has to be unsigned |
| [S002](S002.md) | A top-level binding can't be moved |
| [S003](S003.md) | Only an owner can move what it holds |
| [S004](S004.md) | An array's size has to be known when the program compiles |
| [S005](S005.md) | Only an array or a pointer can be unscoped or scoped |
| [S006](S006.md) | An address names what a pointer points at |
| [S007](S007.md) | A condition has to be a bool |
| [S008](S008.md) | Every input and output has a type |
| [S009](S009.md) | Tests go in a .toya file |
| [S010](S010.md) | `@test` goes on a function |
| [S011](S011.md) | A `@test` takes `traps` and `timeout`, named, each once |
| [S012](S012.md) | `traps` is a string and `timeout` a whole number of seconds above 0 |
| [S013](S013.md) | Only inputs have defaults |
| [S014](S014.md) | Every path through a scope that yields a value has to yield one |
| [S015](S015.md) | A view is of a place |
| [S016](S016.md) | An uninitialized binding has a type |
| [S017](S017.md) | An uninitialized binding owns nothing |
| [S018](S018.md) | An uninitialized binding is mutable |
| [S019](S019.md) | A binding holds a value |
| [S020](S020.md) | A view or an address is only made in a function |
| [S021](S021.md) | An address is of a place |
| [S022](S022.md) | An address is never mut |
| [S023](S023.md) | A view writes only what its place can write |
| [S024](S024.md) | A top-level binding can't be unscoped |
| [S025](S025.md) | A value has the type its place expects |
| [S026](S026.md) | A function that yields a view yields a view of one of its inputs |
| [S027](S027.md) | A function that yields an address yields one of its inputs' |
| [S028](S028.md) | A yield is inside a function or scope |
| [S029](S029.md) | A yield's target is a function or scope around it |
| [S030](S030.md) | A function's yields have its output's type |
| [S031](S031.md) | Every yield to one scope has the same type |
| [S032](S032.md) | A pattern has the subject's type |
| [S033](S033.md) | A match covers every value when a missing case would matter |
| [S034](S034.md) | Only an owner can replace what it holds |
| [S035](S035.md) | A value is used or discarded |
| [S036](S036.md) | A name is declared before it's used |
| [S037](S037.md) | A nested function can't use the locals of the function around it |
| [S038](S038.md) | Only mutable elements can be assigned |
| [S039](S039.md) | Only a binding can be assigned |
| [S040](S040.md) | Only a binding declared mut can be assigned |
| [S041](S041.md) | A fool literal has to be from 0 to 1 |
| [S042](S042.md) | An integer literal has to be exact in the float it stands for |
| [S043](S043.md) | An integer literal has to fit in its type |
| [S044](S044.md) | A float literal has to fit in its type |
| [S045](S045.md) | A character literal has to be ASCII |
| [S046](S046.md) | A string of chars has to be ASCII |
| [S047](S047.md) | An operator only takes the types it works on |
| [S048](S048.md) | Only a signed or wrapping integer can be negated |
| [S049](S049.md) | Both sides of an operator have the same type |
| [S050](S050.md) | A conversion's value is unnamed |
| [S051](S051.md) | A conversion takes one value |
| [S052](S052.md) | A fool becomes a bool only by a cutoff |
| [S053](S053.md) | A conversion is between kinds of values that convert |
| [S054](S054.md) | An array's length is an integer |
| [S055](S055.md) | A run-time array length is unsigned |
| [S056](S056.md) | Making an array or a handle takes the values its kind takes |
| [S057](S057.md) | An array made without a fill needs elements with a default |
| [S058](S058.md) | An uninitialized array's elements own nothing |
| [S059](S059.md) | An uninitialized array's elements are mutable |
| [S060](S060.md) | An array's length goes in brackets |
| [S061](S061.md) | An array on the heap is made from a fixed array or a string |
| [S062](S062.md) | A call passes as many arguments as its function takes |
| [S063](S063.md) | A named argument names an input |
| [S064](S064.md) | Unnamed arguments come before named ones |
| [S065](S065.md) | An input gets one argument |
| [S066](S066.md) | Every input without a default gets an argument |
| [S067](S067.md) | A method without its object is piped into |
| [S068](S068.md) | A method is called |
| [S069](S069.md) | A method is one its object's type has |
| [S070](S070.md) | An empty array's type is known |
| [S071](S071.md) | Only a pointer is dereferenced |
| [S072](S072.md) | Only an array is indexed |
| [S073](S073.md) | An array takes one index |
| [S074](S074.md) | An index is an integer |
| [S075](S075.md) | An index known when the program compiles is in range |
| [S076](S076.md) | Only a function is called |
| [S077](S077.md) | What an input can write is writable where it comes from |
| [S078](S078.md) | '_' is a place or an initializer |
| [S079](S079.md) | A program has a start function |
| [S080](S080.md) | start is declared the way the runtime calls it |
| [S081](S081.md) | A .toya file has no start |
| [S082](S082.md) | Names in one scope are distinct |
| [S083](S083.md) | A moved binding holds nothing until it's assigned again |
| [S084](S084.md) | An unscoped owner is moved before its scope ends |
| [S085](S085.md) | A handle moved in a loop is assigned again before the iteration ends |
| [S086](S086.md) | Nothing a live view points into is freed or moved |
| [S087](S087.md) | An array's length is a method, not a function |
| [S088](S088.md) | A range's elements are integers, characters, floats, or fools |
| [S089](S089.md) | A range's elements have one type |
| [S090](S090.md) | A range's first two elements differ |
| [S091](S091.md) | An exclusivity marker agrees with the way a range counts |
| [S092](S092.md) | A range of floats needs a stride to be counted, indexed, or looped over |
| [S093](S093.md) | range[T] takes one type |
| [S094](S094.md) | Counting is a range, not a function |
| [S095](S095.md) | A range's elements can't be assigned |
| [S096](S096.md) | A for-each loops over an array or a range |
| [S097](S097.md) | A loop's binder over a range is never mut |
| [S098](S098.md) | An array stays the same array while a loop goes over it |
| [S099](S099.md) | A yield that goes on to a loop's next pass has no value |
| [S100](S100.md) | The last element is xs[xs.len() - 1] |
| [S101](S101.md) | A slice is never moved |
| [S102](S102.md) | A type named the way another language names it |
| [S103](S103.md) | A tuple's index is known when the program compiles |
| [S104](S104.md) | A destructuring has a name for every value |
| [S105](S105.md) | A binding's pattern matches every value |
| [S106](S106.md) | A destructured name says its own type |
| [S107](S107.md) | `nan` is a NaN-carrying float |
| [S108](S108.md) | A mutable copy in an arm owns nothing |
| [S109](S109.md) | A type holds itself only through a handle |
| [S110](S110.md) | A field's default is in a type definition |
| [S111](S111.md) | A record's fields have distinct names |
| [S112](S112.md) | A type's predicate and defaults read only what's outside every function |
| [S113](S113.md) | A field is one the record has |
| [S114](S114.md) | A pack's values are all named or all unnamed |
| [S115](S115.md) | Every field of a record has a value |
| [S116](S116.md) | A type is defined to use it |
| [S117](S117.md) | A construction's target is a type |
| [S118](S118.md) | A type that isn't made of parts is made by calling it |
| [S119](S119.md) | A record pattern names every field or ends with `...` |
| [S120](S120.md) | `...` after named values is a record pattern's |
| [S121](S121.md) | A construction in an argument goes in parentheses |
| [S122](S122.md) | A field's value is given with `<-` |
| [S123](S123.md) | `Maybe` takes at most two types |
| [S124](S124.md) | A variant two sums share needs its sum's name |
| [S125](S125.md) | `None` needs to know which `Maybe` it is |
| [S126](S126.md) | A variant that holds something is made and matched with it |
| [S127](S127.md) | A variant that holds nothing is written alone |
| [S128](S128.md) | A `Maybe[T, E]` is matched, not discarded |
| [S129](S129.md) | A missing value is a `Maybe` |
| [S130](S130.md) | A generic's types have to be known where it's used |
| [S131](S131.md) | A generic is given the types it takes |
| [S132](S132.md) | A generic's brackets hold its types and comptime integers |
| [S133](S133.md) | Only an input can be scoped |
| [S134](S134.md) | An array's size parameter is unsigned |
| [S135](S135.md) | A generic's comptime integer is known when the program compiles |
| [S136](S136.md) | An operator's definition takes what it goes between |
| [S137](S137.md) | An operator is defined for types it doesn't already work on |
| [S138](S138.md) | An operator is defined for what it's used on |
| [S139](S139.md) | A name is defined once for the same types |
| [S140](S140.md) | An operator's definition yields a value |
| [S141](S141.md) | A value a call takes over is given to it once |
| [S142](S142.md) | A value is ordered to be compared by order |
| [S143](S143.md) | A cmp takes two values of one type and yields an Order |
| [S144](S144.md) | A definition of == takes two values of one type and yields a bool |
| [S145](S145.md) | A call fits one of the functions by its name |
| [S146](S146.md) | A call picks one of the functions by its name |
| [S147](S147.md) | A protocol takes the type that follows it |
| [S148](S148.md) | A type follows the protocol it's asserted to |
| [S149](S149.md) | A wit names a type and a protocol |
| [S150](S150.md) | A partialCmp takes two values of one type and yields a Maybe[Order] |
| [S151](S151.md) | A generic is called with a type that holds its literals |
| [S152](S152.md) | A number protocol's width is one its types have |
| [S153](S153.md) | An import names a module that exists |
| [S154](S154.md) | What a module doesn't export stays in it |
| [S155](S155.md) | A module exports what it declares |
| [S156](S156.md) | Modules don't import each other in a circle |
| [S157](S157.md) | Imports and exports go at the top of a file |
| [S158](S158.md) | An import names a type without its fields |
| [S159](S159.md) | A value in a string has to be Printable |
| [S160](S160.md) | A drop has the wrong shape |
| [S161](S161.md) | A value with a drop would be copied |
| [S162](S162.md) | A scan's format is wrong |
| [S163](S163.md) | A function's written effects leave one out |
| [S164](S164.md) | What's written as an effect isn't one |
| [S165](S165.md) | A function that yields never finishes |
| [S166](S166.md) | `<-\|` takes a Maybe |
| [S167](S167.md) | `<-\|` passes a None on to a function that yields a Maybe |
| [S168](S168.md) | A None passed on keeps its reason |
| [S169](S169.md) | A reason passed on as another type needs a fromError |
| [W001](W001.md) | A statement after one that always yields never runs |
| [W002](W002.md) | A string pattern of another length than a fixed subject never matches |
| [W003](W003.md) | An arm the arms before it cover never runs |
| [W004](W004.md) | A .toya file with no test runs nothing |
| [W005](W005.md) | A NaN has no order (retired) |
| [W006](W006.md) | A program's own Maybe or Some hides the prelude's |
| [N001](N001.md) | Types that aren't built in aren't supported yet (retired) |
| [N002](N002.md) | Allocators aren't supported yet |
| [N003](N003.md) | wit values aren't supported yet |
| [N004](N004.md) | A mode anywhere but on an input, a binding, or an output isn't supported yet |
| [N005](N005.md) | Tuple types aren't supported yet (retired) |
| [N006](N006.md) | Record types aren't supported yet (retired) |
| [N007](N007.md) | A view among several outputs isn't supported yet |
| [N008](N008.md) | Some operator definitions aren't supported yet (retired) |
| [N009](N009.md) | Generic functions aren't supported yet (retired) |
| [N010](N010.md) | Destructuring isn't supported yet (retired) |
| [N011](N011.md) | A value out of a loop with a header isn't supported yet (retired) |
| [N012](N012.md) | Variant patterns aren't supported yet (retired) |
| [N013](N013.md) | Pack patterns aren't supported yet (retired) |
| [N014](N014.md) | Range patterns aren't supported yet (retired) |
| [N015](N015.md) | Set-builder patterns aren't supported yet (retired) |
| [N016](N016.md) | For-each loops aren't supported yet (retired) |
| [N017](N017.md) | Extra operators aren't supported yet (retired) |
| [N018](N018.md) | Asserting that a type parameter follows a protocol isn't supported yet (retired) |
| [N019](N019.md) | Protocols aren't supported yet (retired) |
| [N020](N020.md) | Naming a module where a type is used isn't supported yet |
| [N021](N021.md) | Functions as values aren't supported yet |
| [N022](N022.md) | Fields aren't supported yet (retired) |
| [N023](N023.md) | Named packs aren't supported yet (retired) |
| [N024](N024.md) | Slicing isn't supported yet (retired) |
| [N025](N025.md) | Calling anything but a function's name isn't supported yet |
| [N026](N026.md) | old isn't supported yet |
| [N027](N027.md) | Constructing from anything but a name isn't supported yet |
| [N028](N028.md) | Ranges aren't supported yet (retired) |
| [N029](N029.md) | Comprehensions aren't supported yet |
| [N030](N030.md) | Folds aren't supported yet |
| [N031](N031.md) | Types as values aren't supported yet |
| [N032](N032.md) | Closures aren't supported yet |
| [N033](N033.md) | Moving out of an element or a pointer isn't built yet |
| [N034](N034.md) | A test with inputs or outputs isn't built yet |
| [N035](N035.md) | Packs whose elements have different types aren't supported yet (retired) |
| [N036](N036.md) | Strided slices aren't supported yet |
| [N037](N037.md) | Slicing a range isn't supported yet |
| [N038](N038.md) | Yielding a slice out of a function isn't supported yet |
| [N039](N039.md) | A protocol for a kind of value isn't a type yet |
| [N040](N040.md) | Some generic types aren't supported yet |
| [N041](N041.md) | Moving out of a match whose arm views its subject isn't supported yet |
| [N042](N042.md) | A generic's copy failed its check |
| [N043](N043.md) | Defaults for a generic's parameters aren't supported yet (retired) |
| [N044](N044.md) | A protocol as a type isn't supported yet |
| [N045](N045.md) | A default body for a protocol's operator isn't supported yet (retired) |
