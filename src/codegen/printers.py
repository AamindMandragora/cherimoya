# the gdb pretty-printers a debug build embeds, for the values gdb would print wrong, found by each type's name: the floats DWARF can't
# describe, FP8, bfloat16, and f128, which the debug info holds as their raw bits, the 1-byte integers, which gdb would print as C chars,
# alone or in an array, which it would print as a C string, runes, which it would print as hex escapes, arrays on the heap, which it
# would print as an address and a length, strings, which it would print as their elements, and ranges, which it would print as their
# fields, where CMake puts this file's text in printers.hpp, so it can't hold the raw string's closing delimiter, a ) then py then a quote
import gdb
from decimal import Decimal, localcontext
from fractions import Fraction

# each encoding by the names its types are written with: its exponent and significand bits, and whether it's IEEE's kind, with infinities and a NaN for every all-ones exponent, where E4M3 has no infinity and only all ones is a NaN
FORMATS = {}
for names, layout in (
    (("f8", "f8e4m3n"), (4, 3, False)),
    (("f8e5m2", "f8e5m2n"), (5, 2, True)),
    (("f16e8m7", "f16e8m7n"), (8, 7, True)),
    (("f128", "f128n"), (15, 112, True)),
):
    for name in names:
        FORMATS[name] = layout

# the value a float's bits stand for, written the way gdb writes a float, where f128 keeps its 34 significant digits and the narrower ones fit a double exactly
def decode(bits, exponent, significand, isIeee):
    isNegative = bits >> (exponent + significand) & 1
    raw = (bits >> significand) & ((1 << exponent) - 1)
    fraction = bits & ((1 << significand) - 1)
    allOnes = (1 << exponent) - 1
    if isIeee and raw == allOnes:
        return "nan(0x%x)" % fraction if fraction else ("-inf" if isNegative else "inf")
    if not isIeee and raw == allOnes and fraction == (1 << significand) - 1:
        return "nan(0x%x)" % fraction
    if raw == 0 and fraction == 0:
        return "-0" if isNegative else "0"
    bias = (1 << (exponent - 1)) - 1
    scale = Fraction(fraction, 1 << significand)
    magnitude = (scale if raw == 0 else 1 + scale) * Fraction(2) ** ((1 if raw == 0 else raw) - bias)
    value = -magnitude if isNegative else magnitude
    if exponent + significand < 64:
        return repr(float(value))
    with localcontext() as context:
        context.prec = 34
        return str((Decimal(value.numerator) / Decimal(value.denominator)).normalize())

class FloatPrinter:
    def __init__(self, value, layout):
        self.value = value
        self.layout = layout

    def to_string(self):
        bits = int.from_bytes(bytes(self.value.bytes), "little")
        return decode(bits, *self.layout)

# a 1-byte integer as the number it is, like every wider integer
class BytePrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        return str(int(self.value))

# a rune as its code point and the character, the way gdb prints a char, written with cherimoya's escapes when it doesn't print or would end the quotes
class RunePrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        point = int(self.value)
        character = chr(point) if point < 0xD800 or 0xDFFF < point <= 0x10FFFF else ""
        if character in ("'", "\\"):
            text = "\\" + character
        elif character and character.isprintable():
            text = character
        else:
            text = "\\u{%X}" % point
        return "%d '%s'" % (point, text)

# a tool as the value it holds, since gdb would print its byte
class ToolPrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        return {0: "false", 1: "indet", 2: "true"}.get(int(self.value), "tool %d" % int(self.value))

BYTES = ("i8", "i8u", "i8w", "i8uw")

# a string as cherimoya writes it, quoted with its escapes, by the kind of string its elements make: bytes as their numbers then the text
# they spell when they're valid UTF-8, since bytes are also binary data, chars as their text, and runes as theirs after a U, or none when
# the elements aren't a kind of string or don't spell text
def stringText(values, name):
    if name in ("i8u", "i8uw"):
        try:
            text = bytes(values).decode("utf-8")
        except UnicodeDecodeError:
            return None
    elif name == "ascii":
        text = "".join(chr(value) for value in values)
    elif name == "rune":
        if any(value > 0x10FFFF or 0xD800 <= value <= 0xDFFF for value in values):
            return None
        text = "".join(chr(value) for value in values)
    else:
        return None
    escapes = {"\n": "\\n", "\t": "\\t", "\r": "\\r", "\0": "\\0", "\\": "\\\\", '"': '\\"'}
    quoted = '"' + "".join(escapes.get(c, c if c.isprintable() else "\\u{%X}" % ord(c)) for c in text) + '"'
    if name == "rune":
        return "U" + quoted
    if name == "ascii":
        return quoted
    return "{" + ", ".join(str(value) for value in values) + "} " + quoted

