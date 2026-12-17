// which values a match's arms cover, by usefulness: an arm is useful when some value reaches it and matches it, and a match is complete when a catch-all after its arms would never be useful

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <vector>
#include "type.hpp"
#include "ast.hpp"

class Coverage {
public:
    // the types coverage tells apart by pointer, since sema interns them
    struct Builtins {
        SemaType* boolType;
        SemaType* toolType;
        SemaType* asciiType;
        SemaType* runeType;
        SemaType* foolType;
    };
    // the value of a pattern's literal or a range's end the program knows when it compiles, or nothing
    using Constant = std::function<std::optional<long double>(const Expr&)>;
    // the field each element of a record pattern matches, or null for a pack whose elements are in order
    using Parts = std::function<const std::vector<size_t>*(const PackPattern&)>;
    // the variant a pattern matches and the type of the payload it takes apart, or nothing when it isn't a variant
    using Variants = std::function<std::optional<std::pair<size_t, SemaType*>>(const Pattern&)>;

    Coverage(Builtins b, Constant c, Parts p, Variants v, SemaType* s) : builtins(b), constant(std::move(c)), parts(std::move(p)), variants(std::move(v)), subject(s) {}

    // adds an arm's pattern, and returns whether it can match a value the arms before it don't, where a pattern coverage can't reason about, like a set-builder, covers nothing, but is still unreachable when the arms before it cover everything
    bool add(const Pattern& pattern) {
        Pat pat = convert(pattern, subject);
        bool isUseful = useful(rows, {pat}, {subject});
        if (!hasOpaque(pat)) rows.push_back({pat});
        return isUseful;
    }

    // whether the arms so far match every value
    bool isComplete() {
        return !useful(rows, {Pat{}}, {subject});
    }

    // the first value no arm matches, written as a pattern, "_" when nothing more specific helps, or nothing when the arms cover every value
    std::optional<std::string> missing() {
        auto found = witness(rows, {subject});
        if (!found) return std::nullopt;
        return (*found)[0];
    }

private:
    using u128 = unsigned __int128;

    // an integer-like pattern, in a domain where every value is biased to be unsigned, so order is unsigned order: the values from lo to hi that leave residue when divided by stride
    struct IntAtom {
        u128 lo = 0;
        u128 hi = 0;
        u128 stride = 1;
        u128 residue = 0;
        bool isEmpty = false;
        bool isRange = false;
    };
    // a float pattern: the values between lo and hi, each end in or out, where a strided range isn't an interval, so it's never counted as covering
    struct FloatAtom {
        long double lo = 0;
        long double hi = 0;
        bool isLoOpen = false;
        bool isHiOpen = false;
        bool isExact = true;
        bool isRange = false;
    };
    // a pattern as coverage sees it
    struct Pat {
        enum class Kind { Wild, Value, Pack, Variant, Ints, Floats, Nan, Opaque } kind = Kind::Wild;
        int value = 0;
        std::vector<Pat> parts;
        IntAtom ints;
        FloatAtom floats;
    };
    using Row = std::vector<Pat>;

    // one piece of a type's values, small enough that every pattern either covers all of it or none of it
    struct Cell {
        enum class Kind { Value, Pack, Length, OtherLength, Variant, Ints, Point, Gap, Nan, Other } kind = Kind::Other;
        int value = 0;
        size_t length = 0;
        u128 lo = 0;
        u128 hi = 0;
        u128 modulus = 1;
        u128 residue = 0;
        long double a = 0;
        long double b = 0;
        // a gap at an infinite edge holds the infinity too, which no literal can name on its own
        bool isAClosed = false;
        bool isBClosed = false;
    };

    // what kind of values a type has, for splitting them into cells
    enum class Domain { Bool, Tool, Tuple, FixedArray, HeapArray, Sum, Ints, Floats, Opaque };

    // the values an integer-like type has, biased so they're unsigned, and the ones it skips, like a rune's surrogates
    struct IntDomain {
        u128 lo = 0;
        u128 hi = 0;
        u128 bias = 0;
        bool isSigned = false;
        std::vector<std::pair<u128, u128>> holes;
    };

    Builtins builtins;
    Constant constant;
    Parts parts;
    Variants variants;
    SemaType* subject;
    std::vector<Row> rows;

