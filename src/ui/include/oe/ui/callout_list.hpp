#pragma once
// The list of freeplay calls (OECallout) at the top of the screen: a small tab with the
// number of calls, opened into a row per call with its name, the time since the report and
// the casualties and fires as icons with counts. Tab opens and closes it; a click on a name
// asks to move the camera to the call. Like ui::Hud it knows nothing of the game.

#include "oe/render/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/panel.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::ui {

enum class CalloutColour : std::uint8_t { Grey, Orange, Red };

struct CalloutRow {
    std::uint32_t id = 0;
    std::string title; // a text or a string table id
    double age = 0;    // seconds since the report
    int casualties = 0;
    int fires = 0;
    CalloutColour colour = CalloutColour::Orange;
};

class CalloutList {
  public:
    explicit CalloutList(UiResources& resources) : resources_(&resources) {}

    // The calls, in the order to show them.
    void set_rows(std::vector<CalloutRow> rows);
    const std::vector<CalloutRow>& rows() const { return rows_; }
    void toggle() { open_ = !open_; }
    bool open() const { return open_; }
    // The screen row (pixels) under which the tab sits: below the HUD's top window.
    void set_top(float y) { top_ = y; }

    // Lays out for a window (`scale` screen pixels per layout pixel), takes the pointer and
    // the wheel (steps, positive away from the player); the id of the call whose name was
    // clicked.
    std::optional<std::uint32_t> update(const HudInput& input, float wheel, float width, float height,
                                        float scale);
    void draw(render::UiDrawList& list) const;
    // Whether the pointer is over the list: the HUD and the world must then ignore the mouse.
    bool captures_mouse() const { return captures_; }

    // Where things are on screen; empty if not shown (tests and input scripts).
    render::UiRect tab_rect() const;
    render::UiRect name_rect(std::uint32_t id) const;

  private:
    static constexpr int kShown = 8; // rows before the list scrolls

    int rows_shown() const;
    render::UiRect row(int line) const; // layout pixels
    render::UiRect to_screen(const render::UiRect& r) const;
    void draw_box(render::UiDrawList& list, const render::UiRect& r, std::uint32_t color,
                  std::uint32_t border = 0) const;
    void draw_text(render::UiDrawList& list, const std::string& s, const render::UiRect& r, std::uint32_t color,
                   model::UiHAlign halign = model::UiHAlign::Left, bool wrap = false) const;

    UiResources* resources_;
    std::vector<CalloutRow> rows_;
    bool open_ = false;
    bool captures_ = false;
    int first_ = 0;           // the first row shown
    int hover_ = -1;          // line under the pointer
    int hover_icon_ = 0;      // 1 casualties, 2 fires
    bool hover_tab_ = false;
    int held_ = -1;           // line pressed; kTab for the tab
    float top_ = 0;                  // screen pixels
    float width_ = 1024, scale_ = 1; // layout width, screen pixels per layout pixel
    float mouse_x_ = -1, mouse_y_ = -1;
};

} // namespace oe::ui
