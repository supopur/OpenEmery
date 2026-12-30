#include "page.hpp"

#include <algorithm>
#include <iterator>

namespace oe::setup {
namespace {

using ui::modern::Face;
using ui::modern::Input;
using ui::modern::Kit;
using ui::modern::Look;
using ui::modern::Text;
using ui::modern::UiRect;
using ui::modern::VAlign;
namespace color = ui::modern::color;

constexpr float kLeft = 44, kRight = soft_app::kWidth - 44;
constexpr float kTop = 176, kTape = 20, kBody = 224, kFoot = 422, kButton = 48;

std::string_view phase_text(std::string_view phase) {
    return phase == "editor"    ? "Copying the editor"
           : phase == "modding" ? "Copying the modding files"
           : phase == "menu"    ? "Adding OpenEmery to the Start menu"
           : phase == "cancel"  ? "Cancelling"
                                : "Copying the game";
}

} // namespace

std::string game_name(std::string_view folder) {
    std::string lower(folder);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return lower.find("first responders") != std::string::npos ? "911: First Responders"
           : lower.find("emergency 4") != std::string::npos    ? "Emergency 4"
                                                               : "Your game";
}

void Page::head(Kit& kit, std::string_view title, std::string_view sub, float done, bool yellow) {
    kit.fill(kit.screen(), color::kPanel, 0);
    kit.fill({0, 0, kit.width(), kTop}, color::kFront, 0);
    Text big{.size = 92, .color = yellow ? color::kSignal : color::kInk, .face = Face::Title};
    while (big.size > 48 && kit.text_width(title, big) > kRight - kLeft) {
        big.size -= 4;
    }
    kit.text({kLeft, 24, kRight, 118}, title, big);
    kit.text({kLeft, 122, kRight, 150}, sub, {.size = 19, .color = color::kInk2});
    const UiRect tape{0, kTop, kit.width(), kTop + kTape};
    empty_.draw(kit, assets_, tape);
    if (done > 0) {
        kit.push_clip({0, kTop, kit.width() * std::min(done, 1.0f), kTop + kTape});
        filled_.draw(kit, assets_, tape);
        kit.pop_clip();
    }
}

void Page::body(Kit& kit, std::string_view text) {
    kit.text({kLeft, kBody, kLeft + 620, kFoot - 10}, text, {.size = 18, .v = VAlign::Top, .wrap = true});
}

Action Page::foot(Kit& kit, std::string_view note, std::initializer_list<Button> buttons) {
    Action action = Action::None;
    float right = kRight;
    for (auto it = std::rbegin(buttons); it != std::rend(buttons); ++it) {
        const float width =
            std::max(kit.text_width(it->label, {.size = 21, .face = Face::Strong}) + 48, it->main ? 150.0f : 110.0f);
        const UiRect r{right - width, kFoot, right, kFoot + kButton};
        if (kit.button(it->label, r, it->main ? Look::Main : Look::Plain, it->enabled)) {
            action = it->action;
        }
        // Enter is the yellow button, unless Tab or an arrow went somewhere else.
        if (it->main && it->enabled && !walked_ && kit.input().keys[Input::Enter]) {
            action = it->action;
        }
        right -= width + 10;
    }
    kit.text({kLeft, kFoot, right - 10, kFoot + kButton}, note, {.size = 16, .color = color::kInk2, .wrap = true});
    return action;
}

Action Page::choose(Kit& kit, State& state) {
    const bool update = !state.old_version.empty(), again = state.old_version == state.version;
    const bool found = !state.game.empty() && state.wrong.empty();
    if (!state.wrong.empty()) {
        head(kit, "Where is your game?", "Choose the folder that has Data in it.", 0);
    } else if (!found) {
        head(kit, "Where is your game?", "Setup looked in Steam and the usual folders.", 0);
    } else if (again) {
        head(kit, "Reinstall " + state.version, "You already have this version.", 0);
    } else if (update) {
        head(kit, "Update to " + state.version, "You have version " + state.old_version + ".", 0);
    } else {
        head(kit, "OpenEmery", "Version " + state.version, 0, true);
    }

    Action action = Action::None;
    const UiRect row{kLeft, kBody, kRight, kBody + 80};
    kit.fill(row, color::kWell, 0);
    const std::string_view label = found ? "Change" : "Choose folder";
    const float width = kit.text_width(label, {.size = 21, .face = Face::Strong}) + 48;
    const UiRect change{row.x1 - 14 - width, row.y0 + 16, row.x1 - 14, row.y1 - 16};
    if (!found) {
        kit.fill({row.x0, row.y0, row.x0 + 4, row.y1}, state.wrong.empty() ? color::kSignal : color::kBad, 0);
    }
    const std::string name = !state.wrong.empty() ? "The game isn't in this folder"
                             : found              ? game_name(state.game)
                                                  : "No game found";
    kit.text({row.x0 + 20, row.y0 + 12, change.x0 - 18, row.y0 + 42}, name,
             {.size = 20, .color = state.wrong.empty() ? color::kInk : color::kBad, .face = Face::Strong});
    kit.text({row.x0 + 20, row.y0 + 42, change.x0 - 18, row.y0 + 68},
             !state.wrong.empty() ? std::string_view(state.wrong)
             : found              ? std::string_view(state.game)
                                  : "Choose the folder of Emergency 4 or 911: First Responders",
             {.size = 16, .color = color::kInk2});
    if (kit.button(label, change, found ? Look::Plain : Look::Main)) {
        action = Action::Choose;
    }

    const std::string_view editor = "Install the editor too";
    const UiRect box{kLeft, row.y1 + 18, kLeft + 24, row.y1 + 42};
    const UiRect line{box.x0, box.y0, box.x1 + 12 + kit.text_width(editor, {.size = 18}) + 4, box.y1};
    const auto hit = kit.hit(editor, line);
    if (hit) {
        state.with_editor = !state.with_editor;
    }
    kit.fill(box, state.with_editor ? (hit.over ? color::kSignalOver : color::kSignal) : color::kWell, 0);
    if (state.with_editor) {
        kit.icon({box.x0 + 3, box.y0 + 3, box.x1 - 3, box.y1 - 3}, ui::modern::Icon::Check, color::kDark);
    } else {
        kit.frame(box, hit.over ? color::kInk2 : color::kLine);
    }
    if (hit.focused) {
        kit.frame({line.x0 - 4, line.y0 - 4, line.x1 + 4, line.y1 + 4}, color::kInk);
    }
    kit.text({box.x1 + 12, line.y0, line.x1 + 20, line.y1}, editor, {.size = 18});

    // Enter chooses a folder while there is none to install with.
    if (!found && !walked_ && kit.input().keys[Input::Enter]) {
        action = Action::Choose;
    }
    const Action below = foot(kit,
                              update ? "Your settings and mods stay as they are."
                                     : "Your game and mods stay as they are.",
                              {{again    ? "Reinstall"
                                : update ? "Update"
                                         : "Install",
                                Action::Install, found, found}});
    return below != Action::None ? below : action;
}

Action Page::draw(Kit& kit, State& state) {
    const auto& keys = kit.input().keys;
    if (state.screen != last_) {
        last_ = state.screen;
        walked_ = false;
    }
    walked_ |= keys[Input::Next] || keys[Input::Previous] || keys[Input::Up] || keys[Input::Down] ||
               keys[Input::Left] || keys[Input::Right];
    const bool update = !state.old_version.empty();
    switch (state.screen) {
    case Screen::Start:
        return choose(kit, state);
    case Screen::Work: {
        head(kit, update ? "Updating" : "Installing", "You can keep using your computer.",
             static_cast<float>(state.percent) / 100);
        kit.text({kLeft, kBody, kRight, kBody + 66}, std::to_string(state.percent) + "%",
                 {.size = 64, .face = Face::Title});
        kit.text({kLeft, kBody + 70, kRight, kBody + 98}, phase_text(state.phase),
                 {.size = 18, .color = color::kInk2});
        // An update replaces files that would be missing after half of it.
        return update ? Action::None
                      : foot(kit, "", {{"Cancel", Action::Cancel, false, state.phase != "cancel"}});
    }
    case Screen::Done:
        head(kit, "Ready to play", "OpenEmery is in your Start menu.", 1);
        body(kit, "To remove it later, open Apps in Windows Settings.");
        return state.with_editor ? foot(kit, "",
                                        {{"Close", Action::Close},
                                         {"Open editor", Action::Edit},
                                         {"Play", Action::Play, true}})
                                 : foot(kit, "", {{"Close", Action::Close}, {"Play", Action::Play, true}});
    case Screen::Running:
        head(kit, "Close OpenEmery first",
             state.removing ? "It can't be removed while it's running." : "Its files can't be replaced while it's running.",
             0);
        body(kit, "Save your work in the editor if you have it open, then close both programs.");
        return foot(kit, "",
                    {{"Cancel", Action::Close},
                     {"Try again", state.removing ? Action::Remove : Action::Install, true}});
    case Screen::Failed:
        head(kit, "That didn't work", update ? "OpenEmery wasn't updated." : "OpenEmery wasn't installed.", 0);
        body(kit, "Check that the disk has free space, then try again.");
        return foot(kit, "", {{"Close", Action::Close}, {"Try again", Action::Install, true}});
    case Screen::Remove:
        head(kit, "Remove OpenEmery?", state.with_editor ? "The editor is removed too." : "", 0);
        body(kit, "Your game, mods and settings stay on this computer.");
        return foot(kit, "", {{"Keep it", Action::Close}, {"Remove", Action::Remove, true}});
    case Screen::Gone:
        head(kit, "OpenEmery is removed", "Your game, mods and settings are still here.", 0);
        return foot(kit, "", {{"Close", Action::Close, true}});
    }
    return Action::None;
}

} // namespace oe::setup