    // the largest number of residues a stride splits a range into, past which a stride isn't counted
    static constexpr uint64_t maxModulus = 64;

    Domain domainOf(SemaType* type) const {
        if (type == nullptr) return Domain::Opaque;
        if (type == builtins.boolType) return Domain::Bool;
        if (type == builtins.toolType) return Domain::Tool;
        // an enum counts like an integer, by where each variant is, so its ranges cover the way an integer's do
        if (SumSemaType* sum = asSum(type)) return sum->isEnum() ? Domain::Ints : Domain::Sum;
        if (asTuple(type)) return Domain::Tuple;
        if (asArray(type)) return Domain::FixedArray;
        if (asHeapArray(type)) return Domain::HeapArray;
        if (asInt(type) || type == builtins.asciiType || type == builtins.runeType || type == builtins.foolType) return Domain::Ints;
        if (asFloat(type)) return Domain::Floats;
        return Domain::Opaque;
    }

    IntDomain intDomain(SemaType* type) const {
        IntDomain domain;
        if (IntSemaType* integer = asInt(type)) {
            domain.isSigned = integer->isSigned;
            domain.hi = integer->bits >= 128 ? ~u128(0) : (u128(1) << integer->bits) - 1;
            domain.bias = integer->isSigned ? u128(1) << (integer->bits - 1) : 0;
        } else if (SumSemaType* sum = asSum(type)) {
            domain.hi = sum->variants.size() - 1;
        } else if (type == builtins.asciiType) {
            domain.hi = 0x7F;
        } else if (type == builtins.runeType) {
            domain.hi = 0x10FFFF;
            domain.holes.push_back({0xD800, 0xDFFF});
        } else {
            domain.hi = 0xFF;
        }
        return domain;
    }

    // the edges of a float type's values: infinities, or E4M3's largest value, which has none
    std::pair<long double, long double> floatDomain(SemaType* type) const {
        FloatSemaType* floating = asFloat(type);
        if (floating->format == FloatFormat::E4M3) return {-floating->max, floating->max};
        return {-std::numeric_limits<long double>::infinity(), std::numeric_limits<long double>::infinity()};
    }

    // the types of a cell's parts: a tuple's elements, or as many of an array's elements as the cell has
    std::vector<SemaType*> partTypes(SemaType* type, const Cell& cell) const {
        if (TupleSemaType* tuple = asTuple(type)) return tuple->elements;
        if (ArraySemaType* array = asArray(type)) return std::vector<SemaType*>(array->size, array->element);
        if (HandleSemaType* heap = asHeapArray(type); heap && cell.kind == Cell::Kind::Length) return std::vector<SemaType*>(cell.length, heap->element);
        if (SumSemaType* sum = asSum(type); sum && cell.kind == Cell::Kind::Variant) return sum->variants[cell.value].elements;
        return {};
    }

    // a value in an integer-like type's biased domain, clamped to it, where a fool counts in its 256 steps
    u128 biased(long double value, SemaType* type) const {
        IntDomain domain = intDomain(type);
        if (type == builtins.foolType) value = std::round(value * 255);
        long double lowest = -static_cast<long double>(domain.bias);
        long double highest = static_cast<long double>(domain.hi - domain.bias);
        if (value <= lowest) return domain.lo;
        if (value >= highest) return domain.hi;
        return static_cast<u128>(static_cast<__int128>(value)) + domain.bias;
    }

