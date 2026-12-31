#pragma once
// A material open in the editor (docs/editor.md "Materials"): its values with undo, saving to its
// file, and the two other things the editor does with materials: the list of slots beside a model
// and the picture or material of a surface of a map.

#include "oe/codec/native/material.hpp"
#include "oe/editor/command_stack.hpp"
#include "oe/model/map.hpp"
#include "oe/model/surface_material.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace oe::editor {

enum class MaterialPreset : std::uint8_t { Rubber, Plastic, Chrome, Gold, Glass, WetAsphalt, CarPaint };
inline constexpr std::array<MaterialPreset, 7> kMaterialPresets{
    MaterialPreset::Rubber, MaterialPreset::Plastic,    MaterialPreset::Chrome,  MaterialPreset::Gold,
    MaterialPreset::Glass,  MaterialPreset::WetAsphalt, MaterialPreset::CarPaint};
const char* preset_name(MaterialPreset preset);
// The values of the preset; the maps and the mapping stay.
void apply_preset(model::SurfaceMaterial& material, MaterialPreset preset);

class MaterialDocument final : public Document {
  public:
    // `file`: the material's path from the root of the game's files. `parent`: what it extends, with
    // that path; both empty for none. The two functions are for read().
    MaterialDocument(std::string file, model::SurfaceMaterial material, std::string extends = {},
                     std::optional<model::SurfaceMaterial> parent = {},
                     codec::native::MaterialReader read = {}, codec::native::MaterialExists exists = {});

    std::string_view kind() const override { return "material"; }
    Bytes write() const override;
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    const std::string& file() const { return file_; }
    const std::string& extends() const { return extends_; }
    const model::SurfaceMaterial& material() const { return material_; }
    void set_material(model::SurfaceMaterial material) { material_ = std::move(material); }

  private:
    std::string file_;
    model::SurfaceMaterial material_;
    std::string extends_;
    std::optional<model::SurfaceMaterial> parent_;
    codec::native::MaterialReader read_;
    codec::native::MaterialExists exists_;
};

class MaterialEditor {
  public:
    // Reads `file` through `read`; `disk` is where save() writes (empty: it cannot be saved).
    static Result<std::unique_ptr<MaterialEditor>> open(const std::string& file, std::filesystem::path disk,
                                                        const codec::native::MaterialReader& read,
                                                        const codec::native::MaterialExists& exists);
    explicit MaterialEditor(std::unique_ptr<MaterialDocument> document, std::filesystem::path disk);

    const std::string& file() const { return document_->file(); }
    const model::SurfaceMaterial& material() const { return document_->material(); }
    bool writable() const { return !disk_.empty(); }

    std::uint64_t new_gesture() { return ++gestures_; }
    // One undo step, or part of the last with the same non-zero `gesture`. False if nothing differs.
    bool change(const std::function<void(model::SurfaceMaterial&)>& edit, std::string_view label,
                std::uint64_t gesture = 0);
    bool undo() { return history_.undo(); }
    bool redo() { return history_.redo(); }
    bool dirty() const { return history_.dirty(); }
    // Counts every change, for previews.
    std::uint64_t revision() const { return revision_; }
    Result<void> save();

  private:
    std::unique_ptr<MaterialDocument> document_;
    CommandStack history_;
    std::filesystem::path disk_;
    std::uint64_t gestures_ = 0, revision_ = 1;
};

// The text of a `<model>.materials.toml` after the surface `name` (number `index`) got `material`;
// `before`: the file as it is, if there is one. Fails if it cannot be read: it is then left alone.
Result<std::string> with_material_slot(const std::optional<Bytes>& before, std::string_view name,
                                       std::size_t index, const std::string& material);

// The picture or material of a detail polygon. Changing between the two resets how often it repeats:
// a material's "repeat" multiplies its own size.
inline constexpr double kMaterialRepeat = 1, kPictureRepeat = 4;
void set_surface_texture(model::MapEntity& entity, const std::string& texture);

} // namespace oe::editor
