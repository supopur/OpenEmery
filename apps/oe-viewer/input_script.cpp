#include "input_script.hpp"

#include <fstream>
#include <sstream>

namespace oe::viewer {
namespace {

// The key a letter or digit names, or Count.
drivers::Key key_named(const std::string& name) {
    using drivers::Key;
    if (name.size() == 2 && (name[0] | 0x20) == 'f' && name[1] >= '1' && name[1] <= '3') {
        return static_cast<Key>(static_cast<int>(Key::F1) + (name[1] - '1'));
    }
    if (name == "Tab" || name == "tab") {
        return Key::Tab;
    }
    if (name == "F10" || name == "f10") {
        return Key::F10;
    }
    if (name.size() != 1) {
        return Key::Count;
    }
    if (name[0] >= '0' && name[0] <= '9') { // the digit keys: unit groups
        return static_cast<Key>(static_cast<int>(Key::Num0) + (name[0] - '0'));
    }
    switch (name[0] | 0x20) { // lower case
    case 'w': return Key::W;
    case 'a': return Key::A;
    case 's': return Key::S;
    case 'd': return Key::D;
    case 'q': return Key::Q;
    case 'e': return Key::E;
    case 'r': return Key::R;
    case 'f': return Key::F;
    case 'n': return Key::N;
    case 'p': return Key::P;
    case 'i': return Key::I;
    case 'j': return Key::J;
    case 'k': return Key::K;
    case 'l': return Key::L;
    case 'o': return Key::O;
    case 't': return Key::T;
    case 'v': return Key::V;
    case 'g': return Key::G;
    case 'b': return Key::B;
    case 'h': return Key::H;
    case 'x': return Key::X;
    case 'c': return Key::C;
    case 'm': return Key::M;
    case 'u': return Key::U;
    default: break;
    }
    return Key::Count;
}

} // namespace

bool InputScript::load(const std::string& path, std::string& error) {
    std::ifstream file(path);
    if (!file) {
        error = "cannot read " + path;
        return false;
    }
    std::string line;
    int number = 0;
    while (std::getline(file, line)) {
        ++number;
        if (const auto hash = line.find('#'); hash != std::string::npos) {
            line.resize(hash);
        }
        std::istringstream in(line);
        Step s;
        if (!(in >> s.t)) {
            continue; // empty line
        }
        in >> s.verb;
        const bool point = s.verb == "down" || s.verb == "move" || s.verb == "left" ||
                           s.verb == "right" || s.verb == "double";
        if (point) {
            if (!(in >> s.x >> s.y)) {
                error = path + ":" + std::to_string(number) + ": " + s.verb + " wants x y";
                return false;
            }
            if ((s.verb == "left" || s.verb == "down") && (in >> s.arg) &&
                s.arg != "ctrl" && s.arg != "shift") {
                error = path + ":" + std::to_string(number) + ": expected ctrl or shift";
                return false;
            }
            if (s.verb == "right" && (in >> s.arg) && s.arg != "lctrl" && s.arg != "rctrl") {
                error = path + ":" + std::to_string(number) + ": expected lctrl or rctrl";
                return false;
            }
        } else if (s.verb == "look" || s.verb == "select" || s.verb == "shot" || s.verb == "command" ||
                   s.verb == "key" || s.verb == "callout") {
            std::getline(in >> std::ws, s.arg);
            if (s.arg.empty()) {
                error = path + ":" + std::to_string(number) + ": " + s.verb + " wants an argument";
                return false;
            }
        } else if (s.verb != "escape" && s.verb != "quit" && s.verb != "up") {
            error = path + ":" + std::to_string(number) + ": unknown step " + s.verb;
            return false;
        }
        if (!steps_.empty() && s.t < steps_.back().t) {
            error = path + ":" + std::to_string(number) + ": steps must be in time order";
            return false;
        }
        if (s.verb == "key" && key_named(s.arg) == drivers::Key::Count) {
            error = path + ":" + std::to_string(number) + ": key wants one letter or digit, or F1..F3";
            return false;
        }
        steps_.push_back(std::move(s));
    }
    return true;
}

std::vector<InputScript::Action> InputScript::apply(drivers::InputFrame& in, double t, float width,
                                                    float height) {
    std::vector<Action> out;
    if (x_ >= 0) {
        in.mouse_x = x_;
        in.mouse_y = y_;
    }
    const auto apply_modifier = [&] {
        if (click_modifier_ != drivers::Key::Count) {
            in.held[static_cast<int>(click_modifier_)] = true;
            const auto key = click_modifier_ == drivers::Key::LShift ? drivers::Key::Shift : drivers::Key::Ctrl;
            in.held[static_cast<int>(key)] = true;
        }
    };
    if (dragging_) {
        in.left_button = true;
        apply_modifier();
    }
    // A click presses in one frame and releases in the next.
    if (release_ != Release::None) {
        apply_modifier();
        click_modifier_ = drivers::Key::Count;
        if (release_ == Release::Right) {
            in.right_clicked = true;
        } else {
            in.left_clicked = true;
            in.left_double_clicked = release_ == Release::Double;
        }
        release_ = Release::None;
        return out;
    }
    while (next_ < steps_.size() && steps_[next_].t <= t) {
        const Step& s = steps_[next_++];
        if (s.verb == "up") {
            dragging_ = in.left_button = false;
            click_modifier_ = drivers::Key::Count;
            break;
        }
        if (s.verb == "down" || s.verb == "move" || s.verb == "left" || s.verb == "right" ||
            s.verb == "double") {
            in.mouse_dx = s.x * width - (x_ >= 0 ? x_ : s.x * width);
            in.mouse_dy = s.y * height - (y_ >= 0 ? y_ : s.y * height);
            x_ = in.mouse_x = s.x * width;
            y_ = in.mouse_y = s.y * height;
            if (s.verb == "right") {
                if (s.arg == "lctrl") click_modifier_ = drivers::Key::LCtrl;
                if (s.arg == "rctrl") click_modifier_ = drivers::Key::RCtrl;
                apply_modifier();
                in.right_pressed = in.right_button = true;
                in.right_down_x = x_;
                in.right_down_y = y_;
                release_ = Release::Right;
            } else if (s.verb != "move") {
                if (s.arg == "ctrl") click_modifier_ = drivers::Key::LCtrl;
                if (s.arg == "shift") click_modifier_ = drivers::Key::LShift;
                apply_modifier();
                in.left_pressed = in.left_button = true;
                in.left_down_x = x_;
                in.left_down_y = y_;
                if (s.verb == "down") {
                    dragging_ = true;
                    break;
                }
                release_ = s.verb == "double" ? Release::Double : Release::Left;
            }
            if (release_ != Release::None) {
                break; // the release comes first
            }
        } else if (s.verb == "escape") {
            in.pressed[static_cast<int>(drivers::Key::Escape)] = true;
        } else if (s.verb == "key") {
            in.pressed[static_cast<int>(key_named(s.arg))] = true;
        } else if (s.verb == "command") {
            out.push_back({Action::Kind::Command, s.arg});
        } else if (s.verb == "callout") {
            out.push_back({Action::Kind::Callout, s.arg});
        } else if (s.verb == "look") {
            out.push_back({Action::Kind::Look, s.arg});
        } else if (s.verb == "select") {
            out.push_back({Action::Kind::Select, s.arg});
        } else if (s.verb == "shot") {
            out.push_back({Action::Kind::Shot, s.arg});
            break; // the screenshot shows the state after the steps before it
        } else if (s.verb == "quit") {
            out.push_back({Action::Kind::Quit, {}});
        }
    }
    return out;
}

} // namespace oe::viewer
