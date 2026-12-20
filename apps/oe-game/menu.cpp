#include "game.hpp"
#include "oe/codec/audio/sound.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/video/mpeg_player.hpp"
#include "oe/drivers/audio_device.hpp"
#include "oe/vfs/path.hpp"
#include "system_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oe::game {
namespace {
constexpr auto kBlue = IM_COL32(178, 235, 255, 255);
constexpr auto kGold = IM_COL32(255, 230, 124, 255);
constexpr auto kWindow = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;

// The movie fills the window, the separate logo overlay and PDA stay in layout coordinates.
class Background {
    Screen& screen_;
    std::unique_ptr<codec::video::MpegPlayer> video_;
    double start_ = 0;
    std::uint64_t frame_ = 0;
    std::uint32_t texture_ = 0;
    std::unique_ptr<audio::Engine> engine_;
    std::unique_ptr<drivers::AudioDevice> device_;

  public:
    explicit Background(Screen& screen) : screen_(screen) {}
    void stop_video() { video_.reset(); }
    ~Background() {
        if (texture_)
            screen_.gpu.destroy_texture(texture_);
    }
    void update() {
        auto& game = screen_.game;
        if (game.page == Page::Setup)
            return;
        using Player = codec::video::MpegPlayer;
        auto& gpu = screen_.gpu;
        if (!video_) {
            video_ = std::make_unique<Player>(
                [&game] { return game.files.read("base:Video/video_background.mpg"); }, false);
            start_ = ImGui::GetTime();
            frame_ = 0;
        }
        if (video_->state() == Player::State::Ready) {
            double elapsed = ImGui::GetTime() - start_;
            auto picture = video_->picture(elapsed);
            if (picture.rgba && frame_ != picture.number + 1) {
                if (!texture_) {
                    if (auto t = gpu.create_stream_texture(video_->width(), video_->height()))
                        texture_ = *t;
                }
                if (texture_)
                    gpu.update_stream_texture(
                        texture_, {picture.rgba, std::size_t{video_->width()} * video_->height() * 4});
                frame_ = picture.number + 1;
            }
            if (video_->finished(elapsed))
                video_.reset();
        }
        if (texture_)
            ImGui::GetBackgroundDrawList()->AddImage(gpu.stream_ui_image(texture_), {},
                                                     ImGui::GetIO().DisplaySize);
        const auto& prefs = game.prefs;
        if (!engine_ && prefs.audio) {
            engine_ = std::make_unique<audio::Engine>();
            if (auto data = game.files.read("base:Audio/Soundtracks/01_maintheme.ogg")) {
                if (auto stream =
                        codec::audio::open_sound_stream(std::make_shared<Bytes>(std::move(*data)))) {
                    audio::VoiceParams params;
                    params.loop = true;
                    params.bus = audio::Bus::Music;
                    engine_->play_stream(std::move(*stream), params);
                    auto device = drivers::AudioDevice::open(
                        {}, [this](float* out, std::size_t n) { engine_->render(out, n); });
                    if (device)
                        device_ = std::move(*device);
                }
            }
        }
        if (device_) {
            engine_->set_master_volume(
                prefs.audio ? prefs.master * prefs.volume[static_cast<std::size_t>(audio::Bus::Music)] : 0);
            engine_->update();
        }
    }
};
} // namespace

void style() {
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto& s = ImGui::GetStyle();
    s.FrameRounding = 3;
    s.GrabRounding = 3;
    s.WindowRounding = 5;
    s.Colors[ImGuiCol_FrameBg] = {0.08f, 0.28f, 0.45f, 0.94f};
    s.Colors[ImGuiCol_Button] = {0.04f, 0.33f, 0.54f, 1};
    s.Colors[ImGuiCol_CheckMark] = {0.53f, 0.93f, 1, 1};
    s.Colors[ImGuiCol_SliderGrab] = {0.4f, 0.84f, 1, 1};
    s.Colors[ImGuiCol_Header] = {0.04f, 0.46f, 0.73f, 0.94f};
    s.Colors[ImGuiCol_TextDisabled] = {0.60f, 0.76f, 0.87f, 1};
}

bool input(const char* label, std::string& text, const char* hint, std::size_t max) {
    std::array<char, 1025> buf{};
    max = std::min(max, buf.size() - 1);
    text.copy(buf.data(), max);
    if (!ImGui::InputTextWithHint(label, hint, buf.data(), max + 1))
        return false;
    text = buf.data();
    return true;
}

