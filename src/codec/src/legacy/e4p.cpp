#include "oe/codec/legacy/e4p.hpp"

#include "oe/codec/legacy/xml.hpp"
#include "oe/core/text.hpp"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <string>

namespace oe::codec::legacy {
namespace {

// Attribute type ids of the binary encoding.
constexpr std::uint32_t kTypeInt = 1;
constexpr std::uint32_t kTypeFloat = 2;
constexpr std::uint32_t kTypeString = 4;

// Smallest encodings, used to reject counts that cannot fit in the remaining
// bytes before allocating anything.
constexpr std::size_t kMinNodeSize = 4 + 4 + 4; // name length, group count, attribute count
constexpr std::size_t kMinAttrSize = 4 + 4 + 4; // key length, type, value
constexpr int kMaxDepth = 64;

class BinaryReader {
public:
    explicit BinaryReader(ByteView data) : r_(data) {}

    Result<model::PropertyDocument> document() {
        model::PropertyDocument doc;
        if (!lstr(doc.path) || !groups(doc.root, 0)) {
            return error();
        }
        if (!r_.at_end()) {
            return make_error(std::to_string(r_.remaining()) + " trailing bytes at offset " +
                              std::to_string(r_.position()));
        }
        return doc;
    }

private:
    bool fail(std::string message) {
        if (error_.empty()) {
            error_ = std::move(message) + " at offset " + std::to_string(r_.position());
        }
        return false;
    }
    Error error() const { return Error{error_}; }

    bool count(std::uint32_t& out, std::size_t min_item_size, const char* what) {
        auto v = r_.u32();
        if (!v) {
            return fail(std::string("truncated ") + what + " count");
        }
        if (min_item_size != 0 && *v > r_.remaining() / min_item_size) {
            return fail(std::string("implausible ") + what + " count " + std::to_string(*v));
        }
        out = *v;
        return true;
    }

    bool lstr(std::string& out) {
        std::uint32_t n = 0;
        if (!count(n, 2, "string length")) {
            return false;
        }
        auto bytes = r_.bytes(std::size_t{n} * 2);
        if (!bytes) {
            return fail("truncated string");
        }
        out = text::utf16le_to_utf8(*bytes);
        return true;
    }

    bool groups(model::PropertyNode& node, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        std::uint32_t n_groups = 0;
        if (!count(n_groups, 4, "group")) {
            return false;
        }
        bool all_single = true;
        std::vector<std::uint32_t> sizes;
        sizes.reserve(n_groups);
        for (std::uint32_t g = 0; g < n_groups; ++g) {
            std::uint32_t n = 0;
            if (!count(n, kMinNodeSize, "node")) {
                return false;
            }
            sizes.push_back(n);
            all_single = all_single && n == 1;
            for (std::uint32_t i = 0; i < n; ++i) {
                if (!this->node(node.children.emplace_back(), depth + 1)) {
                    return false;
                }
            }
        }
        if (!all_single) {
            node.child_groups = std::move(sizes);
        }
        return true;
    }

    bool node(model::PropertyNode& node, int depth) {
        if (!lstr(node.name) || !groups(node, depth)) {
            return false;
        }
        std::uint32_t n_attrs = 0;
        if (!count(n_attrs, kMinAttrSize, "attribute")) {
            return false;
        }
        node.properties.reserve(n_attrs);
        for (std::uint32_t i = 0; i < n_attrs; ++i) {
            model::Property p;
            if (!lstr(p.key)) {
                return false;
            }
            auto type = r_.u32();
            if (!type) {
                return fail("truncated attribute type");
            }
            if (*type == kTypeInt) {
                auto v = r_.i32();
                if (!v) {
                    return fail("truncated int");
                }
                p.value = *v;
            } else if (*type == kTypeFloat) {
                auto v = r_.f32();
                if (!v) {
                    return fail("truncated float");
                }
                p.value = *v;
            } else if (*type == kTypeString) {
                std::string s;
                if (!lstr(s)) {
                    return false;
                }
                p.value = std::move(s);
            } else {
                return fail("unknown attribute type " + std::to_string(*type));
            }
            node.properties.push_back(std::move(p));
        }
        return true;
    }

