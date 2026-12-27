#include "oe/script/legacy_preprocess.hpp"

#include "oe/core/bytes.hpp"
#include "oe/core/text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>

namespace oe::script {
using namespace std::string_view_literals;

namespace {

enum class Tok { Ident, Punct, Other, Directive, End };

struct Token {
    Tok kind = Tok::End;
    std::size_t begin = 0;
    std::size_t end = 0;
};

// A C++ token scanner that skips comments, string and character literals and
// preprocessor lines (or returns them as Tok::Directive when emit_directives is set).
// Enough for finding `object` declarations, braces, and top-level `#include`s.
class Scanner {
public:
    explicit Scanner(std::string_view s, bool emit_directives = false)
        : s_(s), emit_directives_(emit_directives) {}

    Token next()
    {
        skip_space_and_comments();
        Token t;
        t.begin = pos_;
        if (pos_ >= s_.size()) {
            t.kind = Tok::End;
            t.end = pos_;
            return t;
        }
        const char c = s_[pos_];
        if (c == '#' && emit_directives_ && at_line_start_) {
            while (pos_ < s_.size() && s_[pos_] != '\n') {
                if (s_[pos_] == '\\' && pos_ + 1 < s_.size()) ++pos_;
                ++pos_;
            }
            t.kind = Tok::Directive;
        } else if (is_ident_start(c)) {
            while (pos_ < s_.size() && is_ident_char(s_[pos_])) ++pos_;
            t.kind = Tok::Ident;
        } else if (std::isdigit(static_cast<unsigned char>(c))) {
            while (pos_ < s_.size() && (is_ident_char(s_[pos_]) || s_[pos_] == '.')) ++pos_;
            t.kind = Tok::Other;
        } else if (c == '"' || c == '\'') {
            skip_literal(c);
            t.kind = Tok::Other;
        } else {
            ++pos_;
            t.kind = Tok::Punct;
        }
        t.end = pos_;
        return t;
    }

    std::size_t pos() const { return pos_; }
    void set_pos(std::size_t p) { pos_ = p; }

private:
    static bool is_ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
    static bool is_ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

    void skip_literal(char quote)
    {
        ++pos_;
        while (pos_ < s_.size() && s_[pos_] != quote && s_[pos_] != '\n') {
            if (s_[pos_] == '\\' && pos_ + 1 < s_.size()) ++pos_;
            ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == quote) ++pos_;
    }

    void skip_space_and_comments()
    {
        bool line_start = pos_ == 0 || s_[pos_ - 1] == '\n';
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c == '\n') {
                line_start = true;
                ++pos_;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                ++pos_;
            } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
                while (pos_ < s_.size() && s_[pos_] != '\n') ++pos_;
            } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '*') {
                const std::size_t close = s_.find("*/", pos_ + 2);
                pos_ = close == std::string_view::npos ? s_.size() : close + 2;
            } else if (c == '#' && line_start) {
                if (emit_directives_) {
                    at_line_start_ = true;
                    return;
                }
                while (pos_ < s_.size() && s_[pos_] != '\n') {
                    if (s_[pos_] == '\\' && pos_ + 1 < s_.size()) ++pos_;
                    ++pos_;
                }
            } else {
                at_line_start_ = line_start;
                return;
            }
        }
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    bool emit_directives_ = false;
    bool at_line_start_ = false;
};

struct Edit {
    std::size_t begin;
    std::size_t end;
    std::string text;
};

std::uint32_t fnv1a(std::string_view s)
{
    std::uint32_t h = 2166136261u;
    for (char c : s) {
        h ^= static_cast<std::uint8_t>(std::tolower(static_cast<unsigned char>(c)));
        h *= 16777619u;
    }
    return h;
}

