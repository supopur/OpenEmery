#include "oe/codec/native/toml.hpp"

// toml++ 3.4 reaches its own asserts on some bad input ("[[.x]]"): an abort in a debug build, and
// undefined behaviour in a release one, where they become compiler assumptions. Without them its
// parser goes on to the check that reports the error. This is the only file that includes it.
#undef NDEBUG
#define TOML_ASSERT(expression) static_assert(true)

#define TOML_EXCEPTIONS 0
#define TOML_ENABLE_FORMATTERS 0
#include <toml++/toml.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>

namespace oe::codec::native {
namespace {

constexpr int kMaxDepth = 64;

bool convert(const toml::table& from, Table& to, int depth);

bool convert(const toml::node& from, Value& to, int depth) {
    if (depth > kMaxDepth) {
        return false;
    }
    if (const auto* v = from.as_boolean()) {
        to = Value(v->get());
    } else if (const auto* i = from.as_integer()) {
        to = Value(static_cast<std::int64_t>(i->get()));
    } else if (const auto* f = from.as_floating_point()) {
        to = Value(f->get());
    } else if (const auto* s = from.as_string()) {
        to = Value(std::string(s->get()));
    } else if (const auto* a = from.as_array()) {
        Array out;
        out.reserve(a->size());
        for (const auto& item : *a) {
            if (!convert(item, out.emplace_back(), depth + 1)) {
                return false;
            }
        }
        to = Value(std::move(out));
    } else if (const auto* t = from.as_table()) {
        Table out;
        if (!convert(*t, out, depth + 1)) {
            return false;
        }
        to = Value(std::move(out));
    } else {
        return false; // a date or a time
    }
    return true;
}

bool convert(const toml::table& from, Table& to, int depth) {
    // toml++ keeps keys sorted; the order of the file is restored from where each value is.
    struct Item {
        toml::source_position at;
        const toml::key* key;
        const toml::node* node;
    };
    std::vector<Item> items;
    for (const auto& [key, node] : from) {
        items.push_back({node.source().begin, &key, &node});
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return a.at.line != b.at.line ? a.at.line < b.at.line : a.at.column < b.at.column;
    });
    for (const auto& item : items) {
        auto& entry = to.entries.emplace_back(std::string(item.key->str()), Value());
        if (!convert(*item.node, entry.second, depth)) {
            return false;
        }
    }
    return true;
}

void write_string(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (u < 0x20 || u == 0x7f) {
                constexpr char kHex[] = "0123456789ABCDEF";
                out += "\\u00";
                out += kHex[u >> 4];
                out += kHex[u & 15];
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

void write_key(std::string& out, std::string_view key) {
    const bool bare = !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '-';
    });
    if (bare) {
        out += key;
    } else {
        write_string(out, key);
    }
}

void write_float(std::string& out, double v) {
    if (std::isnan(v)) {
        out += "nan";
        return;
    }
    if (std::isinf(v)) {
        out += v < 0 ? "-inf" : "inf";
        return;
    }
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof buf, v);
    const std::string_view text(buf, static_cast<std::size_t>(r.ptr - buf));
    out += text;
    if (text.find_first_of(".e") == std::string_view::npos) {
        out += ".0"; // or it would be read back as an integer
    }
}

// A value on the right of '=': tables inside are inline tables.
void write_value(std::string& out, const Value& value) {
    if (const auto* b = std::get_if<bool>(&value.data)) {
        out += *b ? "true" : "false";
    } else if (const auto* i = std::get_if<std::int64_t>(&value.data)) {
        out += std::to_string(*i);
    } else if (const auto* f = std::get_if<double>(&value.data)) {
        write_float(out, *f);
    } else if (const auto* s = std::get_if<std::string>(&value.data)) {
        write_string(out, *s);
    } else if (const auto* a = std::get_if<Array>(&value.data)) {
        out += '[';
        for (std::size_t n = 0; n < a->size(); ++n) {
            out += n ? ", " : "";
            write_value(out, (*a)[n]);
        }
        out += ']';
    } else {
        const Table& t = std::get<Table>(value.data);
        out += '{';
        for (std::size_t n = 0; n < t.entries.size(); ++n) {
            out += n ? ", " : " ";
            write_key(out, t.entries[n].first);
            out += " = ";
            write_value(out, t.entries[n].second);
        }
        out += t.entries.empty() ? "}" : " }";
    }
}

bool list_of_tables(const Value& v) {
    const auto* a = std::get_if<Array>(&v.data);
    return a && !a->empty() && std::all_of(a->begin(), a->end(), [](const Value& item) {
               return std::holds_alternative<Table>(item.data);
           });
}

bool has_section(const Value& v) {
    return std::holds_alternative<Table>(v.data) || list_of_tables(v);
}

void write_table(std::string& out, const Table& table, const std::string& path, bool rows);