Screen::~Screen() {
    for (auto& [_, picture] : images_)
        if (picture.id)
            gpu.destroy_ui_image(picture.id);
}

void Screen::begin() {
    if (!font) {
        auto* atlas = ImGui::GetIO().Fonts;
        if (const auto* bytes = viewer::menu_font()) {
            // ImGui owns this copy for the lifetime of the renderer.
            void* data = ImGui::MemAlloc(bytes->size());
            std::memcpy(data, bytes->data(), bytes->size());
            font = atlas->AddFontFromMemoryTTF(data, static_cast<int>(bytes->size()), 16);
        }
        if (!font)
            font = atlas->Fonts.front();
    }
    gpu.debug_ui_begin();
    const auto size = ImGui::GetIO().DisplaySize;
    scale = std::max(0.1f, std::min(size.x / 920, size.y / 690));
    origin = {(size.x - 1024 * scale) * 0.5f, (size.y - 679 * scale) * 0.5f};
    ImGui::SetNextWindowPos({});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::Begin("##menu", nullptr, kWindow);
    ImGui::PopStyleVar();
    ImGui::PushFont(font, std::max(12.f, 17 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {5 * scale, 3 * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {6 * scale, 3 * scale});
    ImGui::GetBackgroundDrawList()->AddRectFilledMultiColor({}, size, IM_COL32(7, 28, 49, 255),
                                                            IM_COL32(6, 23, 48, 255), IM_COL32(2, 7, 18, 255),
                                                            IM_COL32(2, 9, 21, 255));
    if (game.page != Page::Setup)
        image("MainMenu/bg_video");
}

void Screen::loading(const std::string& title) {
    begin();
    const auto key = vfs::fold_case(utf8(path_of(vfs::parse(game.loading_map).path).stem()));
    if (game.files.exists("base:UI/Game/Loading/bg_" + key + ".dds"))
        image("Loading/bg_" + key);
    else
        image("Loading/bg_freeplay");
    image("Loading/background");
    label("Loading...", 246, 255, 140, 38, 19);
    label(title, 254, 332, 516, 60, 21);
    label(game.mods[game.active].info.name, 254, 396, 516, 42, 16, kBlue);
    end();
}

void Screen::end() {
    if (!game.message.empty()) {
        auto* draw = ImGui::GetForegroundDrawList();
        draw->AddRectFilled(point(140, 602), point(884, 667), IM_COL32(40, 11, 15, 245), 5);
        auto p = point(156, 612);
        draw->AddText(ImGui::GetFont(), 16 * scale, p, kGold, game.message.c_str(), nullptr, 710 * scale);
        at(140, 602);
        if (ImGui::InvisibleButton("dismiss", {744 * scale, 65 * scale}))
            game.message.clear();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    ImGui::End();
    if (auto result = gpu.draw_ui(); !result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        game.quit = true;
    }
}

void Screen::at(float x, float y, float width) const {
    ImGui::SetCursorScreenPos(point(x, y));
    if (width > 0)
        ImGui::SetNextItemWidth(width * scale);
}

void Screen::image(const std::string& file, float x, float y, float w, float h, const Bytes* bytes) {
    const bool whole = bytes || file.starts_with("MainMenu/mm_icon");
    auto [it, added] = images_.try_emplace(file);
    auto& pic = it->second;
    if (added) {
        Bytes data;
        if (!bytes) {
            auto result = game.files.read("base:UI/Game/" + file + ".dds");
            if (!result)
                return;
            data = std::move(*result);
            bytes = &data;
        }
        auto tex = codec::image::read_dds(*bytes);
        if (!tex)
            return;
        auto pixels = codec::image::decode_level(*tex, 1024);
        if (!pixels)
            return;
        auto id = gpu.create_ui_image(*pixels);
        if (!id)
            return;
        pic = {*id, static_cast<float>(pixels->width), static_cast<float>(pixels->height)};
    }
    if (pic.id) {
        auto* draw = ImGui::GetWindowDrawList();
        if (file == "MainMenu/bg_video") {
            // Stretch just the translucent edges of the fade to the window. Keep
            // the central logo at the same scale as the PDA on every aspect ratio.
            auto size = ImGui::GetIO().DisplaySize;
            float left = std::max(0.f, origin.x);
            float top = std::max(0.f, origin.y);
            float right = std::min(size.x, point(1024, 0).x);
            auto fade = IM_COL32(0, 0, 0, 161);
            draw->AddRectFilled({0, 0}, {size.x, top}, fade);
            draw->AddRectFilled({0, top}, {left, size.y}, fade);
            draw->AddRectFilled({right, top}, size, fade);
            draw->AddRectFilled({left, point(0, 768).y}, {right, std::max(size.y, point(0, 768).y)}, fade);
        }
        if (file.starts_with("Loading/bg_")) {
            // Keep the cutout aligned with the PDA and extend the scene at the edges.
            draw->AddImage(pic.id, {}, ImGui::GetIO().DisplaySize, {}, {1, 0.75f},
                           IM_COL32(110, 110, 110, 255));
        }
        ImVec2 uv = whole ? ImVec2(1, 1) : ImVec2(std::min(1.f, w / pic.w), std::min(1.f, h / pic.h));
        draw->AddImage(pic.id, point(x, y), point(x + w, y + h), {}, uv);
    }
}

void Screen::label(const std::string& text, float x, float y, float w, float h, float size, ImU32 color,
                   bool left) const {

    float px = size * scale;
    auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
    if (extent.x > w * scale) {
        px = std::max(px * 0.78f, px * w * scale / extent.x);
        extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
    }
    auto pos = point(x, y);
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(pos, point(x + w, y + h), true);
    if (!left)
        pos.x += std::max(0.f, (w * scale - extent.x) * 0.5f);
    pos.y += (h * scale - extent.y) * 0.5f;
    draw->AddText(font, px, {pos.x + 1, pos.y + 1}, IM_COL32(0, 14, 48, 210), text.c_str());
    draw->AddText(font, px, pos, color, text.c_str());
    draw->PopClipRect();
}

bool Screen::button(const std::string& art, const std::string& title, float x, float y, float w, float h,
                    bool enabled, int align) {
    at(x, y);
    ImGui::BeginDisabled(!enabled);
    bool clicked = ImGui::InvisibleButton(art.c_str(), {w * scale, h * scale}, ImGuiButtonFlags_EnableNav);
    bool over = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    auto state = !enabled ? "_dis" : ImGui::IsItemActive() ? "_cl" : over ? "_ov" : "_on";
    image(art + state, x, y, w, h);
    label(title, x + (align < 0 ? 35 : 4), y + 1, w - (align ? 40 : 8), h, 16,
          !enabled ? IM_COL32(133, 167, 186, 255)
          : over   ? kGold
                   : IM_COL32_WHITE);
    ImGui::EndDisabled();
    return clicked;
}
bool Screen::ok(const std::string& title, bool enabled) {
    return button("MainMenu/ok", title, 234, 502, 145, 35, enabled, 1);
}
bool Screen::back(const std::string& title) {
    return button("MainMenu/cancel", title, 649, 502, 145, 35, true, -1);
}
void Screen::panel(const std::string& background, const std::string& title) {
    image(background);
    label(title, 266, 190, 103, 34, 15);
}

bool Screen::list(const char* id, const std::vector<std::string>& items, std::size_t& selected, float y,
                  float height, float row) {
    bool open = false;
    at(247, y);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(3, 43, 82, 168));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {0.03f, 0.5f});
    ImGui::BeginChild(id, {534 * scale, height * scale});
    for (std::size_t i = 0; i < items.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(items[i].c_str(), i == selected, ImGuiSelectableFlags_AllowDoubleClick,
                              {0, row * scale})) {
            selected = i;
            open = ImGui::IsMouseDoubleClicked(0);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return open;
}

void Menu::previous() {
    if (!game.message.empty()) {
        game.message.clear();
        return;
    }
    switch (game.page) {
    case Page::Home:
        game.page = Page::Quit;
        break;
    case Page::Host:
    case Page::Direct:
        address.clear();
        pin.clear();
        game.page = Page::Network;
        break;
    case Page::Setup:
        game.quit = true;
        break;
    default:
        game.page = Page::Home;
    }
}

void Menu::main_page() {
    image("MainMenu/mm_background");
    label("M A I N   M E N U", 234, 189, 557, 34, 18);
    struct Choice {
        const char* id;
        const char* art;
        const char* title;
        const char* help;
        Page page;
    };
    static constexpr Choice choices[] = {
        {"startgame", "campaign", "Campaign", "Choose a mission and take command of the rescue operation.",
         Page::Campaign},
        {"freeplay", "freeplay", "Free Play", "Play an endless game or take on a challenge.", Page::Freeplay},
        {"multiplayer", "multiplayer", "Multiplayer",
         "Host a game or join other players on your local network.", Page::Network},
        {"mods", "modifications", "Modifications", "Choose which installed modification to play.",
         Page::Mods},
        {"options", "options", "Settings", "Adjust graphics, sound, game controls and developer options.",
         Page::Settings},
        {"savegames", "loadsave", "Saved Games", "Loading saved games is unavailable.", Page::Home},
        {"credits", "credits", "Credits", "View the original game's credits.", Page::Credits},
        {"quit", "exitgame", "Quit", "Close OpenEmery and return to the desktop.", Page::Quit}};
    std::string help = "Choose a mode to begin.";
    for (const auto& item : choices) {
        auto* e = game.home.root.child(item.id);
        if (!e)
            continue;
        auto x = static_cast<float>(e->x.value_or(0));
        auto y = static_cast<float>(e->y.value_or(0));
        if (button(std::string("MainMenu/mm_btn_") + item.art, item.title, x, y, 156, 43,
                   item.page != Page::Home, x < 512 ? -1 : 1)) {
            game.page = item.page;
            game.message.clear();
            if (item.page == Page::Settings) {
                draft = game.prefs;
                tab = 0;
            }
            if (item.page == Page::Network) {
                pin.clear();
                for (std::size_t i = 0; i < game.maps.size(); ++i) {
                    if (vfs::fold_case(game.maps[i]).starts_with("maps/multiplayer."))
                        network_map = i;
                }
                refresh();
            }
            if (item.page == Page::Mods)
                chosen = game.active;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) || ImGui::IsItemFocused())
            help = item.help;
    }
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddText(ImGui::GetFont(), 16 * scale, point(435, 269), kBlue, help.c_str(), nullptr, 148 * scale);
    label("Playing", 432, 391, 152, 20, 14, kBlue);
    draw->PushClipRect(point(430, 415), point(586, 469), true);
    draw->AddText(ImGui::GetFont(), 15 * scale, point(435, 419), kGold,
                  game.mods[game.active].info.name.c_str(), nullptr, 150 * scale);
    draw->PopClipRect();
    label("OpenEmery", 234, 501, 557, 32, 15, kBlue);
}

void Menu::run() {
    style();
    Background background(*this);
    while (!game.quit && game.launch.empty()) {
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        if (auto folder = gpu.take_chosen_folder()) {
            if (game.page == Page::Setup) {
                game.discover(path_of(*folder));
                if (game.page == Page::Home)
                    game.save_preferences();
            } else if (game.page == Page::Mods) {
                chosen = game.add_mod(path_of(*folder));
            }
        }
        begin();
        background.update();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive())
            previous();
        switch (game.page) {
        case Page::Setup:
            label("OpenEmery", 200, 238, 624, 64, 42);
            label("Select your Emergency 4 or 911: First Responders installation.", 150, 310, 724, 46, 19,
                  kBlue);
            at(233, 374, 558);
            input("##folder", folder_path, "Installation path");
            at(233, 428);
            if (ImGui::Button("Choose game folder", {263 * scale, 44 * scale}))
                gpu.choose_folder(folder_path);
            at(528, 428);
            ImGui::BeginDisabled(folder_path.empty());
            if (ImGui::Button("Open", {263 * scale, 44 * scale})) {
                game.discover(path_of(folder_path));
                if (game.page == Page::Home)
                    game.save_preferences();
            }
            ImGui::EndDisabled();
            break;
        case Page::Home:
            main_page();
            break;
        case Page::Mods: {
            panel("MainMenu/Mods/background", "Modifications");
            at(620, 191);
            if (ImGui::Button("Add folder...", {147 * scale, 28 * scale}))
                gpu.choose_folder(utf8(game.base.parent_path()));
            std::vector<std::string> names;
            for (const auto& m : game.mods)
                names.push_back(m.info.name);
            bool activate = list("mods", names, chosen, 277, 125, 27);
            const auto& m = game.mods[chosen];
            if (m.icon.empty())
                image(chosen ? "MainMenu/mm_icon_moddefault" : "MainMenu/mm_icon_modoriginal", 248, 420, 46,
                      46);
            else
                image(utf8(m.path), 248, 420, 46, 46, &m.icon);
            label(m.info.author.empty() ? m.info.name : m.info.author, 304, 415, 456, 22, 16, kGold, true);
            at(304, 438);
            ImGui::BeginChild("description", {463 * scale, 41 * scale});
            ImGui::TextWrapped("%s", m.info.info.c_str());
            ImGui::EndChild();
            if (ok("Load") || activate) {
                // Finish drawing before replacing the mounted files used by the video worker.
                end();
                game.loading_map.clear();
                loading("Loading " + m.info.name);
                background.stop_video();
                if (game.mount(chosen))
                    return;
                continue;
            }
            if (back())
                previous();
            break;
        }
        case Page::Campaign: {
            panel("MainMenu/Campaign/background", "Campaign");
            std::vector<std::string> names;
            for (auto& m : game.missions)
                names.push_back(std::to_string(m.index) + "   " + game.strings.text(m.name));
            bool start = list("missions", names, mission, 262, 177, 24);
            if (names.empty())
                label("No installed missions found", 250, 300, 520, 50);
            else
                label("Starting budget   " + std::to_string(game.missions[mission].budget), 245, 450, 535, 28,
                      16, kGold);
            if (ok("Start", !names.empty()) || start)
                game.play(game.missions[mission].map);
            if (back())
                previous();
            break;
        }
        case Page::Freeplay: {
            panel("MainMenu/Freeplay/background", "Free Play");
            for (int i = 0; i < 2; ++i) {
                float x = i ? 513 : 385;
                at(x, 186);
                if (ImGui::InvisibleButton(i ? "Challenge" : "Endless", {128 * scale, 45 * scale},
                                           ImGuiButtonFlags_EnableNav))
                    challenge = i != 0;
                bool selected = challenge == (i != 0);
                image(std::string("MainMenu/Freeplay/selector_") + (i ? "challenge" : "neverending") +
                          (selected                 ? "_cl"
                           : ImGui::IsItemHovered() ? "_ov"
                                                    : "_on"),
                      x, 186, 132, 45);
                label(i ? "Challenge" : "Endless Game", x, 186, 132, 45, 16,
                      selected ? kGold : IM_COL32_WHITE);
            }
            at(250, 300);
            ImGui::BeginChild("rules", {523 * scale, 99 * scale});
            ImGui::TextWrapped(
                "%s",
                game.strings.text(challenge ? "ID_FREEPLAY_CHALLENGE_DESC" : "ID_FREEPLAY_NEVERENDING_DESC")
                    .c_str());
            ImGui::EndChild();
            if (!game.freeplay.empty()) {
                at(301, 432, 356);
                if (ImGui::BeginCombo("Map", game.freeplay[map].c_str())) {
                    for (std::size_t i = 0; i < game.freeplay.size(); ++i)
                        if (ImGui::Selectable(game.freeplay[i].c_str(), i == map))
                            map = i;
                    ImGui::EndCombo();
                }
            } else
                label("No free play maps found", 250, 425, 520, 32);
            if (ok("Start", !game.freeplay.empty())) {
                std::vector<std::string> extra;
                if (challenge)
                    extra.push_back("--challenge");
                game.play(game.freeplay[map], extra);
            }
            if (back())
                previous();
            break;
        }
        case Page::Credits:
            panel("MainMenu/Credits/background", "Credits");
            at(255, 252);
            ImGui::BeginChild("names", {510 * scale, 228 * scale});
            ImGui::TextUnformatted("OpenEmery contributors");
            ImGui::TextUnformatted(game.credits.c_str());
            ImGui::EndChild();
            if (back())
                previous();
            break;
        case Page::Quit:
            panel("MainMenu/Freeplay/background", "Quit");
            label("Quit OpenEmery?", 240, 295, 542, 86, 24);
            if (ok("Quit"))
                game.quit = true;
            if (back("Cancel"))
                previous();
            break;
        case Page::Settings:
            settings();
            break;
        default:
            network();
        }
        end();
        if (!game.launch.empty()) {
            std::string title = game.loading_map;
            if (game.page == Page::Campaign)
                title = game.strings.text(game.missions[mission].name);
            if (game.page == Page::Freeplay)
                title = challenge ? "Challenge" : "Endless Game";
            if (game.page == Page::Network || game.page == Page::Direct || game.page == Page::Host)
                title = "Multiplayer";
            loading(title);
        }
    }
}
} // namespace oe::game