STRINGS = ("i8u", "i8uw", "ascii", "rune")

# a value gdb shows as one line of text, like a string's bytes and what they spell
class TextPrinter:
    def __init__(self, text):
        self.text = text

    def to_string(self):
        return self.text

# an array of 1-byte integers as its numbers, since gdb would print it as a C string
class ByteArrayPrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        return None

    def display_hint(self):
        return "array"

    def children(self):
        low, high = self.value.type.strip_typedefs().range()
        for i in range(low, high + 1):
            yield "[%d]" % i, int(self.value[i])

# an array on the heap, a structure of its elements' address and how many there are, as its elements, the way a fixed array prints,
# where 1-byte elements print as their numbers too
class HeapArrayPrinter:
    def __init__(self, value, name):
        self.value = value
        self.name = name

    def to_string(self):
        return "%s of %d" % (self.name, int(self.value["len"]))

    def display_hint(self):
        return "array"

    def children(self):
        data = self.value["data"]
        isByte = data.type.target().strip_typedefs().unqualified().name in BYTES
        for i in range(int(self.value["len"])):
            element = (data + i).dereference()
            yield "[%d]" % i, int(element) if isByte else element

# a tuple, as its elements in order, the way it's written, or a record, as each field by its name
class TuplePrinter:
    def __init__(self, value):
        self.value = value
        self.fields = self.value.type.strip_typedefs().fields()
        self.isRecord = any(not field.name.isdigit() for field in self.fields)

    def to_string(self):
        return None

    def display_hint(self):
        return None if self.isRecord else "array"

    def children(self):
        for i, field in enumerate(self.fields):
            element = self.value[field]
            isByte = element.type.strip_typedefs().unqualified().name in BYTES
            yield field.name if self.isRecord else "[%d]" % i, int(element) if isByte else element

# a sum, as the variant it holds, Circle[1.5] or Rect[w = 2, h = 3], or the variant alone when it holds nothing
class SumPrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        variant = str(self.value["tag"])
        payload = self.value["payload"][variant]
        fields = payload.type.strip_typedefs().fields()
        if not fields:
            return variant
        isRecord = any(not field.name.isdigit() for field in fields)
        shown = ["%s = %s" % (field.name, payload[field]) if isRecord else str(payload[field]) for field in fields]
        return "%s[%s]" % (variant, ", ".join(shown))

# a Maybe of a pointer, which is the pointer, null for None
class NullablePrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        pointer = self.value.cast(self.value.type.strip_typedefs().unqualified())
        return "None" if int(pointer) == 0 else "Some[%s]" % pointer

# an address, as hex, with how many elements there are when it names an array on the heap
class AddressPrinter:
    def __init__(self, value):
        self.value = value

    def to_string(self):
        if self.value.type.strip_typedefs().code == gdb.TYPE_CODE_STRUCT:
            return "addr 0x%x of %d" % (int(self.value["address"]), int(self.value["len"]))
        return "addr 0x%x" % int(self.value)

# a float's value from its bits or as gdb reads it, as a Python float, for working out a range's elements
def floatValue(value, name):
    if name in FORMATS:
        text = decode(int.from_bytes(bytes(value.bytes), "little"), *FORMATS[name])
        return float("nan") if text.startswith("nan") else float(text)
    return float(value)

FLOATS = ("f8", "f8e4m3n", "f8e5m2", "f8e5m2n", "f16", "f16n", "f16e8m7", "f16e8m7n", "f32", "f32n", "float", "f64", "f64n", "f128", "f128n")

