#include "sdl_gpu_renderer.hpp"

#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

namespace oe::drivers {
namespace {
// Indexed by Key.
constexpr SDL_Scancode kScancodes[] = {
    SDL_SCANCODE_W,      SDL_SCANCODE_A,        SDL_SCANCODE_S,      SDL_SCANCODE_D,
    SDL_SCANCODE_Q,      SDL_SCANCODE_E,        SDL_SCANCODE_R,      SDL_SCANCODE_F,
    SDL_SCANCODE_UP,     SDL_SCANCODE_DOWN,     SDL_SCANCODE_LEFT,   SDL_SCANCODE_RIGHT,
    SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_SPACE,  SDL_SCANCODE_LSHIFT,
    SDL_SCANCODE_ESCAPE, SDL_SCANCODE_N,        SDL_SCANCODE_P,      SDL_SCANCODE_I,
    SDL_SCANCODE_J,      SDL_SCANCODE_K,        SDL_SCANCODE_L,      SDL_SCANCODE_O,
    SDL_SCANCODE_T,      SDL_SCANCODE_V,        SDL_SCANCODE_G,      SDL_SCANCODE_B,
    SDL_SCANCODE_H,      SDL_SCANCODE_X,        SDL_SCANCODE_C,      SDL_SCANCODE_M,
    SDL_SCANCODE_U,      SDL_SCANCODE_LCTRL,    SDL_SCANCODE_0,      SDL_SCANCODE_1,
    SDL_SCANCODE_2,      SDL_SCANCODE_3,        SDL_SCANCODE_4,      SDL_SCANCODE_5,
    SDL_SCANCODE_6,      SDL_SCANCODE_7,        SDL_SCANCODE_8,      SDL_SCANCODE_9,
    SDL_SCANCODE_KP_0,   SDL_SCANCODE_KP_1,     SDL_SCANCODE_KP_2,   SDL_SCANCODE_KP_3,
    SDL_SCANCODE_F1,     SDL_SCANCODE_F2,       SDL_SCANCODE_F3,     SDL_SCANCODE_F4,
    SDL_SCANCODE_F10,    SDL_SCANCODE_F12,    SDL_SCANCODE_GRAVE,  SDL_SCANCODE_LSHIFT,
    SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LCTRL,  SDL_SCANCODE_RCTRL,  SDL_SCANCODE_TAB,
    SDL_SCANCODE_LGUI, SDL_SCANCODE_Y, SDL_SCANCODE_Z,
    SDL_SCANCODE_HOME, SDL_SCANCODE_END, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER,
    SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5,
    SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9,
    SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9,
    SDL_SCANCODE_F11, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_DELETE, SDL_SCANCODE_INSERT,
    SDL_SCANCODE_LALT, SDL_SCANCODE_RALT, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,
    SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH};
static_assert(std::size(kScancodes) == static_cast<std::size_t>(Key::Count));
} // namespace

std::string key_label(Key key) {
    // Digits stay digits where the layout has letters there (Czech, French).
    if (key >= Key::Num0 && key <= Key::Num9) {
        return std::string(1, static_cast<char>('0' + static_cast<int>(key) - static_cast<int>(Key::Num0)));
    }
    if (key >= Key::Count) {
        return {};
    }
    return SDL_GetKeyName(SDL_GetKeyFromScancode(kScancodes[static_cast<std::size_t>(key)], SDL_KMOD_NONE, false));
}

} // namespace oe::drivers

