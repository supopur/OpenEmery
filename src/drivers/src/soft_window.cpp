#include "oe/drivers/soft_window.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dwmapi.h>
#endif

namespace oe::drivers {
namespace {

// A dark title bar on Windows, in the colour the pages begin with where the system can (Windows 11).
void colour_title_bar([[maybe_unused]] SDL_Window* window) {
#ifdef _WIN32
    const auto handle = static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    constexpr DWORD kDarkMode = 20, kCaptionColour = 35; // DWMWA_, missing in older SDKs
    const BOOL dark = TRUE;
    const COLORREF front = RGB(0x1d, 0x23, 0x26);
    DwmSetWindowAttribute(handle, kDarkMode, &dark, sizeof(dark));
    DwmSetWindowAttribute(handle, kCaptionColour, &front, sizeof(front));
#endif
}

} // namespace

Result<std::unique_ptr<SoftWindow>> SoftWindow::create(const std::string& title, int width, int height) {
    // Without the graphics driver where the system can (Windows, X11): it may be what crashed. macOS and
    // Wayland cannot. SDL reads the hint once per start, so every try starts it anew.
#ifdef __APPLE__
    constexpr const char* kTries[] = {"1"};
#else
    constexpr const char* kTries[] = {"0", "1"};
#endif
    std::string problem;
    for (const char* accelerated : kTries) {
        SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, accelerated);
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            return make_error(std::string("SDL_Init: ") + SDL_GetError());
        }
        // Where window sizes are pixels, a large display needs a larger window.
        float scale = 1;
#ifndef __APPLE__
        scale = std::clamp(SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()), 1.0f, 4.0f);
#endif
        std::unique_ptr<SoftWindow> window(new SoftWindow); // its end also ends SDL
        window->window_ =
            SDL_CreateWindow(title.c_str(), static_cast<int>(std::lround(static_cast<float>(width) * scale)),
                             static_cast<int>(std::lround(static_cast<float>(height) * scale)),
                             SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_ALWAYS_ON_TOP);
        if (!window->window_ || !SDL_GetWindowSurface(window->window_)) {
            problem = SDL_GetError();
            continue;
        }
        colour_title_bar(window->window_);
        // The system may not let a program that just appeared take the keyboard, and reports the focus all
        // the same (macOS). So it stays on top until it is first used.
        SDL_RaiseWindow(window->window_);
        SDL_FlashWindow(window->window_, SDL_FLASH_UNTIL_FOCUSED);
        return window;
    }
    return make_error("cannot open a window: " + problem);
}

SoftWindow::~SoftWindow() {
    if (window_) {
        SDL_DestroyWindow(window_);
    }
    SDL_Quit();
}

SoftInput SoftWindow::wait(int milliseconds) {
    SoftInput in;
    const float density = SDL_GetWindowPixelDensity(window_);
    SDL_Event e;
    for (bool more = SDL_WaitEventTimeout(&e, milliseconds); more; more = SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_KEY_DOWN) {
            SDL_SetWindowAlwaysOnTop(window_, false);
        }
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            in.quit = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            mouse_x_ = e.motion.x * density;
            mouse_y_ = e.motion.y * density;
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            if (!down_) {
                mouse_x_ = mouse_y_ = -1;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT) {
                mouse_x_ = e.button.x * density;
                mouse_y_ = e.button.y * density;
                down_ = e.button.down;
                (down_ ? in.pressed : in.released) = true;
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            in.wheel += e.wheel.y;
            break;
        case SDL_EVENT_TEXT_INPUT:
            in.text += e.text.text;
            break;
        case SDL_EVENT_KEY_DOWN: {
            const bool command = (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
            const auto add = [&](SoftKey key) { in.keys.push_back(key); };
            switch (e.key.key) {
            case SDLK_TAB:
                add((e.key.mod & SDL_KMOD_SHIFT) != 0 ? SoftKey::BackTab : SoftKey::Tab);
                break;
            case SDLK_UP:
                add(SoftKey::Up);
                break;
            case SDLK_DOWN:
                add(SoftKey::Down);
                break;
            case SDLK_LEFT:
                add(SoftKey::Left);
                break;
            case SDLK_RIGHT:
                add(SoftKey::Right);
                break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
                add(SoftKey::Enter);
                break;
            case SDLK_SPACE:
                add(SoftKey::Space);
                break;
            case SDLK_ESCAPE:
                add(SoftKey::Escape);
                break;
            case SDLK_BACKSPACE:
                add(SoftKey::Backspace);
                break;
            case SDLK_DELETE:
                add(SoftKey::Delete);
                break;
            case SDLK_HOME:
                add(SoftKey::Home);
                break;
            case SDLK_END:
                add(SoftKey::End);
                break;
            case SDLK_A:
                if (command) add(SoftKey::SelectAll);
                break;
            case SDLK_C:
                if (command) add(SoftKey::Copy);
                break;
            case SDLK_X:
                if (command) add(SoftKey::Cut);
                break;
            case SDLK_V:
                if (command) add(SoftKey::Paste);
                break;
            default:
                break;
            }
            break;
        }
        default:
            break;
        }
    }
    {
        const std::lock_guard lock(answer_->mutex);
        in.folder = std::exchange(answer_->folder, std::nullopt);
    }
    in.mouse_x = mouse_x_;
    in.mouse_y = mouse_y_;
    in.down = down_;
    return in;
}