    ByteReader r_;
    std::string error_;
};

class BinaryWriter {
public:
    Result<Bytes> document(const model::PropertyDocument& doc) {
        lstr(doc.path);
        if (!groups(doc.root)) {
            return make_error(error_);
        }
        return std::move(out_);
    }

private:
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }
    void lstr(const std::string& s) {
        const Bytes u16 = text::utf8_to_utf16le(s);
        u32(static_cast<std::uint32_t>(u16.size() / 2));
        out_.insert(out_.end(), u16.begin(), u16.end());
    }

    bool groups(const model::PropertyNode& node) {
        const auto& kids = node.children;
        if (node.child_groups.empty()) {
            u32(static_cast<std::uint32_t>(kids.size()));
            for (const auto& c : kids) {
                u32(1);
                if (!this->node(c)) {
                    return false;
                }
            }
            return true;
        }
        const auto total = std::accumulate(node.child_groups.begin(), node.child_groups.end(), std::size_t{0});
        if (total != kids.size()) {
            error_ = "child_groups of '" + node.name + "' do not match its children";
            return false;
        }
        u32(static_cast<std::uint32_t>(node.child_groups.size()));
        std::size_t next = 0;
        for (const std::uint32_t n : node.child_groups) {
            u32(n);
            for (std::uint32_t i = 0; i < n; ++i) {
                if (!this->node(kids[next++])) {
                    return false;
                }
            }
        }
        return true;
    }

    bool node(const model::PropertyNode& node) {
        lstr(node.name);
        if (!groups(node)) {
            return false;
        }
        u32(static_cast<std::uint32_t>(node.properties.size()));
        for (const auto& p : node.properties) {
            lstr(p.key);
            if (const auto* i = std::get_if<std::int32_t>(&p.value)) {
                u32(kTypeInt);
                u32(static_cast<std::uint32_t>(*i));
            } else if (const auto* f = std::get_if<float>(&p.value)) {
                u32(kTypeFloat);
                std::uint32_t bits;
                std::memcpy(&bits, f, sizeof bits);
                u32(bits);
            } else {
                u32(kTypeString);
                lstr(std::get<std::string>(p.value));
            }
        }
        return true;
    }

    Bytes out_;
    std::string error_;
};

} // namespace

std::optional<E4pEncoding> detect_e4p(ByteView data) noexcept {
    if (data.size() >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF))) {
        return E4pEncoding::Xml;
    }
    // Binary starts with a u32 path length and UTF-16 text, so its first 8 bytes
    // always hold a zero byte. 8-bit text XML never does. (Checking for a leading
    // '<' is wrong: a binary file whose path is 60 characters long starts with 3C.)
    const std::size_t head = std::min<std::size_t>(data.size(), 8);
    for (std::size_t i = 0; i < head; ++i) {
        if (data[i] == 0) {
            return data.size() >= 4 ? std::optional(E4pEncoding::Binary) : std::nullopt;
        }
    }
    std::size_t i = (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) ? 3 : 0;
    while (i < data.size() && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) {
        ++i;
    }
    if (i < data.size() && data[i] == '<') {
        return E4pEncoding::Xml;
    }
    return std::nullopt;
}

Result<model::PropertyDocument> read_e4p_binary(ByteView data) { return BinaryReader(data).document(); }

Result<model::PropertyDocument> read_e4p(ByteView data, E4pEncoding* encoding) {
    const auto enc = detect_e4p(data);
    if (!enc) {
        return make_error("not a prototype file");
    }
    if (encoding) {
        *encoding = *enc;
    }
    return *enc == E4pEncoding::Binary ? read_e4p_binary(data) : read_legacy_xml(data);
}

Result<Bytes> write_e4p_binary(const model::PropertyDocument& doc) { return BinaryWriter().document(doc); }

} // namespace oe::codec::legacy
