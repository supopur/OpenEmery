#pragma once
// A vehicle's light sidecar (<name>.oelights.toml, docs/presentation.md "Step 8 spec") as a
// document: model::LightSetup, read and written by codec/native, changed by one kind of command.
// The operations of the light editor are light_edit.hpp.

#include "oe/editor/command_stack.hpp"
#include "oe/model/light_setup.hpp"

#include <cstdint>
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

// One entry of one of the setup's lists, or its settings.
using LightItem = std::variant<model::SetupLight, model::Beacon, model::StepPattern, model::LightGroupDef,
                               model::GlowSurface, LightSettings, model::LightMove>;

// An entry added (no `before`), removed (no `after`) or changed. `index`: its place in the list.
struct LightChange {
    std::optional<LightItem> before, after;
    std::uint32_t index = 0;
};

class LightDocument final : public Document {
  public:
    std::string_view kind() const override { return "lights"; }
    Bytes write() const override; // the canonical sidecar text
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    const model::LightSetup& setup() const { return setup_; }
    // What the last read() left out or changed.
    const std::vector<std::string>& warnings() const { return warnings_; }
    // Counts every change, for the preview.
    std::uint64_t revision() const { return revision_; }

    // For the commands: makes `change`, or takes it back. A change that does not fit the lists (a
    // damaged journal) is left out.
    void apply(const LightChange& change, bool forward);

  private:
    model::LightSetup setup_;
    std::vector<std::string> warnings_;
    std::uint64_t revision_ = 0;
};

// The changes, made in order and taken back in reverse. Two commands of the same `gesture` (not 0)
// that change the same entries are one step: a drag of a light or a slider.
std::unique_ptr<Command> light_command(std::vector<LightChange> changes, std::string label,
                                       std::uint64_t gesture = 0);

// The sidecar of a prototype: "mod:a/b.e4p" -> "mod:a/b.oelights.toml".
std::string light_sidecar_path(std::string_view prototype);

// Whether two entries are the same.
bool same_light_item(const LightItem& a, const LightItem& b);

} // namespace oe::editor
