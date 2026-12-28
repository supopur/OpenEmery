#pragma once
// The line a focused text field is editing (ui::ScriptUi): UTF-8 text and a caret that
// moves and deletes by whole characters.

#include "oe/model/text_input.hpp"

#include <cstddef>
#include <string>
#include <utility>

namespace oe::ui {

class TextEdit {
  public:
    // Starts on `text` with the caret at its end.
    void reset(std::string text, std::size_t max_chars, std::size_t max_bytes) {
        text_ = std::move(text);
        caret_ = text_.size();
        max_chars_ = max_chars;
        max_bytes_ = max_bytes;
    }
    const std::string& text() const { return text_; }
    std::size_t caret() const { return caret_; } // a byte index at a character's start

    // Typing, deleting and moving. Commit and Cancel are the field's to handle.
    void apply(const model::TextInputEvent& event) {
        using Kind = model::TextInputEvent::Kind;
        switch (event.kind) {
        case Kind::Text:
            insert(event.text);
            break;
        case Kind::Backspace:
            if (caret_ > 0) {
                const std::size_t from = previous(caret_);
                text_.erase(from, caret_ - from);
                caret_ = from;
            }
            break;
        case Kind::Delete:
            if (caret_ < text_.size()) {
                text_.erase(caret_, next(caret_) - caret_);
            }
            break;
        case Kind::Left:
            if (caret_ > 0) {
                caret_ = previous(caret_);
            }
            break;
        case Kind::Right:
            if (caret_ < text_.size()) {
                caret_ = next(caret_);
            }
            break;
        case Kind::Home:
            caret_ = 0;
            break;
        case Kind::End:
            caret_ = text_.size();
            break;
        case Kind::Commit:
        case Kind::Cancel:
            break;
        }
    }

  private:
    static bool continues(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }
    std::size_t previous(std::size_t at) const {
        do {
            --at;
        } while (at > 0 && continues(text_[at]));
        return at;
    }
    std::size_t next(std::size_t at) const {
        do {
            ++at;
        } while (at < text_.size() && continues(text_[at]));
        return at;
    }
    // Character by character while there is room; control characters are left out.
    void insert(const std::string& typed) {
        if (!text::is_valid_utf8(typed)) {
            return;
        }
        for (std::size_t at = 0; at < typed.size();) {
            std::size_t end = at + 1;
            while (end < typed.size() && continues(typed[end])) {
                ++end;
            }
            std::string with = text_;
            with.insert(caret_, typed, at, end - at);
            if (model::is_line_text(with, max_chars_, max_bytes_)) {
                text_ = std::move(with);
                caret_ += end - at;
            }
            at = end;
        }
    }

    std::string text_;
    std::size_t caret_ = 0;
    std::size_t max_chars_ = 0, max_bytes_ = 0;
};

} // namespace oe::ui
