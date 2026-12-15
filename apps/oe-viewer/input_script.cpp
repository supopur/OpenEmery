#include "input_script.hpp"

#include <fstream>
#include <sstream>

namespace oe::viewer {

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
        const bool point = s.verb == "move" || s.verb == "left" || s.verb == "right" || s.verb == "double";
        if (point) {
            if (!(in >> s.x >> s.y)) {
                error = path + ":" + std::to_string(number) + ": " + s.verb + " wants x y";
                return false;
            }
        } else if (s.verb == "look" || s.verb == "select" || s.verb == "shot") {
            std::getline(in >> std::ws, s.arg);
            if (s.arg.empty()) {
                error = path + ":" + std::to_string(number) + ": " + s.verb + " wants an argument";
                return false;
            }
        } else if (s.verb != "escape" && s.verb != "quit") {
            error = path + ":" + std::to_string(number) + ": unknown step " + s.verb;
            return false;
        }
        if (!steps_.empty() && s.t < steps_.back().t) {
            error = path + ":" + std::to_string(number) + ": steps must be in time order";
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
    // A click presses in one frame and releases in the next.
    if (release_ != Release::None) {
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
        if (s.verb == "move" || s.verb == "left" || s.verb == "right" || s.verb == "double") {
            in.mouse_dx = s.x * width - (x_ >= 0 ? x_ : s.x * width);
            in.mouse_dy = s.y * height - (y_ >= 0 ? y_ : s.y * height);
            x_ = in.mouse_x = s.x * width;
            y_ = in.mouse_y = s.y * height;
            if (s.verb == "right") {
                in.right_pressed = in.right_button = true;
                in.right_down_x = x_;
                in.right_down_y = y_;
                release_ = Release::Right;
            } else if (s.verb != "move") {
                in.left_pressed = in.left_button = true;
                in.left_down_x = x_;
                in.left_down_y = y_;
                release_ = s.verb == "double" ? Release::Double : Release::Left;
            }
            if (release_ != Release::None) {
                break; // the release comes first
            }
        } else if (s.verb == "escape") {
            in.pressed[static_cast<int>(drivers::Key::Escape)] = true;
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
