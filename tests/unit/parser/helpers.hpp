#pragma once

#include <string>
#include <memory>
#include <algorithm>

#include "parser.hpp"

// forward declare dump helpers
inline std::string dumpType(const Type& t);

inline std::string dumpPattern(const Pattern& p);

inline std::string dumpStmt(const Stmt& s);

inline std::string dumpParams(const std::vector<Param>& ps);

inline std::string dumpDecl(const Decl& d);

// converts an expression to text
inline std::string dumpExpr(const Expr& e) {
    switch (e.kind) {
        case ExprKind::IntLiteral:
            return std::string(static_cast<const IntLiteralExpr&>(e).literal);
        case ExprKind::FloatLiteral:
            return std::string(static_cast<const FloatLiteralExpr&>(e).literal);
        case ExprKind::BoolLiteral:
            return static_cast<const BoolLiteralExpr&>(e).isIndet ? "indet" : static_cast<const BoolLiteralExpr&>(e).literal ? "true" : "false";
        case ExprKind::StringLiteral:
            return std::string(static_cast<const StringLiteralExpr&>(e).literal);
        case ExprKind::Text: {
            auto& text = static_cast<const TextExpr&>(e);
            std::string s = "(text";
            for (size_t i = 0; i < text.pieces.size(); i++) s += " '" + std::string(text.pieces[i]) + "'" + (i < text.values.size() ? " " + dumpExpr(*text.values[i]) : "");
            return s + ")";
        }
        case ExprKind::CharLiteral:
            return std::string(static_cast<const CharLiteralExpr&>(e).literal);
        case ExprKind::Identifier:
            return std::string(static_cast<const IdentifierExpr&>(e).name);
        case ExprKind::Wildcard:
            return "_";
        case ExprKind::Unary: {
            auto& u = static_cast<const UnaryExpr&>(e);
            return "(pre:" + std::string(u.op.text) + " " + dumpExpr(*u.operand) + ")";
        }
        case ExprKind::Binary: {
            auto& b = static_cast<const BinaryExpr&>(e);
            return "(" + std::string(b.op.text) + " " + dumpExpr(*b.lhs) + " " + dumpExpr(*b.rhs) + ")";
        }
        case ExprKind::ExtraBinary: {
            auto& b = static_cast<const ExtraBinaryExpr&>(e);
            return "(" + std::string(b.op.text) + " " + dumpExpr(*b.lhs) + " " + dumpExpr(*b.rhs) + ")";
        }
        case ExprKind::Chain: {
            auto& c = static_cast<const ChainExpr&>(e);
            std::string s = "(chain " + dumpExpr(*c.operands[0]);
            for (size_t i = 0; i < c.ops.size(); i++) s += " " + std::string(c.ops[i].text) + " " + dumpExpr(*c.operands[i + 1]);
            return s + ")";
        }
        case ExprKind::Pipe: {
            auto& p = static_cast<const PipeExpr&>(e);
            return "(" + std::string(p.op.text) + " " + dumpExpr(*p.lhs) + " " + dumpExpr(*p.rhs) + ")";
        }
        case ExprKind::OpRef:
            return "(op " + std::string(static_cast<const OpRefExpr&>(e).op.text) + ")";
        case ExprKind::Old:
            return "(old " + dumpExpr(*static_cast<const OldExpr&>(e).operand) + ")";
        case ExprKind::Addr:
            return "(addr " + dumpExpr(*static_cast<const AddrExpr&>(e).operand) + ")";
        case ExprKind::Call: {
            auto& c = static_cast<const CallExpr&>(e);
            std::string s = "(call " + dumpExpr(*c.callee);
            for (auto& a : c.args) s += " " + (a.name ? std::string(a.name->text) + "<-" : "") + dumpExpr(*a.value);
            return s + ")";
        }
        case ExprKind::Index: {
            auto& i = static_cast<const IndexExpr&>(e);
            if (i.field) return "(. " + dumpExpr(*i.object) + " " + std::string(i.field->text) + ")";
            std::string s = "(index " + dumpExpr(*i.object);
            for (auto& a : i.args) s += " " + dumpExpr(*a);
            return s + ")";
        }
        case ExprKind::Member: {
            auto& m = static_cast<const MemberExpr&>(e);
            return "(. " + (m.object ? dumpExpr(*m.object) + " " : "") + std::string(m.field) + ")";
        }
        case ExprKind::Construct: {
            auto& c = static_cast<const ConstructExpr&>(e);
            return "(<- " + dumpExpr(*c.target) + " " + dumpExpr(*c.pack) + ")";
        }
        case ExprKind::Pack: {
            auto& p = static_cast<const PackExpr&>(e);
            std::string s = "(pack";
            for (auto& el : p.elems) {
                s += " ";
                if (el.name) s += std::string(el.name->text) + (el.isMatched ? "->" : "<-");
                s += dumpExpr(*el.value);
            }
            if (p.hasRest) s += " ...";
            return s + ")";
        }
        case ExprKind::Range: {
            auto& r = static_cast<const RangeExpr&>(e);
            std::string s = "(range";
            for (auto& el : r.elems) {
                s += " ";
                if (!el.value) { s += "..."; continue; }
                if (el.marker) s += std::string(el.marker->text);
                s += dumpExpr(*el.value);
            }
            return s + ")";
        }
        case ExprKind::Compr: {
            auto& c = static_cast<const ComprExpr&>(e);
            std::string s = "(compr " + dumpExpr(*c.head);
            for (auto& cl : c.clauses) {
                if (cl.pattern) s += " (in " + dumpPattern(*cl.pattern) + " " + dumpExpr(*cl.expr) + ")";
                else s += " " + dumpExpr(*cl.expr);
            }
            return s + ")";
        }
        case ExprKind::Fold: {
            auto& f = static_cast<const FoldExpr&>(e);
            return "(fold " + dumpExpr(*f.reducer) + " " + dumpExpr(*f.seed) + " " + dumpExpr(*f.sequence) + ")";
        }
        case ExprKind::Ann: {
            auto& a = static_cast<const AnnExpr&>(e);
            return "(:: " + dumpExpr(*a.expr) + " " + dumpType(*a.annotation) + ")";
        }
        case ExprKind::TypeExpr:
            return "(type " + dumpType(*static_cast<const TypeExprExpr&>(e).typeExpr) + ")";
        case ExprKind::Closure: {
            auto& c = static_cast<const ClosureExpr&>(e);
            std::string s = "(fn";
            if (!c.captures.empty()) {
                s += " [";
                for (size_t i = 0; i < c.captures.size(); i++) s += (i ? " " : "") + dumpExpr(*c.captures[i]);
                s += "]";
            }
            s += " " + dumpParams(c.params);
            if (c.outputs) s += " -> " + dumpParams(*c.outputs);
            return s + " " + dumpExpr(*c.body) + ")";
        }
        case ExprKind::Block: {
            auto& b = static_cast<const BlockExpr&>(e);
            std::string s = "(block";
            if (b.name) s += ":" + std::string(b.name->text);
            for (auto& st : b.stmts) s += " " + dumpStmt(*st);
            return s + ")";
        }
        case ExprKind::Match: {
            auto& m = static_cast<const MatchExpr&>(e);
            std::string s = "(match";
            if (m.name) s += ":" + std::string(m.name->text);
            if (m.equality) s += " (eq " + std::string(m.equality->text) + ")";
            if (m.subject) s += " " + dumpExpr(*m.subject);
            for (auto& arm : m.arms) s += " (" + dumpPattern(*arm.pattern) + " -> " + dumpExpr(*arm.body) + ")";
            return s + ")";
        }
        case ExprKind::Repeat: {
            auto& r = static_cast<const RepeatExpr&>(e);
            std::string s = "(repeat";
            if (r.name) s += ":" + std::string(r.name->text);
            if (r.binder) s += " (for " + dumpPattern(*r.binder) + (r.binderType ? " :: " + dumpType(*r.binderType) : "") + " " + dumpExpr(*r.source) + ")";
            if (r.cond) s += " (while " + dumpExpr(*r.cond) + ")";
            if (r.invariant) s += " (wit " + dumpExpr(*r.invariant) + ")";
            return s + " " + dumpExpr(*r.body) + ")";
        }
        case ExprKind::Chunk: {
            auto& c = static_cast<const ChunkExpr&>(e);
            std::string s = "(chunk";
            if (c.name) s += ":" + std::string(c.name->text);
            return s + " " + dumpExpr(*c.body) + ")";
        }
        case ExprKind::Error:
            return "<error>";
    }
    return "<unknown>";
}

