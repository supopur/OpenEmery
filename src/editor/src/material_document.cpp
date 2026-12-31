#include "oe/editor/material_document.hpp"

#include "oe/editor/entity_edit.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/vfs/path.hpp"

#include <system_error>
#include <utility>
#include <vector>

namespace oe::editor {
namespace {

using model::SurfaceMaterial;

// The text of a material with every path whole, which reads back as it is written.
std::string whole_text(const SurfaceMaterial& material) {
    return codec::native::write_material(material, {});
}

Result<SurfaceMaterial> from_text(const std::string& text) {
    const codec::native::MaterialReader read = [&text](const std::string&) -> Result<Bytes> {
        return Bytes(text.begin(), text.end());
    };
    return codec::native::read_material("m.oemat.toml", read, {});
}

class SetMaterial final : public CommandOf<MaterialDocument> {
  public:
    SetMaterial(SurfaceMaterial before, SurfaceMaterial after, std::string label, std::uint64_t gesture)
        : before_(std::move(before)), after_(std::move(after)), label_(std::move(label)), gesture_(gesture) {}
    std::string_view type() const override { return "material.set"; }
    std::string label() const override { return label_; }
    bool merge(const Command& next) override {
        const auto* other = dynamic_cast<const SetMaterial*>(&next);
        if (!other || gesture_ == 0 || other->gesture_ != gesture_) {
            return false;
        }
        after_ = other->after_;
        return true;
    }
    void parts(std::vector<std::string>& out) const override { out.emplace_back("material"); }
    std::size_t bytes() const override { return sizeof(*this) + label_.size(); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.text(whole_text(before_));
        out.text(whole_text(after_));
    }