std::string namespace_for(std::string_view path)
{
    std::size_t slash = path.find_last_of("/\\:");
    std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    std::size_t dot = file.find('.');
    if (dot != std::string_view::npos) file = file.substr(0, dot);
    std::string name = "_";
    for (char c : file) {
        name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    }
    char hash[16];
    std::snprintf(hash, sizeof hash, "_%08x", static_cast<unsigned>(fnv1a(path)));
    return name + hash;
}

std::string newlines_in(std::string_view s)
{
    return std::string(static_cast<std::size_t>(std::count(s.begin(), s.end(), '\n')), '\n');
}

int line_of(std::string_view s, std::size_t pos)
{
    return 1 + static_cast<int>(std::count(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
}

// Some preprocessed scripts ship short or long source lengths. Validate the entire
// namespace before trusting the file boundary instead of the third length.
bool complete_namespace(std::string_view source, std::optional<std::size_t> declared, std::string_view name)
{
    for (unsigned char c : source) {
        if (c < 0x20 && c != '\t' && c != '\r' && c != '\n') return false;
    }

    Scanner sc(source);
    sc.next(); // "namespace" was checked against the header
    const Token id = sc.next();
    if (id.kind != Tok::Ident || source.substr(id.begin, id.end - id.begin) != name) return false;
    const Token open = sc.next();
    if (open.kind != Tok::Punct || (declared && open.begin >= *declared) || source[open.begin] != '{') return false;

    std::size_t depth = 1;
    for (Token t = sc.next(); t.kind != Tok::End; t = sc.next()) {
        if (t.kind != Tok::Punct) continue;
        if (source[t.begin] == '{') ++depth;
        if (source[t.begin] == '}' && --depth == 0) {
            if (!source.substr(t.end).starts_with(';') ||
                source.find_first_not_of(" \t\r\n", t.end + 1) != std::string_view::npos) return false;
            if (!declared) return true; // Headerless source has no length field.
            if (*declared < source.size()) return t.begin >= *declared;
            // With a length past EOF, require a complete generated last line too.
            const auto before = source.substr(0, t.begin);
            const auto line = before.rfind("\n#line ");
            if (!source.ends_with('\n') || line == std::string_view::npos) return false;
            const auto tail = before.substr(line + 7);
            const auto end = tail.find_first_not_of("0123456789");
            return end != 0 && end != std::string_view::npos && tail[end] == '\n' &&
                   tail.find_first_not_of(" \t\r\n", end) == std::string_view::npos;
        }
    }
    return false;
}

} // namespace

std::optional<PreprocessedScript> read_preprocessed_legacy_script(std::string_view data, std::string_view path,
                                                                  int process_id)
{
    // u32 (unknown, varies), then three strings, each a u32 length and its bytes: the
    // script's path with a hash appended, its namespace, and the preprocessed source,
    // which ends the file.
    PreprocessedScript out;
    std::string_view original_path;
    std::string_view original_ns;
    std::string_view body;
    std::string head;
    // Some mods (AUBMP) ship a rewritten header: the u32s are filler, the path is replaced by
    // "[longpath]" and the strings end in NULs, so there are no lengths to follow. The source
    // starts at its namespace and ends the file.
    constexpr std::string_view kLongPath = "\x12\x12\x12\x12\x12\0\0\0[longpath]"sv;
    constexpr std::string_view kNamespace = "namespace ";
    if (data.starts_with("namespace _")) {
        // An exported script can be just the generated source. Require its
        // process declaration and a complete wrapper before treating it as such.
        Scanner sc(data);
        sc.next();
        const Token id = sc.next();
        original_ns = data.substr(id.begin, id.end - id.begin);
        constexpr std::string_view prefix = " { const int PROCESS_ID=";
        if (!data.substr(id.end).starts_with(prefix)) return std::nullopt;
        const auto digits = id.end + prefix.size();
        const auto end = data.find_first_not_of("0123456789", digits);
        if (end == digits || end == data.npos || data[end] != ';' ||
            !complete_namespace(data, std::nullopt, original_ns)) return std::nullopt;
        body = data;
        head = data.substr(0, id.end);
        original_path = path;
    } else if (data.starts_with(kLongPath)) {
        const std::size_t at = data.substr(0, 512).find(kNamespace);
        if (at == std::string_view::npos) return std::nullopt;
        body = data.substr(at);
        std::size_t end = kNamespace.size();
        while (end < body.size() && (std::isalnum(static_cast<unsigned char>(body[end])) || body[end] == '_')) ++end;
        head = std::string(body.substr(0, end));
        original_path = "[longpath]";
    } else {
        ByteReader reader(ByteView(reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
        if (!reader.skip(4)) return std::nullopt;
        std::string_view fields[2];
        for (std::string_view& field : fields) {
            const auto len = reader.u32();
            if (!len || *len > reader.remaining()) return std::nullopt;
            field = data.substr(reader.position(), *len);
            reader.skip(*len);
        }
        original_path = fields[0];
        original_ns = fields[1];
        const auto declared = reader.u32();
        if (!declared) return std::nullopt;
        body = data.substr(reader.position());
        if (original_path.empty() || original_ns.empty() || original_ns.front() != '_') return std::nullopt;
        for (char c : original_path) {
            if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
        }
        head = "namespace " + std::string(original_ns);
        if (*declared < head.size() || !body.starts_with(head)) return std::nullopt;
        if (*declared != body.size()) {
            if (!complete_namespace(body, *declared, original_ns)) return std::nullopt;
            const bool short_length = *declared < body.size();
            out.warnings.push_back(std::string("preprocessed source length was ") +
                                   (short_length ? "short" : "long") + " by " +
                                   std::to_string(short_length ? body.size() - *declared : *declared - body.size()) +
                                   " bytes, read through namespace end");
        }
    }

    out.namespace_name = namespace_for(path);
    std::string text = text::decode_legacy_text(
        ByteView(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()));
    // Own namespace (scripts copied from each other share the original's) and PROCESS_ID.
    text.replace(0, head.size(), "namespace " + out.namespace_name);
    const std::string pid = "const int PROCESS_ID=";
    const std::size_t at = text.find(pid);
    if (at != std::string::npos && at < 200) {
        std::size_t end = at + pid.size();
        while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end]))) ++end;
        text.replace(at + pid.size(), end - at - pid.size(), std::to_string(process_id));
    }
    // Objects: "class CLASS_<name> :  public  <base>".
    Scanner sc(text);
    const std::string_view sv = text;
    Token prev2{}, prev{};
    for (Token t = sc.next(); t.kind != Tok::End; t = sc.next()) {
        if (prev2.kind == Tok::Ident && sv.substr(prev2.begin, prev2.end - prev2.begin) == "class" &&
            prev.kind == Tok::Ident && sv.substr(prev.begin, 6) == "CLASS_" && sv.substr(t.begin, 1) == ":") {
            Token pub = sc.next();
            Token base = sc.next();
            if (sv.substr(pub.begin, pub.end - pub.begin) == "public" && base.kind == Tok::Ident) {
                LegacyObjectDecl d;
                d.name = std::string(sv.substr(prev.begin + 6, prev.end - prev.begin - 6));
                d.base = std::string(sv.substr(base.begin, base.end - base.begin));
                d.line = line_of(sv, prev.begin);
                d.had_constructor = true;
                out.objects.push_back(std::move(d));
            }
        }
        prev2 = prev;
        prev = t;
    }
    out.source = std::move(text);
    out.warnings.push_back("the file holds a script the original engine had already preprocessed (from " +
                           std::string(original_path) + "); used as it is");
    return out;
}