// converts a generic argument to text
inline std::string dumpArg(const GenericArg& a) {
    return a.type ? dumpType(*a.type) : dumpExpr(*a.value);
}

// converts a type to text
inline std::string dumpType(const Type& t) {
    switch (t.kind) {
        case TypeKind::Named: {
            auto& n = static_cast<const NamedType&>(t);
            std::string name;
            for (size_t i = 0; i < n.path.size(); i++) name += (i ? "." : "") + std::string(n.path[i].text);
            if (n.args.empty()) return name;
            std::string s = "(" + name;
            for (auto& a : n.args) s += " " + dumpArg(a);
            return s + ")";
        }
        case TypeKind::Qualified: {
            auto& q = static_cast<const QualifiedType&>(t);
            const char* pos = q.position == QualPosition::Handle ? "@handle" : q.position == QualPosition::Elements ? "@elems" : "@value";
            std::string s = "(" + std::string(q.qualifier.text) + pos;
            if (q.inner) s += " " + dumpType(*q.inner);
            return s + ")";
        }
        case TypeKind::Handle: {
            auto& h = static_cast<const HandleType&>(t);
            std::string s = "(" + std::string(h.handle.text);
            if (h.arg) s += " [" + dumpArg(*h.arg) + "]";
            return s + " " + dumpType(*h.inner) + ")";
        }
        case TypeKind::Mode: {
            auto& m = static_cast<const ModeType&>(t);
            std::string s = "(" + std::string(m.mode.text);
            if (m.inner) s += " " + dumpType(*m.inner);
            return s + ")";
        }
        case TypeKind::Tuple: {
            auto& tu = static_cast<const TupleType&>(t);
            std::string s = "(tuple";
            for (auto& el : tu.elems) s += " " + dumpType(*el);
            return s + ")";
        }
        case TypeKind::Record: {
            auto& r = static_cast<const RecordType&>(t);
            std::string s = "(record";
            for (auto& f : r.fields) s += " " + std::string(f.name.text) + ":" + dumpType(*f.type);
            return s + ")";
        }
        case TypeKind::Refined: {
            auto& r = static_cast<const RefinedType&>(t);
            std::string s = "(refine " + dumpType(*r.inner);
            if (r.binder) s += " " + std::string(r.binder->text) + " :";
            return s + " " + dumpExpr(*r.predicate) + ")";
        }
        case TypeKind::Error:
            return "<error-type>";
    }
    return "<unknown-type>";
}

