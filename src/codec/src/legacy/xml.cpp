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

} // namespace

Result<model::PropertyDocument> read_legacy_xml(ByteView data) {
    const std::string utf8 = text::decode_legacy_text(data);

    // parse_default checks well-formedness only loosely: no duplicate-attribute
    // check, several top-level elements allowed, unknown entities (a bare '&')
    // kept as text, and comments end at the first "-->".
    pugi::xml_document doc;
    const unsigned options = pugi::parse_default & ~pugi::parse_wconv_attribute;
    const pugi::xml_parse_result res =
        doc.load_buffer(utf8.data(), utf8.size(), options, pugi::encoding_utf8);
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
