#pragma once

#include "oe/editor/prototype_document.hpp"

namespace oe::editor {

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
    bool commit(const PrototypeDocument& doc, CommandStack& history, std::string label,
                std::uint64_t gesture = 0);
    static model::PropertyNode& append(model::PropertyNode& parent, std::string name);
    static void erase(model::PropertyNode& parent, std::size_t index);

  private:
    model::PropertyDocument tree_;
};

} // namespace oe::editor