namespace oe::drivers::sdl_gpu {

std::string SdlGpuRenderer::clipboard() {
    char* text = SDL_GetClipboardText();
    std::string out = text ? text : "";
    SDL_free(text);
    return out;
}

void SdlGpuRenderer::set_clipboard(const std::string& text) {
    SDL_SetClipboardText(text.c_str());
}

std::uint32_t SdlGpuRenderer::create_cursor(model::Image image, int hot_x, int hot_y) {
    if (!window_ || !image.valid() || !image.width || !image.height ||
        image.width > 512 || image.height > 512) return 0;
    const int width = static_cast<int>(image.width);
    auto* surface = SDL_CreateSurfaceFrom(width, static_cast<int>(image.height), SDL_PIXELFORMAT_RGBA32,
                                          image.rgba.data(), width * 4);
    if (!surface) return 0;
    auto* cursor = SDL_CreateColorCursor(surface, hot_x, hot_y);
    SDL_DestroySurface(surface);
    if (!cursor) return 0;
    cursors_.push_back(cursor);
    return static_cast<std::uint32_t>(cursors_.size());
}

void SdlGpuRenderer::show_cursor(bool show, std::uint32_t id) {
    if (!window_) return;
    if (!show || id > cursors_.size()) id = 0;
    if (id != cursor_id_) {
        SDL_SetCursor(id ? cursors_[id - 1] : SDL_GetDefaultCursor());
        cursor_id_ = id;
    }
    if (show != cursor_shown_) {
        cursor_shown_ = show;
        show ? SDL_ShowCursor() : SDL_HideCursor();
    }
}

void SdlGpuRenderer::poll_input(InputFrame& input) {
    input = {};
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (debug_ui_enabled_ && debug_ui_visible_) {
            // Dear ImGui knows + and - by their place on a US keyboard; on others they lie elsewhere
            // (Czech, German), and then count as the numpad's.
            SDL_Event seen = e;
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) &&
                e.key.scancode != SDL_SCANCODE_EQUALS && e.key.scancode != SDL_SCANCODE_MINUS) {
                if (e.key.key == SDLK_PLUS) {
                    seen.key.key = SDLK_KP_PLUS, seen.key.scancode = SDL_SCANCODE_KP_PLUS;
                } else if (e.key.key == SDLK_MINUS) {
                    seen.key.key = SDLK_KP_MINUS, seen.key.scancode = SDL_SCANCODE_KP_MINUS;
                }
            }
            ImGui_ImplSDL3_ProcessEvent(&seen);
        }
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            input.quit = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            input.mouse_dx += e.motion.xrel;
            input.mouse_dy += e.motion.yrel;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (scroll_turn_.feed((SDL_GetModState() & SDL_KMOD_ALT) != 0, e.wheel.timestamp)) {
                const float way = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
                input.scroll_turn_x += e.wheel.x * way;
                input.scroll_turn_y += e.wheel.y * way;
            } else {
                input.wheel += e.wheel.y;
                input.wheel_x += e.wheel.x;
            }
            break;
#if SDL_VERSION_ATLEAST(3, 4, 0)
        case SDL_EVENT_PINCH_UPDATE:
            if (e.pinch.scale > 0) {
                input.pinch *= e.pinch.scale;
            }
            break;
