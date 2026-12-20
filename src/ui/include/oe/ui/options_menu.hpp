#pragma once
// The original's options menu (UI/Game/MainMenu/Options/optionsmenu.xml, read from the
// player's game) with a "Mods" section for the mods' settings (`namespace OEConfig`), built
// from the menu's own pieces: its selector tab, its "Tooltips" row (name, value, left and
// right arrows), its background, its OK and Cancel. The original tabs are hidden until
// OpenEmery has what they set. oe-viewer --options shows it. oe-game has its own Mods tab.

#include "oe/model/mod_config.hpp"
#include "oe/model/ui.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/panel.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace oe::ui {

inline constexpr int kOptionsRows = 6; // settings on one page

class OptionsMenu {
  public:
    enum class Result { None, Ok, Cancel };

    // `original`: the options menu dialog. Without the pieces it needs the menu stays empty.
    OptionsMenu(model::UiDialog original, UiResources& resources);
    bool valid() const { return !panel_.empty(); }

    // The settings to show and edit. Locked (a map is loaded): shown only.
    void set_settings(std::vector<model::ConfigSetting> settings, bool locked);
    // With the changes made on the menu; save them after Result::Ok.
    const std::vector<model::ConfigSetting>& settings() const { return settings_; }
    bool locked() const { return locked_; }

    Result update(const HudInput& in, float screen_w, float screen_h);
    void draw(render::UiDrawList& list, float screen_w, float screen_h, double time) const;

    // The menu's 1024x768 layout, as large as the screen allows, centered.
    static UiPlacement placement(float screen_w, float screen_h);
    std::size_t pages() const { return pages_.size(); }
    std::size_t page() const { return page_; }
    const Panel& panel() const { return panel_; }

  private:
    struct Page {
        std::string title;
        std::vector<std::size_t> settings;
    };

    void refresh();
    void change(std::size_t setting, int direction);

    Panel panel_;
    std::vector<model::ConfigSetting> settings_;
    bool locked_ = false;
    std::vector<Page> pages_;
    std::size_t page_ = 0;
    int held_node_ = -1;
    int hover_row_ = -1;
};

} // namespace oe::ui
