#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/core/text.hpp"
#include "loading_art.hpp"
#include "session.hpp"
#include "sim_view.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <map>
#include <stop_token>
#include <thread>

namespace oe::viewer {
namespace {
enum class Choice { Wait, Start, Leave };

// Lightweight native-texture UI helper used only when oe-viewer runs standalone
// without oe-game's callbacks. Uses the game's real Loading/progressbar.dds and
// PDA frames instead of ImGui::ProgressBar.
class NativeLoadingArt {
  public:
    NativeLoadingArt(const vfs::Vfs& vfs, drivers::Renderer& renderer) : vfs_(vfs), gpu_(renderer) {}
    ~NativeLoadingArt() {
        for (auto& [_, pic] : images_) {
            if (pic.id)
                gpu_.destroy_ui_image(pic.id);
        }
    }

    void draw_setup(const SetupProgress& progress, bool& cancelled) {
        const auto size = ImGui::GetIO().DisplaySize;
        const float scale = std::max(0.1f, std::min(size.x / 920.f, size.y / 690.f));
        const ImVec2 origin{(size.x - 1024.f * scale) * 0.5f, (size.y - 679.f * scale) * 0.5f};
        const auto pt = [&](float x, float y) { return ImVec2{origin.x + x * scale, origin.y + y * scale}; };

        ImGui::GetBackgroundDrawList()->AddRectFilledMultiColor(
            {}, size, IM_COL32(7, 28, 49, 255), IM_COL32(6, 23, 48, 255), IM_COL32(2, 7, 18, 255),
            IM_COL32(2, 9, 21, 255));
        ImGui::SetNextWindowPos({});
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("##standalone_loading", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
        ImGui::PopStyleVar();
        auto* draw = ImGui::GetWindowDrawList();
        const auto draw_image = [&](const std::string& file, float x, float y, float w, float h) {
            const auto& pic = load(file);
            if (!pic.id)
                return;
            if (file.starts_with("Loading/bg_")) {
                // The scene behind the PDA, once, over the whole window.
                const auto [uv0, uv1] = loading_backdrop_uv(size);
                draw->AddImage(pic.id, {}, size, uv0, uv1);
                return;
            }
            const ImVec2 uv{std::min(1.f, w / pic.w), std::min(1.f, h / pic.h)};
            draw->AddImage(pic.id, pt(x, y), pt(x + w, y + h), {}, uv);
        };
        if (vfs_.exists("mod:UI/Game/Loading/bg_multiplayer.dds"))
            draw_image("Loading/bg_multiplayer", 0, 0, 1024, 768);
        else
            draw_image("Loading/bg_freeplay", 0, 0, 1024, 768);
        draw_image("Loading/background", 0, 0, 1024, 768);

        const float frac = progress.fraction >= 0.f
                               ? std::clamp(progress.fraction, 0.f, 1.f)
                               : (0.25f + 0.75f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.f)));
        if (frac > 0.f)
            draw_image("Loading/progressbar", 374, 272, 390.f * frac, 7);

        auto* font = ImGui::GetFont();
        const auto draw_label = [&](const std::string& text, float x, float y, float w, float h, float sz,
                                    ImU32 color, int align) {
            const float px = sz * scale;
            const auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
            ImVec2 pos = pt(x, y);
            if (align == 0)
                pos.x += std::max(0.f, (w * scale - extent.x) * 0.5f);
            else if (align > 0)
                pos.x += std::max(0.f, w * scale - extent.x);
            pos.y += (h * scale - extent.y) * 0.5f;
            draw->AddText(font, px, {pos.x + 1, pos.y + 1}, IM_COL32(0, 12, 38, 220), text.c_str());
            draw->AddText(font, px, pos, color, text.c_str());
        };
        draw_label("Loading ...", 230, 260, 138, 28, 14.f, IM_COL32(107, 251, 255, 255), 1);
        draw_label(progress.status, 252, 345, 517, 28, 13.5f, IM_COL32_WHITE, 0);
        if (!progress.detail.empty())
            draw_label(progress.detail, 252, 382, 517, 24, 12.f, IM_COL32(185, 234, 255, 255), 0);

        ImGui::SetCursorScreenPos(pt(649, 502));
        bool clicked = ImGui::InvisibleButton("##cancel", {145 * scale, 35 * scale});
        const bool over = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        draw_image(std::string("MainMenu/cancel") + (active ? "_cl" : over ? "_ov" : "_on"), 649, 502, 145, 35);
        draw_label("Cancel", 683, 502, 100, 21, 13.5f, over ? IM_COL32(255, 230, 124, 255) : IM_COL32_WHITE, -1);
        if (clicked || ImGui::IsKeyPressed(ImGuiKey_Escape))
            cancelled = true;
        ImGui::End();
    }

