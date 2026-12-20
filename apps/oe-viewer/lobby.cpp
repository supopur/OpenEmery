#include "oe/core/text.hpp"
#include "session.hpp"
#include "sim_view.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <stop_token>
#include <thread>

namespace oe::viewer {
namespace {
enum class Choice { Wait, Start, Leave };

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
    // Keep input, rendering and window events on the main thread. The future joins
    // its worker on every return path, before the loader or the session can go away.
    const auto wait_for_setup = [&](auto& job, bool checking) -> Result<bool> {
        while (window && job.wait_for(16ms) == std::future_status::timeout) {
            drivers::InputFrame input;
            renderer.poll_input(input);
            renderer.debug_ui_begin();
            const auto* screen = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
            ImGui::SetNextWindowSize({std::min(440.f, screen->Size.x - 16), 0});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24, 20});
            ImGui::Begin("Multiplayer", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                                    ImGuiWindowFlags_NoSavedSettings |
                                                    ImGuiWindowFlags_AlwaysAutoResize);
            ImGui::TextColored({1.f, 0.74f, 0.36f, 1.f},
                               checking ? "Checking game and mod files" : "Connecting to the host...");
            ImGui::TextWrapped("%s", map_path.c_str());
            const auto count = checked.load(), files = total.load();
            if (checking && files) {
                ImGui::ProgressBar(static_cast<float>(count) / static_cast<float>(files), {-1, 0});
                ImGui::Text("%zu of %zu files", count, files);
            }
            const bool cancel = ImGui::Button("Cancel", {100, 32}) || ImGui::IsKeyPressed(ImGuiKey_Escape);
            ImGui::End();
            ImGui::PopStyleVar();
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
        std::fprintf(stderr, "%s: checking mounted content...\n", lan.online ? "Online" : "LAN");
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
        auto connecting = std::async(policy, [&] { return lan_->join(endpoint, lan.pin, stop.get_token()); });
        if (auto result = wait_for_setup(connecting, false); !result || !*result)
            return result;
        auto connection = connecting.get();
        if (!connection) {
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
    const int automatic = lan.lobby_players ? lan.lobby_players : (window ? 0 : 1);
    while (!lobby_->started()) {
        if (auto result = lobby_->poll(); !result)
            return result.error();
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
} // namespace oe::viewer