#endif
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) {
                const int b = e.button.button == SDL_BUTTON_LEFT ? 0 : 1;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    press_[b] = {e.button.x, e.button.y, true};
                    const float density = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
                    const float scale = density > 0 ? density : 1.0f;
                    (b == 0 ? input.left_pressed : input.right_pressed) = true;
                    (b == 0 ? input.left_down_x : input.right_down_x) = e.button.x * scale;
                    (b == 0 ? input.left_down_y : input.right_down_y) = e.button.y * scale;
                } else if (press_[b].down) {
                    press_[b].down = false;
                    const float dx = e.button.x - press_[b].x, dy = e.button.y - press_[b].y;
                    if (dx * dx + dy * dy <= kClickSlop * kClickSlop) {
                        (b == 0 ? input.left_clicked : input.right_clicked) = true;
                        if (e.button.clicks >= 2) {
                            (b == 0 ? input.left_double_clicked : input.right_double_clicked) = true;
                        }
                    }
                }
            }
            break;
        case SDL_EVENT_DROP_FILE:
            if (e.drop.data) {
                input.dropped.emplace_back(e.drop.data);
            }
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (text_input_ && e.text.text) {
                input.typed.push_back({model::TextInputEvent::Kind::Text, e.text.text});
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (text_input_) {
                using Kind = model::TextInputEvent::Kind;
                std::optional<Kind> edit;
                switch (e.key.scancode) {
                case SDL_SCANCODE_BACKSPACE: edit = Kind::Backspace; break; // "delete" on a Mac
                case SDL_SCANCODE_DELETE: edit = Kind::Delete; break;
                case SDL_SCANCODE_LEFT: edit = Kind::Left; break;
                case SDL_SCANCODE_RIGHT: edit = Kind::Right; break;
                case SDL_SCANCODE_HOME: edit = Kind::Home; break;
                case SDL_SCANCODE_END: edit = Kind::End; break;
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER:
                    if (!e.key.repeat) edit = Kind::Commit;
                    break;
                case SDL_SCANCODE_ESCAPE:
                    if (!e.key.repeat) edit = Kind::Cancel;
                    break;
                default: break;
                }
                if (edit) {
                    input.typed.push_back({*edit});
                }
            }
            for (std::size_t k = 0; k < std::size(kScancodes); ++k) {
                if (e.key.scancode == kScancodes[k]) {
                    input.struck[k] = true;
                    input.pressed[k] = input.pressed[k] || !e.key.repeat;
                }
            }
            break;
        default:
            break;
        }
    }
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    for (std::size_t k = 0; k < std::size(kScancodes); ++k) {
        input.held[k] = kScancodes[k] < count && keys[kScancodes[k]];
    }
    input.held[static_cast<int>(Key::Shift)] = input.held[static_cast<int>(Key::Shift)] ||
                                               (SDL_SCANCODE_RSHIFT < count && keys[SDL_SCANCODE_RSHIFT]);
    input.held[static_cast<int>(Key::Ctrl)] =
        input.held[static_cast<int>(Key::Ctrl)] || (SDL_SCANCODE_RCTRL < count && keys[SDL_SCANCODE_RCTRL]);
    input.held[static_cast<int>(Key::Cmd)] =
        input.held[static_cast<int>(Key::Cmd)] || (SDL_SCANCODE_RGUI < count && keys[SDL_SCANCODE_RGUI]);
    float mx = 0, my = 0;
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    const float density = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
    input.mouse_x = mx * (density > 0 ? density : 1.0f);
    input.mouse_y = my * (density > 0 ? density : 1.0f);
    input.pointer_active = window_ && SDL_GetMouseFocus() == window_ && SDL_GetKeyboardFocus() == window_ &&
                           !SDL_GetWindowRelativeMouseMode(window_);
    input.click_slop = kClickSlop * (density > 0 ? density : 1.0f);
    input.left_button = (buttons & SDL_BUTTON_LMASK) != 0;
    input.right_button = (buttons & SDL_BUTTON_RMASK) != 0;
    input.middle_button = (buttons & SDL_BUTTON_MMASK) != 0;
    if (debug_ui_enabled_ && debug_ui_visible_ && debug_ui_drawn_) {
        const ImGuiIO& io = ImGui::GetIO();
        input.debug_ui_mouse = io.WantCaptureMouse;
        input.debug_ui_keyboard = io.WantCaptureKeyboard;
        if (input.debug_ui_mouse) {
            if (!(window_ && SDL_GetWindowRelativeMouseMode(window_))) {
                input.mouse_dx = 0;
                input.mouse_dy = 0;
            }
            input.wheel = input.wheel_x = input.scroll_turn_x = input.scroll_turn_y = 0;
            input.left_button = input.right_button = input.middle_button = false;
            input.left_clicked = input.right_clicked = input.left_double_clicked = input.right_double_clicked = false;
            input.left_pressed = input.right_pressed = false;
        }
        if (input.debug_ui_keyboard) {
            input.typed.clear();
            const auto f12 = static_cast<std::size_t>(Key::F12);
            const auto grave = static_cast<std::size_t>(Key::Grave);
            const bool f12_pressed = input.pressed[f12];
            const bool grave_pressed = input.pressed[grave];
            const bool f12_held = input.held[f12];
            const bool grave_held = input.held[grave];
            std::fill(std::begin(input.pressed), std::end(input.pressed), false);
            std::fill(std::begin(input.held), std::end(input.held), false);
            input.pressed[f12] = f12_pressed;
            input.pressed[grave] = grave_pressed;
            input.held[f12] = f12_held;
            input.held[grave] = grave_held;
        }
    }
}

