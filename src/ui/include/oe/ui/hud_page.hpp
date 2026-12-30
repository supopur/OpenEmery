#pragma once
// The bottom bar of the new interface (data/engine/OpenEmery/UI/Hud/bar.html): turns the same HudData the
// original's HUD shows into the page's values and rows, and the page's clicks into the same HudEvents.
// It knows no HTML engine; whoever shows the page passes the rows on and hands the clicks back.

#include "oe/model/ui_document.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/page_rows.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace oe::ui {

class HudPage {
  public:
    static constexpr const char* kPath = "OpenEmery/UI/Hud/bar.html";
    // CSS pixels, as bar.css has them. A window has at least kMinWidth of them.
    static constexpr float kHeight = 208, kNavigatorWidth = 664, kInfoWidth = 424;
    static constexpr float kMinWidth = 604 + kInfoWidth;

    // What the bar shows that is not in HudData.
    struct State {
        bool navigator_open = true, infobar_open = true;
        model::Service service = model::Service::Count; // whose vehicle list is open
        bool money_flash = false, score_flash = false;
        float width = 1920; // of the window, CSS pixels
    };
    // Clicks HudEvents has no place for.
    struct Clicks {
        std::optional<model::Service> service; // its list opens, or closes if it was open
        bool fold_navigator = false, fold_infobar = false;
        int pick_type = -1; // an index into HudData::types: keep only these selected
    };

    // `strings`: names of commands may be ids of it.
    explicit HudPage(const model::StringTable& strings) : strings_(strings) {}

    // The page's rows now. The same storage every time.
    const std::vector<model::UiRow>& rows(const HudData& data, const State& state);
    // The same, into a page that has other panels too.
    void add_rows(PageRows& rows, const HudData& data, const State& state);
    // An action of the page. What is disabled or gone since is ignored. `ctrl`: the key is held.
    void act(const std::string& name, std::span<const model::UiField> arguments, bool ctrl, const HudData& data,
             HudEvents& out, Clicks& clicks);

    // The equipment shows instead of the commands.
    bool equipment_open() const { return equipment_open_; }
    static bool tight(float css_width) { return css_width < kNavigatorWidth + kInfoWidth; }
    // Whether the right half shows: only while something is selected.
    static bool shows_unit(const HudData& data) {
        return data.selection && !data.infobar_hidden && data.parts.shown(model::InterfacePart::Unit);
    }
    // How wide the left half is with the parts that show; 0: nothing of it does.
    static float navigator_width(const model::InterfaceParts& parts, bool tight);

  private:
    const model::StringTable& strings_;
    PageRows rows_;
    bool equipment_open_ = false;
    std::uint32_t selection_ = 0;
};

} // namespace oe::ui
