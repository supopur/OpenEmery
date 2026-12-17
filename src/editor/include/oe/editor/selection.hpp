#pragma once
// Stable ids of a document's elements, and what of them is selected.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

// Made when an element is made and never used again (docs/editor-plan.md 3.2). 0: none.
struct ElementId {
    std::uint64_t value = 0;

    explicit operator bool() const { return value != 0; }
    auto operator<=>(const ElementId&) const = default;
};

// An id by when it is made: milliseconds since 2026 above 22 random bits, and never below the one
// before. New elements so come after those there are, and two people's do not collide. Never 0.
ElementId make_element_id();
// The text form in files: 13 characters of base32 (Crockford's digits, lower case).
std::string to_string(ElementId id);
std::optional<ElementId> parse_element_id(std::string_view text);

// The selected elements of a document, with a primary one (the pivot of gizmos). Selecting is not
// an undo step; a command whose apply() or revert() changes it has that change undone with it.
class Selection {
  public:
    std::span<const ElementId> ids() const { return ids_; } // sorted
    ElementId primary() const { return primary_; }          // 0 when empty
    bool empty() const { return ids_.empty(); }
    std::size_t size() const { return ids_.size(); }
    bool contains(ElementId id) const;

    void clear();
    void set(ElementId id);    // only this one
    void add(ElementId id);    // and makes it primary
    void remove(ElementId id); // the primary passes to another
    void toggle(ElementId id);
    // Many at once (a whole map's worth in one go). `primary` if it is among them, else the last.
    void assign(std::vector<ElementId> ids, ElementId primary = {});
    void add_all(std::span<const ElementId> ids);
    void remove_all(std::span<const ElementId> ids);

    bool operator==(const Selection&) const = default;

  private:
    std::vector<ElementId> ids_;
    ElementId primary_;
};

} // namespace oe::editor