    bool confirm_mismatch(const std::string& reason, bool& quit_out) {
        for (;;) {
            drivers::InputFrame input;
            gpu_.poll_input(input);
            if (input.quit) {
                quit_out = true;
                return false;
            }
            gpu_.debug_ui_begin();
            const auto size = ImGui::GetIO().DisplaySize;
            const float scale = std::max(0.1f, std::min(size.x / 920.f, size.y / 690.f));
            const ImVec2 origin{(size.x - 1024.f * scale) * 0.5f, (size.y - 679.f * scale) * 0.5f};
            const auto pt = [&](float x, float y) { return ImVec2{origin.x + x * scale, origin.y + y * scale}; };
            ImGui::GetBackgroundDrawList()->AddRectFilledMultiColor(
                {}, size, IM_COL32(7, 28, 49, 255), IM_COL32(6, 23, 48, 255), IM_COL32(2, 7, 18, 255),
                IM_COL32(2, 9, 21, 255));
            ImGui::SetNextWindowPos({});
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            ImGui::Begin("##standalone_mismatch", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            ImGui::PopStyleVar();
            auto* draw = ImGui::GetWindowDrawList();
            const auto draw_image = [&](const std::string& file, float x, float y, float w, float h) {
                const auto& pic = load(file);
                if (!pic.id)
                    return;
                const ImVec2 uv{std::min(1.f, w / pic.w), std::min(1.f, h / pic.h)};
                draw->AddImage(pic.id, pt(x, y), pt(x + w, y + h), {}, uv);
            };
            draw_image("MainMenu/background_notice", 0, 0, 1024, 768);
            auto* font = ImGui::GetFont();
            const auto draw_label = [&](const std::string& text, float x, float y, float w, float h, float sz,
                                        ImU32 color, int align) {
                const float px = sz * scale;
                const auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
                ImVec2 pos = pt(x, y);
                if (align == 0)
                    pos.x += std::max(0.f, (w * scale - extent.x) * 0.5f);
                else if (align > 0)
                    pos.x += std::max(0.f, w * scale - extent.x);
                pos.y += (h * scale - extent.y) * 0.5f;
                draw->AddText(font, px, {pos.x + 1, pos.y + 1}, IM_COL32(0, 12, 38, 220), text.c_str());
                draw->AddText(font, px, pos, color, text.c_str());
            };
            draw_label("Gameplay files differ", 244, 314, 534, 28, 15.f, IM_COL32(255, 230, 124, 255), 0);
            draw->AddText(font, 12.5f * scale, pt(268, 354), IM_COL32_WHITE, reason.c_str(), nullptr,
                          488.f * scale);
            draw_label("Accept the risk and proceed anyway?", 244, 424, 534, 24, 13.f,
                       IM_COL32(185, 234, 255, 255), 0);

            ImGui::SetCursorScreenPos(pt(234, 502));
            bool accept = ImGui::InvisibleButton("##accept_risk", {145 * scale, 35 * scale});
            const bool a_over = ImGui::IsItemHovered();
            const bool a_act = ImGui::IsItemActive();
            draw_image(std::string("MainMenu/ok") + (a_act ? "_cl" : a_over ? "_ov" : "_on"), 234, 502, 145, 35);
            draw_label("Accept risk", 242, 502, 100, 21, 13.f,
                       a_over ? IM_COL32(255, 230, 124, 255) : IM_COL32_WHITE, 1);

            ImGui::SetCursorScreenPos(pt(649, 502));
            bool cancel = ImGui::InvisibleButton("##cancel_risk", {145 * scale, 35 * scale}) ||
                          ImGui::IsKeyPressed(ImGuiKey_Escape);
            const bool c_over = ImGui::IsItemHovered();
            const bool c_act = ImGui::IsItemActive();
            draw_image(std::string("MainMenu/cancel") + (c_act ? "_cl" : c_over ? "_ov" : "_on"), 649, 502,
                       145, 35);
            draw_label("Cancel", 683, 502, 100, 21, 13.f,
                       c_over ? IM_COL32(255, 230, 124, 255) : IM_COL32_WHITE, -1);
            ImGui::End();
            if (!gpu_.draw_ui())
                return false;
            if (accept)
                return true;
            if (cancel)
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

  private:
    struct Picture {
        std::uint64_t id = 0;
        float w = 1, h = 1;
    };
    const Picture& load(const std::string& file) {
        auto [it, added] = images_.try_emplace(file);
        if (!added)
            return it->second;
        auto data = vfs_.read((file.starts_with("Loading/") ? "mod:UI/Game/" : "base:UI/Game/") +
                              file + ".dds");
        if (!data)
            return it->second;
        auto tex = codec::image::read_dds(*data);
        if (!tex)
            return it->second;
        auto pixels = codec::image::decode_level(*tex, 1024);
        if (!pixels)
            return it->second;
        auto id = gpu_.create_ui_image(*pixels);
        if (!id)
            return it->second;
        it->second = {*id, static_cast<float>(pixels->width), static_cast<float>(pixels->height)};
        return it->second;
    }
    const vfs::Vfs& vfs_;
    drivers::Renderer& gpu_;
    std::map<std::string, Picture> images_;
};

Choice draw_lobby(const net::Lobby& lobby, const std::string& map, bool online, int automatic) {
    const auto* screen = ImGui::GetMainViewport();
    const auto top = IM_COL32(24, 46, 63, 255);
    const auto bottom = IM_COL32(9, 17, 28, 255);
    ImGui::GetBackgroundDrawList()->AddRectFilledMultiColor(
        screen->Pos, {screen->Pos.x + screen->Size.x, screen->Pos.y + screen->Size.y}, top, top, bottom,
        bottom);
    ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(460.f, screen->Size.x - 16), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24, 20});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10, 10});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4);
    ImGui::Begin("Multiplayer", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_AlwaysAutoResize);
    constexpr ImVec4 accent{1.f, 0.74f, 0.36f, 1.f};
    ImGui::TextColored(accent, "%s  /  MULTIPLAYER", online ? "ONLINE" : "LAN");
    ImGui::SameLine(ImGui::GetWindowWidth() - 70);
    ImGui::TextDisabled("%u / 4", unsigned(lobby.names().size()));
    ImGui::TextWrapped("%s", map.c_str());
    ImGui::Separator();
    const auto& names = lobby.names();
    for (std::size_t i = 0; i < 4; ++i) {
        ImGui::TextDisabled("0%u", unsigned(i + 1));
        ImGui::SameLine(48);
        if (i < names.size()) {
            ImGui::TextWrapped("%s", names[i].c_str());
            if (i == 0) {
                ImGui::SameLine();
                ImGui::TextColored(accent, "(host)");
            }
        } else
            ImGui::TextDisabled("Open seat");
    }
    ImGui::Separator();
    if (lobby.started())
        ImGui::TextColored(accent, "Loading map...");
    else if (!lobby.hosting())
        ImGui::TextUnformatted("Waiting for the host to start.");
    else if (automatic)
        ImGui::Text("Starting when %d players are here.", automatic);
    else
        ImGui::TextWrapped("Start when everyone is here. This locks the player list.");
    Choice choice = Choice::Wait;
    if (!lobby.started()) {
        if (ImGui::Button(lobby.hosting() ? "Cancel" : "Leave", {100, 34}) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape))
            choice = Choice::Leave;
        if (lobby.hosting() && !automatic) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.12f, 0.42f, 0.37f, 1.f});
            if (ImGui::Button("Start game", {-1, 34}))
                choice = Choice::Start;
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
    return choice;
}
} // namespace