    // turns an arm's pattern into coverage's, given the type of what it matches
    Pat convert(const Pattern& pattern, SemaType* type) const {
        Pat pat;
        Domain domain = domainOf(type);
        // a literal or a range on a Maybe is its Some, holding what the literal or range matches
        if ((pattern.kind == PatternKind::Literal || pattern.kind == PatternKind::Range) && domain == Domain::Sum && asSum(type)->isMaybe() && !asNamed(type)) {
            pat.kind = Pat::Kind::Variant;
            pat.value = SumSemaType::someIndex;
            pat.parts.push_back(convert(pattern, asSum(type)->some));
            return pat;
        }
        // a variant, written alone or with its payload, which an enum's is where it is in it
        if (auto variant = variants(pattern)) {
            if (domain == Domain::Ints) {
                pat.kind = Pat::Kind::Ints;
                pat.ints.lo = pat.ints.hi = variant->first;
                return pat;
            }
            if (domain != Domain::Sum) {
                pat.kind = Pat::Kind::Opaque;
                return pat;
            }
            pat.kind = Pat::Kind::Variant;
            pat.value = static_cast<int>(variant->first);
            pat.parts.assign(asSum(type)->variants[variant->first].elements.size(), Pat{});
            auto& payload = static_cast<const VariantPattern&>(pattern).payload;
            if (pattern.kind == PatternKind::Variant && payload && variant->second) {
                Pat inner = convert(*payload, variant->second);
                if (inner.kind == Pat::Kind::Pack && inner.parts.size() == pat.parts.size()) {
                    pat.parts = inner.parts;
                } else {
                    pat.kind = Pat::Kind::Opaque;
                }
            }
            return pat;
        }
        switch (pattern.kind) {
            case PatternKind::Wildcard:
            case PatternKind::Binder:
                return pat;
            case PatternKind::Literal: {
                const Expr& literal = *static_cast<const LiteralPattern&>(pattern).literal;
                if (literal.kind == ExprKind::BoolLiteral && (domain == Domain::Bool || domain == Domain::Tool)) {
                    auto& value = static_cast<const BoolLiteralExpr&>(literal);
                    pat.kind = Pat::Kind::Value;
                    pat.value = domain == Domain::Bool ? (value.literal ? 1 : 0) : (value.isIndet ? 1 : value.literal ? 2 : 0);
                    return pat;
                }
                if (literal.kind == ExprKind::FloatLiteral && static_cast<const FloatLiteralExpr&>(literal).isNan && domain == Domain::Floats) {
                    pat.kind = Pat::Kind::Nan;
                    return pat;
                }
                auto value = constant(literal);
                if (value && domain == Domain::Ints) {
                    pat.kind = Pat::Kind::Ints;
                    pat.ints.lo = pat.ints.hi = biased(*value, type);
                    return pat;
                }
                if (value && domain == Domain::Floats) {
                    pat.kind = Pat::Kind::Floats;
                    pat.floats.lo = pat.floats.hi = *value;
                    return pat;
                }
                pat.kind = Pat::Kind::Opaque;
                return pat;
            }
            case PatternKind::Pack: {
                auto& elems = static_cast<const PackPattern&>(pattern).elems;
                // a record pattern matches the fields it names, and anything in the ones it leaves out
                if (const std::vector<size_t>* fields = parts(static_cast<const PackPattern&>(pattern))) {
                    TupleSemaType* record = asTuple(type);
                    if (record == nullptr || domain == Domain::Opaque) {
                        pat.kind = Pat::Kind::Opaque;
                        return pat;
                    }
                    pat.kind = Pat::Kind::Pack;
                    pat.parts.assign(record->elements.size(), Pat{});
                    for (size_t i = 0; i < elems.size(); i++) pat.parts[(*fields)[i]] = convert(*elems[i].pattern, record->elements[(*fields)[i]]);
                    return pat;
                }
                std::vector<SemaType*> types;
                if (TupleSemaType* tuple = asTuple(type)) types = tuple->elements;
                if (ArraySemaType* array = asArray(type)) types.assign(array->size, array->element);
                if (HandleSemaType* heap = asHeapArray(type)) types.assign(elems.size(), heap->element);
                if (types.size() != elems.size() || domain == Domain::Opaque) {
                    pat.kind = Pat::Kind::Opaque;
                    return pat;
                }
                pat.kind = Pat::Kind::Pack;
                for (size_t i = 0; i < elems.size(); i++) pat.parts.push_back(convert(*elems[i].pattern, types[i]));
                return pat;
            }
            case PatternKind::Range:
                return convertRange(*static_cast<const RangePattern&>(pattern).range, type, domain);
            default:
                pat.kind = Pat::Kind::Opaque;
                return pat;
        }
    }

