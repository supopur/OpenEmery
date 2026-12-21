#pragma once

#include "oe/editor/prototype_document.hpp"

namespace oe::editor {

enum class PrototypeKind { Object, House, OpenHouse, Person, Vehicle, Particle };
PrototypeKind prototype_kind(const model::PropertyNode& root, std::string_view path);
const char* prototype_label(PrototypeKind kind);

// A pending model click holds no pointers into the prototype. Any intervening edit
// invalidates the indices, including undo followed by redo.
struct FirePlacement {
    enum class Mode { Add, Move, Duplicate };
    Mode mode = Mode::Add;
    std::uint64_t revision = 0;
    bool under_root = false;
    std::size_t index = 0;

    bool apply(const PrototypeDocument& doc, CommandStack& history, Vec3 position) const;
};

// Work on a private copy until the operation is complete. A cancelled edit has no effect.
class VehicleEdit {
  public:
    explicit VehicleEdit(const PrototypeDocument& doc) : tree_(doc.definition().tree) {}
    model::PropertyNode* root();
    model::PropertyNode* list(std::string_view group, bool create = false);
    model::PropertyNode* part(std::string_view group, std::size_t index);
    // Appends a part, copying all metadata when duplicating. Returns the new list index.
    std::optional<std::size_t> add(std::string_view group, std::string file,
                                   const model::PropertyNode* copy = nullptr);
    bool remove(std::string_view group, std::size_t index);
    bool add_fire_source();
    void resistance(int reason, float value);
    model::PropertyNode& add_body();
    static model::PropertyNode& add_shape(model::PropertyNode& body);
    // Keep routing references aligned. Do not silently detach joints.
    bool remove_physics(int body, int shape = -1);
    bool commit(const PrototypeDocument& doc, CommandStack& history, std::string label,
                std::uint64_t gesture = 0);
    static model::PropertyNode& append(model::PropertyNode& parent, std::string name);
    static void erase(model::PropertyNode& parent, std::size_t index);

  private:
    model::PropertyDocument tree_;
};

} // namespace oe::editor
