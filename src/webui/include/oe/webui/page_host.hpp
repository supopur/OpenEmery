#pragma once
// The HTML pages of mods on a client (`OEUI::Document`, docs/modding/html-ui.md): loads each page a
// player was given, runs its script, keeps its data up to date, and draws it over the HUD.
//
// A page can do nothing but show itself and ask: what it wants from the game comes out of update()
// as a PageAction, which the server checks and answers (sim/ui_documents.cpp).

#include "oe/model/script_ui.hpp"
#include "oe/model/text_input.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/ui.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace oe::webui {

// What a page may reach, given by whoever has the files and the GPU.
struct PageServices {
    // A file of the mounted game and mods, by path without "mod:".
    std::function<std::optional<std::string>(const std::string& path)> read;
    std::function<std::optional<model::Image>(const std::string& path)> picture;
    // A texture of straight-alpha RGBA rows, top first; 0 if it cannot be made.
    std::function<std::uint32_t(std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba)>
        create_texture;
    std::function<void(std::uint32_t texture)> destroy_texture;
    // Optional: plays the sound file at `path` under a number of the host's choice, until it ends or
    // stop() is called with that number. Both or neither.
    std::function<void(std::uint32_t sound, const std::string& path, float volume, bool loop)> play;
    std::function<void(std::uint32_t sound)> stop;
    std::function<void(const std::string& line)> log; // errors of pages and their console.log
};

struct PageFont {
    std::string family;
    bool bold = false;
    std::vector<std::uint8_t> data; // a TrueType or OpenType file
};

struct PageInput {
    float mouse_x = 0, mouse_y = 0; // pixels from the top left
    bool left_down = false, right_down = false;
    float wheel = 0;      // steps, positive away from the player
    bool enabled = true;  // false: something above the pages has the pointer and the keyboard
    bool shift = false, ctrl = false;
    std::vector<model::TextInputEvent> typed;
    std::vector<std::string> keys; // actions of OEInput whose key went down
};

struct PageAction {
    std::uint32_t document = 0;
    std::uint32_t request = 0;
    std::string name;
    std::vector<model::UiField> arguments;
};

struct PageStats {
    double script_ms = 0, layout_ms = 0; // of the last update()
};

class PageHost {
  public:
    // One at a time in a process (RmlUi keeps global state): ok() is false for a second one.
    PageHost(PageServices services, std::vector<PageFont> fonts);
    ~PageHost();
    PageHost(const PageHost&) = delete;
    PageHost& operator=(const PageHost&) = delete;
    bool ok() const;

    // A page of the program itself: shown under the mods' pages, with `rows` as its data. Its actions come out
    // of update() with the document number kOwnPage. Call it before update(); costs little when nothing changed.
    static constexpr std::uint32_t kOwnPage = 0xffffffffu;
    void set_own_page(const std::string& path, const std::vector<model::UiRow>& rows, bool visible);

    // `scale`: screen pixels per CSS pixel. `seconds` only ever grows. Appends what the pages ask
    // for to `out`.
    void update(const std::shared_ptr<const model::ScriptUiView>& view, const PageInput& input, float width,
                float height, float scale, double seconds, std::vector<PageAction>& out);
    void draw(render::UiDrawList& list);

    // The pointer is over something of a page, and no button is held that went down elsewhere.
    bool captures_mouse() const;
    bool text_focused() const;   // a field of a page has the keyboard
    std::size_t size() const;    // pages loaded
    const PageStats& stats() const;
    std::size_t script_bytes() const; // memory of all pages' scripts; walks them, not for every frame

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::webui
