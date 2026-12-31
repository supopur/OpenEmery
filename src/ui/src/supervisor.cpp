// The supervisor window (oe/ui/supervisor.hpp).
#include "oe/ui/supervisor.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::ui {
namespace {

using render::UiRect;

bool same_id(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool ends_with_ci(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && same_id(s.substr(s.size() - suffix.size()), suffix);
}

constexpr std::string_view kVideoExtensions[] = {".mpg", ".mpeg"};
constexpr std::string_view kPictureExtensions[] = {".png", ".jpg", ".jpeg", ".dds", ".tga", ".bmp"};
// Tried in this order where a name has no extension.
constexpr std::string_view kTried[] = {".mpg", ".png", ".jpg", ".dds", ".tga"};

bool has_media_extension(std::string_view path) {
    for (std::string_view e : kVideoExtensions) {
        if (ends_with_ci(path, e)) {
            return true;
        }
    }
    return is_supervisor_picture(path);
}

} // namespace

bool is_supervisor_picture(std::string_view path) {
    for (std::string_view e : kPictureExtensions) {
        if (ends_with_ci(path, e)) {
            return true;
        }
    }
    return false;
}

std::string find_supervisor_file(std::string_view name, std::string_view language,
                                 const SupervisorFileExists& exists) {
    if (name.empty() || !exists) {
        return {};
    }
    std::string n(name);
    for (char& c : n) {
        if (c == '\\') {
            c = '/';
        }
    }
    const std::string lang = language.empty() ? std::string("us") : std::string(language);
    const std::size_t colon = n.find(':');
    const std::size_t slash = n.find('/');
    const bool has_device = colon != std::string::npos && (slash == std::string::npos || colon < slash);
    if (has_device || slash != std::string::npos) {
        std::string device = "mod", path = n;
        if (has_device) {
            device = n.substr(0, colon);
            for (char& c : device) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            path = n.substr(colon + 1);
        }
        while (!path.empty() && path.front() == '/') {
            path.erase(0, 1);
        }
        if (device == "lang") {
            path = "Lang/" + lang + "/" + path;
            device = "mod";
        }
        if (device != "mod" && device != "base") {
            return {};
        }
        const std::string full = device + ":" + path;
        if (has_media_extension(full)) {
            return exists(full) ? full : std::string();
        }
        for (std::string_view e : kTried) {
            std::string candidate = full + std::string(e);
            if (exists(candidate)) {
                return candidate;
            }
        }
        return {};
    }
    std::vector<std::string> folders = {"Lang/" + lang + "/Supervisor/", "Supervisor/"};
    for (const char* other : {"us", "de"}) {
        if (lang != other) {
            folders.push_back("Lang/" + std::string(other) + "/Supervisor/");
        }
    }
    std::vector<std::string> candidates;
    for (const std::string& folder : folders) {
        for (std::string_view e : kTried) {
            candidates.push_back(folder + n + std::string(e));
        }
    }
    // A mod's own file first (it is not in the base game), then any.
    for (const std::string& c : candidates) {
        if (exists("mod:" + c) && !exists("base:" + c)) {
            return "mod:" + c;
        }
    }
    for (const std::string& c : candidates) {
        if (exists("mod:" + c)) {
            return "mod:" + c;
        }
    }
    return {};
}

// ---- SupervisorQueue ----

void SupervisorQueue::push(SupervisorClip clip) {
    if (clip.name.empty()) {
        return;
    }
    if (!settings_.queue) {
        waiting_.clear();
        cut_ = current_.has_value();
    }
    waiting_.push_back(std::move(clip));
    while (waiting_.size() > std::max<std::size_t>(settings_.max_waiting, 1)) {
        waiting_.pop_front();
    }
}

std::optional<SupervisorClip> SupervisorQueue::next(bool current_done) {
    if (current_ && (current_done || cut_)) {
        current_.reset();
    }
    cut_ = false;
    if (current_ || waiting_.empty()) {
        return std::nullopt;
    }
    current_ = std::move(waiting_.front());
    waiting_.pop_front();
    if (current_->seconds < 0) {
        current_->seconds = settings_.picture_seconds;
    }
    return current_;
}

void SupervisorQueue::clear() {
    waiting_.clear();
    current_.reset();
    cut_ = false;
}

// ---- SupervisorWindow ----

SupervisorWindow::SupervisorWindow(model::UiDialog dialog, UiResources& resources, SupervisorSettings settings)
    : panel_(std::move(dialog), resources), queue_(settings) {
    // The dialog's own id is "supervisor" too: the picture is the first element below it.
    for (std::size_t i = 1; i < panel_.size(); ++i) {
        const auto& id = panel_.id(static_cast<int>(i));
        if (screen_ < 0 && same_id(id, "supervisor")) {
            screen_ = static_cast<int>(i);
        }
    }
    button_ = panel_.find("btnOpenClose");
    if (button_ < 0) {
        button_ = panel_.find("btnClose"); // mpalarm.xml's layout
    }
    const int background = panel_.find("background");
    // The background node can cover 1024 x 768 even in a 222 x 161 dialog. Anchor only
    // what draw() can show, including when opaque_rect falls back to the whole node.
    frame_ = panel_.rect(0);
    if (background >= 0) {
        // The original single-player dialog omits the extension, unlike mpalarm.xml.
        auto& node = panel_.node(background);
        const auto& path = node.element->look.image;
        if (path && same_id(*path, "base:UI/Game/Supervisor/background") && resources.image(*path + ".dds")) {
            node.image = *path + ".dds";
        }
        const UiRect visible = panel_.opaque_rect(background).intersect(frame_);
        if (!visible.empty()) {
            frame_ = visible;
        }
    }
    if (screen_ >= 0) {
        panel_.node(screen_).visible = false; // nothing plays yet
    }
}

std::optional<SupervisorClip> SupervisorWindow::next(bool current_done) {
    auto clip = queue_.next(current_done);
    if (clip && queue_.settings().open_on_clip) {
        collapsed_ = false;
    }
    return clip;
}

UiRect SupervisorWindow::to_screen(const UiRect& r) const {
    return {at_.sx(r.x0), at_.sy(r.y0), at_.sx(r.x1), at_.sy(r.y1)};
}

void SupervisorWindow::update(const HudInput& input, const Hud& hud) {
    update_at(input, hud.above_infobar(frame_));
}

void SupervisorWindow::update(const HudInput& input, float scale, float right, float bottom) {
    update_at(input, {right - frame_.x1 * scale, bottom - frame_.y1 * scale, scale});
}

void SupervisorWindow::update_at(const HudInput& input, UiPlacement open) {
    if (panel_.empty() || open.scale <= 0) {
        at_ = open; // no room this frame; the clip and its sound keep playing
        held_ = captures_ = false;
        return;
    }
    const auto place = [&] {
        at_ = open;
        // Collapsed, only the button stays at the right edge; the window slides out to the right
        // (**likely**: the collapsed window is not recorded).
        if (collapsed_) {
            const float tab_right = button_ >= 0 ? panel_.rect(button_).x1 : frame_.x0;
            at_.x += (frame_.x1 - tab_right) * at_.scale;
        }
    };
    place();

    Panel::Hit hit;
    if (to_screen(panel_.rect(0)).contains(input.mouse_x, input.mouse_y)) {
        hit = panel_.pick(input.mouse_x, input.mouse_y, at_);
    }
    const bool on_button = button_ >= 0 && hit.node == button_;
    if (input.left_pressed && on_button) {
        held_ = true;
    }
    if (held_ && input.left_released) {
        if (on_button) {
            collapsed_ = !collapsed_;
        }
        held_ = false;
    } else if (held_ && !input.left_down && !input.left_pressed) {
        held_ = false; // the release was missed (focus lost)
    }
    Panel::Hit held;
    if (held_) {
        held.node = button_;
    }
    panel_.set_hover(hit);
    panel_.set_held(held);
    // A drag that began in the world keeps going over the window.
    captures_ = held_ || (hit && !input.left_down && !input.right_down) ||
                (hit && (input.left_pressed || input.right_pressed));
    place(); // the button may have moved it
}

void SupervisorWindow::draw(render::UiDrawList& list, double time) const {
    if (panel_.empty() || at_.scale <= 0) {
        return;
    }
    // The background is 1024 x 768 in the dialog with a smaller picture: cut at the dialog's size, so
    // that the picture is not repeated.
    panel_.draw(list, at_, to_screen(panel_.rect(0)), time);
}

void SupervisorWindow::show_picture(const std::string& image, int width, int height) {
    if (screen_ < 0) {
        return;
    }
    Panel::Node& n = panel_.node(screen_);
    if (image.empty() || width <= 0 || height <= 0) {
        n.visible = false;
        picture_.clear();
        n.image.reset();
        n.image_width.reset();
        n.image_height.reset();
        return;
    }
    if (picture_ != image) {
        picture_ = image;
        n.image = image;
    }
    n.image_width = width;
    n.image_height = height;
    n.visible = true;
}

UiRect SupervisorWindow::frame_rect() const { return panel_.empty() ? UiRect{} : to_screen(frame_); }

UiRect SupervisorWindow::screen_rect() const {
    if (screen_ < 0 || !panel_.node(screen_).visible) {
        return {};
    }
    return to_screen(panel_.rect(screen_));
}

UiRect SupervisorWindow::button_rect() const { return button_ < 0 ? UiRect{} : to_screen(panel_.rect(button_)); }

} // namespace oe::ui
