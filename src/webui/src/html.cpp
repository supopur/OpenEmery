#include "html.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>
#include <utility>

namespace oe::webui {
namespace {

// What a browser does without being told, as far as RmlUi can.
constexpr const char* kDefaultStyle = R"css(
body { font-family: "Sofia Sans"; font-size: 15dp; line-height: 1.3; color: #e8e8e8; width: 100%; height: 100%;
       pointer-events: none; }
body > * { pointer-events: auto; }
div, p, h1, h2, h3, h4, h5, h6, ul, ol, li, section, header, footer, main, nav, article, aside, form, fieldset, pre {
  display: block; }
h1 { font-size: 2em; font-weight: bold; } h2 { font-size: 1.5em; font-weight: bold; }
h3 { font-size: 1.2em; font-weight: bold; } h4, h5, h6 { font-size: 1em; font-weight: bold; }
p { margin: 0.6em 0; } ul, ol { padding-left: 1.4em; }
b, strong { font-weight: bold; } i, em { font-style: italic; }
table { box-sizing: border-box; display: table; } tr { box-sizing: border-box; display: table-row; }
td, th { box-sizing: border-box; display: table-cell; } th { font-weight: bold; }
thead, tbody, tfoot { display: table-row-group; } col { display: table-column; }
button { display: inline-block; padding: 4dp 10dp; background-color: #3a3f45; border-radius: 3dp; tab-index: auto;
         text-align: center; }
button:hover { background-color: #4a5058; } button:active { background-color: #2a2e33; }
button[disabled] { color: #808080; background-color: #2a2e33; pointer-events: none; }
input.text, input.password, textarea, select { display: inline-block; padding: 4dp 6dp; background-color: #1c1f23;
  border: 1dp #4a5058; box-sizing: border-box; height: 28dp; width: 160dp; tab-index: auto; }
textarea { height: 4em; }
input.checkbox, input.radio { display: inline-block; width: 14dp; height: 14dp; border: 1dp #8a9098; tab-index: auto; }
input.checkbox:checked, input.radio:checked { background-color: #f2c230; }
input.range { display: inline-block; width: 160dp; height: 16dp; }
input.range slidertrack { height: 4dp; margin-top: 6dp; background-color: #4a5058; }
input.range sliderbar { width: 12dp; height: 16dp; border-radius: 3dp; background-color: #f2c230; }
select selectbox { background-color: #1c1f23; border: 1dp #4a5058; }
select selectbox option { padding: 4dp 6dp; } select selectbox option:hover { background-color: #4a5058; }
scrollbarvertical { width: 8dp; } scrollbarhorizontal { height: 8dp; }
scrollbarvertical sliderbar, scrollbarhorizontal sliderbar { background-color: #5a6068; border-radius: 4dp;
  }
scrollbarvertical sliderbar { min-height: 20dp; } scrollbarhorizontal sliderbar { min-width: 20dp; }
)css";

constexpr std::array<std::string_view, 12> kVoidTags = {"area", "base", "br",   "col",   "embed",  "hr",
                                                        "img",  "input", "link", "meta", "source", "wbr"};

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool is_name(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ':';
}

struct Attribute {
    std::string name, value;
};
struct Tag {
    std::string name; // lower case
    bool close = false, closed = false; // </name>, <name/>
    std::vector<Attribute> attributes;
    std::size_t end = 0; // after '>'
};

// The tag that starts at html[at] == '<'; false if it is cut off.
bool read_tag(const std::string& html, std::size_t at, Tag& tag) {
    std::size_t i = at + 1;
    const auto space = [&] {
        while (i < html.size() && std::isspace(static_cast<unsigned char>(html[i]))) ++i;
    };
    if (i < html.size() && html[i] == '/') {
        tag.close = true;
        ++i;
    }
    const std::size_t start = i;
    while (i < html.size() && is_name(html[i])) ++i;
    tag.name = lower(std::string_view(html).substr(start, i - start));
    for (;;) {
        space();
        if (i >= html.size()) {
            return false;
        }
        if (html[i] == '>') {
            tag.end = i + 1;
            return true;
        }
        if (html[i] == '/') {
            tag.closed = true;
            ++i;
            continue;
        }
        const std::size_t name = i;
        while (i < html.size() && !std::isspace(static_cast<unsigned char>(html[i])) && html[i] != '=' &&
               html[i] != '>' && html[i] != '/') {
            ++i;
        }
        if (i == name) { // a stray '='
            ++i;
            continue;
        }
        Attribute a{html.substr(name, i - name), {}};
        space();
        if (i < html.size() && html[i] == '=') {
            ++i;
            space();
            if (i < html.size() && (html[i] == '"' || html[i] == '\'')) {
                const std::size_t close = html.find(html[i], i + 1);
                if (close == std::string::npos) {
                    return false;
                }
                a.value = html.substr(i + 1, close - i - 1);
                i = close + 1;
            } else {
                const std::size_t from = i;
                while (i < html.size() && !std::isspace(static_cast<unsigned char>(html[i])) && html[i] != '>') ++i;
                a.value = html.substr(from, i - from);
            }
        }
        tag.attributes.push_back(std::move(a));
    }
}

const std::string* attribute(const Tag& tag, std::string_view name) {
    for (const Attribute& a : tag.attributes) {
        if (a.name == name) {
            return &a.value;
        }
    }
    return nullptr;
}

void write_tag(std::string& out, const Tag& tag) {
    out += tag.close ? "</" : "<";
    out += tag.name;
    for (const Attribute& a : tag.attributes) {
        std::string value; // it may hold both kinds of quotes
        for (const char c : a.value) {
            value += c == '"' ? std::string("&quot;") : std::string(1, c);
        }
        out += ' ' + a.name + "=\"" + value + '"';
    }
    out += tag.closed && !tag.close ? "/>" : ">";
}

// Where "</name" starts at or after `at`, any case; npos if nowhere.
std::size_t find_close(const std::string& html, std::string_view name, std::size_t at) {
    for (std::size_t i = html.find("</", at); i != std::string::npos; i = html.find("</", i + 2)) {
        if (lower(std::string_view(html).substr(i + 2, name.size())) == name) {
            return i;
        }
    }
    return std::string::npos;
}

} // namespace

namespace {

// Where the quoted text or the url(...) that starts at css[i] ends; `i` itself if none does.
std::size_t skip_literal(std::string_view css, std::size_t i) {
    if (css[i] == '"' || css[i] == '\'') {
        const std::size_t end = css.find(css[i], i + 1);
        return end == std::string_view::npos ? css.size() : end + 1;
    }
    if (lower(css.substr(i, 4)) == "url(") {
        const std::size_t quote = css.find_first_not_of(" \t", i + 4);
        const bool quoted = quote != std::string_view::npos && (css[quote] == '"' || css[quote] == '\'');
        const std::size_t end = css.find(')', quoted ? skip_literal(css, quote) : i);
        return end == std::string_view::npos ? css.size() : end + 1;
    }
    return i;
}

// Splits at `separator` or, for ' ', at white space, but not inside quotes and brackets.
std::vector<std::string> split_css(std::string_view css, char separator) {
    std::vector<std::string> parts(1);
    int depth = 0;
    for (std::size_t i = 0; i < css.size();) {
        if (const std::size_t end = skip_literal(css, i); end != i) {
            parts.back() += css.substr(i, end - i);
            i = end;
            continue;
        }
        const char c = css[i++];
        depth += c == '(' ? 1 : c == ')' ? -1 : 0;
        const bool space = std::isspace(static_cast<unsigned char>(c)) != 0;
        if (depth <= 0 && (separator == ' ' ? space : c == separator)) {
            parts.emplace_back();
        } else {
            parts.back() += c;
        }
    }
    if (separator == ' ') {
        std::erase(parts, std::string());
    }
    return parts;
}

std::string trim(std::string_view s) {
    const std::size_t from = s.find_first_not_of(" \t\r\n");
    return from == std::string_view::npos ? std::string()
                                          : std::string(s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1));
}

std::string scale_pixels(std::string_view css) {
    std::string out;
    out.reserve(css.size());
    for (std::size_t i = 0; i < css.size(); ++i) {
        if (const std::size_t end = skip_literal(css, i); end != i) { // icon32px.png stays
            out += css.substr(i, end - i);
            i = end - 1;
            continue;
        }
        const bool unit = i > 0 && i + 1 < css.size() && css[i] == 'p' && css[i + 1] == 'x' &&
                          (std::isdigit(static_cast<unsigned char>(css[i - 1])) || css[i - 1] == '.') &&
                          (i + 2 == css.size() || !is_name(css[i + 2]));
        out += unit ? 'd' : css[i];
        if (unit) {
            out += 'p';
            ++i;
        }
    }
    return out;
}

} // namespace

std::string translate_declarations(const std::string& css) {
    struct Declaration {
        std::string text, name, value;
    };
    std::vector<Declaration> list;
    bool picture = false;
    for (std::string& text : split_css(scale_pixels(css), ';')) {
        Declaration d;
        if (const std::size_t colon = text.find(':'); colon != std::string::npos) {
            d.name = lower(trim(std::string_view(text).substr(0, colon)));
            d.value = trim(std::string_view(text).substr(colon + 1));
        }
        d.text = std::move(text);
        picture = picture || ((d.name == "background" || d.name == "background-image") &&
                              lower(d.value).find("url(") != std::string::npos);
        list.push_back(std::move(d));
    }
    std::string out, file, color, size, repeat = "repeat", across, down;
    const auto background = [&](const std::string& value) {
        for (const std::string& layer_part : split_css(split_css(value, ',').front(), '/')) {
            for (const std::string& word : split_css(layer_part, ' ')) {
                const std::string w = lower(word);
                if (w.starts_with("url(")) {
                    file = trim(std::string_view(word).substr(4, word.size() - 4 - (word.ends_with(')') ? 1 : 0)));
                    if (file.size() >= 2 && (file.front() == '"' || file.front() == '\'')) {
                        file = file.substr(1, file.size() - 2);
                    }
                } else if (w == "cover" || w == "contain") {
                    size = w;
                } else if (w == "100%") {
                    size = "fill";
                } else if (w == "repeat" || w == "repeat-x" || w == "repeat-y") {
                    repeat = w;
                } else if (w == "no-repeat") {
                    repeat = "scale-none";
                } else if (w == "left" || w == "right") {
                    across = w;
                } else if (w == "top" || w == "bottom") {
                    down = w;
                } else if (w == "center") {
                    across = across.empty() ? w : across;
                    down = down.empty() ? w : down;
                } else if (w[0] == '#' || w.starts_with("rgb") || std::isalpha(static_cast<unsigned char>(w[0]))) {
                    color = word;
                }
            }
        }
    };
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Declaration& d = list[i];
        std::string text = d.text;
        if (picture && (d.name == "background" || d.name == "background-image" || d.name == "background-size" ||
                        d.name == "background-repeat" || d.name == "background-position")) {
            background(d.value);
            continue;
        }
        if (d.name == "background-image" && lower(d.value) == "none") {
            text = "decorator: none";
        } else if (d.name.starts_with("border") && !d.value.empty()) { // RmlUi's borders are all solid
            std::string value;
            for (const std::string& word : split_css(d.value, ' ')) {
                const std::string w = lower(word);
                if (w != "solid") {
                    value += (value.empty() ? "" : " ") + (w == "none" ? "0" : word);
                }
            }
            if (value != d.value) {
                text = d.name + ": " + value;
            }
        }
        out += text;
        if (i + 1 < list.size()) {
            out += ';';
        }
    }
    if (picture) {
        if (!trim(out).empty() && !trim(out).ends_with(';')) {
            out += ';';
        }
        if (!color.empty()) {
            out += " background-color: " + color + ";";
        }
        if (!file.empty()) {
            out += " decorator: image(\"" + file + "\" none " + (size.empty() ? repeat : size) + " " +
                   (across.empty() ? (down.empty() ? "left" : "center") : across) + " " +
                   (down.empty() ? (across.empty() ? "top" : "center") : down) + ");";
        }
    }
    return out;
}

// RmlUi has no element above the body: rules for :root and html are the body's.
std::string translate_selector(std::string_view selector) {
    if (trim(selector).starts_with('@')) {
        return scale_pixels(selector);
    }
    std::string out;
    for (std::size_t i = 0; i < selector.size();) {
        const char before = i > 0 ? selector[i - 1] : ' ';
        const std::size_t length = selector.substr(i, 5) == ":root"                                ? 5
                                   : selector.substr(i, 4) == "html" && !is_name(before) &&
                                           before != '.' && before != '#' && before != '[' ? 4
                                                                                                  : 0;
        if (length > 0 && (i + length == selector.size() || !is_name(selector[i + length]))) {
            i += length;
            const std::size_t next = selector.find_first_not_of(" \t\r\n>", i);
            const bool body_follows = next != std::string_view::npos && next > i && selector.substr(next, 4) == "body" &&
                                      (next + 4 == selector.size() || !is_name(selector[next + 4]));
            if (body_follows) { // html > body
                i = next;
            } else {
                out += "body";
            }
        } else {
            out += selector[i++];
        }
    }
    return out;
}

std::string translate_css(const std::string& source) {
    std::string css; // without comments, whose lines stay for the line numbers in messages
    for (std::size_t i = 0; i < source.size();) {
        if (const std::size_t literal = skip_literal(source, i); literal != i) {
            css.append(source, i, literal - i);
            i = literal;
        } else if (source.compare(i, 2, "/*") == 0) {
            const std::size_t end = std::min(source.find("*/", i + 2), source.size());
            css.append(static_cast<std::size_t>(std::count(source.begin() + static_cast<std::ptrdiff_t>(i),
                                                           source.begin() + static_cast<std::ptrdiff_t>(end), '\n')),
                       '\n');
            i = std::min(end + 2, source.size());
        } else {
            css += source[i++];
        }
    }
    std::string out;
    std::size_t at = 0; // what is before has been written
    for (std::size_t i = 0; i < css.size();) {
        if (const std::size_t literal = skip_literal(css, i); literal != i) {
            i = literal;
        } else if (css[i] == '{') { // another block may follow inside (@media, @keyframes)
            out += translate_selector(std::string_view(css).substr(at, i + 1 - at));
            at = ++i;
        } else if (css[i] == '}') {
            out += translate_declarations(css.substr(at, i - at)) + '}';
            at = ++i;
        } else {
            ++i;
        }
    }
    return out + css.substr(at);
}

std::string resolve_path(const std::string& from, const std::string& path) {
    std::string joined;
    if (path.starts_with("mod:")) {
        joined = path.substr(4);
    } else if (path.starts_with('/')) {
        joined = path;
    } else {
        const std::size_t slash = from.rfind('/');
        joined = (slash == std::string::npos ? std::string() : from.substr(0, slash + 1)) + path;
    }
    std::replace(joined.begin(), joined.end(), '\\', '/');
    std::vector<std::string> parts;
    for (std::size_t at = 0; at <= joined.size();) {
        const std::size_t next = std::min(joined.find('/', at), joined.size());
        std::string part = joined.substr(at, next - at);
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else if (!part.empty() && part != ".") {
            parts.push_back(std::move(part));
        }
        at = next + 1;
    }
    std::string out;
    for (const std::string& part : parts) {
        out += (out.empty() ? "" : "/") + part;
    }
    return out;
}

PreparedPage prepare_page(const std::string& html, const std::string& path, const std::string& model,
                          const ReadFile& read) {
    PreparedPage page;
    const std::string style = std::string("<style>") + kDefaultStyle + "</style>";
    const std::string whole = lower(html);
    const bool has_body = whole.find("<body") != std::string::npos;
    const bool has_head = whole.find("<head") != std::string::npos;
    std::string& out = page.markup;
    out = "<rml>";
    if (!has_head) {
        out += "<head>" + style + "</head>";
    }
    if (!has_body) {
        out += "<body data-model=\"" + model + "\">";
    }
    std::string late; // styles written outside the head, where RmlUi would not see them
    bool in_head = false;
    std::size_t at = html.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    while (at < html.size()) {
        const std::size_t open = html.find('<', at);
        out.append(html, at, std::min(open, html.size()) - at);
        if (open == std::string::npos) {
            break;
        }
        if (html.compare(open, 4, "<!--") == 0) {
            const std::size_t end = html.find("-->", open);
            at = end == std::string::npos ? html.size() : end + 3;
            continue;
        }
        if (open + 1 < html.size() && (html[open + 1] == '!' || html[open + 1] == '?')) { // doctype
            const std::size_t end = html.find('>', open);
            at = end == std::string::npos ? html.size() : end + 1;
            continue;
        }
        if (open + 1 < html.size() && html[open + 1] != '/' && !is_name(html[open + 1])) { // a plain '<'
            out += "&lt;";
            at = open + 1;
            continue;
        }
        Tag tag;
        if (!read_tag(html, open, tag)) {
            page.problems.push_back(path + ": a tag is not closed: " + html.substr(open, 40));
            break;
        }
        at = tag.end;
        if (tag.name == "html" || tag.name == "rml" || tag.name == "meta") {
            continue;
        }
        if (tag.name == "script") {
            if (tag.close) {
                continue;
            }
            const std::size_t end = tag.closed ? at : find_close(html, "script", at);
            const std::string* src = attribute(tag, "src");
            if (src && !src->empty()) {
                const std::string file = resolve_path(path, *src);
                if (auto code = read(file)) {
                    page.scripts.push_back({file, std::move(*code)});
                } else {
                    page.problems.push_back(path + ": no script " + file);
                }
            } else {
                const auto line = std::count(html.begin(), html.begin() + static_cast<std::ptrdiff_t>(at), '\n');
                page.scripts.push_back({path, std::string(static_cast<std::size_t>(line), '\n') +
                                                  html.substr(at, end == std::string::npos ? end : end - at)});
            }
            at = end == std::string::npos ? html.size() : end;
            continue;
        }
        if (tag.name == "style" && !tag.close) {
            const std::size_t end = find_close(html, "style", at);
            (in_head ? out : late) += "<style>" + translate_css(html.substr(at, end == std::string::npos ? end : end - at)) + "</style>";
            Tag close;
            at = end != std::string::npos && read_tag(html, end, close) ? close.end : html.size();
            continue;
        }
        for (Attribute& a : tag.attributes) {
            if (a.name == "style") {
                for (const auto& [entity, character] :
                     {std::pair{"&quot;", "\""}, std::pair{"&apos;", "'"}, std::pair{"&#39;", "'"}}) {
                    for (std::size_t i; (i = a.value.find(entity)) != std::string::npos;) {
                        a.value.replace(i, std::string_view(entity).size(), character);
                    }
                }
                a.value = translate_declarations(a.value);
            }
        }
        if (tag.name == "link" && !attribute(tag, "type")) {
            tag.attributes.push_back({"type", "text/css"});
        }
        if (tag.name == "body" && !tag.close) {
            std::erase_if(tag.attributes, [](const Attribute& a) { return a.name == "data-model"; });
            tag.attributes.push_back({"data-model", model});
        }
        if (std::find(kVoidTags.begin(), kVoidTags.end(), tag.name) != kVoidTags.end()) {
            if (tag.close) {
                continue;
            }
            tag.closed = true;
        }
        if (tag.name == "head") {
            in_head = !tag.close;
        }
        write_tag(tag.name == "link" && !in_head ? late : out, tag);
        if (tag.name == "head" && !tag.close) {
            out += style;
        }
    }
    if (const std::size_t end = out.find("</head>"); end != std::string::npos) {
        out.insert(end, late);
    }
    out += has_body ? "</rml>" : "</body></rml>";
    return page;
}

} // namespace oe::webui