    // a range pattern's values: from its first element, or the type's smallest value, toward its last, or the type's largest, by its stride, where a marker leaves that end out, which with a stride leaves out a whole step
    Pat convertRange(const RangeExpr& range, SemaType* type, Domain domain) const {
        Pat pat;
        pat.kind = Pat::Kind::Opaque;
        std::vector<std::pair<const Expr*, bool>> before;
        std::optional<std::pair<const Expr*, bool>> after;
        bool isAfter = false;
        for (auto& elem : range.elems) {
            if (!elem.value) {
                isAfter = true;
                continue;
            }
            std::pair<const Expr*, bool> value{elem.value.get(), elem.marker.has_value()};
            if (isAfter) {
                after = value;
            } else {
                before.push_back(value);
            }
        }
        // a marker's direction says which way a range goes when nothing else does
        std::optional<bool> isUpByMarker;
        for (auto& elem : range.elems) {
            if (elem.marker) isUpByMarker = (&elem == &range.elems.front()) == (elem.marker->kind == TokenKind::Gt);
        }
        std::optional<long double> first;
        std::optional<long double> second;
        std::optional<long double> last;
        if (!before.empty()) {
            first = constant(*before[0].first);
            if (!first) return pat;
        }
        if (before.size() > 1) {
            second = constant(*before[1].first);
            if (!second) return pat;
        }
        if (after) {
            last = constant(*after->first);
            if (!last) return pat;
        }
        bool isFirstOpen = !before.empty() && before[0].second;
        bool isLastOpen = after && after->second;
        bool isUp = second ? *second > *first : first && last ? (isUpByMarker ? *isUpByMarker : *first <= *last) : true;
        if (domain == Domain::Floats) {
            auto [low, high] = floatDomain(type);
            FloatAtom atom;
            atom.isRange = true;
            atom.isExact = !second;
            long double start = first ? *first : (isUp ? low : high);
            long double end = last ? *last : (isUp ? high : low);
            atom.lo = isUp ? start : end;
            atom.hi = isUp ? end : start;
            atom.isLoOpen = isUp ? isFirstOpen : isLastOpen;
            atom.isHiOpen = isUp ? isLastOpen : isFirstOpen;
            pat.kind = Pat::Kind::Floats;
            pat.floats = atom;
            return pat;
        }
        if (domain != Domain::Ints) return pat;
        IntDomain ints = intDomain(type);
        u128 stride = 1;
        if (second) {
            u128 a = biased(*first, type);
            u128 b = biased(*second, type);
            stride = a > b ? a - b : b - a;
            if (stride == 0) return pat;
        }
        IntAtom atom;
        atom.isRange = true;
        atom.stride = stride;
        u128 start = first ? biased(*first, type) : (isUp ? ints.lo : ints.hi);
        u128 end = last ? biased(*last, type) : (isUp ? ints.hi : ints.lo);
        // an open first element leaves out its whole step, and an open last one just itself
        if (isFirstOpen) {
            if (isUp ? start > ints.hi - stride : start < ints.lo + stride) atom.isEmpty = true;
            start = isUp ? start + stride : start - stride;
        }
        if (isLastOpen) {
            if (isUp ? end == ints.lo : end == ints.hi) atom.isEmpty = true;
            end = isUp ? end - 1 : end + 1;
        }
        atom.lo = isUp ? start : end;
        atom.hi = isUp ? end : start;
        if (atom.lo > atom.hi) atom.isEmpty = true;
        atom.residue = start % stride;
        pat.kind = Pat::Kind::Ints;
        pat.ints = atom;
        return pat;
    }

    bool hasOpaque(const Pat& pat) const {
        if (pat.kind == Pat::Kind::Opaque) return true;
        return std::any_of(pat.parts.begin(), pat.parts.end(), [&](const Pat& part) { return hasOpaque(part); });
    }

    // the residues a column's strides split ranges into, as many as their least common multiple, leaving out a stride that would make it more than maxModulus
    u128 modulusOf(const std::vector<const Pat*>& heads) const {
        uint64_t modulus = 1;
        for (const Pat* head : heads) {
            if (head->kind != Pat::Kind::Ints || head->ints.stride <= 1 || head->ints.stride > maxModulus) continue;
            uint64_t combined = std::lcm(modulus, static_cast<uint64_t>(head->ints.stride));
            if (combined <= maxModulus) modulus = combined;
        }
        return modulus;
    }