# a range the way it's written, [first, second, ..., last], with its real last element, where a stride of 1 between integers isn't
# written, a range of floats with no stride is an interval with its markers, and runes skip the surrogates
class RangePrinter:
    def __init__(self, value, name):
        self.value = value
        self.name = name

    def to_string(self):
        value = self.value
        element = value["first"].type.strip_typedefs().unqualified().name
        flags = int(value["flags"])
        isDown = flags & 1
        direction = -1 if isDown else 1
        isFloat = element in FLOATS
        # an enum's range counts by where each variant is, and shows each by its name
        kind = value["first"].type.strip_typedefs()
        variants = {int(field.enumval): field.name for field in kind.fields()} if kind.code == gdb.TYPE_CODE_ENUM else None
        def number(field):
            if isFloat:
                return floatValue(value[field], element)
            return int.from_bytes(bytes(value[field].bytes), "little", signed=variants is None and element.startswith("i") and "u" not in element)
        def shown(n):
            if variants is not None:
                return variants.get(n, str(n))
            if element == "ascii":
                return "'%s'" % chr(n) if chr(n).isprintable() and chr(n) not in "'\\" else "'\\u{%X}'" % n
            if element == "rune":
                return "'%s'" % RunePrinter(n).to_string().split("'", 1)[1][:-1]
            if element == "fool":
                return "%g" % round(n / 255, 3)
            if isFloat:
                return repr(n)
            return str(n)
        if flags & 2:
            return "%s = []" % self.name
        first = number("first")
        if flags & 8:
            start = (">" if not isDown else "<") if flags & 16 else ""
            stop = ("<" if not isDown else ">") if flags & 32 else ""
            return "%s = [%s%s, ..., %s%s]" % (self.name, start, shown(first), stop, shown(number("end")))
        stride = number("stride")
        def at(i):
            return first + direction * i * stride
        # a range of runes counts the surrogates it skips in its last index, so the second element jumps past them, and how many it holds doesn't count them
        last = number("end") if flags & 4 else at(int(value["last"]))
        count = None if flags & 4 else int(value["last"])
        second = at(1)
        if element == "rune" and count is not None:
            def reach(edge):
                return max(0, -(-(edge - first) * direction // stride))
            low, high = reach(0xD800 if not isDown else 0xDFFF), reach(0xE000 if not isDown else 0xD7FF)
            skipped = max(0, min(high, count + 1) - low)
            if skipped > count:
                return "%s = []" % self.name
            if low <= 1 < high:
                second = at(high)
            count -= skipped
        if count == 0:
            return "%s = [%s]" % (self.name, shown(first))
        if count == 1:
            return "%s = [%s, %s]" % (self.name, shown(first), shown(second))
        if not isFloat and stride == 1:
            return "%s = [%s, ..., %s]" % (self.name, shown(first), shown(last))
        return "%s = [%s, %s, ..., %s]" % (self.name, shown(first), shown(second), shown(last))

# every name a type has on its way through its typedefs, outermost first
def typedefNames(type):
    names = []
    type = type.unqualified()
    while type.code == gdb.TYPE_CODE_TYPEDEF:
        names.append(type.name or "")
        type = type.target().unqualified()
    return names

# finds the printer for a value, by its type's name without const, or none for every type gdb already prints right
def lookup(value):
    name = value.type.strip_typedefs().unqualified().name
    if name in FORMATS:
        return FloatPrinter(value, FORMATS[name])
    if name in BYTES:
        return BytePrinter(value)
    if name == "rune":
        return RunePrinter(value)
    if name == "tool":
        return ToolPrinter(value)
    # a structure is named by its tag, the way C names it
    stripped = value.type.strip_typedefs().unqualified()
    if (stripped.tag or name or "").startswith("addr["):
        return AddressPrinter(value)
    if stripped.code == gdb.TYPE_CODE_STRUCT and (stripped.tag or "").startswith("["):
        return TuplePrinter(value)
    if stripped.code == gdb.TYPE_CODE_STRUCT and [field.name for field in stripped.fields()] == ["tag", "payload"]:
        return SumPrinter(value)
    if stripped.code == gdb.TYPE_CODE_PTR and any(named.startswith("Maybe[") for named in typedefNames(value.type)):
        return NullablePrinter(value)
    if stripped.code == gdb.TYPE_CODE_STRUCT and (stripped.tag or "").startswith("range["):
        return RangePrinter(value, stripped.tag)
    if stripped.code == gdb.TYPE_CODE_STRUCT and (stripped.tag or "").startswith("arr["):
        data = value["data"]
        element = data.type.target().strip_typedefs().unqualified().name
        text = element in STRINGS and stringText([int((data + i).dereference()) & 0xFFFFFFFF for i in range(int(value["len"]))], element)
        if text:
            return TextPrinter("%s of %d = %s" % (stripped.tag, int(value["len"]), text))
        return HeapArrayPrinter(value, stripped.tag)
    if stripped.code == gdb.TYPE_CODE_ARRAY and stripped.target().strip_typedefs().unqualified().name in STRINGS + BYTES:
        element = stripped.target().strip_typedefs().unqualified().name
        low, high = stripped.range()
        text = stringText([int(value[i]) & 0xFFFFFFFF for i in range(low, high + 1)], element)
        if text:
            return TextPrinter(text)
        return ByteArrayPrinter(value) if element in BYTES else None
    return None

objfile = gdb.current_objfile()
(objfile.pretty_printers if objfile else gdb.pretty_printers).append(lookup)
