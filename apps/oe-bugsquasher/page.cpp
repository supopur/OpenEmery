#include "page.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <random>
#include <string_view>

namespace oe::bugsquasher {
namespace {

using ui::modern::Face;
using ui::modern::HAlign;
using ui::modern::Kit;
using ui::modern::Look;
using ui::modern::Text;
using ui::modern::UiRect;
namespace color = ui::modern::color;

// Only in the window, never in the report.
constexpr std::string_view kLines[] = {
    "You had a fire so big that even the game burnt down.",
    "For best results, check that your computer is switched on.",
    "Why does this always happen after the best gameplay session?",
    "Look at you, thinking you could play OE without issues.",
    "OpenEmery, show me Code 4.",
    "Advanced diagnostics identified a skill issue.",
    "This is not meant to happen.",
};

constexpr float kLeft = 44, kRight = kWidth - 44, kTape = 20;

std::string_view fact(const crash::Report& report, std::string_view key) {
    for (const auto& [name, value] : report.facts) {
        if (name == key) {
            return value;
        }
    }
    return {};
}

} // namespace

Page::Page(crash::Report& report, Assets& assets)
    : report_(report), assets_(assets), line_(kLines[std::random_device{}() % std::size(kLines)]) {}

void begin(Kit& kit, Assets& assets, const ui::modern::Input& input, int width, int height, double time) {
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    // The kit lays out for 1600 x 900 units and more; this window is smaller.
    const float wanted = std::min(w / static_cast<float>(kWidth), h / static_cast<float>(kHeight));
    kit.begin(assets, input, w, h, time, wanted / std::min(w / 1600, h / 900));
}

// Warning tape, leaning like that of the installer and the disk image.
void Page::tape(Kit& kit, float y) {
    const UiRect r{0, y, kit.width(), y + kTape};
    const UiRect p = kit.pixels(r);
    const int w = static_cast<int>(p.width()), h = static_cast<int>(p.height());
    if (w <= 0 || h <= 0) {
        return;
    }
    if (tape_ == 0 || tape_width_ != w) {
        model::Image image{static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), {}};
        image.rgba.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        const float period = 26 * kit.scale();
        const auto mix = [](std::uint32_t c, int shift) { return static_cast<float>((c >> shift) & 255u); };
        for (int py = 0; py < h; ++py) {
            for (int px = 0; px < w; ++px) {
                const float along = (static_cast<float>(px) + 0.5f) * 0.891f + (static_cast<float>(py) + 0.5f) * 0.454f;
                const float at = std::fmod(along, period);
                // Distance to the nearest edge, positive inside a yellow stripe.
                const float inside = at < period / 2 ? std::min(at, period / 2 - at)
                                                     : -std::min(at - period / 2, period - at);
                const float yellow = std::clamp(inside + 0.5f, 0.0f, 1.0f);
                for (const int shift : {0, 8, 16}) {
                    image.rgba.push_back(static_cast<std::uint8_t>(std::lround(
                        mix(color::kFront, shift) + (mix(color::kSignal, shift) - mix(color::kFront, shift)) * yellow)));
                }
                image.rgba.push_back(255);
            }
        }
        tape_ = assets_.add(std::move(image));
        tape_width_ = w;
    }
    kit.texture(r, tape_);
}

void Page::show_report(bool on) {
    details_ = on;
    lines_.clear();
    if (on) {
        const std::string text = crash::to_text(report_);
        for (std::size_t at = 0; at < text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            lines_.push_back(text.substr(at, end - at));
            at = end + 1;
        }
    }
}

void Page::answered(crash::Answer answer) {
    sending_ = false;
    sent_ = answer == crash::Answer::Taken;
    message_ = sent_ ? "" : crash::explain(answer);
}

Action Page::draw(Kit& kit) {
    kit.fill(kit.screen(), color::kPanel, 0);
    return details_ ? details(kit) : summary(kit);
}