    // splits a type's values into cells, using the patterns at the head of a column, so each pattern covers whole cells
    std::vector<Cell> cellsOf(SemaType* type, const std::vector<const Pat*>& heads) const {
        std::vector<Cell> cells;
        switch (domainOf(type)) {
            case Domain::Bool:
            case Domain::Tool: {
                int count = domainOf(type) == Domain::Bool ? 2 : 3;
                for (int i = 0; i < count; i++) {
                    Cell cell;
                    cell.kind = Cell::Kind::Value;
                    cell.value = i;
                    cells.push_back(cell);
                }
                return cells;
            }
            case Domain::Tuple:
            case Domain::FixedArray: {
                Cell cell;
                cell.kind = Cell::Kind::Pack;
                cells.push_back(cell);
                return cells;
            }
            // a sum has a cell for each variant
            case Domain::Sum: {
                for (size_t i = 0; i < asSum(type)->variants.size(); i++) {
                    Cell cell;
                    cell.kind = Cell::Kind::Variant;
                    cell.value = static_cast<int>(i);
                    cells.push_back(cell);
                }
                return cells;
            }
            // an array on the heap has a cell for every length a pattern names, and one for every other length
            case Domain::HeapArray: {
                std::vector<size_t> lengths;
                for (const Pat* head : heads) {
                    if (head->kind == Pat::Kind::Pack) lengths.push_back(head->parts.size());
                }
                std::sort(lengths.begin(), lengths.end());
                lengths.erase(std::unique(lengths.begin(), lengths.end()), lengths.end());
                for (size_t length : lengths) {
                    Cell cell;
                    cell.kind = Cell::Kind::Length;
                    cell.length = length;
                    cells.push_back(cell);
                }
                Cell other;
                other.kind = Cell::Kind::OtherLength;
                cells.push_back(other);
                return cells;
            }
            case Domain::Ints:
                return intCells(type, heads);
            case Domain::Floats:
                return floatCells(type, heads);
            case Domain::Opaque: {
                cells.push_back(Cell{});
                return cells;
            }
        }
        return cells;
    }

    // an integer-like type's cells: the stretches between every pattern's ends, each split by residue when a stride divides it
    std::vector<Cell> intCells(SemaType* type, const std::vector<const Pat*>& heads) const {
        IntDomain domain = intDomain(type);
        u128 modulus = modulusOf(heads);
        std::vector<u128> starts{domain.lo};
        auto addEdges = [&](u128 lo, u128 hi) {
            starts.push_back(lo);
            if (hi < domain.hi) starts.push_back(hi + 1);
        };
        for (const Pat* head : heads) {
            if (head->kind == Pat::Kind::Ints && !head->ints.isEmpty) addEdges(head->ints.lo, head->ints.hi);
        }
        for (auto& [lo, hi] : domain.holes) addEdges(lo, hi);
        std::sort(starts.begin(), starts.end());
        starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
        std::vector<Cell> cells;
        for (size_t i = 0; i < starts.size(); i++) {
            u128 lo = starts[i];
            u128 hi = i + 1 < starts.size() ? starts[i + 1] - 1 : domain.hi;
            bool isHole = std::any_of(domain.holes.begin(), domain.holes.end(), [&](const std::pair<u128, u128>& hole) { return lo >= hole.first && hi <= hole.second; });
            if (isHole) continue;
            u128 count = hi - lo + 1;
            for (u128 r = 0; r < modulus; r++) {
                // a stretch shorter than the modulus only has the residues its values leave
                if (count != 0 && count < modulus && (r + modulus - lo % modulus) % modulus >= count) continue;
                Cell cell;
                cell.kind = Cell::Kind::Ints;
                cell.lo = lo;
                cell.hi = hi;
                cell.modulus = modulus;
                cell.residue = r;
                cells.push_back(cell);
            }
        }
        return cells;
    }

