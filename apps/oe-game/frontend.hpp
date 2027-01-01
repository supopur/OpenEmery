#pragma once
// The modern menus' ground (D-186): a renderer, the kit's fonts and pictures, and what every page shares.

#include "bug_page.hpp"
#include "game.hpp"
#include "game_menu.hpp"
#include "loading_host.hpp"
#include "loading_view.hpp"
#include "oe/crash/script_errors.hpp"
#include "oe/drivers/background_process.hpp"
#include "oe/model/key_settings.hpp"
#include "oe/model/map_picture.hpp"
#include "oe/ui/modern/kit.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace oe::game {
namespace ui = oe::ui::modern;

// Fonts of the engine's data folder and pictures of the mounted game. Paths of pictures: a file of the
// game ("mod:...", "base:..."), "icon#<n>" for a mod's icon, "file:<path>" for one outside the game.
class FrontendAssets final : public ui::Assets {
  public:
    explicit FrontendAssets(Game& game) : game_(game) {}
    void bind(drivers::Renderer& renderer); // what an older renderer held is forgotten
    void release();                         // gives everything back to the renderer
    drivers::Renderer& gpu() const { return *gpu_; }
    void forget_pictures();                 // after another game was mounted
    void forget_picture(const std::string& path);
    // A picture of our own under a name, "@...", until release().
    bool holds(const std::string& name) const { return pictures_.contains(name); }
    void put_picture(const std::string& name, const model::Image& pixels);
    const render::UiFont* font(ui::Face face, int pixels) override;
    std::uint32_t icons() override;
    const oe::ui::UiImage* image(const std::string& path) override;

  private:
    struct Font {
        std::unique_ptr<render::UiFont> font;
        std::uint32_t texture = 0;
    };
    Game& game_;
    drivers::Renderer* gpu_ = nullptr;
    std::array<Bytes, static_cast<std::size_t>(ui::Face::Count)> faces_;
    std::map<std::pair<ui::Face, int>, Font> fonts_;
    std::map<std::string, std::unique_ptr<oe::ui::UiImage>> pictures_;
    Bytes icon_file_; // kept like the fonts: the folder may change while the game runs
    std::uint32_t icons_ = 0;
};

class Frontend {
  public:
    explicit Frontend(Game& of) : game(of), assets(of) {}
    Game& game;
    ui::Kit kit;
    FrontendAssets assets;
    // While a page waits for a key to bind, the kit gets none and this is what was pressed.
    bool wait_for_key = false;
    model::InputKey key_pressed = model::kNoKey;
    BugPage bug; // here, so that a text begun outlives the menu it was begun in

    void bind(drivers::Renderer& renderer);
    void release();
    drivers::Renderer& gpu() const { return *gpu_; }
    // A new frame; false: the window was closed (game.quit is set).
    bool begin();
    // A new frame of a page the viewer draws (PauseMenu): it has read the input and shows the list.
    void begin(const drivers::InputFrame& in, std::uint32_t width, std::uint32_t height);
    // Shows it, over `scene` if there is one.
    void end(const render::FrameParams& scene = {}, const render::DrawList& list = {},
             const render::ShadowFrame* shadows = nullptr);
    Result<model::Image>
    capture(const render::FrameParams& scene = {}, const render::DrawList& list = {},
            const render::ShadowFrame* shadows = nullptr); // the frame begun, as a picture
    double now() const;                                    // seconds since the program started
    std::uint32_t pixel_width() const { return width_; }
    std::uint32_t pixel_height() const { return height_; }
    Result<void> save(const model::Image& picture) const; // to game.screenshot

