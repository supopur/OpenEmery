#pragma once
// What a mod's HTML document shows and says (`OEUI::Document`, docs/modding/html-ui.md): rows of
// typed values the scripts write, and notes to its page. No layout, no script engine: the sim keeps
// them, the protocol carries them one by one, and src/webui hands them to the page.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::model {

inline constexpr std::size_t kMaxUiName = 32;           // tables, fields, actions and events
inline constexpr std::size_t kMaxUiText = 512;          // one text value, in bytes
inline constexpr std::size_t kMaxUiFields = 32;         // of a row
inline constexpr std::size_t kMaxUiArguments = 16;      // of an action
inline constexpr std::size_t kMaxUiRows = 1024;         // of a document, all tables together
inline constexpr std::size_t kMaxUiActions = 64;        // of a document
inline constexpr std::size_t kMaxUiNotes = 64;          // kept at once in a world

enum class UiValueType : std::uint8_t { Int, Float, Bool, Text };
inline constexpr std::uint8_t kUiValueTypeCount = 4;

struct UiField {
    std::string name;
    UiValueType type = UiValueType::Int;
    std::int32_t integer = 0; // Int, Bool
    float number = 0;         // Float
    std::string text;         // Text
    bool operator==(const UiField&) const = default;
};

// One row of a table. The document's plain values are row 0 of the table "".
struct UiRow {
    std::uint32_t id = 0; // unique in the world, ascending
    std::uint32_t document = 0;
    std::string table;
    std::int32_t row = 0; // the script's own number
    std::vector<UiField> fields;
    bool operator==(const UiRow&) const = default;
};

// Said once to the page: an event (`request` 0), or the answer to an action it sent.
struct UiNote {
    std::uint32_t id = 0; // ascending; a client hands each one out once
    std::uint32_t document = 0;
    std::uint32_t request = 0;
    bool ok = true; // answers
    std::string name;
    std::string text;
    std::int32_t value = 0;
    bool operator==(const UiNote&) const = default;
};

// Names appear in page expressions and in JavaScript, so they are plain identifiers.
inline bool is_ui_name(std::string_view s) {
    if (s.empty() || s.size() > kMaxUiName || (s[0] >= '0' && s[0] <= '9')) {
        return false;
    }
    for (const char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

} // namespace oe::model