void SoftWindow::pixels(int& width, int& height) const {
    SDL_GetWindowSizeInPixels(window_, &width, &height);
}

void SoftWindow::show(const model::Image& picture) {
    SDL_Surface* screen = SDL_GetWindowSurface(window_);
    const int w = static_cast<int>(picture.width), h = static_cast<int>(picture.height);
    SDL_Surface* mine = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32,
                                              const_cast<std::uint8_t*>(picture.rgba.data()), w * 4);
    if (screen && mine) {
        SDL_SetSurfaceBlendMode(mine, SDL_BLENDMODE_NONE);
        SDL_BlitSurface(mine, nullptr, screen, nullptr);
        SDL_UpdateWindowSurface(window_);
    }
    SDL_DestroySurface(mine);
}

void SoftWindow::ask_folder(const std::string& start) {
    SDL_SetWindowAlwaysOnTop(window_, false); // or the dialog may open behind it
    // SDL may answer from another thread.
    const auto answered = [](void* user, const char* const* files, int) {
        const std::unique_ptr<std::shared_ptr<Answer>> answer(static_cast<std::shared_ptr<Answer>*>(user));
        if (files && *files) {
            const std::lock_guard lock((*answer)->mutex);
            (*answer)->folder = *files;
        }
    };
    SDL_ShowOpenFolderDialog(answered, new std::shared_ptr<Answer>(answer_), window_,
                             start.empty() ? nullptr : start.c_str(), false);
}

void SoftWindow::set_text_input(bool on) {
    if (on != typing_) {
        typing_ = on;
        if (on) {
            SDL_StartTextInput(window_);
        } else {
            SDL_StopTextInput(window_);
        }
    }
}

std::string clipboard_text() {
    char* text = SDL_GetClipboardText();
    std::string out = text ? text : "";
    SDL_free(text);
    return out;
}

void set_clipboard_text(const std::string& text) {
    SDL_SetClipboardText(text.c_str());
}

bool open_folder(const std::string& path) {
    std::string url = "file://";
#ifdef _WIN32
    url += '/';
#endif
    for (const char c : path) {
        const auto b = static_cast<unsigned char>(c);
        if (SDL_isalnum(b) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':') {
            url += c;
        } else if (c == '\\') {
            url += '/';
        } else {
            constexpr char kHex[] = "0123456789ABCDEF";
            url += '%';
            url += kHex[b >> 4];
            url += kHex[b & 15];
        }
    }
    return SDL_OpenURL(url.c_str());
}

bool start_program(const std::vector<std::string>& arguments) {
    std::vector<const char*> args;
    for (const auto& a : arguments) {
        args.push_back(a.c_str());
    }
    args.push_back(nullptr);
    SDL_Process* process = SDL_CreateProcess(args.data(), false);
    const bool started = process != nullptr;
    SDL_DestroyProcess(process); // forgets it, does not end it
    return started;
}

} // namespace oe::drivers