    // a float type's cells: every pattern's ends as points, the gaps between them, and NaN when the type can hold it
    std::vector<Cell> floatCells(SemaType* type, const std::vector<const Pat*>& heads) const {
        auto [low, high] = floatDomain(type);
        std::vector<long double> edges{low, high};
        for (const Pat* head : heads) {
            if (head->kind != Pat::Kind::Floats) continue;
            edges.push_back(std::clamp(head->floats.lo, low, high));
            edges.push_back(std::clamp(head->floats.hi, low, high));
        }
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        std::vector<Cell> cells;
        for (size_t i = 0; i < edges.size(); i++) {
            if (!std::isinf(edges[i])) {
                Cell point;
                point.kind = Cell::Kind::Point;
                point.a = edges[i];
                cells.push_back(point);
            }
            if (i + 1 == edges.size()) break;
            Cell gap;
            gap.kind = Cell::Kind::Gap;
            gap.a = edges[i];
            gap.b = edges[i + 1];
            gap.isAClosed = std::isinf(gap.a);
            gap.isBClosed = std::isinf(gap.b);
            cells.push_back(gap);
        }
        if (!asFloat(type)->isNanFree) {
            Cell nan;
            nan.kind = Cell::Kind::Nan;
            cells.push_back(nan);
        }
        return cells;
    }

    // whether a pattern matches every value in a cell, where a pattern coverage can't reason about counts as matching all of it when it's the one being asked about, and none of it when it's an arm before
    bool covers(const Pat& pat, const Cell& cell, bool isAsked) const {
        switch (pat.kind) {
            case Pat::Kind::Wild:
                return true;
            case Pat::Kind::Opaque:
                return isAsked;
            case Pat::Kind::Value:
                return cell.kind == Cell::Kind::Value && cell.value == pat.value;
            case Pat::Kind::Pack:
                return cell.kind == Cell::Kind::Pack || (cell.kind == Cell::Kind::Length && cell.length == pat.parts.size());
            case Pat::Kind::Variant:
                return cell.kind == Cell::Kind::Variant && cell.value == pat.value;
            case Pat::Kind::Ints: {
                const IntAtom& atom = pat.ints;
                if (cell.kind != Cell::Kind::Ints || atom.isEmpty || cell.lo < atom.lo || cell.hi > atom.hi) return false;
                if (atom.stride == 1) return true;
                if (cell.modulus % atom.stride != 0) return isAsked;
                return cell.residue % atom.stride == atom.residue;
            }
            case Pat::Kind::Floats: {
                const FloatAtom& atom = pat.floats;
                if (!atom.isExact && !isAsked) return false;
                if (cell.kind == Cell::Kind::Point) {
                    long double b = cell.a;
                    return (b > atom.lo && b < atom.hi) || (b == atom.lo && !atom.isLoOpen) || (b == atom.hi && !atom.isHiOpen);
                }
                if (cell.kind != Cell::Kind::Gap || atom.lo > cell.a || cell.b > atom.hi) return false;
                if (cell.isAClosed && cell.a == atom.lo && atom.isLoOpen) return false;
                return !(cell.isBClosed && cell.b == atom.hi && atom.isHiOpen);
            }
            case Pat::Kind::Nan:
                return cell.kind == Cell::Kind::Nan;
        }
        return false;
    }

    // the rows whose head covers a cell, with the head replaced by its parts, a catch-all's being catch-alls
    std::vector<Row> specialize(const std::vector<Row>& matrix, const Cell& cell, size_t arity, bool isAsked) const {
        std::vector<Row> specialized;
        for (const Row& row : matrix) {
            const Pat& head = row[0];
            if (!covers(head, cell, isAsked)) continue;
            Row next;
            if (head.kind == Pat::Kind::Pack || head.kind == Pat::Kind::Variant) {
                next = head.parts;
            } else {
                next.assign(arity, Pat{});
            }
            next.insert(next.end(), row.begin() + 1, row.end());
            specialized.push_back(std::move(next));
        }
        return specialized;
    }

    // the rows whose head is a catch-all, without it
    std::vector<Row> defaulted(const std::vector<Row>& matrix) const {
        std::vector<Row> rest;
        for (const Row& row : matrix) {
            if (row[0].kind == Pat::Kind::Wild) rest.push_back(Row(row.begin() + 1, row.end()));
        }
        return rest;
    }

    std::vector<const Pat*> column(const std::vector<Row>& matrix, const Pat* asked = nullptr) const {
        std::vector<const Pat*> heads;
        for (const Row& row : matrix) heads.push_back(&row[0]);
        if (asked) heads.push_back(asked);
        return heads;
    }

    // whether some cell is covered by no arm's head but a catch-all
    bool isPresent(const std::vector<Row>& matrix, const Cell& cell) const {
        return std::any_of(matrix.begin(), matrix.end(), [&](const Row& row) { return row[0].kind != Pat::Kind::Wild && covers(row[0], cell, false); });
    }