// converts a list of name :: type params to text
inline std::string dumpParams(const std::vector<Param>& ps) {
    std::string s = "(";
    for (size_t i = 0; i < ps.size(); i++) {
        if (i) s += " ";
        s += std::string(ps[i].name.text);
        if (ps[i].type) s += ":" + dumpType(*ps[i].type);
        if (ps[i].fallback) s += "<-" + dumpExpr(*ps[i].fallback);
    }
    return s + ")";
}

// converts a pattern to text
inline std::string dumpPattern(const Pattern& p) {
    switch (p.kind) {
        case PatternKind::Literal:
            return dumpExpr(*static_cast<const LiteralPattern&>(p).literal);
        case PatternKind::Wildcard:
            return "_";
        case PatternKind::Binder: {
            auto& binder = static_cast<const BinderPattern&>(p);
            return std::string(binder.name.text) + (binder.type ? ":" + dumpType(*binder.type) : "");
        }
        case PatternKind::Variant: {
            auto& v = static_cast<const VariantPattern&>(p);
            std::string s = "(" + (v.sum ? std::string(v.sum->text) + "." : "") + std::string(v.name.text);
            if (!v.payload) return s + ")";
            for (auto& el : v.payload->elems) s += " " + (el.name ? std::string(el.name->text) + "->" : "") + dumpPattern(*el.pattern);
            if (v.payload->hasRest) s += " ...";
            return s + ")";
        }
        case PatternKind::Pack: {
            auto& pk = static_cast<const PackPattern&>(p);
            std::string s = "(pack";
            for (auto& el : pk.elems) {
                s += " ";
                if (el.name) s += std::string(el.name->text) + "->";
                s += dumpPattern(*el.pattern);
            }
            if (pk.hasRest) s += " ...";
            return s + ")";
        }
        case PatternKind::Range: {
            auto& r = static_cast<const RangePattern&>(p);
            std::string s = "(range";
            for (auto& el : r.range->elems) {
                s += " ";
                if (!el.value) { s += "..."; continue; }
                if (el.marker) s += std::string(el.marker->text);
                s += dumpExpr(*el.value);
            }
            return s + ")";
        }
        case PatternKind::SetBuilder: {
            auto& sb = static_cast<const SetBuilderPattern&>(p);
            std::string s = "(set " + dumpPattern(*sb.binder);
            for (auto& pr : sb.predicates) s += " " + dumpExpr(*pr);
            return s + ")";
        }
        case PatternKind::Guard:
            return "(guard " + dumpExpr(*static_cast<const GuardPattern&>(p).cond) + ")";
        case PatternKind::Error:
            return "<error-pattern>";
    }
    return "<unknown-pattern>";
}

