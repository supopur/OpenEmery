// Vision shader libraries (.vsf). Structure: docs/formats/vsf.md.

#include "oe/codec/legacy/vsf.hpp"

#include "oe/core/text.hpp"

#include <string>
#include <string_view>

namespace oe::codec::legacy {
namespace {

constexpr std::string_view kCodeTag = "$SOURCECODETAG";
constexpr int kMaxDepth = 8;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    Result<model::PropertyDocument> document() {
        model::PropertyDocument doc;
        body(doc.root, 0);
        if (!error_.empty()) {
            return make_error(error_);
        }
        return doc;
    }

private:
    void fail(const std::string& what) {
        if (error_.empty()) {
            std::size_t line = 1;
            for (std::size_t i = 0; i < pos_ && i < s_.size(); ++i) {
                line += s_[i] == '\n' ? 1 : 0;
            }
            error_ = what + " (line " + std::to_string(line) + ")";
        }
    }

    // Skips whitespace and comments.
    void skip() {
        while (pos_ < s_.size()) {
            if (is_space(s_[pos_])) {
                ++pos_;
            } else if (s_.compare(pos_, 2, "//") == 0) {
                const auto end = s_.find('\n', pos_);
                pos_ = end == std::string_view::npos ? s_.size() : end + 1;
            } else if (s_.compare(pos_, 2, "/*") == 0) {
                const auto end = s_.find("*/", pos_ + 2);
                if (end == std::string_view::npos) {
                    fail("unterminated comment");
                    pos_ = s_.size();
                    return;
                }
                pos_ = end + 2;
            } else {
                return;
            }
        }
    }

    void optional_semicolon() {
        skip();
        if (pos_ < s_.size() && s_[pos_] == ';') {
            ++pos_;
        }
    }

    // Text between the brace at pos_ and its matching brace; pos_ ends after it.
    std::string braced() {
        const std::size_t open = pos_;
        int depth = 0;
        for (; pos_ < s_.size(); ++pos_) {
            if (s_[pos_] == '{') {
                ++depth;
            } else if (s_[pos_] == '}' && --depth == 0) {
                ++pos_;
                return std::string(trim(s_.substr(open + 1, pos_ - open - 2)));
            }
        }
        fail("unbalanced braces");
        return {};
    }

    // Value up to the next ';' outside quotes; pos_ ends after the ';'.
    std::string plain_value() {
        const std::size_t start = pos_;
        bool quoted = false;
        for (; pos_ < s_.size(); ++pos_) {
            const char c = s_[pos_];
            if (c == '"') {
                quoted = !quoted;
            } else if (!quoted && c == ';') {
                ++pos_;
                return std::string(trim(s_.substr(start, pos_ - 1 - start)));
            } else if (!quoted && (c == '{' || c == '}')) {
                break;
            }
        }
        fail("value without ';'");
        return {};
    }

    void body(model::PropertyNode& node, int depth) {
        while (error_.empty()) {
            skip();
            if (pos_ >= s_.size()) {
                if (depth != 0) {
                    fail("missing '}' at end of file");
                }
                return;
            }
            if (s_[pos_] == '}') {
                if (depth == 0) {
                    fail("unexpected '}'");
                    return;
                }
                ++pos_;
                return;
            }
            const std::size_t head_start = pos_;
            while (pos_ < s_.size() && s_[pos_] != '=' && s_[pos_] != '{' && s_[pos_] != ';' && s_[pos_] != '}') {
                ++pos_;
            }
            if (pos_ >= s_.size() || s_[pos_] == ';' || s_[pos_] == '}') {
                fail("expected '=' or '{'");
                return;
            }
            const std::string head(trim(s_.substr(head_start, pos_ - head_start)));
            if (head.empty()) {
                fail("missing key");
                return;
            }
            if (s_[pos_] == '{') { // NAME [title] { ... }
                block(node, head, depth);
                continue;
            }
            ++pos_; // '='
            skip();
            if (s_.compare(pos_, kCodeTag.size() + 1, std::string(kCodeTag) + "{") == 0) {
                const std::size_t start = pos_ + kCodeTag.size() + 1;
                const auto end = s_.find(std::string("}") + std::string(kCodeTag), start);
                if (end == std::string_view::npos) {
                    fail("unterminated " + std::string(kCodeTag) + " block");
                    return;
                }
                node.properties.push_back({head, std::string(trim(s_.substr(start, end - start)))});
                pos_ = end + 1 + kCodeTag.size();
                optional_semicolon();
            } else if (pos_ < s_.size() && s_[pos_] == '{') {
                if (head.rfind("STAGE", 0) == 0 && head.size() > 5 && is_space(head[5])) {
                    block(node, head, depth);
                    optional_semicolon();
                } else {
                    node.properties.push_back({head, braced()});
                    optional_semicolon();
                }
            } else {
                node.properties.push_back({head, plain_value()});
            }
        }
    }

    // A named block at pos_ == '{': child node named by the head's first word.
    void block(model::PropertyNode& parent, const std::string& head, int depth) {
        if (depth >= kMaxDepth) {
            fail("blocks nested too deeply");
            return;
        }
        ++pos_; // '{'
        auto& child = parent.children.emplace_back();
        const auto space = head.find_first_of(" \t");
        child.name = head.substr(0, space);
        if (space != std::string::npos) {
            child.properties.push_back({"name", std::string(trim(std::string_view(head).substr(space)))});
        }
        body(child, depth + 1);
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::string error_;
};

} // namespace

Result<model::PropertyDocument> read_vsf(ByteView data) {
    const std::string text = text::decode_legacy_text(data);
    return Parser(text).document();
}

} // namespace oe::codec::legacy
