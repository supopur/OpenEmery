#include "oe/codec/legacy/xml.hpp"

#include "oe/core/text.hpp"

#include <pugixml.hpp>

#include <string>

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

} // namespace

Result<model::PropertyDocument> read_legacy_xml(ByteView data) {
    const std::string utf8 = text::decode_legacy_text(data);

    // parse_default checks well-formedness only loosely: no duplicate-attribute
    // check, several top-level elements allowed, unknown entities (a bare '&')
    // kept as text, and comments end at the first "-->".
    pugi::xml_document doc;
    const unsigned options = pugi::parse_default & ~pugi::parse_wconv_attribute;
    pugi::xml_parse_result res = doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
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
