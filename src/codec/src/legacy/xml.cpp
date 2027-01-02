#include "oe/codec/legacy/xml.hpp"

#include "oe/core/text.hpp"

#include <pugixml.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::legacy {
namespace {

void convert(const pugi::xml_node& src, model::PropertyNode& dst) {
    dst.name = src.name();
    for (const pugi::xml_attribute& a : src.attributes()) {
        dst.properties.push_back(model::Property{a.name(), std::string(a.value())});
    }
    std::string text;
    for (const pugi::xml_node& c : src.children()) {
        if (c.type() == pugi::node_element) {
            convert(c, dst.children.emplace_back());
        } else if (c.type() == pugi::node_pcdata || c.type() == pugi::node_cdata) {
            text += c.value();
        }
    }
    if (!text.empty()) {
        dst.properties.push_back(model::Property{"", std::move(text)});
    }
}

// True if `s` is nothing but closing tags and whitespace.
bool only_end_tags(std::string_view s) {
    auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::size_t i = 0;
    while (true) {
        while (i < s.size() && is_space(s[i])) {
            ++i;
        }
        if (i == s.size()) {
            return true;
        }
        if (s.compare(i, 2, "</") != 0) {
            return false;
        }
        const std::size_t close = s.find('>', i);
        if (close == std::string_view::npos || s.substr(i, close - i).find('<', 1) != std::string_view::npos) {
            return false;
        }
        i = close + 1;
    }
}

// The names of the elements open at `end` (outermost first), skipping comments, CDATA,
// processing instructions, declarations and quoted attribute values. Used only on text that
// pugixml has read up to `end` without an error.
std::vector<std::string_view> open_elements(std::string_view s, std::size_t end) {
    std::vector<std::string_view> open;
    const auto skip_to = [&](std::size_t from, std::string_view token) {
        const std::size_t at = s.find(token, from);
        return at == std::string_view::npos ? end : at + token.size();
    };
    const auto name_at = [&](std::size_t from) {
        std::size_t to = from;
        while (to < end && s[to] != '>' && s[to] != '/' && s[to] != ' ' && s[to] != '\t' && s[to] != '\r' &&
               s[to] != '\n') {
            ++to;
        }
        return s.substr(from, to - from);
    };
    std::size_t i = 0;
    while (i < end) {
        if (s[i] != '<') {
            ++i;
        } else if (s.compare(i, 4, "<!--") == 0) {
            i = skip_to(i + 4, "-->");
        } else if (s.compare(i, 9, "<![CDATA[") == 0) {
            i = skip_to(i + 9, "]]>");
        } else if (s.compare(i, 2, "<?") == 0) {
            i = skip_to(i + 2, "?>");
        } else if (s.compare(i, 2, "<!") == 0) {
            i = skip_to(i + 2, ">");
        } else if (s.compare(i, 2, "</") == 0) {
            if (!open.empty() && open.back() == name_at(i + 2)) {
                open.pop_back();
            }
            i = skip_to(i + 2, ">");
        } else {
            const std::string_view name = name_at(i + 1);
            std::size_t j = i + 1 + name.size();
            char quote = 0;
            for (; j < end && (quote || s[j] != '>'); ++j) {
                if (quote) {
                    quote = s[j] == quote ? 0 : quote;
                } else if (s[j] == '"' || s[j] == '\'') {
                    quote = s[j];
                }
            }
            if (j < end && s[j - 1] != '/') {
                open.push_back(name);
            }
            i = j + 1;
        }
    }
    return open;
}

} // namespace