  private:
    void apply_to(MaterialDocument& d) override { d.set_material(after_); }
    void revert_in(MaterialDocument& d) override { d.set_material(before_); }
    SurfaceMaterial before_, after_;
    std::string label_;
    std::uint64_t gesture_;
};

std::unique_ptr<Command> load_set(ByteReader& in) {
    auto label = read_text(in);
    const auto before = label ? read_text(in) : std::nullopt;
    const auto after = before ? read_text(in) : std::nullopt;
    if (!after) {
        return nullptr;
    }
    auto a = from_text(*before);
    auto b = from_text(*after);
    if (!a || !b) {
        return nullptr;
    }
    return std::make_unique<SetMaterial>(std::move(*a), std::move(*b), std::move(*label), 0);
}

} // namespace

const char* preset_name(MaterialPreset preset) {
    switch (preset) {
    case MaterialPreset::Rubber: return "Rubber";
    case MaterialPreset::Plastic: return "Plastic";
    case MaterialPreset::Chrome: return "Chrome";
    case MaterialPreset::Gold: return "Gold";
    case MaterialPreset::Glass: return "Glass";
    case MaterialPreset::WetAsphalt: return "Wet Asphalt";
    case MaterialPreset::CarPaint: return "Car Paint";
    }
    return "";
}

void apply_preset(SurfaceMaterial& m, MaterialPreset preset) {
    const SurfaceMaterial fresh;
    m.type = model::MaterialType::Standard;
    m.metallic_value = 0;
    m.roughness_value = fresh.roughness_value;
    m.roughness_min = 0;
    m.roughness_max = 1;
    m.ior = fresh.ior;
    m.coat = 0;
    m.coat_roughness = fresh.coat_roughness;
    m.flakes = 0;
    m.alpha_mode = model::MaterialAlpha::Opaque;
    m.color = fresh.color;
    m.absorbs = fresh.absorbs;
    switch (preset) {
    case MaterialPreset::Rubber:
        m.color = {0.08f, 0.08f, 0.08f, 1};
        m.roughness_value = 0.9f;
        m.roughness_min = 0.7f;
        m.absorbs = 0.1f;
        break;
    case MaterialPreset::Plastic:
        m.roughness_value = 0.35f;
        m.roughness_max = 0.6f;
        m.ior = 1.46f;
        m.absorbs = 0;
        break;
    case MaterialPreset::Chrome:
        m.color = {0.77f, 0.78f, 0.78f, 1};
        m.metallic_value = 1;
        m.roughness_value = 0.06f;
        m.roughness_max = 0.2f;
        m.absorbs = 0;
        break;
    case MaterialPreset::Gold:
        m.color = {1.0f, 0.86f, 0.57f, 1};
        m.metallic_value = 1;
        m.roughness_value = 0.2f;
        m.roughness_max = 0.4f;
        m.absorbs = 0;
        break;
    case MaterialPreset::Glass:
        m.type = model::MaterialType::Glass;
        m.color = {0.9f, 0.95f, 0.96f, 0.25f};
        m.roughness_value = 0.03f;
        m.roughness_max = 0.1f;
        m.ior = 1.52f;
        m.alpha_mode = model::MaterialAlpha::Blend;
        m.absorbs = 0;
        break;
    case MaterialPreset::WetAsphalt:
        m.color = {0.18f, 0.18f, 0.19f, 1};
        m.roughness_value = 0.12f;
        m.roughness_max = 0.3f;
        m.ior = 1.33f;
        m.absorbs = 0.6f;
        break;
    case MaterialPreset::CarPaint:
        m.type = model::MaterialType::CarPaint;
        m.color = {0.7f, 0.04f, 0.03f, 1};
        m.metallic_value = 0.6f;
        m.roughness_value = 0.35f;
        m.coat = 1;
        m.coat_roughness = 0.05f;
        m.flakes = 0.4f;
        m.absorbs = 0;
        break;
    }
}

MaterialDocument::MaterialDocument(std::string file, SurfaceMaterial material, std::string extends,
                                   std::optional<SurfaceMaterial> parent, codec::native::MaterialReader read,
                                   codec::native::MaterialExists exists)
    : file_(std::move(file)), material_(std::move(material)), extends_(std::move(extends)),
      parent_(std::move(parent)), read_(std::move(read)), exists_(std::move(exists)) {}

Bytes MaterialDocument::write() const {
    const std::string text =
        codec::native::write_material(material_, file_, extends_, parent_ ? &*parent_ : nullptr);
    return Bytes(text.begin(), text.end());
}

Result<void> MaterialDocument::read(ByteView data) {
    const codec::native::MaterialReader reader = [this, data](const std::string& path) -> Result<Bytes> {
        if (path == file_) {
            return Bytes(data.begin(), data.end());
        }
        return read_ ? read_(path) : Result<Bytes>(make_error("not found"));
    };
    auto material = codec::native::read_material(file_, reader, exists_);
    if (!material) {
        return material.error();
    }
    material_ = std::move(*material);
    return {};
}

const CommandRegistry& MaterialDocument::commands() const {
    static const CommandRegistry registry = [] {
        CommandRegistry r;
        r.add("material.set", load_set);
        return r;
    }();
    return registry;
}

MaterialEditor::MaterialEditor(std::unique_ptr<MaterialDocument> document, std::filesystem::path disk)
    : document_(std::move(document)), history_(*document_, CommandStack::Options{}), disk_(std::move(disk)) {}

Result<std::unique_ptr<MaterialEditor>> MaterialEditor::open(const std::string& file, std::filesystem::path disk,
                                                             const codec::native::MaterialReader& read,
                                                             const codec::native::MaterialExists& exists) {
    auto material = codec::native::read_material(file, read, exists);
    if (!material) {
        return material.error();
    }
    const auto data = read(file);
    if (!data) {
        return data.error();
    }
    std::string extends = codec::native::material_parent(*data);
    std::optional<SurfaceMaterial> parent;
    if (!extends.empty()) {
        if (!codec::native::is_material_path(extends)) {
            extends += codec::native::kMaterialSuffix;
        }
        const auto slash = file.find_last_of('/');
        const std::string beside =
            slash == std::string::npos ? extends : file.substr(0, slash + 1) + extends;
        if (exists && exists(beside)) {
            extends = beside;
        }
        auto read_parent = codec::native::read_material(extends, read, exists);
        if (!read_parent) {
            return read_parent.error();
        }
        parent = std::move(*read_parent);
    }
    auto document = std::make_unique<MaterialDocument>(file, std::move(*material), std::move(extends),
                                                       std::move(parent), read, exists);
    return std::make_unique<MaterialEditor>(std::move(document), std::move(disk));
}

bool MaterialEditor::change(const std::function<void(SurfaceMaterial&)>& edit, std::string_view label,
                            std::uint64_t gesture) {
    SurfaceMaterial after = document_->material();
    edit(after);
    if (after == document_->material()) {
        return false;
    }
    history_.push(std::make_unique<SetMaterial>(document_->material(), std::move(after), std::string(label),
                                                gesture));
    if (gesture == 0) {
        history_.seal();
    }
    ++revision_;
    return true;
}

Result<void> MaterialEditor::save() {
    if (disk_.empty()) {
        return make_error("read only");
    }
    std::error_code error;
    std::filesystem::create_directories(disk_.parent_path(), error);
    const Bytes data = document_->write();
    if (auto r = write_file_atomic(disk_, data); !r) {
        return r;
    }
    history_.mark_saved();
    history_.seal();
    return {};
}

Result<std::string> with_material_slot(const std::optional<Bytes>& before, std::string_view name,
                                       std::size_t index, const std::string& material) {
    std::vector<codec::native::MaterialSlot> slots;
    if (before) {
        auto read = codec::native::read_material_slots(*before);
        if (!read) {
            return read.error();
        }
        slots = std::move(*read);
    }
    const std::string number = std::to_string(index);
    const std::string slot = name.empty() ? number : std::string(name);
    const std::string folded = vfs::fold_case(slot);
    // What named this surface before goes, by its name or number.
    std::erase_if(slots, [&](const codec::native::MaterialSlot& s) {
        return vfs::fold_case(s.slot) == folded || s.slot == number;
    });
    slots.push_back({slot, material});
    return codec::native::write_material_slots(slots);
}

void set_surface_texture(model::MapEntity& entity, const std::string& texture) {
    const EntityField* field = find_field(entity.kind, "texture");
    if (!field) {
        return;
    }
    const bool was = codec::native::is_material_path(field->text(entity));
    const bool is = codec::native::is_material_path(texture);
    field->set_text(entity, texture);
    if (was != is) {
        if (const EntityField* repeat = find_field(entity.kind, "repeat")) {
            repeat->set_number(entity, is ? kMaterialRepeat : kPictureRepeat);
        }
    }
}

} // namespace oe::editor