Action Page::summary(Kit& kit) {
    Action action = Action::None;
    kit.fill({0, 0, kit.width(), 160}, color::kFront, 0);
    const std::string title = report_.name + " crashed";
    Text big{.size = 92, .face = Face::Title};
    while (big.size > 48 && kit.text_width(title, big) > kRight - kLeft) {
        big.size -= 4;
    }
    kit.text({kLeft, 18, kRight, 112}, title, big);
    const auto mod = fact(report_, "Mod"), map = fact(report_, "Map");
    std::string about(mod);
    for (const std::string_view more : {map, std::string_view(report_.detail)}) {
        about += about.empty() || more.empty() ? "" : ", ";
        about += more;
    }
    kit.text({kLeft, 114, kRight, 142}, line_, {.size = 19, .color = color::kInk2});
    tape(kit, 160);

    const UiRect box{kLeft, 208, kRight, 284};
    kit.fill(box, color::kWell);
    kit.text({box.x0 + 20, 216, box.x1 - 180, 246}, report_.reason, {.size = 20, .face = Face::Strong});
    kit.text({box.x0 + 20, 246, box.x1 - 180, 274}, about, {.size = 16, .color = color::kInk2});
    if (kit.button("Show report", {box.x1 - 164, 222, box.x1 - 14, 270})) {
        show_report(true);
    }

    kit.text({kLeft, 304, kRight, 330}, "What were you doing?", {.size = 18, .face = Face::Strong});
    kit.field("player", {kLeft, 336, kRight, 384}, report_.player, "For example: I sent a fire engine to a burning house",
              1000);

    const std::string_view state = sending_ ? "Sending the report."
                                   : sent_  ? "Sent. Thank you!"
                                            : "Nothing is sent until you press Send.";
    kit.text({kLeft, 418, kRight - 430, 470}, message_.empty() ? state : std::string_view(message_),
             {.size = 16, .color = message_.empty() ? color::kInk2 : color::kBad, .wrap = true});
    if (kit.button("Close", {kRight - 414, 420, kRight - 292, 468})) {
        action = Action::Close;
    }
    if (kit.button("Restart", {kRight - 280, 420, kRight - 142, 468}, sent_ ? Look::Main : Look::Plain,
                   !report_.restart.empty())) {
        action = Action::Restart;
    }
    if (kit.button(sent_ ? "Sent" : "Send", {kRight - 130, 420, kRight, 468}, sent_ ? Look::Plain : Look::Main,
                   !sending_ && !sent_)) {
        action = Action::Send;
    }
    if (kit.escape()) {
        action = Action::Close;
    }
    return action;
}

Action Page::details(Kit& kit) {
    Action action = Action::None;
    kit.fill({0, 0, kit.width(), 84}, color::kFront, 0);
    const bool back = kit.icon_button("Back", {kLeft, 20, kLeft + 44, 64}, ui::modern::Icon::Back);
    kit.text({kLeft + 64, 14, kRight, 70}, "Crash report", {.size = 54, .face = Face::Title});
    tape(kit, 84);

    const UiRect well{kLeft, 124, kRight, 400};
    kit.fill(well, color::kWell);
    const UiRect view{well.x0, well.y0 + 4, well.x1, well.y1 - 4};
    const float shift = kit.begin_scroll("report", view);
    const float right = well.x1 - 34;
    float y = view.y0 + 10;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        const Text style{.size = 16,
                         .color = i == 0 ? color::kInk : color::kInk2,
                         .face = i == 0 ? Face::Strong : Face::Text,
                         .v = ui::modern::VAlign::Top,
                         .wrap = true};
        const float height = lines_[i].empty() ? 12 : kit.text_height(lines_[i], right - well.x0 - 20, style);
        if (y + shift < view.y1 && y + shift + height > view.y0) {
            kit.text({well.x0 + 20, y + shift, right, y + shift + height}, lines_[i], style);
        }
        y += height + 2;
    }
    kit.end_scroll(y + 8);

    if (!message_.empty()) {
        kit.text({kLeft, 420, 480, 468}, message_, {.size = 16, .color = color::kBad});
    }
    if (kit.button("Open folder", {kRight - 292, 420, kRight - 142, 468})) {
        action = Action::Folder;
    }
    if (kit.button(kit.time() < copied_until_ ? "Copied" : "Copy", {kRight - 130, 420, kRight, 468})) {
        action = Action::Copy;
    }
    if (back || kit.escape()) {
        show_report(false);
    }
    return action;
}

} // namespace oe::bugsquasher