// converts a statement to text
inline std::string dumpStmt(const Stmt& s) {
    switch (s.kind) {
        case StmtKind::Assign: {
            auto& a = static_cast<const AssignStmt&>(s);
            std::string op = a.op ? std::string(a.op->text) : a.isPassing ? "<-|" : "<-";
            const Expr& value = a.isPassing ? *static_cast<const MatchExpr&>(*a.value).subject : *a.value;
            return "(" + op + " " + dumpExpr(*a.place) + " " + dumpExpr(value) + ")";
        }
        case StmtKind::Expr:
            return "(expr " + dumpExpr(*static_cast<const ExprStmt&>(s).expr) + ")";
        case StmtKind::Yield: {
            auto& y = static_cast<const YieldStmt&>(s);
            std::string r = "(-|";
            if (y.value) r += " " + dumpExpr(*y.value);
            if (y.target) r += " to:" + std::string(y.target->text);
            if (y.isHeader) r += " to:()";
            return r + ")";
        }
        case StmtKind::Let: {
            auto& l = static_cast<const LetStmt&>(s);
            std::string r = "(let " + dumpPattern(*l.pattern);
            if (l.type) r += " :: " + dumpType(*l.type);
            const Expr& init = l.isPassing ? *static_cast<const MatchExpr&>(*l.init).subject : *l.init;
            return r + (l.isPassing ? " <-| " : " <- ") + dumpExpr(init) + ")";
        }
        case StmtKind::Wit: {
            auto& w = static_cast<const WitStmt&>(s);
            std::string r = "(wit " + dumpExpr(*w.predicate);
            if (w.bound) r += " :: " + dumpType(*w.bound);
            return r + ")";
        }
        case StmtKind::Assert:
            return "(assert " + dumpExpr(*static_cast<const AssertStmt&>(s).cond) + ")";
        case StmtKind::Decl:
            return dumpDecl(*static_cast<const DeclStmt&>(s).decl);
        case StmtKind::Attr: {
            auto& a = static_cast<const AttrStmt&>(s);
            std::string r = "(@" + std::string(a.name.text);
            for (auto& arg : a.args) r += " " + (arg.name ? std::string(arg.name->text) + "<-" : "") + dumpExpr(*arg.value);
            if (a.target) r += " " + dumpStmt(*a.target);
            return r + ")";
        }
        case StmtKind::Error:
            return "<error-stmt>";
    }
    return "<unknown-stmt>";
}

// converts generic parameters to text
inline std::string dumpGenerics(const std::vector<GenericParam>& gs) {
    std::string s = "[";
    for (size_t i = 0; i < gs.size(); i++) {
        if (i) s += " ";
        s += std::string(gs[i].name.text);
        for (size_t j = 0; j < gs[i].bounds.size(); j++) s += (j ? "&" : "::") + dumpType(*gs[i].bounds[j]);
        if (gs[i].fallback) s += "<-" + dumpArg(*gs[i].fallback);
    }
    return s + "]";
}

// converts an export or import list to text
inline std::string dumpItems(const std::vector<ModuleItem>& items) {
    std::string s;
    for (auto& it : items) {
        s += " ";
        if (it.fields.empty()) { s += std::string(it.name.text); continue; }
        s += "(" + std::string(it.name.text);
        for (auto& f : it.fields) s += " " + std::string(f.text);
        s += ")";
    }
    return s;
}

