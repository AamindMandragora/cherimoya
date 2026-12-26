#pragma once

#include "diagnostics.hpp"

// the codes of the rules sema reports, each with the section of the reference that explains it
namespace codes {
// an index has to be an unsigned integer
inline constexpr Code indexUnsigned{"S001", "2.9"};
// a top-level binding can't be moved, since every function can use it
inline constexpr Code moveGlobal{"S002", "4.5"};
// only a binding that owns what it holds can move it
inline constexpr Code moveBorrowed{"S003", "4.5"};
// an array's size has to be known when the program compiles
inline constexpr Code arraySizeKnown{"S004", "4.3"};
// only an array or a pointer can be unscoped or scoped
inline constexpr Code unscopedOwns{"S005", "4.1"};
// scoped anywhere but on an input, since a binding is already scoped and an output is its caller's
inline constexpr Code scopedInput{"S133", "4.6"};
// a comptime integer parameter of a signed type sizing an array, arr[K, T] with [K :: i64], since a size below 0 means nothing
inline constexpr Code sizeUnsigned{"S134", "5.4"};
// a comptime integer written between a generic's brackets that the program doesn't know when it compiles, like a mutable binding
inline constexpr Code comptimeKnown{"S135", "5.4"};
// an operator's definition that doesn't take what the operator goes between or before: two inputs for a binary one, one for a prefix one
inline constexpr Code operatorArity{"S136", "5.3"};
// an operator's definition for types the operator already works on, like i64 + i64
inline constexpr Code operatorBuiltin{"S137", "5.3"};
// an operator used on types nothing defines it for, which an extra operator always needs
inline constexpr Code operatorUndefined{"S138", "2.13"};
// an operator or a function defined twice for the same types
inline constexpr Code operatorTwice{"S139", "5.3"};
// an operator's definition that yields nothing, which can't be a value
inline constexpr Code operatorYields{"S140", "5.3"};
// one call given the same value, or part of it, for an input that takes it over and for any other input, so it could free what it also holds or views
inline constexpr Code passTakenOnce{"S141", "4.6"};
// a comparison or a cmp of a type with no order: one holding a ptr or a function, or for cmp, a float that can be NaN
inline constexpr Code unordered{"S142", "5.3"};
// a cmp that doesn't take two values of one type and yield an Order
inline constexpr Code cmpShape{"S143", "5.3"};
// a definition of == that doesn't take two values of one type and yield a bool
inline constexpr Code eqShape{"S144", "5.3"};
// a call of an overloaded name that none of its definitions takes
inline constexpr Code overloadNone{"S145", "2.2"};
// a call of an overloaded name that more than one of its definitions takes equally well
inline constexpr Code overloadAmbiguous{"S146", "2.2"};
// a protocol with no type parameter for the type that follows it
inline constexpr Code protocolImplementer{"S147", "5.3"};
// a type asserted to follow a protocol that it doesn't have a function for every signature of
inline constexpr Code notFollowing{"S148", "5.3"};
// what's after :: in a wit that isn't a protocol
inline constexpr Code notProtocol{"S149", "5.3"};
// a partialCmp that doesn't take two values of one type and yield a Maybe[Order]
inline constexpr Code partialCmpShape{"S150", "5.3"};
// an address names what a pointer points at, never the pointer
inline constexpr Code addressOfPointer{"S006", "2.9"};
// a condition has to be a bool
inline constexpr Code conditionBool{"S007", "3.6"};
// every input and output has a type
inline constexpr Code signatureTyped{"S008", "6.1"};
// tests go in a .toya file
inline constexpr Code testInToya{"S009", "12"};
// @test goes on a function
inline constexpr Code testOnFunction{"S010", "12"};
// a @test's arguments are traps and timeout, named, each at most once
inline constexpr Code testArgument{"S011", "12"};
// traps is a string and timeout a whole number of seconds above 0
inline constexpr Code testArgumentValue{"S012", "12"};
// only inputs have defaults
inline constexpr Code outputDefault{"S013", "6.1"};
// every path through a scope that yields a value has to yield one
inline constexpr Code everyPathYields{"S014", "3.4"};
// a view is of a place
inline constexpr Code viewOfPlace{"S015", "4.7"};
// an uninitialized binding has a type
inline constexpr Code uninitializedBindingTyped{"S016", "4.8"};
// an uninitialized binding owns nothing
inline constexpr Code uninitializedBindingOwns{"S017", "4.8"};
// an uninitialized binding is mutable
inline constexpr Code uninitializedBindingMutable{"S018", "4.8"};
// a binding holds a value, never void
inline constexpr Code bindingVoid{"S019", "3.2"};
// a view or an address is only made in a function
inline constexpr Code topLevelView{"S020", "4.7"};
// an address is of a place
inline constexpr Code addressOfPlace{"S021", "2.9"};
// an address is never mut
inline constexpr Code addressImmutable{"S022", "2.9"};
// a view writes only what the place it views can write
inline constexpr Code viewWritable{"S023", "4.7"};
// a top-level binding can't be unscoped
inline constexpr Code topLevelUnscoped{"S024", "4.1"};
// a value has the type its place expects
inline constexpr Code typeMismatch{"S025", "2.4"};
// a function that yields a view yields a view of one of its inputs
inline constexpr Code yieldViewOfInput{"S026", "4.7"};
// a function that yields an address yields one of its inputs
inline constexpr Code yieldAddressOfInput{"S027", "2.9"};
// a yield is inside a function or scope
inline constexpr Code yieldOutside{"S028", "3.4"};
// a yield's target is a function or scope around it
inline constexpr Code yieldTarget{"S029", "3.4"};
// a function's yields have its output's type
inline constexpr Code yieldType{"S030", "3.4"};
// every yield to one scope has the same type
inline constexpr Code yieldsAgree{"S031", "3.4"};
// a pattern has the subject's type
inline constexpr Code patternType{"S032", "3.6"};
// a match covers every value when a missing case would matter
inline constexpr Code matchCovers{"S033", "3.6"};
// only a binding that owns what it holds can be replaced
inline constexpr Code replaceBorrowed{"S034", "4.6"};
// a value is used or discarded
inline constexpr Code valueDiscarded{"S035", "3.3"};
// a name is declared before it's used
inline constexpr Code undeclaredName{"S036", "6.3"};
// a nested function can't use the locals of the function around it
inline constexpr Code nestedCapture{"S037", "2.12"};
// only mutable elements can be assigned
inline constexpr Code elementsImmutable{"S038", "4.2"};
// a statement after one that always yields never runs
inline constexpr Code unreachableStatement{"W001", "3.4"};
// a string pattern of another length than a fixed subject never matches
inline constexpr Code patternNeverMatches{"W002", "3.6"};
// an arm after ones that match every value never runs
inline constexpr Code unreachableArm{"W003", "3.6"};
// retired once type definitions were built, and kept so the code is never given out again
inline constexpr Code namedTypes{"N001", "5.1"};
// an allocator named in a handle's brackets
inline constexpr Code allocators{"N002", "4.9"};
// a wit mode, for a value only the verifier sees
inline constexpr Code witMode{"N003", "3.2"};
// a mode on anything but an input, a binding, or an output
inline constexpr Code modePosition{"N004", "4.1"};
// retired once tuple types were built, and kept so the code is never given out again
inline constexpr Code tupleTypes{"N005", "2.10"};
// retired once records were built, and kept so the code is never given out again
inline constexpr Code recordTypes{"N006", "2.10"};
// a view among a function's several outputs, which a tuple can't hold yet
inline constexpr Code multipleOutputs{"N007", "6.1"};
// retired: generic operator definitions, and a compound assignment through one on a type that owns memory, which are built
inline constexpr Code operatorOverloading{"N008", "5.3"};
// retired once generic functions were built, and kept so the code is never given out again
inline constexpr Code genericFunctions{"N009", "5.4"};
// retired once destructuring was built, and kept so the code is never given out again
inline constexpr Code destructuring{"N010", "3.2"};
// retired once a loop with a header gave a Maybe of what it yields, and kept so the code is never given out again
inline constexpr Code loopHeaderValue{"N011", "3.8"};
// retired once variant patterns were built, and kept so the code is never given out again
inline constexpr Code variantPatterns{"N012", "3.6"};
// retired once pack patterns were built, and kept so the code is never given out again
inline constexpr Code packPatterns{"N013", "3.6"};
// retired once range patterns were built, and kept so the code is never given out again
inline constexpr Code rangePatterns{"N014", "3.6"};
// retired once set-builder patterns were built, and kept so the code is never given out again
inline constexpr Code setBuilderPatterns{"N015", "3.6"};
// retired once for-each loops were built, and kept so the code is never given out again
inline constexpr Code forEachLoops{"N016", "3.8"};
// retired: extra operators, which programs define like any overloadable operator
inline constexpr Code extraOperators{"N017", "2.13"};
// retired: an assertion that a type parameter follows a protocol, which its bounds now decide
inline constexpr Code protocolAssertions{"N018", "5.3"};
// retired once protocols were built, and kept so the code is never given out again
inline constexpr Code typeDefinitions{"N019", "5.1"};
// a type named through its module, shapes.Circle
inline constexpr Code modules{"N020", "8"};
// a function used as a value rather than called
inline constexpr Code functionValues{"N021", "2.12"};
// retired once records were built, and kept so the code is never given out again
inline constexpr Code fields{"N022", "2.10"};
// retired once records were built, and kept so the code is never given out again
inline constexpr Code namedPacks{"N023", "2.10"};
// retired once slices were built, and kept so the code is never given out again
inline constexpr Code slicing{"N024", "2.9"};
// a call of anything but a function's name
inline constexpr Code calleeName{"N025", "2.2"};
// old outside the refinements that will give it meaning
inline constexpr Code oldValues{"N026", "5.2"};
// constructing from a path that isn't a type's or a variant's name, like another module's type, which modules bring
inline constexpr Code construction{"N027", "2.4"};
// retired once ranges were built, and kept so the code is never given out again
inline constexpr Code ranges{"N028", "2.6"};
// a comprehension
inline constexpr Code comprehensions{"N029", "2.7"};
// a fold, and the operators that are its reducers
inline constexpr Code folds{"N030", "2.8"};
// a type used as a value
inline constexpr Code typeValues{"N031", "7"};
// a closure
inline constexpr Code closures{"N032", "2.12"};
// moving out of an element or a pointer, which take will do
inline constexpr Code moveOutOfElement{"N033", "4.5"};
// a test with inputs or outputs, which will be fuzzed against its contracts
inline constexpr Code testWithSignature{"N034", "12"};
// only a binding can be assigned, never a function
inline constexpr Code assignFunction{"S039", "3.3"};
// only a binding declared mut can be assigned
inline constexpr Code assignImmutable{"S040", "3.3"};
// a number literal that's a fool has to be from 0 to 1
inline constexpr Code foolLiteralRange{"S041", "5.9"};
// an integer literal that stands for a float has to be exact in it
inline constexpr Code floatLiteralExact{"S042", "5.6"};
// an integer literal has to fit in its type
inline constexpr Code intLiteralRange{"S043", "5.5"};
// a float literal has to fit in its type
inline constexpr Code floatLiteralRange{"S044", "5.6"};
// a char literal has to be ASCII
inline constexpr Code charLiteralAscii{"S045", "5.7"};
// a string literal of chars has to be ASCII
inline constexpr Code stringLiteralAscii{"S046", "5.8"};
// an operator only takes operands of the types it works on
inline constexpr Code operandType{"S047", "5.5"};
// only a signed or wrapping integer can be negated
inline constexpr Code negateUnsigned{"S048", "5.5"};
// both sides of an operator have to have the same type
inline constexpr Code operandsSameType{"S049", "5.5"};
// a conversion's value is never named
inline constexpr Code conversionUnnamed{"S050", "2.4"};
// a conversion takes exactly one value
inline constexpr Code conversionCount{"S051", "2.4"};
// a fool only becomes a bool by a cutoff
inline constexpr Code foolCutoff{"S052", "5.9"};
// a conversion is only between numbers, characters and integers, or a fool and a float or a byte
inline constexpr Code conversionKinds{"S053", "2.4"};
// an array's length has to be an integer
inline constexpr Code lengthInteger{"S054", "4.3"};
// an array's length known only at run time has to be unsigned
inline constexpr Code lengthUnsigned{"S055", "4.3"};
// making an array or a handle takes as many values as its kind does
inline constexpr Code makeCount{"S056", "4.3"};
// an array made without a fill needs elements with a default
inline constexpr Code elementsDefault{"S057", "4.3"};
// an uninitialized array's elements have to own nothing
inline constexpr Code uninitializedOwns{"S058", "4.8"};
// an uninitialized array's elements have to be mutable
inline constexpr Code uninitializedMutable{"S059", "4.8"};
// an array's length goes in brackets, not as an argument
inline constexpr Code lengthInBrackets{"S060", "4.3"};
// an array on the heap is made from a fixed array or another kind of string
inline constexpr Code makeSource{"S061", "4.3"};
// a call passes as many arguments as its function takes
inline constexpr Code argumentCount{"S062", "2.2"};
// a named argument has to name an input
inline constexpr Code argumentName{"S063", "2.2"};
// unnamed arguments come before named ones
inline constexpr Code argumentOrder{"S064", "2.2"};
// an input gets one argument
inline constexpr Code argumentTwice{"S065", "2.2"};
// every input without a default gets an argument
inline constexpr Code argumentMissing{"S066", "2.2"};
// a method without its object has to be piped into
inline constexpr Code methodUnpiped{"S067", "2.3"};
// a method has to be called
inline constexpr Code methodUncalled{"S068", "2.2"};
// a method has to be one the object's type has
inline constexpr Code methodUnknown{"S069", "2.2"};
// an empty array's type has to be known
inline constexpr Code packEmptyType{"S070", "2.10"};
// only a pointer is dereferenced
inline constexpr Code derefPointer{"S071", "2.9"};
// only an array is indexed
inline constexpr Code indexArray{"S072", "2.9"};
// an array takes one index
inline constexpr Code indexCount{"S073", "2.9"};
// an index has to be an integer
inline constexpr Code indexInteger{"S074", "2.9"};
// an index known when the program compiles has to be in range
inline constexpr Code indexBounds{"S075", "2.9"};
// only a function is called
inline constexpr Code calleeFunction{"S076", "2.2"};
// what an input can write has to be writable where it comes from
inline constexpr Code passImmutable{"S077", "4.6"};
// '_' is only a place or an initializer
inline constexpr Code wildcardValue{"S078", "3.3"};
// a program has a start function
inline constexpr Code startMissing{"S079", "6.4"};
// start is declared the way the runtime calls it
inline constexpr Code startSignature{"S080", "6.4"};
// a .toya file has no start
inline constexpr Code testsStart{"S081", "12"};
// names in one scope are distinct
inline constexpr Code namesDistinct{"S082", "3.2"};
// a binding that was moved holds nothing until it's assigned again
inline constexpr Code useAfterMove{"S083", "4.5"};
// an unscoped owner has to be moved before its scope ends
inline constexpr Code unscopedUnmoved{"S084", "4.1"};
// a handle moved in a loop has to be assigned again before the iteration ends
inline constexpr Code loopMove{"S085", "3.8"};
// nothing a live view points into can be freed or moved
inline constexpr Code viewedMoved{"S086", "4.7"};
// an array's length is its method, len, never a function called on it
inline constexpr Code lenFunction{"S087", "2.2"};
// a range's elements are integers, characters, floats, or fools
inline constexpr Code rangeElement{"S088", "2.6"};
// a range's elements have one type
inline constexpr Code rangeOneType{"S089", "2.6"};
// a range's first two elements differ, since their difference is its stride
inline constexpr Code strideZero{"S090", "2.6"};
// an exclusivity marker agrees with the way a range counts
inline constexpr Code markerDirection{"S091", "2.6"};
// a range of floats needs a stride to be counted, indexed, or looped over
inline constexpr Code floatStride{"S092", "2.6"};
// range[T] takes one type
inline constexpr Code rangeTypeArgs{"S093", "2.6"};
// counting is a range, never a function called range
inline constexpr Code rangeFunction{"S094", "2.6"};
// a range's elements can't be assigned, since it never stores them
inline constexpr Code rangeAssign{"S095", "2.6"};
// a for-each loops over an array or a range
inline constexpr Code loopSource{"S096", "3.8"};
// a loop's binder over a range is a value, so it's never mut
inline constexpr Code rangeBinderMut{"S097", "3.8"};
// an array stays the same array while a loop goes over it
inline constexpr Code loopedReplaced{"S098", "3.8"};
// a yield that goes on to a loop's next pass has no value
inline constexpr Code skipValue{"S099", "3.8"};
// the last element is xs[xs.len() - 1], since an index is never negative
inline constexpr Code negativeIndex{"S100", "2.9"};
// a slice views elements another array owns, so it's never moved
inline constexpr Code sliceMoved{"S101", "2.9"};
// a type named the way another language names it, like int, u8, double, or string, or a name cherimoya used to have, like boolf
inline constexpr Code typeHabit{"S102", "5.5"};
// a tuple's elements have different types, so which one an index reads has to be known when the program compiles
inline constexpr Code tupleIndex{"S103", "2.10"};
// a destructuring pattern has as many names as what it takes apart has values
inline constexpr Code destructureShape{"S104", "3.2"};
// a binding's pattern matches every value, so it's names, _, and packs of them
inline constexpr Code bindingPattern{"S105", "3.2"};
// a destructured name says its own type, in the pattern
inline constexpr Code destructureType{"S106", "3.2"};
// nan where a NaN-free float is wanted, which can never hold it
inline constexpr Code nanFree{"S107", "5.6"};
// a mutable copy an arm binds of what owns memory, which would share it with the subject
inline constexpr Code matchCopyOwns{"S108", "3.6"};
// a type that holds itself other than through a handle, which would make it infinitely large
inline constexpr Code typeHoldsItself{"S109", "5.1"};
// a default on a record's field outside a type definition
inline constexpr Code fieldDefault{"S110", "2.10"};
// two fields of one record with the same name
inline constexpr Code fieldsDistinct{"S111", "2.10"};
// a type definition's predicate or default reading a local of the function it's defined in, which isn't there where the type is made
inline constexpr Code definitionLocal{"S112", "5.1"};
// a field a value doesn't have, or one read from something that isn't a record
inline constexpr Code fieldUnknown{"S113", "2.10"};
// a pack with some elements named and some not
inline constexpr Code packNamesMixed{"S114", "2.10"};
// a record made without a value for one of its fields, which has no default
inline constexpr Code fieldMissing{"S115", "2.10"};
// a type name nothing defines
inline constexpr Code undefinedType{"S116", "5.1"};
// a construction whose target is a value instead of a type
inline constexpr Code constructValue{"S117", "2.4"};
// a construction of a type that isn't made of parts, which a conversion makes from one value
inline constexpr Code constructScalar{"S118", "2.4"};
// a record pattern that leaves fields out without ending in ...
inline constexpr Code fieldsUnmatched{"S119", "3.6"};
// a pack's ... after named values outside a pattern, where the fields it leaves out have no values
inline constexpr Code restOutsidePattern{"S120", "2.10"};
// a construction as an argument without parentheses, which names the argument instead
inline constexpr Code constructArgument{"S121", "2.2"};
// a field's value is given with '<-', since '->' is a record pattern's
inline constexpr Code valueFieldArrow{"S122", "2.10"};
// Maybe takes one or two types, and Some one
inline constexpr Code maybeTypeArgs{"S123", "2.4"};
// a variant two sums share, with nothing to say which one it is
inline constexpr Code variantAmbiguous{"S124", "5.1"};
// None with no Maybe expected to say which one it is
inline constexpr Code noneType{"S125", "2.4"};
// a variant that holds something, named without it
inline constexpr Code variantPayload{"S126", "2.4"};
// a variant that holds nothing, constructed from a pack
inline constexpr Code variantEmpty{"S127", "2.4"};
// a Maybe whose None holds an error, discarded with _ <-, which would drop the error
inline constexpr Code errorDiscarded{"S128", "2.4"};
// a missing value written the way another language writes it, like Option[T], Result[T, E], null, Some(x), or Err(e)
inline constexpr Code maybeHabit{"S129", "2.4"};
// a generic used where a type it takes is decided by nothing: a call with no argument or expected type that says, or a generic type's value whose payload and expected type don't
inline constexpr Code typeArgumentKnown{"S130", "5.4"};
// a generic given more types than it takes, a generic type written without all of its parameters, or a type that isn't generic given some
inline constexpr Code typeArgumentCount{"S131", "5.4"};
// something between a generic's brackets that isn't what its parameter takes, a value for a type parameter, f[5](x), or a type for a comptime integer
inline constexpr Code typeArgument{"S132", "5.4"};
// a .toya file with no test runs nothing
inline constexpr Code testsMissing{"W004", "12"};
// retired once a float that can be NaN was ordered by the total order, and kept so the code is never given out again
inline constexpr Code orderedNaN{"W005", "5.3"};
// a type a program declares named Maybe or Some, which hides the prelude's
inline constexpr Code preludeHidden{"W006", "5.2"};
// retired once tuples were built, and kept so the code is never given out again
inline constexpr Code packTuple{"N035", "2.10"};
// a slice that skips elements or counts down
inline constexpr Code stridedSlice{"N036", "2.9"};
// slicing a range
inline constexpr Code rangeSlice{"N037", "2.9"};
// a function yielding a slice through a view output
inline constexpr Code sliceYield{"N038", "2.9"};
// a protocol for a kind of value, like Int or String, which come with protocols
inline constexpr Code protocolType{"N039", "5.3"};
// a generic type of a kind generics don't make yet: a refinement over its parameters, or one holding itself, or another, with other arguments
inline constexpr Code genericTypes{"N040", "5.4"};
// moving a name out of a match whose arm also views what it matches, since moving out makes the arm's names own their parts
inline constexpr Code takeViews{"N041", "3.6"};
// a generic's copy for some types that its check for every type let through, which is the compiler's mistake
inline constexpr Code genericCopy{"N042", "5.4"};
// retired: a default for a generic's parameter, which is built
inline constexpr Code genericBounds{"N043", "5.4"};
// a protocol used as a type, which will hold any type that follows it and call through a vtable
inline constexpr Code protocolValues{"N044", "5.3"};
// retired: a default body for a protocol's operator, which is built
inline constexpr Code operatorDefaults{"N045", "5.3"};
// a literal a generic uses that the type it's called with doesn't hold
inline constexpr Code genericLiteral{"S151", "5.3"};
// a number protocol given a width no type has, Int[12], or Char given any
inline constexpr Code numberWidth{"S152", "5.3"};
// an import that names no module
inline constexpr Code moduleMissing{"S153", "8"};
// a name, an operator, or a field used outside its module, which doesn't export it
inline constexpr Code notExported{"S154", "8"};
// an export of something the module doesn't declare
inline constexpr Code exportMissing{"S155", "8"};
// modules that import each other, directly or through others
inline constexpr Code moduleCycle{"S156", "8"};
// an import or an export inside something
inline constexpr Code moduleTop{"S157", "8"};
// fields written after a type in an import
inline constexpr Code importFields{"S158", "8"};
// a value in a string, or given to show, has to be of a type that can be shown
inline constexpr Code notShown{"S159", "5.8"};
// a drop borrows its value and yields nothing, in the module the type's defined in
inline constexpr Code dropShape{"S160", "4.10"};
// a value with a drop is never copied
inline constexpr Code dropCopied{"S161", "4.10"};
// a scan's format is written where it's called, with a name and a type for each value
inline constexpr Code scanFormat{"S162", "8"};
// a function's written effects have to include every one it uses
inline constexpr Code effectMissing{"S163", "6.6"};
// what's written as an effect has to be one
inline constexpr Code effectUnknown{"S164", "6.6"};
// a function that yields never can't finish, by its end or by a yield
inline constexpr Code neverFinishes{"S165", "6.1"};
// <-| takes a Maybe, and passes its None on to a function that yields one, or to start
inline constexpr Code passesMaybe{"S166", "3.4"};
inline constexpr Code passesIntoMaybe{"S167", "3.4"};
// a None with no reason can't become one that needs a reason, and one with a reason can't lose it
inline constexpr Code passesReason{"S168", "3.4"};
// a reason passed on as another type needs a fromError that makes it
inline constexpr Code passesFromError{"S169", "3.4"};
}