namespace {

constexpr std::string_view kCompiledMagic = "OESCR001";

std::string script_header(std::string_view ns, int process_id)
{
    return "namespace " + std::string(ns) + " { const int PROCESS_ID = " + std::to_string(process_id) + "; ";
}

void put_number(std::string& out, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i) out += static_cast<char>((value >> (8 * i)) & 0xff);
}

void put_text(std::string& out, std::string_view text)
{
    put_number(out, text.size());
    out += text;
}

bool take_number(std::string_view& in, std::uint64_t& value)
{
    if (in.size() < 8) return false;
    value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[static_cast<std::size_t>(i)])) << (8 * i);
    in.remove_prefix(8);
    return true;
}

bool take_text(std::string_view& in, std::string& text)
{
    std::uint64_t size = 0;
    if (!take_number(in, size) || size > in.size()) return false;
    text = std::string(in.substr(0, static_cast<std::size_t>(size)));
    in.remove_prefix(static_cast<std::size_t>(size));
    return true;
}

std::uint64_t source_key(std::string_view raw)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const char c : raw) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    return hash;
}

} // namespace

std::string write_compiled_legacy_script(std::string_view raw)
{
    if (read_preprocessed_legacy_script(raw, "x.script", 0)) return {};
    const PreprocessedScript pp = preprocess_legacy_script(
        text::decode_legacy_text(ByteView(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size())),
        "x.script", 0);
    const std::string header = script_header(pp.namespace_name, 0);
    const std::size_t at = pp.source.find(header);
    if (at == std::string::npos) return {};
    std::string out(kCompiledMagic);
    put_number(out, source_key(raw));
    put_number(out, raw.size());
    put_text(out, std::string_view(pp.source).substr(0, at)); // hoisted includes
    put_text(out, std::string_view(pp.source).substr(at + header.size()));
    put_number(out, pp.objects.size());
    for (const LegacyObjectDecl& d : pp.objects) {
        put_text(out, d.name);
        put_text(out, d.base);
        put_number(out, static_cast<std::uint64_t>(d.line));
        put_number(out, d.had_constructor ? 1 : 0);
    }
    put_number(out, pp.warnings.size());
    for (const std::string& warning : pp.warnings) put_text(out, warning);
    return out;
}