    // whether some value matches the asked row and no row of the matrix, column by column
    bool useful(const std::vector<Row>& matrix, const Row& asked, const std::vector<SemaType*>& types) const {
        if (asked.empty()) return matrix.empty();
        SemaType* type = types[0];
        const Pat& head = asked[0];
        std::vector<Cell> cells = cellsOf(type, column(matrix, &head));
        std::vector<SemaType*> rest(types.begin() + 1, types.end());
        auto recurse = [&](const Cell& cell) {
            std::vector<SemaType*> parts = partTypes(type, cell);
            std::vector<SemaType*> next = parts;
            next.insert(next.end(), rest.begin(), rest.end());
            std::vector<Row> one{asked};
            return useful(specialize(matrix, cell, parts.size(), false), specialize(one, cell, parts.size(), true)[0], next);
        };
        bool isCatchAll = head.kind == Pat::Kind::Wild || head.kind == Pat::Kind::Opaque;
        if (isCatchAll) {
            bool isEvery = std::all_of(cells.begin(), cells.end(), [&](const Cell& cell) { return isPresent(matrix, cell); });
            if (!isEvery) return useful(defaulted(matrix), Row(asked.begin() + 1, asked.end()), rest);
        }
        for (const Cell& cell : cells) {
            if (covers(head, cell, true) && recurse(cell)) return true;
        }
        return false;
    }

    // a value no row of the matrix matches, one pattern for each column, or nothing when they cover every value
    std::optional<std::vector<std::string>> witness(const std::vector<Row>& matrix, const std::vector<SemaType*>& types) const {
        if (types.empty()) return matrix.empty() ? std::optional<std::vector<std::string>>(std::vector<std::string>{}) : std::nullopt;
        SemaType* type = types[0];
        std::vector<Cell> cells = cellsOf(type, column(matrix));
        std::vector<SemaType*> rest(types.begin() + 1, types.end());
        std::vector<const Cell*> absent;
        for (const Cell& cell : cells) {
            if (!isPresent(matrix, cell)) absent.push_back(&cell);
        }
        if (absent.empty()) {
            for (const Cell& cell : cells) {
                std::vector<SemaType*> parts = partTypes(type, cell);
                std::vector<SemaType*> next = parts;
                next.insert(next.end(), rest.begin(), rest.end());
                auto found = witness(specialize(matrix, cell, parts.size(), false), next);
                if (!found) continue;
                std::vector<std::string> inner(found->begin(), found->begin() + parts.size());
                std::vector<std::string> result{render(type, cell, inner)};
                result.insert(result.end(), found->begin() + parts.size(), found->end());
                return result;
            }
            return std::nullopt;
        }
        auto found = witness(defaulted(matrix), rest);
        if (!found) return std::nullopt;
        // a missing piece is named when the arms name pieces of this kind, and is a catch-all when they only name single numbers, or nothing
        bool isNamed = false;
        for (const Row& row : matrix) {
            const Pat& head = row[0];
            isNamed = isNamed || head.kind == Pat::Kind::Value || head.kind == Pat::Kind::Pack || head.kind == Pat::Kind::Variant || head.kind == Pat::Kind::Nan
                || (head.kind == Pat::Kind::Ints && head.ints.isRange) || (head.kind == Pat::Kind::Floats && head.floats.isRange);
        }
        const Cell& cell = *absent[0];
        std::string written = "_";
        if (isNamed) {
            std::vector<std::string> wilds(partTypes(type, cell).size(), "_");
            written = render(type, cell, wilds);
        }
        std::vector<std::string> result{written};
        result.insert(result.end(), found->begin(), found->end());
        return result;
    }

