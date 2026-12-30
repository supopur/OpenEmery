#pragma once
// The screens of the Windows installer, after the clickable design.

#include "soft_app/soft_app.hpp"

#include <initializer_list>
#include <string>
#include <string_view>

namespace oe::setup {

enum class Screen : std::uint8_t { Start, Work, Done, Running, Failed, Remove, Gone };
enum class Action : std::uint8_t { None, Close, Choose, Install, Cancel, Play, Edit, Remove };

struct State {
    Screen screen = Screen::Start;
    std::string version, old_version; // old: what is installed; empty on a first installation
    std::string game;                 // its folder; empty: none found
    std::string wrong;                // a chosen folder without the game
    bool with_editor = true;
    bool removing = false; // Running asks before removing, not before installing
    int percent = 0;
    std::string phase; // what is copied now: game, editor, modding, menu or cancel
};

std::string game_name(std::string_view folder);

class Page {
  public:
    explicit Page(soft_app::Assets& assets) : assets_(assets) {}
    // Between the kit's begin and end.
    Action draw(ui::modern::Kit& kit, State& state);

  private:
    struct Button {
        std::string_view label;
        Action action;
        bool main = false, enabled = true;
    };
    void head(ui::modern::Kit& kit, std::string_view title, std::string_view sub, float done, bool yellow = false);
    Action foot(ui::modern::Kit& kit, std::string_view note, std::initializer_list<Button> buttons);
    Action choose(ui::modern::Kit& kit, State& state);
    void body(ui::modern::Kit& kit, std::string_view text);

    soft_app::Assets& assets_;
    soft_app::Tape empty_{ui::modern::rgb(0x3c464b), ui::modern::rgb(0x20272a)};
    soft_app::Tape filled_;
    Screen last_ = Screen::Start;
    bool walked_ = false; // the keyboard moved the focus on this screen
};

} // namespace oe::setup