void SdlGpuRenderer::set_debug_ui_visible(bool visible) {
    if (!debug_ui_enabled_ || debug_ui_visible_ == visible) {
        return;
    }
    debug_ui_visible_ = visible;
    debug_ui_drawn_ = false;
    if (!visible) {
        // The SDL backend tracks held buttons independently of ImGuiIO. Cancel a drag
        // here since the real release may happen during gameplay and never reach it.
        SDL_Event release{};
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        release.button.windowID = SDL_GetWindowID(window_);
        for (Uint8 button = SDL_BUTTON_LEFT; button <= SDL_BUTTON_X2; ++button) {
            release.button.button = button;
            ImGui_ImplSDL3_ProcessEvent(&release);
        }
        auto& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
        ImGui::SetWindowFocus(nullptr);
        SDL_CaptureMouse(false);
        SDL_StopTextInput(window_);
    }
}

void SdlGpuRenderer::debug_ui_begin() {
    if (!debug_ui_enabled_) {
        return;
    }
    if (debug_ui_frame_begun_) {
        ImGui::EndFrame(); // the previous frame was never drawn (draw failed or was skipped)
    }
    for (SDL_GPUTexture* t : dead_ui_images_) { // the frame that could show them is over
        SDL_ReleaseGPUTexture(device_, t);
    }
    dead_ui_images_.clear();
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    debug_ui_frame_begun_ = true;
}

void SdlGpuRenderer::drawable_size(std::uint32_t& width, std::uint32_t& height) const {
    int w = 0, h = 0;
    if (window_) {
        SDL_GetWindowSizeInPixels(window_, &w, &h);
    }
    width = static_cast<std::uint32_t>(std::max(w, 1));
    height = static_cast<std::uint32_t>(std::max(h, 1));
}

void SdlGpuRenderer::choose_folder(const std::string& start) {
    if (!window_) {
        return;
    }
    const auto answer = [](void* userdata, const char* const* list, int) {
        const std::unique_ptr<std::shared_ptr<FolderChoice>> choice(
            static_cast<std::shared_ptr<FolderChoice>*>(userdata));
        if (list && list[0]) {
            std::lock_guard lock((*choice)->mutex);
            (*choice)->path = list[0];
        }
    };
    SDL_ShowOpenFolderDialog(answer, new std::shared_ptr<FolderChoice>(folder_), window_,
                             start.empty() ? nullptr : start.c_str(), false);
}

void SdlGpuRenderer::choose_file(const std::string& start, const char* kind, const char* extension) {
    if (!window_) {
        return;
    }
    const auto answer = [](void* userdata, const char* const* list, int) {
        const std::unique_ptr<std::shared_ptr<FolderChoice>> choice(
            static_cast<std::shared_ptr<FolderChoice>*>(userdata));
        if (list && list[0]) {
            std::lock_guard lock((*choice)->mutex);
            (*choice)->path = list[0];
        }
    };
    // The dialog may read the filter after this returns.
    static std::string name, pattern;
    static SDL_DialogFileFilter filter;
    name = kind;
    pattern = extension;
    filter = {name.c_str(), pattern.c_str()};
    SDL_ShowOpenFileDialog(answer, new std::shared_ptr<FolderChoice>(folder_), window_, &filter, 1,
                           start.empty() ? nullptr : start.c_str(), false);
}

std::optional<std::string> SdlGpuRenderer::take_chosen_folder() {
    std::lock_guard lock(folder_->mutex);
    return std::exchange(folder_->path, std::nullopt);
}

} // namespace oe::drivers::sdl_gpu