    // writes a cell as the pattern that matches it
    std::string render(SemaType* type, const Cell& cell, const std::vector<std::string>& parts) const {
        // a record's parts are written by their fields' names
        TupleSemaType* record = asTuple(type);
        bool isRecord = record && record->isRecord() && record->names.size() == parts.size();
        auto join = [&] {
            std::string text = "[";
            for (size_t i = 0; i < parts.size(); i++) text += (i ? ", " : "") + (isRecord ? record->names[i] + " -> " : "") + parts[i];
            return text + "]";
        };
        switch (cell.kind) {
            case Cell::Kind::Value:
                if (type == builtins.boolType) return cell.value ? "true" : "false";
                return cell.value == 0 ? "false" : cell.value == 1 ? "indet" : "true";
            case Cell::Kind::Pack:
            case Cell::Kind::Length:
                return join();
            // a variant is its name, with its payload when it holds one, by its values' names when they have them
            case Cell::Kind::Variant: {
                auto& variant = asSum(type)->variants[cell.value];
                if (parts.empty()) return variant.name;
                std::string text = variant.name + "[";
                for (size_t i = 0; i < parts.size(); i++) text += (i ? ", " : "") + (variant.names.empty() ? "" : variant.names[i] + " -> ") + parts[i];
                return text + "]";
            }
            case Cell::Kind::Ints: {
                IntDomain domain = intDomain(type);
                if (cell.modulus > 1) {
                    u128 first = cell.lo + (cell.residue + cell.modulus - cell.lo % cell.modulus) % cell.modulus;
                    return intText(first, type);
                }
                if (cell.lo == cell.hi) return intText(cell.lo, type);
                bool isFromLowest = cell.lo == domain.lo;
                bool isToHighest = cell.hi == domain.hi;
                if (isFromLowest && isToHighest) return "_";
                if (isToHighest) return "[" + intText(cell.lo, type) + ", ...]";
                if (isFromLowest) return "[..., " + intText(cell.hi, type) + "]";
                return "[" + intText(cell.lo, type) + ", ..., " + intText(cell.hi, type) + "]";
            }
            case Cell::Kind::Point:
                return floatText(cell.a);
            case Cell::Kind::Gap: {
                bool isFromLowest = std::isinf(cell.a);
                bool isToHighest = std::isinf(cell.b);
                if (isFromLowest && isToHighest) return "_";
                if (isToHighest) return "[>" + floatText(cell.a) + ", ...]";
                if (isFromLowest) return "[..., <" + floatText(cell.b) + "]";
                return "[>" + floatText(cell.a) + ", ..., <" + floatText(cell.b) + "]";
            }
            case Cell::Kind::Nan:
                return "nan";
            default:
                return "_";
        }
    }

    // writes a value of an integer-like type the way a literal of it is written
    std::string intText(u128 value, SemaType* type) const {
        if (SumSemaType* sum = asSum(type)) return sum->variants[static_cast<size_t>(value)].name;
        IntDomain domain = intDomain(type);
        if (type == builtins.foolType) {
            char buffer[16];
            std::snprintf(buffer, sizeof buffer, "%.3f", static_cast<double>(value) / 255.0);
            std::string text = buffer;
            while (text.size() > 3 && text.back() == '0') text.pop_back();
            return text;
        }
        if (type == builtins.asciiType || type == builtins.runeType) {
            uint32_t code = static_cast<uint32_t>(value);
            if (code >= 0x20 && code < 0x7F && code != '\'' && code != '\\') return std::string("'") + static_cast<char>(code) + "'";
            char buffer[16];
            if (type == builtins.asciiType) {
                std::snprintf(buffer, sizeof buffer, "'\\x%02X'", code);
            } else {
                std::snprintf(buffer, sizeof buffer, "'\\u{%X}'", code);
            }
            return buffer;
        }
        bool isNegative = domain.isSigned && value < domain.bias;
        u128 magnitude = isNegative ? domain.bias - value : value - domain.bias;
        std::string digits;
        do {
            digits.insert(digits.begin(), static_cast<char>('0' + static_cast<int>(magnitude % 10)));
            magnitude /= 10;
        } while (magnitude != 0);
        return (isNegative ? "-" : "") + digits;
    }

    // writes a float the shortest way that reads back as the same value, always with a point, so it reads as a float
    std::string floatText(long double value) const {
        char buffer[64];
        for (int digits = 1; digits <= 21; digits++) {
            std::snprintf(buffer, sizeof buffer, "%.*Lg", digits, value);
            if (std::strtold(buffer, nullptr) == value) break;
        }
        std::string text = buffer;
        if (text.find_first_of(".en") == std::string::npos) text += ".0";
        return text;
    }
};