// converts a declaration to text
inline std::string dumpDecl(const Decl& d) {
    switch (d.kind) {
        case DeclKind::Fn: {
            auto& f = static_cast<const FnDecl&>(d);
            std::string s = "(fn-decl " + std::string(f.name.text);
            if (!f.generics.empty()) s += " " + dumpGenerics(f.generics);
            s += " " + dumpParams(f.inputs) + " -> " + (f.isNever ? std::string("never") : dumpParams(f.outputs));
            if (f.obligations) s += " (wit " + dumpExpr(*f.obligations) + ")";
            s += f.body ? " " + dumpExpr(*f.body) : " no-body";
            return s + ")";
        }
        case DeclKind::Type: {
            auto& t = static_cast<const TypeDecl&>(d);
            std::string s = "(type " + std::string(t.name.text);
            if (!t.generics.empty()) s += " " + dumpGenerics(t.generics);
            switch (t.form) {
                case TypeForm::Newtype: s += " newtype"; break;
                case TypeForm::Refinement: s += " refinement"; break;
                case TypeForm::Product: s += " product"; break;
                case TypeForm::Sum: s += " sum"; break;
                case TypeForm::Enum: s += " enum"; break;
                case TypeForm::Protocol: s += " protocol"; break;
            }
            if (t.rhs) s += " " + dumpType(*t.rhs);
            for (auto& v : t.variants) {
                if (v.payload.empty()) { s += " " + std::string(v.name.text); continue; }
                s += " (" + std::string(v.name.text);
                for (size_t i = 0; i < v.payload.size(); i++) s += " " + (v.names[i] ? std::string(v.names[i]->text) + ":" : "") + dumpType(*v.payload[i]);
                s += ")";
            }
            for (auto& m : t.members) s += " " + dumpDecl(*m);
            return s + ")";
        }
        case DeclKind::Export:
            return "(export" + dumpItems(static_cast<const ExportDecl&>(d).items) + ")";
        case DeclKind::Import: {
            auto& i = static_cast<const ImportDecl&>(d);
            std::string path;
            for (size_t j = 0; j < i.path.size(); j++) path += (j ? "." : "") + std::string(i.path[j].text);
            return "(import" + dumpItems(i.items) + " <- " + path + ")";
        }
        case DeclKind::Error:
            return "<error-decl>";
    }
    return "<unknown-decl>";
}

// lexes one input and makes a parser over it, owning the source and tokens whatever it parses points into, named apart from the printer tests' Parsed since both link into one binary
struct Parsing {
    SourceManager sm;
    DiagnosticEngine diag{sm};
    std::vector<Token> tokens;
    std::unique_ptr<Parser> parser;
    explicit Parsing(const std::string& input) {
        sm.loadString(input);
        tokens = Lexer(diag).lex();
        parser = std::make_unique<Parser>(tokens, diag);
    }
};

// parses input and returns text representation
inline std::string parseDump(const std::string& input) {
    Parsing parsed(input);
    return dumpExpr(*parsed.parser->parseExpr());
}

// parses input and returns the outer expression's kind
inline ExprKind parseKind(const std::string& input) {
    Parsing parsed(input);
    return parsed.parser->parseExpr()->kind;
}

// parses input and returns how many errors lexing and parsing reported
inline size_t parseErrors(const std::string& input) {
    Parsing parsed(input);
    parsed.parser->parseExpr();
    return parsed.diag.errorCount();
}

// parses input as one statement and returns text representation
inline std::string stmtDump(const std::string& input) {
    Parsing parsed(input);
    return dumpStmt(*parsed.parser->parseStmt());
}

// parses input as a type and returns text representation
inline std::string typeDump(const std::string& input) {
    Parsing parsed(input);
    return dumpType(*parsed.parser->parseType());
}

// parses input as a pattern and returns text representation
inline std::string patternDump(const std::string& input) {
    Parsing parsed(input);
    return dumpPattern(*parsed.parser->parsePattern());
}

// parses input as a whole program and returns text representation, one statement per line
inline std::string programDump(const std::string& input) {
    Parsing parsed(input);
    auto program = parsed.parser->parseProgram();
    std::string s;
    for (size_t i = 0; i < program.size(); i++) s += (i ? "\n" : "") + dumpStmt(*program[i]);
    return s;
}

// parses input as statements up to the end, the way the compiler does, and returns how many errors lexing and parsing reported
inline size_t stmtErrors(const std::string& input) {
    Parsing parsed(input);
    parsed.parser->parseProgram();
    return parsed.diag.errorCount();
}