    // What pages share. Units of the kit's 1600 x 900.
    float left() const;
    float right() const;
    float bottom() const { return kit.height() - 112; }
    bool header(std::string_view title); // true: back
    ui::UiRect footer_button(float& x, float width) const;
    // The i-th of n equal buttons that together fill a row, as in a popup.
    static ui::UiRect row_button(const ui::UiRect& row, int i, int n);
    // A line of a menu in the title's type, yellow under the pointer. True when it was chosen.
    bool menu_line(const char* name, float x, float y);
    // game.message, over the footer.
    void message();
    // A question over the page: 1 yes, 0 no, -1 not yet.
    int question(std::string_view title, std::string_view text, const char* yes, const char* no);
    void loading_page(const viewer::SetupProgress& progress);

  private:
    void read(const drivers::InputFrame& in); // into input_
    drivers::Renderer* gpu_ = nullptr;
    ui::Input input_;
    bool left_was_ = false, right_was_ = false;
    std::uint32_t width_ = 1, height_ = 1;
    float shown_ = 0; // the loading bar only grows
    friend class ModernLoading;
};

// Pictures of the installed game's own maps for the menus: those a baked mod ships, the others rendered
// once by a hidden run of this program and kept in the user's folder.
class Backdrops {
  public:
    using View = model::MapView;
    explicit Backdrops(Game& game) : game_(game) {}
    // The picture's path for Kit::picture; empty while it is being made.
    std::string get(const std::string& map, View view);
    void update(double now);
    bool busy() const { return helper_ != nullptr; }

  private:
    struct Want {
        model::MapPicture picture;
        std::string file;
        double since = -1;
    };
    Game& game_;
    std::map<std::string, std::string> files_; // map + view + mod -> file, "" if it cannot be made
    std::optional<Want> wanted_, running_;
    std::unique_ptr<drivers::BackgroundProcess> helper_;
};

// The loading screen: a vehicle of the game turning in the dark, its blue lights on when it is ready.
class ModernLoading final : public viewer::LoadingHost {
  public:
    explicit ModernLoading(Frontend& frontend) : ui_(frontend) {}
    void open(drivers::Renderer& renderer, viewer::AssetLoader& loader, viewer::GpuAssets& gpu) override;
    void draw(const viewer::SetupProgress& progress) override;
    void close() override;
    bool quit() const override { return ui_.game.quit; }
    // The screen as a picture, `seconds` into its turn.
    Result<model::Image> capture(const viewer::SetupProgress& progress, double seconds);
    // For the waits of multiplayer: false if the player gave up or closed the window.
    bool wait(const std::function<bool(viewer::SetupProgress&)>& poll);

  private:
    void show(const viewer::SetupProgress& progress, bool may_cancel);
    void ground(); // behind the page without a vehicle
    Frontend& ui_;
    std::unique_ptr<viewer::LoadingView> view_;
    std::string image_; // the mod's own picture, in place of the vehicle
    double start_ = 0, last_ = 0;
    bool cancelled_ = false;
};

// The Esc menu over the game.
class PauseMenu final : public viewer::GameMenu {
  public:
    explicit PauseMenu(Frontend& frontend) : ui_(frontend) {}
    void open(drivers::Renderer& renderer, bool network) override;
    Choice frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height) override;
    const render::UiDrawList& list() const override { return ui_.kit.list(); }
    void close() override;
    bool typing() const override { return page_ != Page::Menu && ui_.kit.typing(); }
    bool in_page() const override { return page_ != Page::Menu; }
    bool wants_picture() const override { return picture_wanted_; }
    void take_picture(model::Image picture) override;
    void script_errors(); // that page, inside a frame of the frontend
    void take_script_errors(); // those of now

  private:
    Frontend& ui_;
    enum class Page : std::uint8_t { Menu, Errors, Bug };
    Page page_ = Page::Menu;
    bool open_ = false, network_ = false, picture_wanted_ = false;
    // The scripts' errors, as they were when their page was opened.
    crash::ScriptErrors errors_;
    std::size_t error_ = 0; // the one shown
    double copied_until_ = 0;
};

void modern_menu(Frontend& frontend);
bool modern_lobby(Frontend& frontend, net::Lobby& client, net::Lan& lan);
bool modern_confirm(Frontend& frontend, const std::string& reason);

} // namespace oe::game