Result<model::PropertyDocument> read_legacy_xml(ByteView data) {
    std::string utf8 = text::decode_legacy_text(data);

    // parse_default checks well-formedness only loosely: no duplicate-attribute
    // check, several top-level elements allowed, unknown entities (a bare '&')
    // kept as text, and comments end at the first "-->".
    pugi::xml_document doc;
    const unsigned options = pugi::parse_default & ~pugi::parse_wconv_attribute;
    pugi::xml_parse_result res = doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
    // A missing opening quote on an attribute value (KREMP Specs/terrain.xml:
    // `<offroad value=1.0" />`): insert the matching quote before the value.
    for (int fixed = 0; res.status == pugi::status_bad_attribute && fixed < 32; ++fixed) {
        std::size_t at = static_cast<std::size_t>(res.offset);
        while (at < utf8.size() && (utf8[at] == ' ' || utf8[at] == '\t')) {
            ++at;
        }
        if (at >= utf8.size() || utf8[at] == '"' || utf8[at] == '\'') {
            break;
        }
        std::size_t end = at;
        while (end < utf8.size() && utf8[end] != '"' && utf8[end] != '\'' && utf8[end] != '>' &&
               utf8[end] != '<' && utf8[end] != ' ' && utf8[end] != '\t' && utf8[end] != '\r' &&
               utf8[end] != '\n') {
            ++end;
        }
        if (end == at || end >= utf8.size() || (utf8[end] != '"' && utf8[end] != '\'')) {
            break;
        }
        utf8.insert(at, 1, utf8[end]);
        res = doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
    }
    // A closing tag inside an element that closes no element open there is dropped: a block
    // commented out by its start tag only ("<!--<EFPBomber> <!-- ... -->" ... "</EFPBomber>-->"),
    // whose end tag stays behind. OpenEmery's leniency; whether the original's reader takes it
    // is unknown.
    for (int dropped = 0; res.status == pugi::status_end_element_mismatch && dropped < 32; ++dropped) {
        const std::size_t stray = utf8.rfind("</", static_cast<std::size_t>(res.offset));
        const std::size_t close = stray == std::string::npos ? std::string::npos : utf8.find('>', stray);
        if (close == std::string::npos) {
            break;
        }
        const std::vector<std::string_view> open = open_elements(utf8, stray);
        const std::string name(std::string_view(utf8).substr(stray + 2, close - stray - 2));
        const auto trimmed = name.substr(0, name.find_first_of(" \t\r\n"));
        if (open.empty() || std::find(open.begin(), open.end(), trimmed) != open.end()) {
            break; // at the top level (below) or a real closing tag whose element was left open
        }
        std::fill(utf8.begin() + static_cast<std::ptrdiff_t>(stray),
                  utf8.begin() + static_cast<std::ptrdiff_t>(close) + 1, ' ');
        res = doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
    }
    if (res.status == pugi::status_end_element_mismatch) {
        // A closing tag with no opening tag after the last element (base
        // UI/Game/ingame_defs.xml ends with a stray "</dialog>"). If only such tags
        // follow, and the text before them is a complete document, drop them.
        const std::size_t stray = utf8.rfind("</", static_cast<std::size_t>(res.offset));
        if (stray != std::string::npos && only_end_tags(std::string_view(utf8).substr(stray))) {
            pugi::xml_document prefix;
            const auto again = prefix.load_buffer(utf8.data(), stray, options, pugi::encoding_utf8);
            if (again) {
                doc.reset(prefix);
                res = again;
            }
        }
    }
    // Wegberg 8's equipment table ends in <\strings>. Repair only the failing
    // final tag, then let the parser check that it closes the right element.
    if (res.status == pugi::status_unrecognized_tag && res.offset > 0) {
        const auto at = static_cast<std::size_t>(res.offset);
        if (at < utf8.size() && utf8[at - 1] == '<' && utf8[at] == '\\' &&
            utf8.find('>', at) == utf8.find_last_not_of(" \t\r\n")) {
            utf8[at] = '/';
            res = doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
        }
    }
    if (!res) {
        return make_error(std::string("XML error at byte ") + std::to_string(res.offset) + ": " +
                          res.description());
    }

    model::PropertyDocument out;
    for (const pugi::xml_node& c : doc.children()) {
        if (c.type() == pugi::node_element) {
            convert(c, out.root.children.emplace_back());
        }
    }
    if (out.root.children.empty()) {
        return make_error("XML document has no element");
    }
    return out;
}

} // namespace oe::codec::legacy
