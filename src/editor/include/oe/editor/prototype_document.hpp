#pragma once
// A prototype (<name>.oeproto.toml, docs/formats/native-prototype.md) as a document: the property
// tree, the lamps and the light setup (model::PrototypeDefinition), read and written by
// codec/native, changed by one kind of command. The operations of the light editor are
// light_edit.hpp.
//
// The document holds the *complete* prototype. A variant (`extends`) is saved as what differs from
// its base, and `own_properties()` says which values are its own.

#include "oe/codec/native/toml.hpp"
#include "oe/editor/command_stack.hpp"
#include "oe/model/prototype.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace oe::editor {

// What of a setup is not a list.
struct LightSettings {
    bool sync = false;
    std::vector<std::string> blue_switch;
    std::vector<std::uint32_t> hidden;
    bool operator==(const LightSettings&) const = default;
};

// A property of a node of the tree. `path`: the child indexes from the root down to the node.
struct PropertyItem {
    std::vector<std::uint32_t> path;
    std::string key;
    model::PropertyValue value;
};

// A structural edit can add a missing parent and change several nested nodes at once.
struct TreeItem {
    model::PropertyDocument tree;
};

// One entry of one of the setup's lists, a lamp, a property of the tree, or the setup's settings.
// (The index of each alternative is written into the history: add new ones at the end.)
using LightItem = std::variant<model::SetupLight, model::Beacon, model::StepPattern, model::LightGroupDef,
                               model::GlowSurface, LightSettings, model::LightMove, model::Light,
                               PropertyItem, TreeItem>;

// An entry added (no `before`), removed (no `after`) or changed. `index`: its place in the list.
struct LightChange {
    std::optional<LightItem> before, after;
    std::uint32_t index = 0;
};

class PrototypeDocument final : public Document {
  public:
    // Gives a variant its base: the complete table of what `extends` names.
    using BaseLoader = std::function<Result<codec::native::Table>(const std::string& extends)>;
    explicit PrototypeDocument(BaseLoader base = {}) : loader_(std::move(base)) {}

    std::string_view kind() const override { return "prototype"; }
    Bytes write() const override; // the canonical file: all of it, or what differs from the base
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    // Starts the document from a prototype (a conversion, or one just read); `base`: of a variant.
    void assign(model::PrototypeDefinition definition, std::optional<codec::native::Table> base = {});

    const model::PrototypeDefinition& definition() const { return definition_; }
    const model::LightSetup& setup() const { return definition_.setup; }
    const std::vector<model::Light>& lamps() const { return definition_.lamps; }
    const std::string& extends() const { return definition_.extends; }
    const std::optional<codec::native::Table>& base() const { return base_; }
    // The paths ("Prototype@0/Doors@0/Child#1/PosX") of the properties that differ from the base:
    // all of them for a prototype of its own. Cached by revision.
    const std::vector<std::string>& own_properties() const;
    // What the last read() left out or changed.
    const std::vector<std::string>& warnings() const { return warnings_; }
    // Counts every change, for the preview.
    std::uint64_t revision() const { return revision_; }

    // For the commands: makes `change`, or takes it back. A change that does not fit the lists (a
    // damaged journal) is left out.
    void apply(const LightChange& change, bool forward);

  private:
    BaseLoader loader_;
    model::PrototypeDefinition definition_;
    std::optional<codec::native::Table> base_;
    std::vector<std::string> warnings_;
    std::uint64_t revision_ = 0;
    mutable std::uint64_t own_revision_ = ~std::uint64_t{0};
    mutable std::vector<std::string> own_;
};

// The changes, made in order and taken back in reverse. Two commands of the same `gesture` (not 0)
// that change the same entries are one step: a drag of a light or a slider.
std::unique_ptr<Command> light_command(std::vector<LightChange> changes, std::string label,
                                       std::uint64_t gesture = 0);

// The sidecar of a prototype: "mod:a/b.e4p" -> "mod:a/b.oelights.toml" (what an old light editor
// wrote; the engine still reads it beside a legacy prototype that has no native file).
std::string light_sidecar_path(std::string_view prototype);
// The native file of a prototype: "mod:a/b.e4p" -> "mod:a/b.oeproto.toml".
std::string prototype_file_path(std::string_view prototype);

// Whether two entries are the same.
bool same_light_item(const LightItem& a, const LightItem& b);

} // namespace oe::editor