std::optional<PreprocessedScript> read_compiled_legacy_script(std::string_view compiled, std::string_view raw,
                                                              std::string_view path, int process_id)
{
    if (!compiled.starts_with(kCompiledMagic)) return std::nullopt;
    compiled.remove_prefix(kCompiledMagic.size());
    std::uint64_t key = 0, size = 0, count = 0;
    if (!take_number(compiled, key) || !take_number(compiled, size) || size != raw.size() || key != source_key(raw)) {
        return std::nullopt;
    }
    PreprocessedScript out;
    out.namespace_name = namespace_for(path);
    std::string prefix, body;
    if (!take_text(compiled, prefix) || !take_text(compiled, body) || !take_number(compiled, count) ||
        count > compiled.size()) {
        return std::nullopt;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        LegacyObjectDecl d;
        std::uint64_t line = 0, had = 0;
        if (!take_text(compiled, d.name) || !take_text(compiled, d.base) || !take_number(compiled, line) ||
            !take_number(compiled, had)) {
            return std::nullopt;
        }
        d.line = static_cast<int>(line);
        d.had_constructor = had != 0;
        out.objects.push_back(std::move(d));
    }
    if (!take_number(compiled, count) || count > compiled.size()) return std::nullopt;
    for (std::uint64_t i = 0; i < count; ++i) {
        std::string warning;
        if (!take_text(compiled, warning)) return std::nullopt;
        out.warnings.push_back(std::move(warning));
    }
    out.source = prefix + script_header(out.namespace_name, process_id) + body;
    return out;
}

std::string legacy_object_class_name(std::string_view object_name)
{
    return "CLASS_" + std::string(object_name);
}

