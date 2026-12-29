#pragma once
// A small window drawn by the processor, for oe-bugsquasher. A library of its own (oe::soft_window):
// it needs nothing of the renderer.

#include "oe/core/result.hpp"
#include "oe/model/image.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace oe::drivers {

enum class SoftKey : std::uint8_t {
    Tab,
    BackTab,
    Up,
    Down,
    Left,
    Right,
    Enter,
    Space,
    Escape,
    Backspace,
    Delete,
    Home,
    End,
    SelectAll,
    Copy,
    Cut,
    Paste
};

struct SoftInput {
    bool quit = false;
    float mouse_x = -1, mouse_y = -1; // pixels
    bool down = false, pressed = false, released = false;
    float wheel = 0;
    std::vector<SoftKey> keys; // went down, repeats included
    std::string text;
};

class SoftWindow {
  public:
    // A fixed size, in units the system scales to its display.
    static Result<std::unique_ptr<SoftWindow>> create(const std::string& title, int width, int height);
    ~SoftWindow();
    SoftWindow(const SoftWindow&) = delete;
    SoftWindow& operator=(const SoftWindow&) = delete;

    // Waits for input, but no longer than `milliseconds`.
    SoftInput wait(int milliseconds);
    void pixels(int& width, int& height) const;
    void show(const model::Image& picture);
    void set_text_input(bool on);

  private:
    SoftWindow() = default;
    SDL_Window* window_ = nullptr;
    bool down_ = false, typing_ = false;
    float mouse_x_ = -1, mouse_y_ = -1;
};

std::string clipboard_text();
void set_clipboard_text(const std::string& text);
bool open_folder(const std::string& path);
// Starts a program that outlives this one.
bool start_program(const std::vector<std::string>& arguments);

} // namespace oe::drivers