void write_section(std::string& out, const Table& table, const std::string& path, bool in_list, bool rows) {
    // A table holding only tables needs no header of its own.
    const bool own = in_list || table.entries.empty() ||
                     std::any_of(table.entries.begin(), table.entries.end(),
                                 [](const auto& e) { return !has_section(e.second); });
    if (own) {
        out += out.empty() ? "" : "\n";
        out += in_list ? "[[" : "[";
        out += path;
        out += in_list ? "]]\n" : "]\n";
    }
    write_table(out, table, path, rows);
}

bool list_of_lists(const Value& v) {
    const auto* a = std::get_if<Array>(&v.data);
    return a && a->size() > 1 && std::all_of(a->begin(), a->end(), [](const Value& item) {
               return std::holds_alternative<Array>(item.data);
           });
}

void write_table(std::string& out, const Table& table, const std::string& path, bool rows) {
    for (const auto& [key, value] : table.entries) {
        if (!has_section(value)) {
            write_key(out, key);
            out += " = ";
            if (rows && list_of_lists(value)) {
                out += "[\n";
                for (const Value& item : std::get<Array>(value.data)) {
                    out += "    ";
                    write_value(out, item);
                    out += ",\n";
                }
                out += ']';
            } else {
                write_value(out, value);
            }
            out += '\n';
        }
    }
    for (const auto& [key, value] : table.entries) {
        if (!has_section(value)) {
            continue;
        }
        std::string child = path.empty() ? std::string() : path + '.';
        write_key(child, key);
        if (const auto* t = std::get_if<Table>(&value.data)) {
            write_section(out, *t, child, false, rows);
        } else {
            for (const Value& item : std::get<Array>(value.data)) {
                write_section(out, std::get<Table>(item.data), child, true, rows);
            }
        }
    }
}

} // namespace

const Value* Table::find(std::string_view key) const {
    for (const auto& [name, value] : entries) {
        if (name == key) {
            return &value;
        }
    }
    return nullptr;
}

void Table::set(std::string key, Value value) {
    for (auto& [name, old] : entries) {
        if (name == key) {
            old = std::move(value);
            return;
        }
    }
    entries.emplace_back(std::move(key), std::move(value));
}

std::string Table::get_string(std::string_view key, std::string_view fallback) const {
    const Value* v = find(key);
    const auto* s = v ? std::get_if<std::string>(&v->data) : nullptr;
    return s ? *s : std::string(fallback);
}

std::int64_t Table::get_int(std::string_view key, std::int64_t fallback) const {
    const Value* v = find(key);
    const auto* i = v ? std::get_if<std::int64_t>(&v->data) : nullptr;
    return i ? *i : fallback;
}

namespace {

// The line of the first byte outside ASCII that is in no string or comment; 0 if there is none.
// Valid TOML has none, and toml++ 3.4 runs into undefined behaviour on some of them (an
// "unreachable" branch of its test for whitespace).
std::size_t stray_non_ascii(std::string_view text) {
    std::size_t i = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    std::size_t line = 1;
    char quote = 0; // of the string we are in
    bool multi = false, comment = false;
    const auto three = [&](char c) {
        return text.substr(i, 3) == std::string_view(c == '"' ? "\"\"\"" : "'''");
    };
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n') {
            ++line;
            comment = false;
            quote = multi ? quote : 0;
        } else if (comment) {
            continue;
        } else if (quote) {
            if (c == '\\' && quote == '"') {
                if (i + 1 < text.size() && text[i + 1] != '\n') {
                    ++i; // the escaped character
                }
            } else if (c == quote && !multi) {
                quote = 0;
            } else if (c == quote && three(quote)) {
                while (i + 1 < text.size() && text[i + 1] == quote) {
                    ++i; // the three that end it, and up to two that belong to it
                }
                quote = 0;
                multi = false;
            }
        } else if (c == '#') {
            comment = true;
        } else if (c == '"' || c == '\'') {
            quote = c;
            multi = three(c);
            i += multi ? 2 : 0;
        } else if (static_cast<unsigned char>(c) >= 0x80) {
            return line;
        }
    }
    return 0;
}

} // namespace

Result<Table> parse_toml(std::string_view text) {
    if (const std::size_t line = stray_non_ascii(text)) {
        return make_error("line " + std::to_string(line) +
                          ": a character outside ASCII that is in no string");
    }
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed) {
        const auto& error = parsed.error();
        return make_error("line " + std::to_string(error.source().begin.line) + ": " +
                          std::string(error.description()));
    }
    Table out;
    if (!convert(parsed.table(), out, 0)) {
        return make_error("a date, a time or nesting deeper than 64 levels, which is not supported");
    }
    return out;
}

std::string write_toml(const Table& root) {
    std::string out;
    write_table(out, root, "", false);
    return out;
}

std::string write_toml_rows(const Table& root) {
    std::string out;
    write_table(out, root, "", true);
    return out;
}

} // namespace oe::codec::native