PreprocessedScript preprocess_legacy_script(std::string_view input, std::string_view path, int process_id)
{
    PreprocessedScript out;
    out.namespace_name = namespace_for(path);

    const std::string decoded = text::decode_legacy_text(
        ByteView(reinterpret_cast<const std::uint8_t*>(input.data()), input.size()));

    // Line ends become '\n'.
    std::string text;
    text.reserve(decoded.size());
    for (std::size_t i = 0; i < decoded.size(); ++i) {
        if (decoded[i] == '\r') {
            text += '\n';
            if (i + 1 < decoded.size() && decoded[i + 1] == '\n') ++i;
        } else {
            text += decoded[i];
        }
    }
    // Brandweer Helmond has a stray SOH after a quoted argument. Keep
    // literal contents, comments and line numbers intact.
    if (text.find('\x01') != std::string::npos) {
        Scanner scan(text);
        for (Token t = scan.next(); t.kind != Tok::End; t = scan.next()) {
            if (t.kind == Tok::Punct && text[t.begin] == '\x01' && t.begin && text[t.begin - 1] == '"' &&
                t.end < text.size() && (text[t.end] == ')' || text[t.end] == ',')) {
                text[t.begin] = ' ';
                out.warnings.push_back("ignored stray byte 0x01 after a string argument");
            }
        }
    }
    const std::string_view s = text;

    std::vector<Edit> edits;
    std::string hoisted;
    Scanner sc(s, /*emit_directives=*/true);
    int depth = 0;
    auto tok_is = [&](const Token& t, std::string_view what) {
        return t.end - t.begin == what.size() && s.substr(t.begin, t.end - t.begin) == what;
    };
    auto str = [&](const Token& t) { return std::string(s.substr(t.begin, t.end - t.begin)); };
    auto is_include_directive = [](std::string_view dir) {
        std::size_t p = 1;
        while (p < dir.size() && (dir[p] == ' ' || dir[p] == '\t')) ++p;
        if (!dir.substr(p).starts_with("include")) return false;
        p += 7;
        if (p >= dir.size() || (dir[p] != ' ' && dir[p] != '\t' && dir[p] != '<' && dir[p] != '"')) return false;
        while (p < dir.size() && (dir[p] == ' ' || dir[p] == '\t')) ++p;
        return p < dir.size() && (dir[p] == '<' || dir[p] == '"');
    };

    for (Token t = sc.next(); t.kind != Tok::End; t = sc.next()) {
        if (t.kind == Tok::Directive) {
            if (depth == 0) {
                const std::string_view dir = s.substr(t.begin, t.end - t.begin);
                if (is_include_directive(dir)) {
                    hoisted.append(dir);
                    hoisted += '\n';
                    edits.push_back({t.begin, t.end, newlines_in(dir)});
                }
            }
            continue;
        }
        if (t.kind == Tok::Punct) {
            if (s[t.begin] == '{') ++depth;
            if (s[t.begin] == '}') depth = std::max(0, depth - 1);
            continue;
        }
        // KH writes "Object" three times; whether the original accepts that is unknown
        // (docs/legacy/engine.md). The pattern after it must match all the same.
        if (depth != 0 || t.kind != Tok::Ident || !(tok_is(t, "object") || tok_is(t, "Object"))) continue;

        // object Name : Base {
        const std::size_t after_keyword = sc.pos();
        Token name = sc.next();
        Token colon = sc.next();
        Token base = sc.next();
        Token open = sc.next();
        if (name.kind != Tok::Ident || !tok_is(colon, ":") || base.kind != Tok::Ident || !tok_is(open, "{")) {
            sc.set_pos(after_keyword);
            continue;
        }
        LegacyObjectDecl decl;
        decl.name = str(name);
        decl.base = str(base);
        decl.line = line_of(s, t.begin);
        const std::string cls = legacy_object_class_name(decl.name);
        const std::string init = decl.base + "(\"" + cls + "\", \"" + decl.name + "\")";

        edits.push_back({t.begin, base.end,
                         "class " + cls + " : public " + decl.base + newlines_in(s.substr(t.begin, base.end - t.begin))});
        edits.push_back({open.end, open.end, " public:"});

        // The body: rename the constructor and destructor, give the constructor its base initializer.
        int body_depth = 1;
        int paren = 0;
        Token prev{};
        Token close{};
        while (true) {
            Token b = sc.next();
            if (b.kind == Tok::End) break;
            if (b.kind == Tok::Punct) {
                const char c = s[b.begin];
                if (c == '{') ++body_depth;
                if (c == '}' && --body_depth == 0) {
                    close = b;
                    break;
                }
                if (c == '(') ++paren;
                if (c == ')') --paren;
            } else if (b.kind == Tok::Ident && tok_is(b, "case")) {
                // Montana's building search omits the separator before a local constant.
                // Even a preceding case can stop there while skipping to the switch end.
                Scanner look = sc;
                const Token label = look.next();
                const auto digits = s.substr(label.begin, label.end - label.begin);
                if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string_view::npos &&
                    tok_is(look.next(), "const") && tok_is(look.next(), "int")) {
                    edits.push_back({label.end, label.end, ":"});
                    out.warnings.push_back("supplied missing colon after numeric case label");
                }
            } else if (b.kind == Tok::Ident && body_depth == 1 && paren == 0 && tok_is(b, decl.name)) {
                const bool is_dtor = prev.kind == Tok::Punct && s[prev.begin] == '~';
                const std::size_t save = sc.pos();
                Token lp = sc.next();
                if (!tok_is(lp, "(")) {
                    sc.set_pos(save);
                } else {
                    edits.push_back({b.begin, b.end, cls});
                    // Skip to the matching ')'.
                    int p = 1;
                    Token q;
                    while (p > 0) {
                        q = sc.next();
                        if (q.kind == Tok::End) break;
                        if (tok_is(q, "(")) ++p;
                        if (tok_is(q, ")")) --p;
                    }
                    if (!is_dtor) {
                        const std::size_t after = sc.pos();
                        Token n = sc.next();
                        if (tok_is(n, "{")) {
                            edits.push_back({n.begin, n.begin, ": " + init + " "});
                            decl.had_constructor = true;
                        } else if (tok_is(n, ":")) {
                            edits.push_back({n.end, n.end, " " + init + ","});
                            decl.had_constructor = true;
                        }
                        sc.set_pos(after);
                    }
                    prev = q;
                    continue;
                }
            }
            prev = b;
        }
        if (close.kind == Tok::End) {
            out.warnings.push_back("line " + std::to_string(decl.line) + ": object " + decl.name +
                                   " has no closing brace");
            out.objects.push_back(decl);
            break;
        }
        if (!decl.had_constructor) {
            edits.push_back({close.begin, close.begin, " public: " + cls + "() : " + init + " {} "});
        }
        // The single instance follows the class.
        const std::size_t after_close = sc.pos();
        Token semi = sc.next();
        if (tok_is(semi, ";")) {
            edits.push_back({semi.end, semi.end, " " + cls + " " + decl.name + ";"});
        } else {
            out.warnings.push_back("line " + std::to_string(line_of(s, close.begin)) + ": object " + decl.name +
                                   " is not followed by ';'");
            edits.push_back({close.end, close.end, "; " + cls + " " + decl.name + ";"});
            sc.set_pos(after_close);
        }
        out.objects.push_back(std::move(decl));
    }

    std::stable_sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin < b.begin; });
    std::string result;
    result.reserve(s.size() + hoisted.size() + 256);
    if (!hoisted.empty()) {
        result += hoisted;
        result += "#line 1\n";
    }
    result += "namespace " + out.namespace_name + " { const int PROCESS_ID = " +
              std::to_string(process_id) + "; ";
    std::size_t at = 0;
    for (const Edit& e : edits) {
        result.append(s.substr(at, e.begin - at));
        result += e.text;
        at = e.end;
    }
    result.append(s.substr(at));
    result += "\n}\n";
    out.source = std::move(result);
    return out;
}

} // namespace oe::script
