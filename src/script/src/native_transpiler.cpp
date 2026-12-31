#include "native_transpiler.hpp"

#include "script_syntax.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace oe::script::native {
namespace {

std::string escape_cpp_string(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (unsigned char c : s) {
        if (c == '\\' || c == '"' || c == '?') { // `?`: no trigraphs
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20 || c >= 0x7f) {
            // Always three octal digits: unlike \x, a following digit cannot join them.
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\%03o", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

// A literal that the script may write into, as in CINT: its own static buffer, whose
// capacity the host is told.
std::string writable_literal(const std::string& literal) {
    return "([]() -> char* { static char _oe_b[] = " + literal +
           "; ::oe_rt::lit_cap(_oe_b, sizeof(_oe_b)); return _oe_b; }())";
}

// API functions with a non-const reference parameter. CINT binds a temporary to it.
bool takes_non_const_reference(std::string_view name) {
    static const std::unordered_set<std::string_view> kSet = {
        "Distance", "DistanceXY", "OccludesSightLine", "GetTargetPoint",
        "SetObjectToEquipmentLocation", "AddPassenger", "RemovePassenger", "AddTransport",
        "RemoveTransport", "IsInsideVirtualObject", "PrintObjectText",
    };
    return kSet.contains(name);
}

bool is_null_constant(const std::string& code) { return code == "0" || code == "NULL"; }

bool is_arithmetic_type_name(std::string_view type) {
    static const std::unordered_set<std::string_view> kSet = {
        "char", "short", "int", "long", "long long", "unsigned", "unsigned char", "unsigned short",
        "unsigned int", "unsigned long", "long int", "short int",
    };
    return kSet.contains(type);
}

// ---------------------------------------------------------------------------
// Function Body AST & Lowering
// ---------------------------------------------------------------------------

struct Expr {
    std::string code;
    int line = 0;
    bool is_string_lit = false;
    bool is_ident = false;
    std::string ident_name;
    bool is_this = false;
};

struct LocalDeclItem {
    std::string name;
    int ptr_stars = 0;
    bool is_ref = false;
    std::vector<std::string> array_dims; // empty = scalar; {""} = unsized []
    enum class InitKind { None, Assign, Ctor, Brace } init_kind = InitKind::None;
    std::string init_code;      // lowered initializer expression or ctor args
    bool init_is_strlit = false;
    std::size_t strlit_len = 0;
    int line = 0;
    bool hoisted = false;
    bool is_second_decl = false; // for non-hoisted duplicate (won't happen once hoisted)
};

struct Stmt {
    enum class Kind {
        Empty,
        Block,
        ExprStmt,
        Decl,
        If,
        For,
        While,
        DoWhile,
        Switch,
        Return,
        Break,
        Continue,
        Goto,
        Label,
        CaseLabel,
        DefaultLabel,
    };
    Kind kind = Kind::Empty;
    int line = 0;
    int block_id = 0;

    // Block / Switch body
    std::vector<std::unique_ptr<Stmt>> stmts;
    // ExprStmt / Return / If cond / While cond / DoWhile cond / Switch expr / Case expr
    Expr expr;
    // If / For / While / DoWhile sub-statements
    std::unique_ptr<Stmt> init_stmt; // For init
    std::unique_ptr<Stmt> body;      // If then, Loop body
    std::unique_ptr<Stmt> else_body; // If else
    Expr inc_expr;                   // For increment
    // Label / Goto
    std::string label;
    // Decl
    bool decl_is_const = false;
    bool decl_is_static = false;
    std::string decl_base_type;
    std::vector<LocalDeclItem> decl_items;
    // Switch metadata
    bool is_string_switch = false;
};

// ---------------------------------------------------------------------------
// Body Parser (recursive descent for statements and expressions)
// ---------------------------------------------------------------------------

class BodyParser {
public:
    BodyParser(const std::vector<Token>& toks, std::size_t start, std::size_t end,
               const std::unordered_set<std::string>& user_types,
               const std::unordered_set<std::string>& initial_cstrs, std::string ret_type)
        : toks_(toks), pos_(start), end_(end), user_types_(user_types), cstr_names_(initial_cstrs),
          ret_type_(std::move(ret_type)) {}

    // Names of pointers to objects, and of script functions that take a `char*`.
    void set_context(std::unordered_set<std::string> object_pointers,
                     const std::unordered_set<std::string>& char_ptr_functions) {
        object_pointers_ = std::move(object_pointers);
        char_ptr_functions_ = &char_ptr_functions;
    }

    std::unique_ptr<Stmt> parse_compound_body() {
        auto blk = parse_block();
        return blk;
    }

    bool ok() const { return ok_; }
    const std::string& error() const { return err_; }
    const std::unordered_set<std::string>& used_idents() const { return used_idents_; }
    bool has_loops() const { return has_loops_; }

private:
    const Token& peek(std::size_t offset = 0) const {
        if (pos_ + offset >= end_) return eof_tok_;
        return toks_[pos_ + offset];
    }
    const Token& advance() {
        if (pos_ >= end_) return eof_tok_;
        return toks_[pos_++];
    }
    bool at_end() const { return pos_ >= end_; }
    bool is_punct(std::string_view p, std::size_t offset = 0) const {
        const Token& t = peek(offset);
        return t.kind == TokKind::Punct && t.text == p;
    }
    bool is_ident(std::string_view s, std::size_t offset = 0) const {
        const Token& t = peek(offset);
        return t.kind == TokKind::Ident && t.text == s;
    }
    bool match_punct(std::string_view p) {
        if (is_punct(p)) {
            advance();
            return true;
        }
        return false;
    }
    void fail(std::string msg) {
        if (ok_) {
            ok_ = false;
            err_ = std::move(msg);
        }
    }

    bool is_known_type_at(std::size_t p, std::size_t* after_type = nullptr) const {
        std::size_t cur = p;
        // Optional qualifiers
        while (cur < end_ && toks_[cur].kind == TokKind::Ident &&
               (toks_[cur].text == "const" || toks_[cur].text == "static" ||
                toks_[cur].text == "unsigned" || toks_[cur].text == "signed" ||
                toks_[cur].text == "struct" || toks_[cur].text == "class" ||
                toks_[cur].text == "enum")) {
            // `unsigned` or `signed` alone can be a type!
            if ((toks_[cur].text == "unsigned" || toks_[cur].text == "signed") &&
                (cur + 1 >= end_ || toks_[cur + 1].kind != TokKind::Ident ||
                 (!builtin_type_keywords().contains(toks_[cur + 1].text) &&
                  toks_[cur + 1].text != "const"))) {
                ++cur;
                if (after_type) *after_type = cur;
                return true;
            }
            ++cur;
        }
        if (cur >= end_ || toks_[cur].kind != TokKind::Ident) return false;
        const std::string& w = toks_[cur].text;
        // Qualified enum/type like OEFire::FireClass
        if (cur + 2 < end_ && toks_[cur + 1].kind == TokKind::Punct && toks_[cur + 1].text == "::" &&
            toks_[cur + 2].kind == TokKind::Ident) {
            std::string q = w + "::" + toks_[cur + 2].text;
            if (legacy_api_qualified_types().contains(q) || user_types_.contains(q)) {
                cur += 3;
                while (cur < end_ && toks_[cur].kind == TokKind::Ident && toks_[cur].text == "const") ++cur;
                if (after_type) *after_type = cur;
                return true;
            }
            return false;
        }
        if (builtin_type_keywords().contains(w) || legacy_api_types().contains(w) ||
            user_types_.contains(w)) {
            ++cur;
            // Multi-word built-in types: `long int`, `long long`, `short int`, `long double`
            while (cur < end_ && toks_[cur].kind == TokKind::Ident &&
                   (toks_[cur].text == "int" || toks_[cur].text == "long" ||
                    toks_[cur].text == "double" || toks_[cur].text == "char" ||
                    toks_[cur].text == "const")) {
                ++cur;
            }
            if (after_type) *after_type = cur;
            return true;
        }
        return false;
    }

    // Distinguishes a variable declaration from a functional cast or expression statement.
    bool looks_like_declaration() const {
        std::size_t cur = pos_;
        // Must not start with control keyword
        if (cur >= end_) return false;
        if (toks_[cur].kind == TokKind::Ident) {
            const std::string& w = toks_[cur].text;
            if (w == "if" || w == "else" || w == "for" || w == "while" || w == "do" ||
                w == "switch" || w == "case" || w == "default" || w == "return" ||
                w == "break" || w == "continue" || w == "goto" || w == "delete" || w == "new") {
                return false;
            }
        }
        std::size_t after = cur;
        if (!is_known_type_at(cur, &after)) return false;
        // Skip pointer/reference/const tokens
        while (after < end_ &&
               ((toks_[after].kind == TokKind::Punct &&
                 (toks_[after].text == "*" || toks_[after].text == "&")) ||
                (toks_[after].kind == TokKind::Ident && toks_[after].text == "const"))) {
            ++after;
        }
        // Must be followed by an identifier (variable name), NOT `(` or `::` or `.`
        if (after >= end_ || toks_[after].kind != TokKind::Ident) return false;
        // If followed by `::`, it's a static member call/expr on a type!
        if (after + 1 < end_ && toks_[after + 1].kind == TokKind::Punct &&
            toks_[after + 1].text == "::") {
            return false;
        }
        return true;
    }

    std::unique_ptr<Stmt> parse_block() {
        auto blk = std::make_unique<Stmt>();
        blk->kind = Stmt::Kind::Block;
        blk->line = peek().line;
        blk->block_id = ++next_block_id_;
        if (!match_punct("{")) {
            fail("expected '{'");
            return blk;
        }
        while (!at_end() && !is_punct("}") && ok_) {
            blk->stmts.push_back(parse_stmt());
        }
        if (!match_punct("}")) fail("expected '}'");
        return blk;
    }

    std::unique_ptr<Stmt> parse_stmt() {
        if (!ok_ || at_end()) return std::make_unique<Stmt>();

        if (is_punct("{")) return parse_block();
        if (is_punct(";")) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::Empty;
            s->line = advance().line;
            return s;
        }
        if (is_ident("if")) return parse_if();
        if (is_ident("for")) return parse_for();
        if (is_ident("while")) return parse_while();
        if (is_ident("do")) return parse_do_while();
        if (is_ident("switch")) return parse_switch();
        if (is_ident("return")) return parse_return();
        if (is_ident("break")) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::Break;
            s->line = advance().line;
            match_punct(";");
            return s;
        }
        if (is_ident("continue")) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::Continue;
            s->line = advance().line;
            match_punct(";");
            return s;
        }
        if (is_ident("goto")) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::Goto;
            s->line = advance().line;
            has_loops_ = true; // backward goto could form a loop
            if (peek().kind == TokKind::Ident) s->label = advance().text;
            match_punct(";");
            return s;
        }
        if (is_ident("case")) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::CaseLabel;
            s->line = advance().line;
            s->expr = parse_expr(/*allow_comma=*/false, /*stop_at_colon=*/true);
            match_punct(":");
            return s;
        }
        if (is_ident("default") && is_punct(":", 1)) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::DefaultLabel;
            s->line = advance().line;
            advance(); // ':'
            return s;
        }
        // Label: `ident :`
        if (peek().kind == TokKind::Ident && is_punct(":", 1)) {
            auto s = std::make_unique<Stmt>();
            s->kind = Stmt::Kind::Label;
            s->line = peek().line;
            s->label = advance().text;
            advance(); // ':'
            return s;
        }
        if (looks_like_declaration()) {
            return parse_local_decl(/*expect_semi=*/true);
        }

        // Expression statement
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::ExprStmt;
        s->line = peek().line;
        s->expr = parse_expr(/*allow_comma=*/true);
        if (!match_punct(";")) {
            // Tolerate missing ';' before '}' if at end of block
            if (!is_punct("}")) fail("expected ';' after expression at line " + std::to_string(s->line));
        }
        return s;
    }

    std::unique_ptr<Stmt> parse_if() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::If;
        s->line = advance().line;
        if (!match_punct("(")) {
            fail("expected '(' after if");
            return s;
        }
        s->expr = parse_expr(/*allow_comma=*/true);
        if (!match_punct(")")) {
            fail("expected ')' after if condition");
            return s;
        }
        s->body = parse_stmt();
        if (is_ident("else")) {
            advance();
            s->else_body = parse_stmt();
        }
        return s;
    }

    std::unique_ptr<Stmt> parse_for() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::For;
        s->line = advance().line;
        has_loops_ = true;
        if (!match_punct("(")) {
            fail("expected '(' after for");
            return s;
        }
        if (!is_punct(";")) {
            if (looks_like_declaration()) {
                s->init_stmt = parse_local_decl(/*expect_semi=*/true);
            } else {
                auto init = std::make_unique<Stmt>();
                init->kind = Stmt::Kind::ExprStmt;
                init->line = peek().line;
                init->expr = parse_expr(/*allow_comma=*/true);
                match_punct(";");
                s->init_stmt = std::move(init);
            }
        } else {
            advance(); // ';'
        }
        if (!is_punct(";")) {
            s->expr = parse_expr(/*allow_comma=*/true);
        }
        if (!match_punct(";")) {
            fail("expected ';' in for");
            return s;
        }
        if (!is_punct(")")) {
            s->inc_expr = parse_expr(/*allow_comma=*/true);
        }
        if (!match_punct(")")) {
            fail("expected ')' in for");
            return s;
        }
        s->body = parse_stmt();
        return s;
    }

    std::unique_ptr<Stmt> parse_while() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::While;
        s->line = advance().line;
        has_loops_ = true;
        if (!match_punct("(")) {
            fail("expected '(' after while");
            return s;
        }
        s->expr = parse_expr(/*allow_comma=*/true);
        if (!match_punct(")")) {
            fail("expected ')' after while condition");
            return s;
        }
        s->body = parse_stmt();
        return s;
    }

    std::unique_ptr<Stmt> parse_do_while() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::DoWhile;
        s->line = advance().line;
        has_loops_ = true;
        s->body = parse_stmt();
        if (!is_ident("while")) {
            fail("expected 'while' after do body");
            return s;
        }
        advance();
        if (!match_punct("(")) {
            fail("expected '(' after while");
            return s;
        }
        s->expr = parse_expr(/*allow_comma=*/true);
        if (!match_punct(")")) {
            fail("expected ')' after do-while condition");
            return s;
        }
        match_punct(";");
        return s;
    }

    std::unique_ptr<Stmt> parse_switch() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::Switch;
        s->line = advance().line;
        if (!match_punct("(")) {
            fail("expected '(' after switch");
            return s;
        }
        s->expr = parse_expr(/*allow_comma=*/true);
        if (!match_punct(")")) {
            fail("expected ')' after switch expression");
            return s;
        }
        if (!match_punct("{")) {
            fail("expected '{' after switch(...)");
            return s;
        }
        s->block_id = ++next_block_id_;
        while (!at_end() && !is_punct("}") && ok_) {
            s->stmts.push_back(parse_stmt());
        }
        if (!match_punct("}")) fail("expected '}' closing switch");

        // Detect string switch: expression is a known cstr OR any case label is a string lit / cstr
        if (s->expr.is_string_lit || (s->expr.is_ident && cstr_names_.contains(s->expr.ident_name))) {
            s->is_string_switch = true;
        }
        for (const auto& child : s->stmts) {
            if (child->kind == Stmt::Kind::CaseLabel) {
                if (child->expr.is_string_lit ||
                    (child->expr.is_ident && cstr_names_.contains(child->expr.ident_name))) {
                    s->is_string_switch = true;
                    break;
                }
            }
        }
        return s;
    }

    std::unique_ptr<Stmt> parse_return() {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::Return;
        s->line = advance().line;
        if (!is_punct(";")) {
            s->expr = parse_expr(/*allow_comma=*/true);
        }
        match_punct(";");
        return s;
    }

    std::unique_ptr<Stmt> parse_local_decl(bool expect_semi) {
        auto s = std::make_unique<Stmt>();
        s->kind = Stmt::Kind::Decl;
        s->line = peek().line;

        // Specifiers & base type
        std::string base;
        while (!at_end() && peek().kind == TokKind::Ident) {
            const std::string& w = peek().text;
            if (w == "const") {
                s->decl_is_const = true;
                advance();
            } else if (w == "static") {
                s->decl_is_static = true;
                advance();
            } else if (w == "struct" || w == "class" || w == "enum") {
                advance();
            } else if (w == "unsigned" || w == "signed") {
                if (!base.empty()) base += ' ';
                base += advance().text;
            } else {
                break;
            }
        }
        if (!at_end() && peek().kind == TokKind::Ident) {
            if (is_punct("::", 1) && peek(2).kind == TokKind::Ident) {
                if (!base.empty()) base += ' ';
                base += advance().text;
                base += advance().text;
                base += advance().text;
            } else if (builtin_type_keywords().contains(peek().text) ||
                       legacy_api_types().contains(peek().text) ||
                       user_types_.contains(peek().text)) {
                if (!base.empty()) base += ' ';
                base += advance().text;
                while (!at_end() && peek().kind == TokKind::Ident &&
                       (peek().text == "int" || peek().text == "long" ||
                        peek().text == "double" || peek().text == "char")) {
                    base += ' ';
                    base += advance().text;
                }
            }
        }
        while (!at_end() && peek().kind == TokKind::Ident && peek().text == "const") {
            s->decl_is_const = true;
            advance();
        }
        if (base == "unsigned" || base == "signed") base += " int";
        s->decl_base_type = base;
        // Scripts start in CINT and switch to native in mid-game: a static local's state
        // would be left behind.
        if (s->decl_is_static) fail("static local variable");

        // Parse declarator list
        bool newline_ended = false;
        while (!at_end() && ok_) {
            LocalDeclItem item;
            item.line = peek().line;
            while (is_punct("*") || is_punct("&") || is_ident("const")) {
                if (is_punct("*")) ++item.ptr_stars;
                else if (is_punct("&")) item.is_ref = true;
                advance();
            }
            if (peek().kind != TokKind::Ident) {
                fail("expected variable name in declaration at line " + std::to_string(s->line));
                return s;
            }
            item.name = advance().text;
            if (is_cpp_keyword(item.name)) fail("variable named '" + item.name + "', a C++ keyword");
            if (item.ptr_stars == 1 && base != "char") object_pointers_.insert(item.name);

            // Array dimensions
            while (match_punct("[")) {
                if (is_punct("]")) {
                    item.array_dims.push_back("");
                    advance();
                } else {
                    Expr dim = parse_expr(/*allow_comma=*/false);
                    item.array_dims.push_back(dim.code);
                    if (!match_punct("]")) {
                        fail("expected ']' in array declaration");
                        return s;
                    }
                }
            }

            // Track local string variables for string-switch detection
            if (base == "char" && (item.ptr_stars == 1 || item.array_dims.size() == 1)) {
                cstr_names_.insert(item.name);
            }

            // `int i == 1`: CINT ignores the value. A new variable is 0, one declared before
            // keeps its value, exactly as `int i` does.
            if (match_punct("==")) {
                parse_expr(/*allow_comma=*/false);
            } else if (match_punct("=")) {
                if (is_punct("{")) {
                    item.init_kind = LocalDeclItem::InitKind::Brace;
                    item.init_code = parse_brace_init(item.ptr_stars > 0);
                } else {
                    item.init_kind = LocalDeclItem::InitKind::Assign;
                    Expr init = parse_expr(/*allow_comma=*/false);
                    const bool is_char_array = base == "char" && item.ptr_stars == 0 && !item.array_dims.empty();
                    if (is_char_array) {
                        if (!init.is_string_lit) fail("char array initialised from a value");
                    } else if (item.ptr_stars > 0) {
                        if (base != "char") object_to_pointer(init);
                        if (base == "char" && item.ptr_stars == 1 && !s->decl_is_const && !init.is_string_lit) {
                            drop_const(init.code);
                        }
                        store_value(init);
                    } else if (init.code.starts_with("::oe_rt::addr(")) {
                        store_value(init);
                    }
                    item.init_code = init.code;
                    if (init.is_string_lit) {
                        item.init_is_strlit = true;
                        item.strlit_len = init.code.size();
                    }
                }
            } else if (match_punct("(")) {
                item.init_kind = LocalDeclItem::InitKind::Ctor;
                std::string args;
                while (!at_end() && !is_punct(")") && ok_) {
                    if (!args.empty()) args += ", ";
                    args += parse_argument(base);
                    if (!match_punct(",")) break;
                }
                int close_line = peek().line;
                if (!match_punct(")")) {
                    fail("expected ')' in constructor declaration");
                    return s;
                }
                item.init_code = std::move(args);
                // CINT quirk: missing ';' after `Type name(args)` when next token is on a later line!
                if (expect_semi && !is_punct(";") && !is_punct(",") && peek().line > close_line) {
                    s->decl_items.push_back(std::move(item));
                    newline_ended = true;
                    break;
                }
            }

            s->decl_items.push_back(std::move(item));
            if (!match_punct(",")) break;
        }

        if (expect_semi && !newline_ended) {
            if (!match_punct(";")) {
                fail("expected ';' after declaration at line " + std::to_string(s->line));
            }
        }
        return s;
    }

    std::string parse_brace_init(bool pointers) {
        std::string out = "{";
        match_punct("{");
        bool first = true;
        while (!at_end() && !is_punct("}") && ok_) {
            if (!first) out += ", ";
            first = false;
            if (is_punct("{")) {
                out += parse_brace_init(pointers);
            } else {
                Expr element = parse_expr(/*allow_comma=*/false);
                if (pointers) store_value(element);
                out += element.code;
            }
            if (!match_punct(",")) break;
        }
        match_punct("}");
        out += "}";
        return out;
    }

    // ---- Expression parser (full C++ precedence) ----

    Expr parse_expr(bool allow_comma, bool stop_at_colon = false) {
        Expr lhs = parse_assign(stop_at_colon);
        if (allow_comma) {
            while (match_punct(",")) {
                Expr rhs = parse_assign(stop_at_colon);
                lhs.code = "(" + lhs.code + ", " + rhs.code + ")";
                lhs.is_string_lit = false;
                lhs.is_ident = false;
                lhs.is_this = false;
            }
        }
        return lhs;
    }

    Expr parse_assign(bool stop_at_colon) {
        Expr lhs = parse_ternary(stop_at_colon);
        if (peek().kind == TokKind::Punct) {
            const std::string op = peek().text;
            if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" ||
                op == "<<=" || op == ">>=" || op == "&=" || op == "^=" || op == "|=") {
                int ln = advance().line;
                Expr rhs = parse_assign(stop_at_colon);
                if (op == "=" && lhs.is_ident) {
                    if (object_pointers_.contains(lhs.ident_name)) object_to_pointer(rhs);
                    if (cstr_names_.contains(lhs.ident_name) && !rhs.is_string_lit) drop_const(rhs.code);
                }
                store_value(rhs);
                if (op == "<<=" || op == ">>=") {
                    lhs.code = std::string(op == "<<=" ? "::oe_rt::shl_assign((" : "::oe_rt::shr_assign((") +
                               lhs.code + "), (" + rhs.code + "))";
                } else if (op == "/=") {
                    lhs.code = "::oe_rt::div_assign((" + lhs.code + "), (" + rhs.code + "), _OE_FILE, " +
                               std::to_string(ln) + ")";
                } else if (op == "%=") {
                    lhs.code = "::oe_rt::mod_assign((" + lhs.code + "), (" + rhs.code + "), _OE_FILE, " +
                               std::to_string(ln) + ")";
                } else {
                    lhs.code = "(" + lhs.code + " " + op + " " + rhs.code + ")";
                }
                lhs.is_string_lit = false;
                lhs.is_ident = false;
                lhs.is_this = false;
            }
        }
        return lhs;
    }

    Expr parse_ternary(bool stop_at_colon) {
        Expr cond = parse_log_or();
        if (!stop_at_colon && match_punct("?")) {
            Expr t = parse_expr(/*allow_comma=*/true, /*stop_at_colon=*/false);
            if (!match_punct(":")) {
                fail("expected ':' in ternary expression");
                return cond;
            }
            Expr f = parse_ternary(stop_at_colon);
            cond.code = "((" + cond.code + ") ? (" + t.code + ") : (" + f.code + "))";
            cond.is_string_lit = false;
            cond.is_ident = false;
            cond.is_this = false;
        }
        return cond;
    }

    Expr parse_log_or() {
        Expr lhs = parse_log_and();
        while (match_punct("||")) {
            Expr rhs = parse_log_and();
            lhs.code = "(" + lhs.code + " || " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_log_and() {
        Expr lhs = parse_bit_or();
        while (match_punct("&&")) {
            Expr rhs = parse_bit_or();
            lhs.code = "(" + lhs.code + " && " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_bit_or() {
        Expr lhs = parse_bit_xor();
        while (match_punct("|")) {
            Expr rhs = parse_bit_xor();
            lhs.code = "(" + lhs.code + " | " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_bit_xor() {
        Expr lhs = parse_bit_and();
        while (match_punct("^")) {
            Expr rhs = parse_bit_and();
            lhs.code = "(" + lhs.code + " ^ " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_bit_and() {
        Expr lhs = parse_equality();
        while (match_punct("&")) {
            Expr rhs = parse_equality();
            lhs.code = "(" + lhs.code + " & " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_equality() {
        Expr lhs = parse_relational();
        while (is_punct("==") || is_punct("!=")) {
            const bool is_eq = (advance().text == "==");
            Expr rhs = parse_relational();
            lhs.code = std::string(is_eq ? "::oe_rt::eq((" : "::oe_rt::neq((") + lhs.code + "), (" +
                       rhs.code + "))";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_relational() {
        Expr lhs = parse_shift();
        while (is_punct("<") || is_punct("<=") || is_punct(">") || is_punct(">=")) {
            std::string op = advance().text;
            Expr rhs = parse_shift();
            lhs.code = "(" + lhs.code + " " + op + " " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_shift() {
        Expr lhs = parse_additive();
        while (is_punct("<<") || is_punct(">>")) {
            std::string op = advance().text;
            Expr rhs = parse_additive();
            lhs.code = std::string(op == "<<" ? "::oe_rt::shl((" : "::oe_rt::shr((") + lhs.code + "), (" +
                       rhs.code + "))";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_additive() {
        Expr lhs = parse_multiplicative();
        while (is_punct("+") || is_punct("-")) {
            std::string op = advance().text;
            Expr rhs = parse_multiplicative();
            lhs.code = "(" + lhs.code + " " + op + " " + rhs.code + ")";
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    Expr parse_multiplicative() {
        Expr lhs = parse_unary();
        while (is_punct("*") || is_punct("/") || is_punct("%")) {
            int ln = peek().line;
            std::string op = advance().text;
            Expr rhs = parse_unary();
            if (op == "/") {
                lhs.code = "::oe_rt::div((" + lhs.code + "), (" + rhs.code + "), _OE_FILE, " +
                           std::to_string(ln) + ")";
            } else if (op == "%") {
                lhs.code = "::oe_rt::mod((" + lhs.code + "), (" + rhs.code + "), _OE_FILE, " +
                           std::to_string(ln) + ")";
            } else {
                lhs.code = "(" + lhs.code + " * " + rhs.code + ")";
            }
            lhs.is_string_lit = false;
            lhs.is_ident = false;
            lhs.is_this = false;
        }
        return lhs;
    }

    // Check if `(` starts a C-style cast `(Type [*|&]*)`
    bool try_parse_c_cast(std::string& cast_type_out) {
        if (!is_punct("(")) return false;
        std::size_t saved = pos_;
        std::size_t cur = pos_ + 1;
        std::size_t after = cur;
        if (!is_known_type_at(cur, &after)) return false;
        while (after < end_ &&
               ((toks_[after].kind == TokKind::Punct &&
                 (toks_[after].text == "*" || toks_[after].text == "&")) ||
                (toks_[after].kind == TokKind::Ident && toks_[after].text == "const"))) {
            ++after;
        }
        if (after >= end_ || toks_[after].kind != TokKind::Punct || toks_[after].text != ")") {
            return false;
        }
        // Check that something castable follows `)` (not `;`, `,`, `)`, `]`, `}`, binary op)
        if (after + 1 >= end_) return false;
        const Token& nxt = toks_[after + 1];
        if (nxt.kind == TokKind::Punct &&
            (nxt.text == ";" || nxt.text == "," || nxt.text == ")" || nxt.text == "]" ||
             nxt.text == "}" || nxt.text == "==" || nxt.text == "!=" || nxt.text == "=" ||
             nxt.text == "&&" || nxt.text == "||" || nxt.text == "?")) {
            return false;
        }
        cast_type_out.clear();
        for (std::size_t k = pos_ + 1; k < after; ++k) {
            if (!cast_type_out.empty() && toks_[k].text != "*" && toks_[k].text != "&" &&
                toks_[k].text != "::" && toks_[k - 1].text != "::") {
                cast_type_out += ' ';
            }
            cast_type_out += toks_[k].text;
        }
        pos_ = after + 1;
        (void)saved;
        return true;
    }

    Expr parse_unary() {
        int ln = peek().line;
        // C-style cast
        std::string cast_type;
        if (try_parse_c_cast(cast_type)) {
            Expr operand = parse_unary();
            Expr e;
            e.line = ln;
            e.code = is_arithmetic_type_name(cast_type)
                         ? "::oe_rt::to_int<" + cast_type + ">(" + operand.code + ")"
                         : "((" + cast_type + ")(" + operand.code + "))";
            return e;
        }
        if (is_ident("sizeof")) {
            advance();
            Expr e;
            e.line = ln;
            if (match_punct("(")) {
                std::size_t after = pos_;
                if (is_known_type_at(pos_, &after)) {
                    std::string ty;
                    while (!at_end() && !is_punct(")")) {
                        if (!ty.empty()) ty += ' ';
                        ty += advance().text;
                    }
                    match_punct(")");
                    e.code = "sizeof(" + ty + ")";
                } else {
                    Expr inner = parse_expr(/*allow_comma=*/true);
                    match_punct(")");
                    e.code = "sizeof(" + inner.code + ")";
                }
            } else {
                Expr inner = parse_unary();
                e.code = "sizeof(" + inner.code + ")";
            }
            return e;
        }
        if (is_ident("new")) {
            advance();
            Expr e;
            e.line = ln;
            std::string ty;
            std::size_t after = pos_;
            if (is_known_type_at(pos_, &after)) {
                for (std::size_t k = pos_; k < after; ++k) {
                    if (!ty.empty()) ty += ' ';
                    ty += toks_[k].text;
                }
                pos_ = after;
            } else if (peek().kind == TokKind::Ident) {
                ty = advance().text;
            }
            std::string extra = "()"; // zeroed, as CINT's storage is
            if (match_punct("[")) {
                Expr sz = parse_expr(/*allow_comma=*/true);
                match_punct("]");
                extra = "[" + sz.code + "]()";
            } else if (match_punct("(")) {
                extra = "(";
                bool first = true;
                while (!at_end() && !is_punct(")") && ok_) {
                    if (!first) extra += ", ";
                    first = false;
                    extra += parse_argument(ty);
                    if (!match_punct(",")) break;
                }
                match_punct(")");
                extra += ")";
            }
            e.code = "(new " + ty + extra + ")";
            return e;
        }
        if (is_ident("delete")) {
            advance();
            bool arr = false;
            if (is_punct("[") && is_punct("]", 1)) {
                arr = true;
                advance();
                advance();
            }
            Expr operand = parse_unary();
            Expr e;
            e.line = ln;
            e.code = std::string(arr ? "(delete[] (" : "(delete (") + operand.code + "))";
            return e;
        }
        if (is_punct("++") || is_punct("--") || is_punct("+") || is_punct("-") || is_punct("!") ||
            is_punct("~")) {
            std::string op = advance().text;
            Expr operand = parse_unary();
            Expr e;
            e.line = ln;
            e.code = "(" + op + operand.code + ")";
            return e;
        }
        if (match_punct("&")) {
            Expr operand = parse_unary();
            Expr e;
            e.line = ln;
            // Allow taking address of both lvalues and temporary rvalues (`&Game::GetActor(id)`).
            // &a[count] is allowed, as CINT allows it.
            if (operand.code.starts_with("::oe_rt::at(")) operand.code.replace(0, 12, "::oe_rt::at_end(");
            e.code = "::oe_rt::addr(" + operand.code + ")";
            return e;
        }
        if (match_punct("*")) {
            Expr operand = parse_unary();
            Expr e;
            e.line = ln;
            e.code = "(*::oe_rt::ptr((" + operand.code + "), _OE_FILE, " + std::to_string(ln) + "))";
            return e;
        }
        return parse_postfix();
    }

    Expr parse_postfix() {
        Expr base = parse_primary();
        while (!at_end() && ok_) {
            int ln = peek().line;
            if (match_punct("->")) {
                if (peek().kind != TokKind::Ident) {
                    fail("expected member name after '->'");
                    return base;
                }
                std::string mem = advance().text;
                if (base.is_this) {
                    base.code = "this->" + mem;
                } else {
                    base.code = "::oe_rt::ptr((" + base.code + "), _OE_FILE, " + std::to_string(ln) +
                                ")->" + mem;
                }
                base.is_string_lit = false;
                base.is_ident = false;
                base.is_this = false;
            } else if (match_punct(".")) {
                if (peek().kind != TokKind::Ident) {
                    fail("expected member name after '.'");
                    return base;
                }
                std::string mem = advance().text;
                base.code = base.code + "." + mem;
                base.is_string_lit = false;
                base.is_ident = false;
                base.is_this = false;
            } else if (is_punct("[")) {
                std::string indices;
                while (ok_ && match_punct("[")) {
                    Expr idx = parse_expr(/*allow_comma=*/true);
                    if (!match_punct("]")) {
                        fail("expected ']'");
                        return base;
                    }
                    indices += ", (" + idx.code + ")";
                }
                base.code = "::oe_rt::at(_OE_FILE, " + std::to_string(ln) + ", (" + base.code + ")" + indices + ")";
                base.is_string_lit = false;
                base.is_ident = false;
                base.is_this = false;
            } else if (is_punct("(")) {
                // The callee is the name before the parenthesis.
                const std::string callee =
                    pos_ > 0 && toks_[pos_ - 1].kind == TokKind::Ident ? toks_[pos_ - 1].text : std::string();
                advance();
                std::string args;
                bool first = true;
                while (!at_end() && !is_punct(")") && ok_) {
                    if (!first) args += ", ";
                    first = false;
                    args += parse_argument(callee);
                    if (!match_punct(",")) break;
                }
                if (!match_punct(")")) {
                    fail("expected ')' in call");
                    return base;
                }
                // `Actor(ptr)` construction from pointer: route through ret_conv<Actor>
                if (base.code == "Actor" && !args.empty() && args.find(',') == std::string::npos) {
                    base.code = "::oe_rt::ret_conv<Actor>(" + args + ")";
                } else if (is_arithmetic_type_name(base.code) && !args.empty()) {
                    base.code = "::oe_rt::to_int<" + base.code + ">(" + args + ")";
                } else if (base.code == "snprintf" || base.code == "::snprintf") {
                    // Ambiguous with the C library's, and C++ varargs would take any type for
                    // any conversion: format as the stubs do.
                    base.code = "::oe_rt::fmt_snprintf(" + args + ")";
                } else if (base.code == "System::Print" || base.code == "System::Error" ||
                           base.code == "System::Log" || base.code == "System::LogFile") {
                    base.code = "::oe_rt::fmt_" + base.code.substr(8) + "(" + args + ")";
                } else {
                    if (is_interpreter_library_call(base.code)) fail("calls '" + base.code + "' of CINT's library");
                    base.code = base.code + "(" + args + ")";
                }
                base.is_string_lit = false;
                base.is_ident = false;
                base.is_this = false;
            } else if (is_punct("++") || is_punct("--")) {
                std::string op = advance().text;
                base.code = "(" + base.code + op + ")";
                base.is_string_lit = false;
                base.is_ident = false;
                base.is_this = false;
            } else {
                break;
            }
        }
        return base;
    }

    // CINT's own stdio and process functions differ from the C library's (their output
    // goes to the interpreter).
    static bool is_interpreter_library_call(std::string_view name) {
        static const std::unordered_set<std::string_view> kSet = {
            "printf", "fprintf", "sprintf", "puts", "putchar", "fputs", "scanf", "sscanf", "fscanf",
            "gets", "fgets", "fopen", "fclose", "fread", "fwrite", "exit", "abort", "system",
            "remove", "rename", "getenv",
        };
        return kSet.contains(name);
    }

    // CINT passes a `const char*` where `char*` is wanted.
    static void drop_const(std::string& code) {
        if (!is_null_constant(code)) code = "::oe_rt::nc(" + code + ")";
    }

    // `pointer = *other` with a pointer to an object stores the object's address in CINT.
    static void object_to_pointer(Expr& e) {
        if (e.code.starts_with("(*::oe_rt::ptr(")) e.code = "::oe_rt::addr(" + e.code + ")";
    }

    std::string parse_argument(const std::string& callee) {
        Expr a = parse_expr(/*allow_comma=*/false);
        if (a.is_string_lit) return writable_literal(a.code);
        if (takes_non_const_reference(callee)) {
            if (!is_null_constant(a.code)) a.code = "::oe_rt::lv(" + a.code + ")";
        } else if (char_ptr_functions_ && char_ptr_functions_->contains(callee)) {
            drop_const(a.code);
        }
        return a.code;
    }

    // A value about to be stored: the address of a temporary would outlive it, and a
    // literal stored in a pointer must be writable.
    static void store_value(Expr& e) {
        if (e.code.starts_with("::oe_rt::addr(")) e.code.replace(0, 14, "::oe_rt::lvalue_addr(");
        if (e.is_string_lit) {
            e.code = writable_literal(e.code);
            e.is_string_lit = false;
        }
    }

    Expr parse_primary() {
        Expr e;
        const Token& t = peek();
        e.line = t.line;
        if (t.kind == TokKind::IntLit || t.kind == TokKind::FloatLit) {
            e.code = advance().text;
            return e;
        }
        if (t.kind == TokKind::CharLit) {
            const std::string bytes = cint_unescape(literal_body(advance().text, '\''));
            const unsigned char c = bytes.empty() ? 0 : static_cast<unsigned char>(bytes.front());
            char buf[16];
            std::snprintf(buf, sizeof(buf), "'\\%03o'", c);
            e.code = buf;
            return e;
        }
        if (t.kind == TokKind::StrLit) {
            std::string bytes = cint_unescape(literal_body(advance().text, '"'));
            // Merge adjacent string literals `"a" "b"`
            while (peek().kind == TokKind::StrLit) bytes += cint_unescape(literal_body(advance().text, '"'));
            e.code = escape_cpp_string(bytes);
            e.is_string_lit = true;
            return e;
        }
        if (match_punct("(")) {
            Expr inner = parse_expr(/*allow_comma=*/true);
            if (!match_punct(")")) fail("expected ')'");
            // A bare literal stays bare: it may initialise an array.
            e.code = inner.is_string_lit ? inner.code : "(" + inner.code + ")";
            e.is_string_lit = inner.is_string_lit;
            return e;
        }
        if (t.kind == TokKind::Ident) {
            std::string name = advance().text;
            if (name == "this") {
                e.code = "this";
                e.is_this = true;
                return e;
            }
            if (name == "true" || name == "false" || name == "NULL" || name == "nullptr") {
                e.code = name;
                return e;
            }
            // Multi-word functional cast like `unsigned int(x)`
            if ((name == "unsigned" || name == "signed") && peek().kind == TokKind::Ident &&
                builtin_type_keywords().contains(peek().text) && is_punct("(", 1)) {
                name += ' ';
                name += advance().text;
            }
            // Qualified name `A::B` (possibly `::A::B`)
            if (is_punct("::")) {
                std::string full = name;
                while (match_punct("::")) {
                    full += "::";
                    if (peek().kind == TokKind::Ident) full += advance().text;
                }
                e.code = std::move(full);
                return e;
            }
            used_idents_.insert(name);
            e.code = name;
            e.is_ident = true;
            e.ident_name = std::move(name);
            return e;
        }
        if (match_punct("::")) {
            std::string full = "::";
            if (peek().kind == TokKind::Ident) full += advance().text;
            while (match_punct("::")) {
                full += "::";
                if (peek().kind == TokKind::Ident) full += advance().text;
            }
            e.code = std::move(full);
            return e;
        }
        fail("unexpected token '" + t.text + "' at line " + std::to_string(t.line));
        advance();
        return e;
    }

    std::unordered_set<std::string> object_pointers_;
    const std::unordered_set<std::string>* char_ptr_functions_ = nullptr;
    const std::vector<Token>& toks_;
    std::size_t pos_ = 0;
    std::size_t end_ = 0;
    const std::unordered_set<std::string>& user_types_;
    std::unordered_set<std::string> cstr_names_;
    std::string ret_type_;
    std::unordered_set<std::string> used_idents_;
    bool has_loops_ = false;
    bool ok_ = true;
    std::string err_;
    int next_block_id_ = 0;
    Token eof_tok_{TokKind::End, "", 0};
};

// ---------------------------------------------------------------------------
// Scope Analyzer for CINT Function-Scoped Variables & Redeclarations
// ---------------------------------------------------------------------------

struct HoistInfo {
    std::string base_type;
    int ptr_stars = 0;
    bool is_cstr_unsized_array = false;
    std::size_t max_cstr_buf = 256;
    std::vector<std::string> array_dims;
    bool is_const = false;
    bool compatible = true;
    int decl_count = 0;
    bool needs_hoist = false;
};

struct ScopeAnalysis {
    std::map<std::string, HoistInfo> vars;
    // Names of parameters, and of the globals and members a local can hide.
    std::unordered_set<std::string> params;
    std::unordered_set<std::string> outer_names;
    std::unordered_set<std::string> used_before_decl;
    std::string unsupported; // why the function must stay in CINT
};

void collect_ident_tokens_in_code(std::string_view code, std::unordered_set<std::string>& out) {
    // Simple scan of identifiers (ignoring string literals and member names after `.` or `->` or `::`)
    std::size_t i = 0;
    const std::size_t n = code.size();
    char prev_nonspace = 0;
    bool prev_arrow_or_colon = false;
    while (i < n) {
        char c = code[i];
        if (c == '"' || c == '\'') {
            char q = c;
            ++i;
            while (i < n && code[i] != q) {
                if (code[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            if (i < n) ++i;
            prev_nonspace = q;
            prev_arrow_or_colon = false;
            continue;
        }
        if (is_ident_start(c)) {
            std::size_t s = i;
            while (i < n && is_ident_char(code[i])) ++i;
            std::string_view w = code.substr(s, i - s);
            if (prev_nonspace != '.' && !prev_arrow_or_colon) {
                out.emplace(w);
            }
            prev_nonspace = 'a';
            prev_arrow_or_colon = false;
            continue;
        }
        if (c == '-' && i + 1 < n && code[i + 1] == '>') {
            i += 2;
            prev_arrow_or_colon = true;
            continue;
        }
        if (c == ':' && i + 1 < n && code[i + 1] == ':') {
            i += 2;
            prev_arrow_or_colon = true;
            continue;
        }
        if (!std::isspace(static_cast<unsigned char>(c))) {
            prev_nonspace = c;
            prev_arrow_or_colon = false;
        }
        ++i;
    }
}

void analyze_scope_pass(Stmt* st, std::vector<int>& scope_stack,
                        std::unordered_map<std::string, std::vector<int>>& active_decl_scopes,
                        std::unordered_map<std::string, int>& same_block_counts,
                        bool in_string_switch, bool single_stmt_branch, bool in_loop,
                        ScopeAnalysis& out) {
    if (!st) return;

    auto record_uses_in = [&](const std::string& code) {
        std::unordered_set<std::string> ids;
        collect_ident_tokens_in_code(code, ids);
        for (const std::string& id : ids) {
            auto it = out.vars.find(id);
            if (it == out.vars.end()) {
                out.used_before_decl.insert(id);
                continue;
            }
            // Check if `id` is currently in C++ block scope
            auto sc = active_decl_scopes.find(id);
            bool in_cpp_scope = false;
            if (sc != active_decl_scopes.end()) {
                for (int blk : sc->second) {
                    if (std::find(scope_stack.begin(), scope_stack.end(), blk) != scope_stack.end()) {
                        in_cpp_scope = true;
                        break;
                    }
                }
            }
            if (!in_cpp_scope) {
                it->second.needs_hoist = true;
            }
        }
    };

    switch (st->kind) {
    case Stmt::Kind::Block: {
        scope_stack.push_back(st->block_id);
        std::unordered_map<std::string, int> local_counts;
        for (auto& child : st->stmts) {
            analyze_scope_pass(child.get(), scope_stack, active_decl_scopes, local_counts,
                               in_string_switch, false, in_loop, out);
        }
        scope_stack.pop_back();
        break;
    }
    case Stmt::Kind::Decl: {
        if (st->decl_is_static) {
            for (const auto& item : st->decl_items) record_uses_in(item.init_code);
            break;
        }
        int cur_blk = scope_stack.empty() ? 0 : scope_stack.back();
        for (auto& item : st->decl_items) {
            record_uses_in(item.init_code);
            // CINT has no block scope: a local that reuses a name is one variable with it.
            if (out.params.contains(item.name)) out.unsupported = "local '" + item.name + "' reuses a parameter name";
            if (out.used_before_decl.contains(item.name) && out.outer_names.contains(item.name)) {
                out.unsupported = "'" + item.name + "' is used before a local of that name";
            }
            auto& info = out.vars[item.name];
            const bool is_unsized_cstr =
                (st->decl_base_type == "char" && item.ptr_stars == 0 && item.array_dims.size() == 1 &&
                 item.array_dims[0].empty() && item.init_is_strlit);
            if (info.decl_count == 0) {
                info.base_type = st->decl_base_type;
                info.ptr_stars = item.ptr_stars;
                info.is_cstr_unsized_array = is_unsized_cstr;
                info.array_dims = item.array_dims;
                info.is_const = st->decl_is_const;
                if (is_unsized_cstr) {
                    info.max_cstr_buf = std::max<std::size_t>(256, item.strlit_len + 16);
                }
            } else {
                // Check type compatibility
                if (info.base_type != st->decl_base_type || info.ptr_stars != item.ptr_stars ||
                    info.is_cstr_unsized_array != is_unsized_cstr ||
                    (!is_unsized_cstr && info.array_dims != item.array_dims)) {
                    info.compatible = false;
                }
                if (is_unsized_cstr) {
                    info.max_cstr_buf = std::max(info.max_cstr_buf, item.strlit_len + 16);
                }
                // Multiple declarations of `char t[] = "..."` (e.g. if/else arms) -> hoist!
                if (is_unsized_cstr) info.needs_hoist = true;
            }
            ++info.decl_count;
            if (info.decl_count > 1) info.needs_hoist = true;
            if (in_string_switch || single_stmt_branch) info.needs_hoist = true;
            if (in_loop && is_unsized_cstr) info.needs_hoist = true;
            // A declaration run again keeps the old value unless it initialises.
            if (in_loop && item.init_kind == LocalDeclItem::InitKind::None) info.needs_hoist = true;
            if (item.is_ref) info.compatible = false;
            active_decl_scopes[item.name].push_back(cur_blk);
        }
        break;
    }
    case Stmt::Kind::ExprStmt:
    case Stmt::Kind::Return:
    case Stmt::Kind::CaseLabel:
        record_uses_in(st->expr.code);
        break;
    case Stmt::Kind::If:
        record_uses_in(st->expr.code);
        analyze_scope_pass(st->body.get(), scope_stack, active_decl_scopes, same_block_counts,
                           in_string_switch, st->body && st->body->kind != Stmt::Kind::Block,
                           in_loop, out);
        if (st->else_body) {
            analyze_scope_pass(st->else_body.get(), scope_stack, active_decl_scopes,
                               same_block_counts, in_string_switch,
                               st->else_body->kind != Stmt::Kind::Block &&
                                   st->else_body->kind != Stmt::Kind::If,
                               in_loop, out);
        }
        break;
    case Stmt::Kind::For: {
        // Give `for` its own pseudo-scope so `for (int i = 0; ...)` detects escaping `i`!
        int for_scope = -st->line - 100000;
        scope_stack.push_back(for_scope);
        std::unordered_map<std::string, int> for_counts;
        if (st->init_stmt) {
            analyze_scope_pass(st->init_stmt.get(), scope_stack, active_decl_scopes, for_counts,
                               in_string_switch, false, true, out);
        }
        record_uses_in(st->expr.code);
        record_uses_in(st->inc_expr.code);
        analyze_scope_pass(st->body.get(), scope_stack, active_decl_scopes, for_counts,
                           in_string_switch, st->body && st->body->kind != Stmt::Kind::Block,
                           true, out);
        scope_stack.pop_back();
        break;
    }
    case Stmt::Kind::While:
    case Stmt::Kind::DoWhile:
        if (st->kind == Stmt::Kind::While) record_uses_in(st->expr.code);
        analyze_scope_pass(st->body.get(), scope_stack, active_decl_scopes, same_block_counts,
                           in_string_switch, st->body && st->body->kind != Stmt::Kind::Block,
                           true, out);
        if (st->kind == Stmt::Kind::DoWhile) record_uses_in(st->expr.code);
        break;
    case Stmt::Kind::Switch: {
        record_uses_in(st->expr.code);
        scope_stack.push_back(st->block_id);
        std::unordered_map<std::string, int> sw_counts;
        for (auto& child : st->stmts) {
            analyze_scope_pass(child.get(), scope_stack, active_decl_scopes, sw_counts,
                               false, child->kind == Stmt::Kind::Decl, in_loop, out);
        }
        scope_stack.pop_back();
        break;
    }
    default:
        break;
    }
}

void mark_hoisted_decls(Stmt* st, ScopeAnalysis& sa) {
    if (!st) return;
    if (st->kind == Stmt::Kind::Decl && !st->decl_is_static) {
        // One hoisted item hoists the whole declaration, so that none is lost in a block.
        bool any = false;
        for (const auto& item : st->decl_items) {
            const auto it = sa.vars.find(item.name);
            if (it != sa.vars.end() && it->second.needs_hoist) any = true;
        }
        if (any) {
            for (auto& item : st->decl_items) {
                HoistInfo& info = sa.vars[item.name];
                info.needs_hoist = true;
                item.hoisted = true;
                const bool char_string = st->decl_base_type == "char" && item.ptr_stars == 0 &&
                                         item.array_dims.size() == 1 && item.init_is_strlit;
                if (!info.compatible) {
                    sa.unsupported = "'" + item.name + "' needs function scope but its declarations differ";
                } else if (!item.array_dims.empty() && item.init_kind != LocalDeclItem::InitKind::None &&
                           !char_string) {
                    sa.unsupported = "'" + item.name + "' needs function scope and has an array initialiser";
                }
            }
        }
    }
    mark_hoisted_decls(st->init_stmt.get(), sa);
    mark_hoisted_decls(st->body.get(), sa);
    mark_hoisted_decls(st->else_body.get(), sa);
    for (auto& child : st->stmts) mark_hoisted_decls(child.get(), sa);
}

// ---------------------------------------------------------------------------
// Statement Emitter
// ---------------------------------------------------------------------------

class StmtEmitter {
public:
    StmtEmitter(std::ostringstream& out, std::string ret_type,
                const std::unordered_set<std::string>& user_classes)
        : out_(out), ret_type_(std::move(ret_type)), user_classes_(user_classes) {}

    void emit_hoisted_header(const ScopeAnalysis& sa) {
        for (const auto& [name, info] : sa.vars) {
            if (!info.needs_hoist || !info.compatible) continue;
            if (info.is_cstr_unsized_array) {
                out_ << "    char " << name << "[" << info.max_cstr_buf << "] = {};\n";
                continue;
            }
            // Uninitialized unsized `char* hint[];` -> `char* hint = nullptr;`
            if (info.ptr_stars > 0 && info.array_dims.size() == 1 && info.array_dims[0].empty()) {
                out_ << "    " << info.base_type;
                for (int p = 0; p < info.ptr_stars; ++p) out_ << "*";
                out_ << " " << name << " = nullptr;\n";
                continue;
            }
            out_ << "    " << info.base_type;
            for (int p = 0; p < info.ptr_stars; ++p) out_ << "*";
            out_ << " " << name;
            for (const auto& d : info.array_dims) {
                out_ << "[" << (d.empty() ? "1" : d) << "]";
            }
            out_ << "{};";
            if (!info.array_dims.empty()) out_ << " static_assert(sizeof(" << name << ") <= 65536);";
            out_ << "\n";
        }
    }

    void emit_stmt(const Stmt* st, const std::string& break_label, int indent = 4) {
        if (!st) return;
        std::string pad(static_cast<std::size_t>(indent), ' ');
        switch (st->kind) {
        case Stmt::Kind::Empty:
            out_ << pad << ";\n";
            break;
        case Stmt::Kind::Block:
            out_ << pad << "{\n";
            for (const auto& c : st->stmts) emit_stmt(c.get(), break_label, indent + 2);
            out_ << pad << "}\n";
            break;
        case Stmt::Kind::ExprStmt:
            out_ << pad << st->expr.code << ";\n";
            break;
        case Stmt::Kind::Decl:
            emit_decl(st, pad, /*for_init=*/false);
            break;
        case Stmt::Kind::If:
            out_ << pad << "if (" << st->expr.code << ")\n";
            emit_stmt(st->body.get(), break_label, indent + 2);
            if (st->else_body) {
                out_ << pad << "else\n";
                emit_stmt(st->else_body.get(), break_label, indent + 2);
            }
            break;
        case Stmt::Kind::For: {
            out_ << pad << "for (";
            if (st->init_stmt) {
                if (st->init_stmt->kind == Stmt::Kind::Decl) {
                    emit_decl(st->init_stmt.get(), "", /*for_init=*/true);
                } else if (st->init_stmt->kind == Stmt::Kind::ExprStmt) {
                    out_ << st->init_stmt->expr.code;
                }
            }
            out_ << "; " << st->expr.code << "; " << st->inc_expr.code << ") {\n";
            out_ << pad << "  ::oe_rt::loop_tick(_oe_ticks, _OE_FILE, " << st->line << ");\n";
            emit_loop_body(st->body.get(), indent + 2);
            out_ << pad << "}\n";
            break;
        }
        case Stmt::Kind::While:
            out_ << pad << "while (" << st->expr.code << ") {\n";
            out_ << pad << "  ::oe_rt::loop_tick(_oe_ticks, _OE_FILE, " << st->line << ");\n";
            emit_loop_body(st->body.get(), indent + 2);
            out_ << pad << "}\n";
            break;
        case Stmt::Kind::DoWhile:
            out_ << pad << "do {\n";
            out_ << pad << "  ::oe_rt::loop_tick(_oe_ticks, _OE_FILE, " << st->line << ");\n";
            emit_loop_body(st->body.get(), indent + 2);
            out_ << pad << "} while (" << st->expr.code << ");\n";
            break;
        case Stmt::Kind::Switch:
            if (st->is_string_switch) {
                emit_string_switch(st, pad, indent);
            } else {
                out_ << pad << "switch (" << st->expr.code << ") {\n";
                // Inside a normal switch, `break` belongs to this C++ switch (clear break_label).
                for (const auto& c : st->stmts) emit_stmt(c.get(), "", indent + 2);
                out_ << pad << "}\n";
            }
            break;
        case Stmt::Kind::Return:
            if (st->expr.code.empty()) {
                out_ << pad << (ret_type_ == "void" || ret_type_.empty() ? "return;\n" : "return {};\n");
            } else if (ret_type_ == "Actor") {
                out_ << pad << "return ::oe_rt::ret_conv<Actor>(" << st->expr.code << ");\n";
            } else if (ret_type_ == "char*" && st->expr.code != "0" && st->expr.code != "NULL") {
                out_ << pad << "return ::oe_rt::nc(" << st->expr.code << ");\n";
            } else {
                out_ << pad << "return (" << st->expr.code << ");\n";
            }
            break;
        case Stmt::Kind::Break:
            if (!break_label.empty()) {
                out_ << pad << "goto " << break_label << ";\n";
            } else {
                out_ << pad << "break;\n";
            }
            break;
        case Stmt::Kind::Continue:
            out_ << pad << "continue;\n";
            break;
        case Stmt::Kind::Goto:
            out_ << pad << "{ ::oe_rt::loop_tick(_oe_ticks, _OE_FILE, " << st->line << "); goto "
                 << st->label << "; }\n";
            break;
        case Stmt::Kind::Label:
            out_ << pad << st->label << ": ;\n";
            break;
        case Stmt::Kind::CaseLabel:
            out_ << pad << "case " << st->expr.code << ": ;\n";
            break;
        case Stmt::Kind::DefaultLabel:
            out_ << pad << "default: ;\n";
            break;
        }
    }

private:
    void emit_loop_body(const Stmt* body, int indent) {
        if (!body) return;
        // Inside a loop, `break;` belongs to the loop, NOT an enclosing string-switch!
        if (body->kind == Stmt::Kind::Block) {
            for (const auto& c : body->stmts) emit_stmt(c.get(), "", indent);
        } else {
            emit_stmt(body, "", indent);
        }
    }

    void emit_string_switch(const Stmt* st, const std::string& pad, int indent) {
        const int id = ++sw_counter_;
        const std::string pfx = "_oe_sw_" + std::to_string(id);
        const std::string end_lbl = pfx + "_end";
        const std::string def_lbl = pfx + "_def";

        out_ << pad << "{\n";
        out_ << pad << "  const char* " << pfx << " = (" << st->expr.code << ");\n";

        // Collect all case labels and check if default exists
        bool has_default = false;
        std::vector<std::pair<std::size_t, std::string>> cases; // (stmt_index, label)
        for (std::size_t i = 0; i < st->stmts.size(); ++i) {
            if (st->stmts[i]->kind == Stmt::Kind::CaseLabel) {
                cases.emplace_back(i, pfx + "_c" + std::to_string(cases.size()));
            } else if (st->stmts[i]->kind == Stmt::Kind::DefaultLabel) {
                has_default = true;
            }
        }
        for (std::size_t k = 0; k < cases.size(); ++k) {
            out_ << pad << "  " << (k == 0 ? "if" : "else if") << " (::oe_rt::eq(" << pfx << ", ("
                 << st->stmts[cases[k].first]->expr.code << "))) goto " << cases[k].second << ";\n";
        }
        if (cases.empty()) {
            out_ << pad << "  goto " << (has_default ? def_lbl : end_lbl) << ";\n";
        } else {
            out_ << pad << "  else goto " << (has_default ? def_lbl : end_lbl) << ";\n";
        }

        // Emit body with labels in original order (natural fallthrough!)
        std::size_t case_idx = 0;
        for (std::size_t i = 0; i < st->stmts.size(); ++i) {
            const Stmt* c = st->stmts[i].get();
            if (c->kind == Stmt::Kind::CaseLabel) {
                out_ << pad << "  " << cases[case_idx++].second << ":\n";
            } else if (c->kind == Stmt::Kind::DefaultLabel) {
                out_ << pad << "  " << def_lbl << ":\n";
            } else {
                emit_stmt(c, end_lbl, indent + 2);
            }
        }
        out_ << pad << "  " << end_lbl << ": ;\n";
        out_ << pad << "}\n";
    }

    void emit_decl(const Stmt* st, const std::string& pad, bool for_init) {
        // Check if all items are hoisted (e.g. `for (int i = 0; ...)` -> `for (i = 0; ...)`)
        if (for_init) {
            bool all_hoisted = !st->decl_items.empty();
            for (const auto& it : st->decl_items) {
                if (!it.hoisted) all_hoisted = false;
            }
            if (all_hoisted) {
                bool first = true;
                for (const auto& it : st->decl_items) {
                    if (it.init_kind == LocalDeclItem::InitKind::None && !resets(st->decl_base_type, it)) continue;
                    if (!first) out_ << ", ";
                    first = false;
                    emit_hoisted_init_expr(st->decl_base_type, it);
                }
                return;
            }
        }

        // If any item is hoisted, emit each item individually so hoisted ones become assignments
        // and non-hoisted ones remain normal declarations.
        bool any_hoisted = false;
        for (const auto& it : st->decl_items) {
            if (it.hoisted) any_hoisted = true;
        }
        if (any_hoisted && !for_init) {
            if (st->decl_items.size() > 1) out_ << pad << "{\n";
            for (const auto& it : st->decl_items) {
                if (it.hoisted) {
                    if (it.init_kind == LocalDeclItem::InitKind::None && !resets(st->decl_base_type, it)) {
                        out_ << pad << ";\n";
                    } else {
                        out_ << pad;
                        emit_hoisted_init_expr(st->decl_base_type, it);
                        out_ << ";\n";
                    }
                } else {
                    emit_single_nonhoisted_decl(st, it, pad, false);
                }
            }
            if (st->decl_items.size() > 1) out_ << pad << "}\n";
            return;
        }

        // Normal C++ declaration (single or multi-declarator)
        if (!for_init) out_ << pad;
        if (st->decl_is_static) out_ << "static ";
        if (st->decl_is_const) out_ << "const ";
        out_ << st->decl_base_type << " ";
        for (std::size_t idx = 0; idx < st->decl_items.size(); ++idx) {
            if (idx > 0) out_ << ", ";
            emit_declarator(st->decl_base_type, st->decl_items[idx]);
        }
        if (!for_init) {
            out_ << ";";
            for (const LocalDeclItem& it : st->decl_items) emit_size_limit(it);
            out_ << "\n";
        }
    }

    // An object declared again without arguments is constructed again.
    bool resets(const std::string& base_type, const LocalDeclItem& it) const {
        if (it.ptr_stars != 0 || !it.array_dims.empty()) return false;
        return user_classes_.contains(base_type) ||
               (legacy_api_types().contains(base_type) && !legacy_enum_types().contains(base_type));
    }

    void emit_hoisted_init_expr(const std::string& base_type, const LocalDeclItem& it) {
        if (it.init_kind == LocalDeclItem::InitKind::None) {
            out_ << "(" << it.name << " = decltype(" << it.name << "){})";
            return;
        }
        if (base_type == "char" && it.ptr_stars == 0 && it.array_dims.size() == 1 && it.init_is_strlit) {
            out_ << "::oe_rt::strcpy_lit(" << it.name << ", " << it.init_code << ")";
            return;
        }
        if (it.init_kind == LocalDeclItem::InitKind::Ctor) {
            if (base_type == "Actor" && it.ptr_stars == 0 && !it.init_code.empty() &&
                it.init_code.find(',') == std::string::npos) {
                out_ << "(" << it.name << " = ::oe_rt::ret_conv<Actor>(" << it.init_code << "))";
            } else {
                out_ << "(" << it.name << " = " << base_type << "(" << it.init_code << "))";
            }
            return;
        }
        if (it.init_kind == LocalDeclItem::InitKind::Assign) {
            if (base_type == "Actor" && it.ptr_stars == 0) {
                out_ << "(" << it.name << " = ::oe_rt::ret_conv<Actor>(" << it.init_code << "))";
            } else {
                out_ << "(" << it.name << " = (" << it.init_code << "))";
            }
            return;
        }
        out_ << "(void)0";
    }

    void emit_single_nonhoisted_decl(const Stmt* st, const LocalDeclItem& it,
                                     const std::string& pad, bool for_init) {
        if (!for_init) out_ << pad;
        if (st->decl_is_static) out_ << "static ";
        if (st->decl_is_const) out_ << "const ";
        out_ << st->decl_base_type << " ";
        emit_declarator(st->decl_base_type, it);
        if (!for_init) {
            out_ << ";";
            emit_size_limit(it);
            out_ << "\n";
        }
    }

    // CINT keeps locals on the heap. One too large for the stack fails to compile here, which
    // leaves its function to CINT.
    void emit_size_limit(const LocalDeclItem& it) {
        if (!it.array_dims.empty()) out_ << " static_assert(sizeof(" << it.name << ") <= 65536);";
    }

    void emit_declarator(const std::string& base_type, const LocalDeclItem& it) {
        // Brandweer Helmond quirk: uninitialized `char *hint[];` -> single pointer `char* hint = nullptr`
        if (it.ptr_stars > 0 && it.array_dims.size() == 1 && it.array_dims[0].empty() &&
            it.init_kind == LocalDeclItem::InitKind::None) {
            for (int p = 0; p < it.ptr_stars; ++p) out_ << "*";
            out_ << it.name << " = nullptr";
            return;
        }
        for (int p = 0; p < it.ptr_stars; ++p) out_ << "*";
        if (it.is_ref) out_ << "&";
        out_ << it.name;
        // 112 Venlo quirk: empty array `const char* a[] = {};` -> `a[1] = {}`
        bool empty_brace = (it.init_kind == LocalDeclItem::InitKind::Brace && it.init_code == "{}");
        for (std::size_t d = 0; d < it.array_dims.size(); ++d) {
            if (it.array_dims[d].empty() && empty_brace) {
                out_ << "[1]";
            } else {
                out_ << "[" << it.array_dims[d] << "]";
            }
        }
        switch (it.init_kind) {
        case LocalDeclItem::InitKind::None:
            // CINT zeroes its storage; value-initialisation also runs default constructors.
            if (!it.is_ref) out_ << "{}";
            break;
        case LocalDeclItem::InitKind::Assign:
            if (base_type == "Actor" && it.ptr_stars == 0 && it.array_dims.empty()) {
                out_ << " = ::oe_rt::ret_conv<Actor>(" << it.init_code << ")";
            } else {
                out_ << " = " << it.init_code;
            }
            break;
        case LocalDeclItem::InitKind::Ctor:
            if (base_type == "Actor" && it.ptr_stars == 0 && !it.init_code.empty() &&
                it.init_code.find(',') == std::string::npos) {
                out_ << " = ::oe_rt::ret_conv<Actor>(" << it.init_code << ")";
            } else {
                out_ << "(" << it.init_code << ")";
            }
            break;
        case LocalDeclItem::InitKind::Brace:
            out_ << " = " << it.init_code;
            break;
        }
    }

    std::ostringstream& out_;
    std::string ret_type_;
    const std::unordered_set<std::string>& user_classes_;
    int sw_counter_ = 0;
};

// ---------------------------------------------------------------------------
// C++ Type & Binding Formatting Helpers
// ---------------------------------------------------------------------------

std::string format_array_ref_decl(const std::string& cpp_type, const std::string& name,
                                  const std::vector<std::size_t>& dims, const std::string& ptr_expr) {
    if (dims.empty()) {
        return cpp_type + "& " + name + " = *reinterpret_cast<" + cpp_type + "*>(" + ptr_expr + ");";
    }
    std::string dstr;
    for (std::size_t d : dims) dstr += "[" + std::to_string(d) + "]";
    return cpp_type + " (&" + name + ")" + dstr + " = *reinterpret_cast<" + cpp_type + "(*)" + dstr +
           ">(" + ptr_expr + ");";
}

std::string format_member_ref_type(const std::string& cpp_type, const std::string& name,
                                   const std::vector<std::size_t>& dims) {
    if (dims.empty()) return cpp_type + "& " + name + ";";
    std::string dstr;
    for (std::size_t d : dims) dstr += "[" + std::to_string(d) + "]";
    return cpp_type + " (&" + name + ")" + dstr + ";";
}

std::string format_member_ref_init(const std::string& cpp_type, const std::string& name,
                                   const std::vector<std::size_t>& dims, const std::string& ptr_expr) {
    if (dims.empty()) {
        return name + "(*reinterpret_cast<" + cpp_type + "*>(" + ptr_expr + "))";
    }
    std::string dstr;
    for (std::size_t d : dims) dstr += "[" + std::to_string(d) + "]";
    return name + "(*reinterpret_cast<" + cpp_type + "(*)" + dstr + ">(" + ptr_expr + "))";
}

bool is_thunk_exportable_return(const std::string& ret) {
    if (ret == "void" || ret == "bool" || ret == "int" || ret == "unsigned int" || ret == "unsigned" ||
        ret == "long" || ret == "unsigned long" || ret == "short" || ret == "unsigned short" ||
        ret == "char" || ret == "unsigned char" || ret == "float" || ret == "double" ||
        ret == "const char*" || ret == "char*") {
        return true;
    }
    if (!ret.empty() && ret.back() == '*') return true;
    if (legacy_enum_types().contains(ret)) return true;
    return false;
}

std::string format_param_sig(const std::vector<ParamDecl>& params, bool with_defaults) {
    std::string s;
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) s += ", ";
        s += params[i].full_type + " " + params[i].name;
        if (with_defaults && !params[i].default_val.empty()) {
            s += " = " + params[i].default_val;
        }
    }
    return s;
}

int count_min_args(const std::vector<ParamDecl>& params) {
    int n = 0;
    for (const auto& p : params) {
        if (!p.default_val.empty()) break;
        ++n;
    }
    return n;
}

int count_lines_so_far(const std::string& s) {
    return 1 + static_cast<int>(std::count(s.begin(), s.end(), '\n'));
}

// A value struct's fields, value-initialised: CINT zeroes its storage.
std::string zero_fields(const std::string& decl) {
    std::string out;
    int depth = 0;
    bool initialised = false;
    for (std::size_t i = 0; i < decl.size(); ++i) {
        const char c = decl[i];
        if (c == '"' || c == '\'') {
            std::size_t k = i + 1;
            while (k < decl.size() && decl[k] != c) k += decl[k] == '\\' ? 2 : 1;
            out.append(decl, i, k + 1 - i);
            i = k;
            continue;
        }
        if (c == '(' || c == '[' || c == '{' || c == '<') ++depth;
        if (c == ')' || c == ']' || c == '}' || c == '>') --depth;
        if (depth == 0 && c == '=') initialised = true;
        if (depth == 0 && (c == ',' || c == ';')) {
            if (!initialised) out += "{}";
            initialised = false;
        }
        out += c;
    }
    return out;
}

std::string float_literal(double v) {
    if (v != v) return "__builtin_nan(\"\")";
    if (v - v != 0) return v > 0 ? "__builtin_huge_val()" : "(-__builtin_huge_val())";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%a", v); // exact
    return buf;
}

std::string int_literal(std::int64_t v) {
    if (v == INT64_MIN) return "(-9223372036854775807LL - 1)";
    return std::to_string(v) + "LL";
}

// The names an `enum ... { A, B = 2 };` defines.
void add_enumerators(const std::string& raw, std::unordered_set<std::string>& names) {
    std::size_t at = raw.find('{');
    if (!raw.starts_with("enum") || at == std::string::npos) return;
    const std::size_t end = raw.rfind('}');
    while (at != std::string::npos && at < end) {
        std::size_t begin = at + 1;
        while (begin < end && std::isspace(static_cast<unsigned char>(raw[begin]))) ++begin;
        std::size_t stop = begin;
        while (stop < end && (std::isalnum(static_cast<unsigned char>(raw[stop])) || raw[stop] == '_')) ++stop;
        if (stop > begin) names.insert(raw.substr(begin, stop - begin));
        at = raw.find(',', stop);
    }
}

constexpr std::size_t kMaxConstantSize = 1u << 20;

// Emits a compile-time constant. False when the value is not known.
bool emit_constant(std::ostringstream& out, const VarBinding& g) {
    const std::string type = g.cpp_type == "::oe_rt::OeBool" ? "bool" : g.cpp_type;
    if (g.dims.empty() && g.const_int.has_value()) {
        out << "static constexpr " << type << " " << g.name << " = static_cast<" << type << ">("
            << int_literal(*g.const_int) << ");\n";
    } else if (g.dims.empty() && g.const_float.has_value()) {
        out << "static constexpr " << type << " " << g.name << " = static_cast<" << type << ">("
            << float_literal(*g.const_float) << ");\n";
    } else if (g.is_cstr && g.const_str.has_value()) {
        out << "static constexpr char " << g.name << "[";
        // The array's declared size, so that sizeof agrees.
        // Never a size out of proportion: the compiler would build all of it in memory.
        if (g.dims.size() == 1 && g.dims[0] > g.const_str->size() && g.dims[0] <= kMaxConstantSize) out << g.dims[0];
        out << "] = " << escape_cpp_string(*g.const_str) << ";\n";
    } else {
        return false;
    }
    return true;
}

struct Lowered {
    const ParsedFunc* fn = nullptr;
    const ParsedClass* cls = nullptr;
    std::unique_ptr<Stmt> body;
    ScopeAnalysis sa;
    std::unordered_set<std::string> used;
    bool has_loops = false;
    std::string skip; // non-empty: stays in CINT
};

// Declarations C++ rejects although CINT takes them.
std::string signature_problem(const ParsedFunc& fn, const ParsedClass* cls, const std::vector<Lowered>& others) {
    bool defaulted = false;
    for (const ParamDecl& p : fn.params) {
        if (!p.default_val.empty()) defaulted = true;
        else if (defaulted) return "parameter without a default after one with a default";
        if (is_cpp_keyword(p.name)) return "parameter named '" + p.name + "', a C++ keyword";
    }
    if (cls && cls->is_value_struct) {
        for (const std::string& field : cls->value_fields) {
            const std::size_t at = field.find(" " + fn.name);
            if (at == std::string::npos) continue;
            const std::size_t end = at + 1 + fn.name.size();
            if (end < field.size() && !is_ident_char(field[end])) return "method and field of one name";
        }
    }
    for (const Lowered& other : others) {
        const ParsedFunc& o = *other.fn;
        if (o.name != fn.name || o.class_name != fn.class_name || o.params.size() != fn.params.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < fn.params.size(); ++i) same = same && o.params[i].full_type == fn.params[i].full_type;
        if (same) return "defined twice";
    }
    return {};
}

// Whether `caller`'s body may call (or construct) the skipped function `callee`.
bool may_call(const std::vector<Token>& toks, const Lowered& caller, const Lowered& callee) {
    const ParsedFunc& target = *callee.fn;
    const bool structor = target.is_ctor || target.is_dtor;
    const std::string& cls = target.class_name;
    for (std::size_t i = caller.fn->body_open_tok; i <= caller.fn->body_close_tok && i < toks.size(); ++i) {
        if (toks[i].kind != TokKind::Ident) continue;
        if (structor) {
            if (toks[i].text == cls) return true;
            continue;
        }
        if (toks[i].text != target.name || i + 1 >= toks.size() || toks[i + 1].text != "(") continue;
        const std::string& before = i > 0 ? toks[i - 1].text : toks[i].text;
        if (before == "::") {
            if (i >= 2 && toks[i - 2].text == cls) return true;
        } else if (before == "." || before == "->") {
            const bool on_this = i >= 2 && toks[i - 2].text == "this";
            if (!cls.empty() && (on_this || (callee.cls && callee.cls->is_value_struct))) return true;
        } else {
            return true;
        }
    }
    return false;
}

// A function calling one that stays in CINT stays there too, at any depth: it has no
// native definition to call.
void close_over_skipped(const std::vector<Token>& toks, std::vector<Lowered>& functions) {
    for (bool changed = true; changed;) {
        changed = false;
        for (const Lowered& callee : functions) {
            if (callee.skip.empty()) continue;
            for (Lowered& caller : functions) {
                if (&callee == &caller || !caller.skip.empty()) continue;
                const bool overload = caller.fn->name == callee.fn->name &&
                                      caller.fn->class_name == callee.fn->class_name;
                if (overload || may_call(toks, caller, callee)) {
                    caller.skip = "calls '" + callee.fn->name + "', which is not native";
                    changed = true;
                }
            }
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public Entrypoint: transpile_batch
// ---------------------------------------------------------------------------

TranspileBatchResult transpile_batch(const std::vector<ScriptInput>& scripts,
                                     const std::set<std::uint32_t>& disabled_fns,
                                     const std::set<std::uint32_t>& disabled_scripts) {
    TranspileBatchResult result;
    std::uint32_t next_fn_id = 1;

    // Parse all scripts first so fn_ids are deterministic across isolation retries!
    std::vector<ParsedScript> parsed;
    parsed.reserve(scripts.size());
    for (const auto& sc : scripts) {
        ParsedScript& ps = parsed.emplace_back(parse_script_structure(sc, next_fn_id));
        for (const ParsedFunc& fn : ps.free_funcs) rename_keyword_locals(ps.tokens, fn);
        for (const ParsedClass& cls : ps.classes) {
            for (const ParsedFunc& fn : cls.methods) rename_keyword_locals(ps.tokens, fn);
        }
    }

    std::ostringstream out;
    out << "// Auto-generated by OpenEmery Native Script Compiler. Do not edit.\n";
    out << "#define OE_NATIVE_SCRIPT_TU 1\n";
    out << "#include \"native_runtime.hpp\"\n\n";
    out << "namespace {\n\n";
    out << "static const std::uint32_t* g_oe_script_ids = nullptr;\n";
    out << "static void** g_oe_slots = nullptr;\n";
    out << "static const std::ptrdiff_t* g_oe_offsets = nullptr;\n\n";

    struct ExportedThunk {
        std::uint32_t fn_id;
        std::uint32_t script_index;
        std::string ns_name;
        std::string thunk_name;
        std::string object_name;
        std::string func_name;
        int min_args;
        int max_args;
    };
    std::vector<ExportedThunk> exported_thunks;

    for (std::size_t si = 0; si < parsed.size(); ++si) {
        const ScriptInput& sc = scripts[si];
        const ParsedScript& ps = parsed[si];
        std::string whole = ps.unsupported;
        if (whole.empty() && !ps.defined_twice.empty()) whole = "class '" + *ps.defined_twice.begin() + "' defined twice";
        const bool script_disabled = disabled_scripts.contains(sc.script_index) || !whole.empty();
        const std::string disabled_why = whole.empty() ? "script disabled" : whole;

        const int script_start_line = count_lines_so_far(out.str());
        const std::string ns_name = "_oe_s" + std::to_string(sc.script_index);

        // Allocate slots for this script's mutable globals and ScriptObjects
        std::unordered_map<std::string, std::size_t> global_slot_idx;
        std::unordered_map<std::string, const VarBinding*> global_by_name;
        for (const auto& g : sc.globals) {
            global_by_name[g.name] = &g;
            if (script_disabled || !g.supported) continue;
            // Constants with known compile-time values don't need runtime slots.
            const bool emit_constexpr =
                g.is_const && g.dims.empty() && (g.const_int.has_value() || g.const_float.has_value());
            const bool emit_const_str = g.is_const && g.is_cstr && g.const_str.has_value();
            if (!emit_constexpr && !emit_const_str) {
                std::size_t slot = result.slots.size();
                result.slots.push_back({sc.script_index, "", g.name, false, false});
                global_slot_idx[g.name] = slot;
            }
        }

        // ScriptObject base slots & member offset slots
        struct ObjSlotMap {
            std::size_t base_slot = 0;
            std::vector<std::pair<const VarBinding*, std::size_t>> member_offsets;
            std::vector<std::pair<const VarBinding*, std::size_t>> static_slots;
            bool all_members_supported = true;
        };
        std::unordered_map<std::string, ObjSlotMap> obj_slots;
        std::unordered_map<std::string, const ObjectMeta*> obj_meta_map;
        for (const auto& o : sc.objects) {
            obj_meta_map[o.class_name] = &o;
            if (script_disabled) continue;
            ObjSlotMap map;
            map.base_slot = result.slots.size();
            result.slots.push_back({sc.script_index, o.name, "", true, false});
            for (const auto& m : o.members) {
                if (!m.supported) {
                    map.all_members_supported = false;
                    continue;
                }
                if (m.is_static) {
                    std::size_t slot = result.slots.size();
                    result.slots.push_back({sc.script_index, o.name, m.name, false, false});
                    map.static_slots.emplace_back(&m, slot);
                } else {
                    std::size_t off_slot = result.slots.size();
                    result.slots.push_back({sc.script_index, o.name, m.name, false, true});
                    map.member_offsets.emplace_back(&m, off_slot);
                }
            }
            obj_slots[o.class_name] = std::move(map);
        }

        if (script_disabled) {
            for (const auto& fn : ps.free_funcs) result.skipped.push_back({sc.script_index, "", fn.name, disabled_why});
            for (const auto& cls : ps.classes) {
                for (const auto& fn : cls.methods) {
                    result.skipped.push_back({sc.script_index, cls.name, fn.name, disabled_why});
                }
            }
            // Record all functions as skipped
            for (const auto& fn : ps.free_funcs) {
                result.functions.push_back({fn.fn_id, sc.script_index, "", fn.name,
                                            count_min_args(fn.params),
                                            static_cast<int>(fn.params.size()), false, true,
                                            disabled_why});
            }
            for (const auto& cls : ps.classes) {
                for (const auto& fn : cls.methods) {
                    if (fn.is_ctor || fn.is_dtor) continue;
                    result.functions.push_back({fn.fn_id, sc.script_index, cls.object_name, fn.name,
                                                count_min_args(fn.params),
                                                static_cast<int>(fn.params.size()), false, true,
                                                disabled_why});
                }
            }
            continue;
        }

        out << "namespace " << ns_name << " {\n";
        out << "using namespace ::oe::legacy_api;\n";
        out << "using ::oe_rt::OeBool;\n";
        out << "static constexpr const char* _OE_FILE = " << escape_cpp_string(sc.path) << ";\n";
        out << "static constexpr int PROCESS_ID = " << sc.process_id << ";\n";

        // Emit compile-time constants from CINT metadata
        std::unordered_set<std::string> emitted_consts = {"PROCESS_ID"};
        // CINT lists enumerators as constants too: those of the script's own enums, which are
        // emitted as they are, must not be defined twice.
        for (const std::string& raw : ps.raw_enums_typedefs) add_enumerators(raw, emitted_consts);
        // Only the constants the script mentions: every script sees every other's.
        std::unordered_set<std::string> mentioned;
        for (const Token& t : ps.tokens) {
            if (t.kind == TokKind::Ident) mentioned.insert(t.text);
        }
        for (const auto& g : sc.globals) {
            if (!g.supported || !g.is_const || emitted_consts.contains(g.name) || !mentioned.contains(g.name)) {
                continue;
            }
            if (emit_constant(out, g)) emitted_consts.insert(g.name);
        }
        // Cross-script const globals the script mentions and does not declare itself
        for (const auto& g : sc.cross_script_consts) {
            if (!mentioned.contains(g.name) || emitted_consts.contains(g.name) ||
                global_by_name.contains(g.name) || ps.user_types.contains(g.name)) {
                continue;
            }
            if (emit_constant(out, g)) emitted_consts.insert(g.name);
        }

        // Lower every function before emitting any prototype: none may lack a definition.
        std::unordered_set<std::string> user_classes;
        for (const auto& cls : ps.classes) user_classes.insert(cls.name);
        std::unordered_set<std::string> char_ptr_functions;
        auto note_char_ptr = [&](const ParsedFunc& fn) {
            for (const auto& p : fn.params) {
                if (p.base_type == "char" && p.ptr_stars == 1 && !p.is_const) {
                    char_ptr_functions.insert(fn.is_ctor ? fn.class_name : fn.name);
                }
            }
        };
        for (const auto& cls : ps.classes) {
            for (const auto& fn : cls.methods) note_char_ptr(fn);
        }
        for (const auto& fn : ps.free_funcs) note_char_ptr(fn);
        std::unordered_set<std::string> object_names;
        for (const auto& o : sc.objects) object_names.insert(o.name);

        std::vector<Lowered> lowered;
        auto lower = [&](const ParsedFunc& fn, const ParsedClass* cls) {
            if (cls && (cls->is_script_object || cls->is_stateless_helper) && (fn.is_ctor || fn.is_dtor)) {
                return;
            }
            std::string problem = signature_problem(fn, cls, lowered);
            Lowered& l = lowered.emplace_back();
            l.fn = &fn;
            l.cls = cls;
            if (!fn.parse_ok) {
                l.skip = fn.skip_reason;
                return;
            }
            if (fn.is_variadic) {
                l.skip = "variadic parameters";
                return;
            }
            if (disabled_fns.contains(fn.fn_id)) {
                l.skip = "isolated after compile error";
                return;
            }
            if (!problem.empty()) {
                l.skip = std::move(problem);
                return;
            }

            // Names known to be `char*` or pointers to objects
            std::unordered_set<std::string> cstrs = ps.cstr_names;
            std::unordered_set<std::string> object_pointers;
            auto note_binding = [&](const VarBinding& v) {
                if (v.cpp_type.ends_with("*") && v.cpp_type.find("char") == std::string::npos && v.dims.empty()) {
                    object_pointers.insert(v.name);
                }
            };
            for (const auto& g : sc.globals) {
                l.sa.outer_names.insert(g.name);
                note_binding(g);
            }
            if (cls && cls->is_script_object) {
                if (auto it = obj_meta_map.find(cls->name); it != obj_meta_map.end()) {
                    for (const auto& m : it->second->members) {
                        l.sa.outer_names.insert(m.name);
                        note_binding(m);
                        if (m.is_cstr) cstrs.insert(m.name);
                    }
                }
            }
            for (const auto& p : fn.params) {
                l.sa.params.insert(p.name);
                if (p.is_cstr) cstrs.insert(p.name);
                if (p.ptr_stars == 1 && p.base_type != "char") object_pointers.insert(p.name);
            }

            // Classes of other scripts have no declaration here.
            for (std::size_t i = fn.body_open_tok + 1; i + 1 < fn.body_close_tok && i + 1 < ps.tokens.size(); ++i) {
                const Token& t = ps.tokens[i];
                if (t.kind != TokKind::Ident || ps.tokens[i + 1].text != "::" || ps.tokens[i - 1].text == "::") {
                    continue;
                }
                if (!legacy_api_namespaces().contains(t.text) && !legacy_api_types().contains(t.text) &&
                    !ps.user_types.contains(t.text)) {
                    l.skip = "refers to '" + t.text + "', which this script does not define";
                    return;
                }
                // `Struct::method()` of a struct with fields has no object to run on.
                for (const auto& other : ps.classes) {
                    if (other.name == t.text && other.is_value_struct && (!cls || cls->name != other.name)) {
                        l.skip = "calls a member of '" + t.text + "' without an object";
                        return;
                    }
                }
            }

            BodyParser bp(ps.tokens, fn.body_open_tok, fn.body_close_tok + 1, ps.user_types, cstrs,
                          fn.ret_type);
            bp.set_context(std::move(object_pointers), char_ptr_functions);
            l.body = bp.parse_compound_body();
            l.used = bp.used_idents();
            l.has_loops = bp.has_loops();
            if (!bp.ok()) {
                l.skip = "parse error: " + bp.error();
                return;
            }

            // Scope analysis for CINT function-scoped variables
            std::vector<int> scope_stack;
            std::unordered_map<std::string, std::vector<int>> active_decls;
            std::unordered_map<std::string, int> same_blk;
            analyze_scope_pass(l.body.get(), scope_stack, active_decls, same_blk, false, false, false, l.sa);
            mark_hoisted_decls(l.body.get(), l.sa);
            l.skip = l.sa.unsupported;
            if (!l.skip.empty()) return;

            for (const auto& id : l.used) {
                if (l.sa.params.contains(id) || l.sa.vars.contains(id)) continue;
                auto git = global_by_name.find(id);
                if (git != global_by_name.end() && !git->second->supported) {
                    l.skip = "uses unsupported global '" + id + "'";
                    return;
                }
                if (object_names.contains(id)) {
                    l.skip = "uses the script object '" + id + "'";
                    return;
                }
            }
        };
        for (const auto& cls : ps.classes) {
            for (const auto& fn : cls.methods) lower(fn, &cls);
        }
        for (const auto& fn : ps.free_funcs) lower(fn, nullptr);
        close_over_skipped(ps.tokens, lowered);
        std::unordered_set<std::uint32_t> native_ids;
        for (const Lowered& l : lowered) {
            if (l.skip.empty()) native_ids.insert(l.fn->fn_id);
            else result.skipped.push_back({sc.script_index, l.fn->class_name, l.fn->name, l.skip});
        }

        // Enums & typedefs
        for (const auto& raw : ps.raw_enums_typedefs) out << raw << "\n";

        // Forward declare all classes/structs
        for (const auto& cls : ps.classes) out << "struct " << cls.name << ";\n";

        // Pass 1: Class / Struct declarations with method prototypes
        for (const auto& cls : ps.classes) {
            out << "struct " << cls.name;
            if (cls.is_script_object) {
                if (cls.base == "CommandScript") out << " : ::oe_rt::CommandScriptView";
                else if (cls.base == "MissionScript") out << " : ::oe_rt::MissionScriptView";
                else if (cls.base == "EditorScript") out << " : ::oe_rt::EditorScriptView";
            } else if (cls.is_stateless_helper && cls.base == "CommandScript") {
                out << " : ::oe_rt::StaticCommandScriptView";
            } else if (cls.is_value_struct && !cls.base.empty()) {
                out << " : public " << cls.base;
            }
            out << " {\n";

            if (cls.is_script_object) {
                const auto& osm = obj_slots[cls.name];
                out << "  char* _oe_self;\n";
                for (const auto& [m, off_slot] : osm.member_offsets) {
                    out << "  " << format_member_ref_type(m->cpp_type, m->name, m->dims) << "\n";
                }
                for (const auto& [m, slot] : osm.static_slots) {
                    out << "  " << format_member_ref_type(m->cpp_type, m->name, m->dims) << "\n";
                }
                out << "  explicit " << cls.name << "(char* self) noexcept\n";
                bool first_init = true;
                auto add_init = [&](const std::string& expr) {
                    out << (first_init ? "    : " : "    , ") << expr << "\n";
                    first_init = false;
                };
                if (cls.base == "CommandScript") {
                    add_init("::oe_rt::CommandScriptView{static_cast<::oe::legacy_api::CommandScript*>(g_oe_slots[" +
                             std::to_string(osm.base_slot) + "])}");
                } else if (cls.base == "MissionScript") {
                    add_init("::oe_rt::MissionScriptView{static_cast<::oe::legacy_api::MissionScript*>(g_oe_slots[" +
                             std::to_string(osm.base_slot) + "])}");
                } else if (cls.base == "EditorScript") {
                    add_init("::oe_rt::EditorScriptView{static_cast<::oe::legacy_api::EditorScript*>(g_oe_slots[" +
                             std::to_string(osm.base_slot) + "])}");
                }
                add_init("_oe_self(self)");
                for (const auto& [m, off_slot] : osm.member_offsets) {
                    add_init(format_member_ref_init(m->cpp_type, m->name, m->dims,
                                                    "self + g_oe_offsets[" + std::to_string(off_slot) + "]"));
                }
                for (const auto& [m, slot] : osm.static_slots) {
                    add_init(format_member_ref_init(m->cpp_type, m->name, m->dims,
                                                    "g_oe_slots[" + std::to_string(slot) + "]"));
                }
                out << "  {}\n";
            } else if (cls.is_value_struct) {
                for (const auto& f : cls.value_fields) out << "  " << zero_fields(f) << "\n";
            }

            // Method prototypes
            for (const auto& fn : cls.methods) {
                if (cls.is_script_object && (fn.is_ctor || fn.is_dtor)) continue;
                if (cls.is_stateless_helper && (fn.is_ctor || fn.is_dtor)) continue;
                if (!native_ids.contains(fn.fn_id)) continue;
                out << "  ";
                if (cls.is_stateless_helper) out << "static ";
                if (fn.is_ctor || fn.is_dtor) {
                    out << fn.name << "(" << format_param_sig(fn.params, true) << ");\n";
                } else {
                    out << fn.ret_type << " " << fn.name << "(" << format_param_sig(fn.params, true) << ")";
                    if (fn.is_const_method && !cls.is_stateless_helper) out << " const";
                    out << ";\n";
                }
            }
            out << "};\n";
        }

        // Free function prototypes
        for (const auto& fn : ps.free_funcs) {
            if (!native_ids.contains(fn.fn_id)) continue;
            out << fn.ret_type << " " << fn.name << "(" << format_param_sig(fn.params, true) << ");\n";
        }

        // Helper to emit a single function/method body + optional exported thunk
        auto emit_func_def = [&](const Lowered& l) {
            const ParsedFunc& fn = *l.fn;
            const ParsedClass* cls = l.cls;
            const bool is_exported_candidate =
                (!cls || cls->is_script_object) && !fn.is_ctor && !fn.is_dtor;
            if (!l.skip.empty()) {
                if (is_exported_candidate) {
                    result.functions.push_back({fn.fn_id, sc.script_index, fn.object_name, fn.name,
                                                count_min_args(fn.params),
                                                static_cast<int>(fn.params.size()), false, true, l.skip});
                }
                return;
            }
            std::unordered_set<std::string> param_names;
            for (const auto& p : fn.params) param_names.insert(p.name);

            const int fn_start_line = count_lines_so_far(out.str());
            out << "// @OE_FN_BEGIN " << fn.fn_id << "\n";
            if (cls) {
                if (fn.is_ctor || fn.is_dtor) {
                    out << cls->name << "::" << fn.name << "(" << format_param_sig(fn.params, false)
                        << ") {\n";
                } else {
                    out << fn.ret_type << " " << cls->name << "::" << fn.name << "("
                        << format_param_sig(fn.params, false) << ")";
                    if (fn.is_const_method && !cls->is_stateless_helper) out << " const";
                    out << " {\n";
                }
            } else {
                out << fn.ret_type << " " << fn.name << "(" << format_param_sig(fn.params, false) << ") {\n";
            }

            // Push call frame for error stack traces (`Outer > Inner`) and bound recursion
            if (!fn.is_dtor) {
                out << "  ::oe_rt::Frame _oe_frame(" << escape_cpp_string(fn.name) << ", _OE_FILE, " << fn.line
                    << ");\n";
            }
            if (l.has_loops) {
                out << "  std::uint32_t _oe_ticks = 0;\n";
            }

            // Bind referenced mutable globals in outer scope (so inner `{}` locals can shadow them!)
            std::unordered_set<std::string> member_names;
            if (cls && cls->is_script_object) {
                if (auto it = obj_meta_map.find(cls->name); it != obj_meta_map.end()) {
                    for (const auto& m : it->second->members) member_names.insert(m.name);
                }
            }
            for (const auto& g : sc.globals) {
                auto sit = global_slot_idx.find(g.name);
                if (sit == global_slot_idx.end()) continue;
                if (!l.used.contains(g.name)) continue;
                if (param_names.contains(g.name) || member_names.contains(g.name)) continue;
                out << "  "
                    << format_array_ref_decl(g.cpp_type, g.name, g.dims,
                                             "g_oe_slots[" + std::to_string(sit->second) + "]")
                    << "\n";
            }

            // Inner scope containing hoisted variables + lowered body
            out << "  {\n";
            StmtEmitter emitter(out, fn.ret_type, user_classes);
            emitter.emit_hoisted_header(l.sa);
            for (const auto& st : l.body->stmts) emitter.emit_stmt(st.get(), "", 4);
            out << "  }\n";

            // Guarantee a return for non-void functions that fall off the end (legacy scripts do this!)
            if (!fn.is_ctor && !fn.is_dtor && fn.ret_type != "void") {
                out << "  return {};\n";
            }
            out << "}\n";

            // Exported host-callable thunk
            bool exported = false;
            if (is_exported_candidate && is_thunk_exportable_return(fn.ret_type)) {
                // Verify all parameters can be extracted from OeNativeVal
                bool params_ok = true;
                for (const auto& p : fn.params) {
                    if (p.ptr_stars > 1) params_ok = false;
                }
                if (params_ok) {
                    exported = true;
                    const std::string thunk = "_oe_thunk_" + std::to_string(fn.fn_id);
                    const int min_a = count_min_args(fn.params);
                    const int max_a = static_cast<int>(fn.params.size());
                    out << "static int " << thunk
                        << "(void* self, int argc, const OeNativeVal* argv, OeNativeVal* out_ret, "
                           "OeNativeError* out_err) {\n";
                    out << "  try {\n";
                    if (cls && cls->is_script_object) {
                        out << "    " << cls->name << " _obj(static_cast<char*>(self));\n";
                    }
                    out << "    switch (argc) {\n";
                    for (int a = min_a; a <= max_a; ++a) {
                        out << "      case " << a << ": {\n";
                        std::string call = (cls && cls->is_script_object)
                                               ? ("_obj." + fn.name + "(")
                                               : (fn.name + "(");
                        for (int k = 0; k < a; ++k) {
                            if (k > 0) call += ", ";
                            const auto& p = fn.params[static_cast<std::size_t>(k)];
                            if (p.is_ref && !p.is_const) {
                                call += "::oe_rt::arg_ref<" + p.base_type + ">(argv[" +
                                        std::to_string(k) + "])";
                            } else if (p.is_ref && p.is_const) {
                                call += "::oe_rt::arg<" + p.base_type + ">(argv[" +
                                        std::to_string(k) + "])";
                            } else {
                                call += "::oe_rt::arg<" + p.full_type + ">(argv[" +
                                        std::to_string(k) + "])";
                            }
                        }
                        call += ")";
                        if (fn.ret_type == "void") {
                            out << "        " << call << ";\n";
                            out << "        ::oe_rt::store_void(out_ret);\n";
                        } else {
                            out << "        ::oe_rt::store_ret(out_ret, " << call << ");\n";
                        }
                        out << "        return 0;\n";
                        out << "      }\n";
                    }
                    out << "      default: return 2;\n";
                    out << "    }\n";
                    out << "  } catch (const ::oe_rt::Abort& e) {\n";
                    out << "    ::oe_rt::fill_error(out_err, e);\n";
                    out << "    return 1;\n";
                    out << "  } catch (const std::exception& e) {\n";
                    out << "    ::oe_rt::fill_error(out_err, _OE_FILE, " << fn.line << ", e.what());\n";
                    out << "    return 1;\n";
                    out << "  }\n";
                    out << "}\n";
                    exported_thunks.push_back(
                        {fn.fn_id, sc.script_index, ns_name, thunk, fn.object_name, fn.name, min_a, max_a});
                }
            }

            out << "// @OE_FN_END " << fn.fn_id << "\n";
            const int fn_end_line = count_lines_so_far(out.str());
            result.fn_spans.push_back({fn.fn_id, fn_start_line, fn_end_line});
            if (is_exported_candidate) {
                result.functions.push_back({fn.fn_id, sc.script_index, fn.object_name, fn.name,
                                            count_min_args(fn.params),
                                            static_cast<int>(fn.params.size()), exported, !exported,
                                            exported ? "" : "non-exportable signature"});
            }
        };

        // Pass 2: Emit all class methods and free functions
        for (const Lowered& l : lowered) emit_func_def(l);

        out << "} // namespace " << ns_name << "\n";
        out << "\n";
        const int script_end_line = count_lines_so_far(out.str());
        result.script_spans.push_back({sc.script_index, script_start_line, script_end_line});
    }

    // Emit module descriptor tables and extern "C" entrypoint
    out << "static const OeNativeSlotDesc kOeSlots[] = {\n";
    if (result.slots.empty()) {
        out << "  {0, \"\", \"\", 0, 0}\n";
    } else {
        for (const auto& s : result.slots) {
            out << "  {" << s.script_index << ", " << escape_cpp_string(s.object_name) << ", "
                << escape_cpp_string(s.member_name) << ", " << (s.is_base_ptr ? 1 : 0) << ", "
                << (s.is_offset ? 1 : 0) << "},\n";
        }
    }
    out << "};\n\n";

    out << "static const OeNativeFnEntry kOeFunctions[] = {\n";
    if (exported_thunks.empty()) {
        out << "  {0, \"\", \"\", 0, 0, nullptr}\n";
    } else {
        for (const auto& t : exported_thunks) {
            out << "  {" << t.script_index << ", " << escape_cpp_string(t.object_name) << ", "
                << escape_cpp_string(t.func_name) << ", " << t.min_args << ", " << t.max_args
                << ", &" << t.ns_name << "::" << t.thunk_name << "},\n";
        }
    }
    out << "};\n\n";

    out << "static void oe_native_bind(const OeNativeRuntime* rt, const std::uint32_t* script_ids, "
           "void** slots, const std::ptrdiff_t* offsets) {\n";
    out << "  ::oe_rt::g_rt = rt;\n";
    out << "  g_oe_script_ids = script_ids;\n";
    out << "  g_oe_slots = slots;\n";
    out << "  g_oe_offsets = offsets;\n";
    out << "}\n\n";

    out << "static const OeNativeModuleInfo kOeModuleInfo = {\n";
    out << "  OE_NATIVE_ABI_VERSION,\n";
    out << "  " << scripts.size() << "u,\n";
    out << "  " << result.slots.size() << "u,\n";
    out << "  kOeSlots,\n";
    out << "  " << exported_thunks.size() << "u,\n";
    out << "  kOeFunctions,\n";
    out << "  &oe_native_bind,\n";
    out << "};\n\n";
    out << "} // namespace\n\n";
    out << "extern \"C\" "
#if defined(_WIN32)
        << "__declspec(dllexport) "
#else
        << "__attribute__((visibility(\"default\"))) "
#endif
        << "const OeNativeModuleInfo* oe_native_module_info() {\n";
    out << "  return &kOeModuleInfo;\n";
    out << "}\n";

    result.cpp_source = out.str();
    return result;
}

} // namespace oe::script::native