Result<bool> SimView::prepare_lobby(AssetLoader& loader, drivers::Renderer& renderer,
                                    const std::string& map_path, const LanOptions& lan, bool window,
                                    Session& frontend) {
    online_ = lan.online;
    session_ = &frontend;
    load_window_ = window;
    std::string online_map;
    std::string endpoint = lan.endpoint;
    if (!lan.host && endpoint.empty())
        return true;
    using namespace std::chrono_literals;
    std::stop_source stop;
    std::atomic<std::size_t> checked{}, total{};
    const auto policy = window ? std::launch::async : std::launch::deferred;
    if (window)
        renderer.set_debug_ui_visible(true);
    std::optional<NativeLoadingArt> standalone_art;
    if (window && (!frontend.wait_setup || !frontend.confirm_mismatch))
        standalone_art.emplace(loader.vfs(), renderer);

    // Keep input, rendering and window events on the main thread. The future joins
    // its worker on every return path, before the loader or the session can go away.
    const auto wait_for_setup = [&](auto& job, bool checking) -> Result<bool> {
        if (!window)
            return true;
        auto fill_progress = [&](SetupProgress& progress) {
            progress.status = checking ? "Checking gameplay files..." : "Connecting to the host...";
            const auto count = checked.load(), files = total.load();
            if (checking && files > 0) {
                progress.fraction = static_cast<float>(count) / static_cast<float>(files);
                progress.detail = std::to_string(count) + " of " + std::to_string(files) + " gameplay files";
            } else {
                progress.fraction = -1.f;
                progress.detail = map_path;
            }
        };
        if (frontend.wait_setup) {
            const bool ok = frontend.wait_setup(renderer, [&](SetupProgress& progress) {
                if (job.wait_for(16ms) != std::future_status::timeout)
                    return false;
                fill_progress(progress);
                return true;
            });
            if (!ok) {
                stop.request_stop();
                return false;
            }
            return true;
        }
        while (job.wait_for(16ms) == std::future_status::timeout) {
            SetupProgress progress;
            fill_progress(progress);
            drivers::InputFrame input;
            renderer.poll_input(input);
            renderer.debug_ui_begin();
            bool cancel = false;
            standalone_art->draw_setup(progress, cancel);
            if (cancel || input.quit) {
                stop.request_stop();
                frontend.quit = input.quit;
                return false;
            }
            if (auto drawn = renderer.draw_ui(); !drawn) {
                stop.request_stop();
                return drawn.error();
            }
        }
        return true;
    };
    {
        if (lan.player.empty() || lan.player.size() > 64 || !text::is_valid_utf8(lan.player) ||
            std::any_of(lan.player.begin(), lan.player.end(),
                        [](unsigned char ch) { return ch < 32 || ch == 127; })) {
            return make_error("player names need 1 to 64 UTF-8 bytes without control characters");
        }
        auto folder = drivers::preferences_folder("lan");
        if (!folder) {
            return folder.error();
        }
        std::fprintf(stderr, "%s: checking gameplay content...\n", lan.online ? "Online" : "LAN");
        auto checking = std::async(policy, [&] {
            return net::lan_game(loader.vfs(), map_path, [&](std::size_t done, std::size_t files) {
                total.store(files);
                checked.store(done);
                return !stop.stop_requested();
            });
        });
        if (auto result = wait_for_setup(checking, true); !result || !*result)
            return result;
        auto game = checking.get();
        if (!game) {
            return game.error();
        }
        if (endpoint == "auto") {
            auto games = net::discover_lan();
            if (!games) {
                return games.error();
            }
            std::erase_if(*games, [&](const auto& g) {
                return g.map != game->map || g.protocol != net::kProtocolVersion;
            });
            if (games->size() != 1) {
                return make_error("expected one matching LAN game, found " + std::to_string(games->size()) +
                                  ". Use --lan-list and --join host:port");
            }
            endpoint = games->front().endpoint;
        }
        const auto* path = reinterpret_cast<const char8_t*>(folder->data());
        net::OnlineBridge bridge;
        if (lan.online && !frontend.bridge.key.empty()) {
            bridge = frontend.bridge;
            online_map = game->map;
        } else if (lan.online) {
            const auto* key = std::getenv("OE_BRIDGE_KEY");
            if (!key || !*key) {
                return make_error("missing internet launcher");
            }
            bridge.key = key;
            if (const auto* password = std::getenv("OE_ROOM_PASSWORD")) {
                bridge.password = password;
            }
            online_map = game->map;
        }
        auto session =
            net::Lan::create(std::u8string(path, folder->size()), std::move(*game), std::move(bridge));
        if (!session) {
            return session.error();
        }
        lan_ = std::move(*session);
    }
    if (!endpoint.empty()) {
        lan_player_ = lan.player;
        bool allow_mismatch = lan.allow_mismatch;
        Result<std::unique_ptr<net::Connection>> connection = make_error("Connection cancelled");
        for (;;) {
            stop = std::stop_source{};
            auto connecting = std::async(policy, [&] {
                return lan_->join(endpoint, lan.pin, stop.get_token(), allow_mismatch);
            });
            if (auto result = wait_for_setup(connecting, false); !result || !*result)
                return result;
            connection = connecting.get();
            if (connection)
                break;
            if (!allow_mismatch && window && net::is_content_mismatch(connection.error().message)) {
                const bool proceed = frontend.confirm_mismatch
                                         ? frontend.confirm_mismatch(renderer, connection.error().message)
                                         : standalone_art->confirm_mismatch(connection.error().message,
                                                                            frontend.quit);
                if (proceed) {
                    allow_mismatch = true;
                    continue;
                }
                return false;
            }
            return connection.error();
        }
        lobby_ = std::make_unique<net::Lobby>(std::move(*connection), lan.player);
    }
    if (lan.host) {
        lobby_ = std::make_unique<net::Lobby>(lan.player, lan.challenge, window && bool(frontend.lobby));
        for (const auto& ip : lan.bans) {
            if (auto banned = lan_->ban(ip); !banned) {
                return banned.error();
            }
        }
        lan_->set_allow_mismatch(lan.allow_mismatch);
        auto port = lan_->listen(lan.port, [this](auto guest) { lobby_->accept(std::move(guest)); });
        if (!port) {
            return port.error();
        }
        std::fprintf(stderr, "%s: hosting on TCP %u, fingerprint %s\n",
                     lan.online ? "Online (loopback only)" : "LAN", unsigned(*port),
                     lan_->fingerprint().c_str());
        if (lan.online && frontend.publish) {
            auto published = frontend.publish(*port, lan_->fingerprint(), online_map);
            if (!published)
                return published.error();
        } else if (lan.online) {
            // Read locally by oe-online. No keys or passwords on the command line.
            std::printf("OE-READY %u %s %u %s\n", unsigned(*port), lan_->fingerprint().c_str(),
                        unsigned(net::kProtocolVersion), online_map.c_str());
            std::fflush(stdout);
        }
        if (lan.advertise) {
            if (auto advertised = lan_->advertise(); !advertised) {
                std::fprintf(stderr, "LAN: %s. Direct join still works.\n",
                             advertised.error().message.c_str());
            }
        }
    }

    std::fprintf(stderr, "Lobby: waiting for %s\n", lan.host ? "players" : "the host");
    if (window && frontend.lobby) {
        if (!frontend.lobby(renderer, *lobby_, *lan_))
            return false;
    } else if (!lan.host) {
        lobby_->request({net::LobbyAction::Ready, sim::kNoPlayer, {}});
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
    auto ready_revision = lobby_->room().team_revision;
    const int automatic = lan.lobby_players ? lan.lobby_players : (window ? 0 : 1);
    while (!lobby_->started()) {
        if (auto result = lobby_->poll(); !result)
            return result.error();
        // Command-line guests automatically ready up again after a team change.
        if (!lan.host && !lobby_->started() && ready_revision != lobby_->room().team_revision) {
            ready_revision = lobby_->room().team_revision;
            lobby_->request({net::LobbyAction::Ready, sim::kNoPlayer, {}});
        }
        if (lan.host && automatic && !lobby_->started() &&
            lobby_->names().size() >= static_cast<std::size_t>(automatic)) {
            if (auto start = lobby_->start(); !start)
                return start.error();
        }
        if (window) {
            drivers::InputFrame input;
            renderer.poll_input(input);
            if (input.quit || input.was_pressed(drivers::Key::Escape))
                return false;
            renderer.debug_ui_begin();
            const auto choice = draw_lobby(*lobby_, map_path, lan.online, automatic);
            if (auto drawn = renderer.draw(render::FrameParams{}, render::DrawList{}); !drawn)
                return drawn.error();
            if (choice == Choice::Leave)
                return false;
            if (choice == Choice::Start) {
                if (auto start = lobby_->start(); !start)
                    return start.error();
                continue;
            }
        } else if (std::chrono::steady_clock::now() >= deadline) {
            return make_error("timed out waiting in the lobby");
        }
        if (lobby_->started())
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    if (lan.host) {
        lan_->stop_advertising();
        if (lan.online && !frontend.publish) {
            std::puts("OE-STARTED");
            std::fflush(stdout);
        }
    }
    if (lobby_->names().empty())
        std::fprintf(stderr, "Lobby: rejoining game\n");
    else
        std::fprintf(stderr, "Lobby: starting with %zu player(s)\n", lobby_->names().size());
    return true;
}

Result<bool> SimView::wait_loading(drivers::Renderer& renderer, const vfs::Vfs& files,
                                   const std::function<bool(SetupProgress&)>& poll) {
    renderer.set_debug_ui_visible(true);
    if (session_->wait_setup) {
        return Result<bool>{session_->wait_setup(renderer, poll)};
    }
    NativeLoadingArt art(files, renderer);
    SetupProgress progress;
    while (poll(progress)) {
        drivers::InputFrame input;
        renderer.poll_input(input);
        renderer.debug_ui_begin();
        bool cancel = false;
        art.draw_setup(progress, cancel);
        if (cancel || input.quit) {
            session_->quit = input.quit;
            return Result<bool>{false};
        }
        if (auto drawn = renderer.draw_ui(); !drawn) {
            return drawn.error();
        }
    }
    return Result<bool>{true};
}
} // namespace oe::viewer
