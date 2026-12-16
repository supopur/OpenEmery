#pragma once
// A small document for trying the document core before maps open (phase 0d): a list of named
// markers on a plane. It is saved, journaled and undone like any other; the game never reads it.

#include "oe/editor/document.hpp"

namespace oe::editor {

class TestDocument final : public Document {
  public:
    struct Marker {
        ElementId id;
        std::string name;
        float x = 0, y = 0;

        bool operator==(const Marker&) const = default;
    };

    std::string_view kind() const override { return "test.markers"; }
    Bytes write() const override;
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    const std::vector<Marker>& markers() const { return markers_; } // sorted by id
    const Marker* find(ElementId id) const;
    // For commands only.
    void insert(Marker marker);
    void erase(ElementId id);
    Marker* edit(ElementId id);

  private:
    std::vector<Marker> markers_;
};

// The commands. Each takes the old values from the document, so make it right before pushing it.
// Null if there is no marker with the id.
std::unique_ptr<Command> add_marker(TestDocument::Marker marker); // and selects it
std::unique_ptr<Command> remove_marker(const TestDocument& document, ElementId id);
std::unique_ptr<Command> move_marker(const TestDocument& document, ElementId id, float x, float y); // merges
std::unique_ptr<Command> rename_marker(const TestDocument& document, ElementId id, std::string name);

} // namespace oe::editor
