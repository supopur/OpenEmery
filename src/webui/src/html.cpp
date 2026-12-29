#include "html.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>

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
        const char quote = a.value.find('"') != std::string::npos ? '\'' : '"';
        out += ' ' + a.name + '=' + quote + a.value + quote;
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

std::string scale_pixels(const std::string& css) {
    std::string out;
    out.reserve(css.size());
    for (std::size_t i = 0; i < css.size(); ++i) {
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
            (in_head ? out : late) += "<style>" + scale_pixels(html.substr(at, end == std::string::npos ? end : end - at)) + "</style>";
            Tag close;
            at = end != std::string::npos && read_tag(html, end, close) ? close.end : html.size();
            continue;
        }
        for (Attribute& a : tag.attributes) {
            if (a.name == "style") {
                a.value = scale_pixels(a.value);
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
