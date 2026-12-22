#include "game.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>

namespace oe::game {
namespace {
constexpr auto kCyan = IM_COL32(107, 251, 255, 255);
constexpr auto kBlue = IM_COL32(185, 234, 255, 255);
constexpr auto kGold = IM_COL32(255, 230, 124, 255);
} // namespace

void Menu::refresh() {
    if (scan.valid())
        return;
    hosts.clear();
    address.clear();
    scan = std::async(std::launch::async, [] { return net::discover_lan(); });
}

void Menu::network() {
    const bool hosting = game.page == Page::Host;
    const bool direct = join_mode == Joining::Direct;
    const bool code_mode = join_mode == Joining::Code;
    const bool internet = hosting ? (hosting_mode == Hosting::Public || hosting_mode == Hosting::Private)
                                  : (join_mode == Joining::Public || code_mode);
    if (pending) {
        if (auto status = read_online(); !status) {
            game.message = status.error().message;
            pending.reset();
        }
        if (!game.launch.empty())
            return;
    }
    const bool busy = pending && !listing;
    ImGui::BeginDisabled(busy);
    panel(hosting                 ? "Multiplayer/createserver_bg"
          : (direct || code_mode) ? "Multiplayer/matchmaking_directip_bg"
                                  : "Multiplayer/matchmaking_bg",
          "Multiplayer");

    if (scan.valid() && scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = scan.get();
        if (result)
            hosts = std::move(*result);
        else
            game.message = result.error().message;
    }

    // Top tabs: Join Game (385, 186, 135x37) and Host Game (520, 186, 135x37).
    if (sprite_button("##mp_tab_join", "Multiplayer/mp_client", 385, 186, 135, 37, true, !hosting, "_off",
                      "_ov", "_cl", "_off")) {
        game.page = direct ? Page::Direct : Page::Network;
        pending.reset();
        password.clear();
        if (join_mode == Joining::Public)
            request_online({"list"});
    }
    label("Join Game", 385, 187, 135, 18, 11.5f,
          !hosting ? IM_COL32_WHITE : IM_COL32(215, 236, 250, 220), 0);

    if (sprite_button("##mp_tab_host", "Multiplayer/mp_server", 520, 186, 135, 37, true, hosting, "_off",
                      "_ov", "_cl", "_off")) {
        game.page = Page::Host;
        pending.reset();
        password.clear();
    }
    label("Host Game", 520, 187, 135, 18, 11.5f,
          hosting ? IM_COL32_WHITE : IM_COL32(215, 236, 250, 220), 0);

    if (network_map >= game.maps.size())
        network_map = 0;

    // Compact frame padding and opaque background for inputs sitting inside baked-in PDA slots.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * scale, 1 * scale});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(8, 56, 104, 245));

    if (hosting) {
        auto cycle_host = [&](int direction) {
            hosting_mode = static_cast<Hosting>((static_cast<int>(hosting_mode) + direction + 4) % 4);
            password.clear();
            game.message.clear();
        };
        if (sprite_button("##vis_l", "Multiplayer/matchmaking_mode_left", 350, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            cycle_host(-1);
        constexpr const char* modes[] = {"LAN server", "Direct IP only", "Public internet",
                                         "Private join code"};
        label(modes[static_cast<int>(hosting_mode)], 420, 260, 186, 20, 11.5f);
        if (sprite_button("##vis_r", "Multiplayer/matchmaking_mode_right", 610, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            cycle_host(1);
        label("Player name", 200, 285, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 286, 195);
        input("##host_name", game.prefs.player, "Your name", 64);
        label(internet ? "Server name" : "Port", 200, 311, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 312, 195);
        if (internet)
            input("##server_name", server_name, "Use player name", 80);
        else
            input("##host_port", port, "42140", 5);
        label(internet ? "Password" : "Blocked IPs", 200, 337, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 338, 195);
        if (internet)
            input("##host_password", password, "Optional", 128, true);
        else
            input("##host_bans", bans, "Optional, comma-separated");
        // Mode row (y = 365)
        if (sprite_button("##mode_l", "Multiplayer/matchmaking_mode_left", 350, 365, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            challenge = !challenge;
        label(challenge ? "Challenge" : "Endless Game", 420, 365, 186, 20, 11.5f, IM_COL32_WHITE, 0);
        if (sprite_button("##mode_r", "Multiplayer/matchmaking_mode_right", 610, 365, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            challenge = !challenge;

        // Map row (y = 393)
        if (sprite_button("##map_l", "Multiplayer/matchmaking_mode_left", 350, 393, 66, 20,
                          game.maps.size() > 1, false, "_off", "_ov", "_cl", "_off"))
            network_map = (network_map + game.maps.size() - 1) % game.maps.size();
        label(game.maps.empty() ? "No maps" : game.maps[network_map], 420, 393, 186, 20, 11.5f,
              IM_COL32_WHITE, 0);
        if (sprite_button("##map_r", "Multiplayer/matchmaking_mode_right", 610, 393, 66, 20,
                          game.maps.size() > 1, false, "_off", "_ov", "_cl", "_off"))
            network_map = (network_map + 1) % game.maps.size();

        if (internet) {
            label("Blocked IPs", 200, 417, 200, 20, 11.5f, IM_COL32_WHITE, 1);
            at(413, 418, 195);
            input("##internet_bans", bans, "Optional, comma-separated");
        } else
            label("Up to 4 players. Anyone who can reach the port can join.", 253, 425, 510, 20, 11.5f, kBlue,
                  -1);
    } else {
        const auto cycle_join = [&](int direction) {
            pending.reset();
            address.clear();
            password.clear();
            pin.clear();
            game.message.clear();
            join_mode = static_cast<Joining>((static_cast<int>(join_mode) + direction + 4) % 4);
            game.page = join_mode == Joining::Direct ? Page::Direct : Page::Network;
            if (join_mode == Joining::Public)
                request_online({"list"});
            else if (join_mode == Joining::Lan)
                refresh();
        };
        if (sprite_button("##jmode_l", "Multiplayer/matchmaking_mode_left", 355, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            cycle_join(-1);
        constexpr const char* modes[] = {"LAN", "Direct IP", "Internet", "Join code"};
        label(modes[static_cast<int>(join_mode)], 423, 260, 138, 20, 11.5f);
        if (sprite_button("##jmode_r", "Multiplayer/matchmaking_mode_right", 564, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            cycle_join(1);
        if (code_mode) {
            label("Private join code", 202, 285, 205, 18, 11.5f, IM_COL32_WHITE, 1);
            at(412, 285, 305);
            input("##invite", code, "Paste the host's code", 32, true);
            label("The host's map will be selected automatically.", 254, 344, 515, 24, 11.5f, kBlue);
        } else if (internet) {
            browser();
        } else if (direct) {
            label("IP address of the server", 200, 285, 207, 18, 11.5f, IM_COL32_WHITE, 1);
            at(412, 285, 210);
            input("##direct_ip", address, "host:42140");

            label("Map:", 200, 314, 207, 18, 11.5f, IM_COL32_WHITE, 1);
            if (sprite_button("##dmap_l", "Multiplayer/matchmaking_mode_left", 412, 313, 48, 18,
                              game.maps.size() > 1, false, "_off", "_ov", "_cl", "_off"))
                network_map = (network_map + game.maps.size() - 1) % game.maps.size();
            label(game.maps.empty() ? "No maps" : game.maps[network_map], 464, 313, 180, 18, 11.f,
                  IM_COL32_WHITE, 0);
            if (sprite_button("##dmap_r", "Multiplayer/matchmaking_mode_right", 648, 313, 48, 18,
                              game.maps.size() > 1, false, "_off", "_ov", "_cl", "_off"))
                network_map = (network_map + 1) % game.maps.size();

            label("Without a pin, the first connection trusts the network.", 253, 355, 515, 24, 11.5f, kBlue,
                  0);
        } else {
            if (sprite_button("##mp_refresh", "Multiplayer/matchmaking_refresh", 660, 262, 109, 16, true,
                              false, "_off", "_ov", "_cl", "_off"))
                refresh();
            label("Refresh", 660, 261, 109, 17, 11.f, IM_COL32_WHITE, 0);

            label("Server Name", 292, 284, 258, 17, 11.f, IM_COL32_WHITE, 0);
            label("Map", 551, 284, 158, 17, 11.f, IM_COL32_WHITE, 0);
            label("Status", 711, 284, 58, 17, 11.f, IM_COL32_WHITE, 0);

            if (hosts.empty()) {
                label(scan.valid() ? "Searching for servers..." : "No server available!", 260, 304, 508, 21,
                      11.5f, IM_COL32_WHITE, 0);
            } else {
                at(255, 304);
                ImGui::BeginChild("rooms", {515 * scale, 82 * scale});
                for (const auto& entry : hosts) {
                    auto found = std::find_if(game.maps.begin(), game.maps.end(), [&](const auto& name) {
                        return vfs::fold_case(name) == entry.map;
                    });
                    bool compatible = found != game.maps.end() && entry.protocol == net::kProtocolVersion;
                    ImGui::BeginDisabled(!compatible);
                    auto text = entry.endpoint + "    " + entry.map + (compatible ? "" : " (incompatible)");
                    if (ImGui::Selectable(text.c_str(), entry.endpoint == address, 0, {0, 20 * scale})) {
                        if (address != entry.endpoint)
                            pin.clear();
                        address = entry.endpoint;
                        network_map = static_cast<std::size_t>(found - game.maps.begin());
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndChild();
            }
        }

        // Bottom baked-in input slots (matchmaking.xml: y = 463).
        label("Name:", 220, 462, 123, 18, 11.5f, IM_COL32_WHITE, 1);
        at(348, 462, 152);
        input("##join_name", game.prefs.player, "Your name", 64);

        label(internet ? "Password" : "Pin:", 510, 462, 115, 18, 11.5f, IM_COL32_WHITE, 1);
        at(628, 462, 156);
        if (internet)
            input("##guest_password", password, "If required", 128, true);
        else
            input("##join_pin", pin, "Optional host pin", 64);
    }

    if (internet) {
        const float y = hosting ? 448.f : 427.f;
        at(262, y);
        ImGui::Checkbox("Relay only", &relay);
        label(relay ? "Host still sees guest IPs for bans." : "Direct first (shares IPs), then relay.", 400,
              y, 373, 19, 11.5f, kBlue, -1);
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (back(busy ? "Cancel" : "Back")) {
        pending.reset();
        if (!busy) {
            password.clear();
            previous();
            if (game.page == Page::Network)
                join_mode = Joining::Lan;
        }
        return;
    }
    const bool chosen_room =
        internet ? (code_mode ? code.size() == 32 : !selected_room.empty()) : !address.empty();
    if (!ok(busy      ? "Connecting"
            : hosting ? "Create"
                      : "Join",
            !pending && !game.prefs.player.empty() && !game.maps.empty() && (hosting || chosen_room)))
        return;
    if (!internet) {
        launch_network(address, pin);
        return;
    }
    const std::string mode = relay ? "relay" : "auto";
    if (hosting) {
        std::string mods = "Base game";
        if (game.active) {
            const auto& info = game.mods[game.active].info;
            mods = info.name + " " + info.version;
        }
        request_online({"host", mode, hosting_mode == Hosting::Private ? "private" : "public",
                        password.empty() ? "open" : "locked",
                        server_name.empty() ? game.prefs.player : server_name, mods});
    } else if (code_mode) {
        request_online({"join", code, "", mode});
    } else {
        for (const auto& room : rooms)
            if (room.id == selected_room) {
                if (room.locked && password.empty())
                    game.message = "Enter the room password.";
                else
                    request_online({"join", room.id, room.pin, mode});
                break;
            }
    }
}

bool lobby(Game& game, drivers::Renderer& gpu, net::Lobby& client, net::Lan& lan) {
    Screen ui(game, gpu);
    auto saved_style = ImGui::GetStyle();
    auto flags = ImGui::GetIO().ConfigFlags;
    style();
    char chat[257]{};
    bool leave = false, focus_chat = false;
    double copied_until = 0;
    using Action = net::LobbyAction;
    auto send = [&](Action action, sim::PlayerId target = sim::kNoPlayer, std::string text = {}) {
        client.request(net::LobbyRequest{action, target, std::move(text)});
    };
    std::string last;
    while (!game.quit && !leave) {
        if (auto result = client.poll(); !result) {
            game.message = result.error().message;
            leave = true;
            break;
        }
        const auto& room = client.room();
        if (client.started())
            break;
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        auto& internet = game.internet;
        if (auto status = internet.update(); !status) {
            game.message = status.error().message;
            leave = true;
            break;
        }
        ui.begin();
        ui.panel("Multiplayer/lobby_bg", internet.helper ? "Internet" : "Multiplayer");
        ui.label(room.challenge ? "Challenge" : "Endless Game", 398, 187, 364, 30, 13.5f);
        ui.label(game.loading_map, 398, 220, 364, 18, 11.5f, kBlue);
        if (internet.helper) {
            if (client.hosting() && internet.published) {
                if (ui.pda_button(ImGui::GetTime() < copied_until ? "Copied" : "Copy code", 252, 227, 113,
                                  21)) {
                    ImGui::SetClipboardText(internet.code.c_str());
                    copied_until = ImGui::GetTime() + 2;
                }
            } else if (client.hosting()) {
                ui.label(internet.offline ? "Offline, retrying..." : "Registering...", 244, 227, 143, 21,
                         10.5f, kBlue);
            } else {
                ui.label(internet.route, 410, 507, 204, 22, 11.5f, kBlue);
            }
        }
        ui.label("Player name", 253, 259, 200, 17, 11.5f, IM_COL32_WHITE, -1);
        ui.label("Unit control", 455, 259, 94, 17, 11.5f);
        ui.label("Ready", 555, 259, 80, 17, 11.5f);
        if (client.hosting())
            ui.label("Kick", 640, 259, 150, 17, 11.5f);
        bool ready = false, all = true;
        float y = 282;
        sim::PlayerId kick{};
        for (std::size_t i=0;i<room.names.size();++i) {
            const sim::PlayerId id{static_cast<std::uint32_t>(i+1)};
            bool me = id.value==room.seat;
            if(me) ready=room.ready[i]!=0;
            all=all && room.ready[i];
            auto suffix = id == sim::kHostPlayer ? " (host)" : me ? " (you)" : "";
            ui.label(room.names[i] + suffix, 253, y, 200, 20, 12.f, IM_COL32_WHITE, -1);
            const auto team = room.teams[i];
            const std::string label = team ? "Team " + std::to_string(team) : "Solo";
            if (client.hosting()) {
                ImGui::PushID(static_cast<int>(i));
                if (ui.pda_button(label.c_str(), 455, y, 94, 19)) {
                    const auto next = static_cast<std::uint8_t>(team >= client.capacity() ? 0 : team + 1);
                    if (auto result = client.set_team(id, next); !result)
                        game.message = result.error().message;
                    all = false;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Players on the same team can command each other's units.");
                ImGui::PopID();
            } else {
                ui.label(label, 455, y, 94, 20, 11.5f);
            }
            ui.image(room.ready[i] ? "Multiplayer/lobby_ready_green" : "Multiplayer/lobby_ready_red", 587,
                     y + 2, 16, 16);
            if (client.hosting() && !me) {
                std::string kid = "##kick" + std::to_string(id.value);
                if (ui.sprite_button(kid.c_str(), "Multiplayer/mp_kick", 665, y + 3, 102, 14, true, false,
                                     "_off", "_ov", "_cl", "_off"))
                    kick=id;
                ui.label("Kick", 665, y + 1, 102, 18, 11.f);
            }
            y+=21;
        }
        if(kick!=sim::kNoPlayer)send(Action::Kick,kick);
        ui.at(251, 373);
        ImGui::BeginChild("chat", {526 * ui.scale, 80 * ui.scale});
        if (client.hosting()) {
            ImGui::PushStyleColor(ImGuiCol_Text, kGold);
            for (const auto& notice : lan.mismatches())
                ImGui::TextWrapped("%s: %s", notice.address.c_str(),
                                   notice.admitted ? "joined with different gameplay files"
                                                   : "refused, gameplay files differ");
            ImGui::PopStyleColor();
        }
        for (auto& line : room.chat)
            ImGui::TextWrapped("%s", line.c_str());
        if (!room.chat.empty() && last != room.chat.back()) {
            last = room.chat.back();
            ImGui::SetScrollHereY(1);
        }
        ImGui::EndChild();
        ui.at(251, 456, 444);
        if (focus_chat) {
            ImGui::SetKeyboardFocusHere();
            focus_chat = false;
        }
        bool enter = ImGui::InputTextWithHint("##chat", "Message", chat, sizeof chat,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        if ((ui.pda_button("Send", 701, 456, 74, 20) || enter) && chat[0]) {
            send(Action::Chat, sim::kNoPlayer, chat);
            chat[0] = 0;
            focus_chat = true;
        }
        if (client.hosting()) {
            if (ui.ok("Start", all && (!internet.helper || internet.published))) {
                if(auto start=client.start();!start){
                    game.message=start.error().message;
                    leave=true;
                } else if (internet.helper) {
                    if (auto sent = internet.helper->send({"started"}); !sent)
                        std::fprintf(stderr, "Directory: %s\n", sent.error().message.c_str());
                }
            }
            if (ui.pda_button("Host details", 456, 507, 112, 22))
                ImGui::OpenPopup("Host details");
            if (ImGui::BeginPopup("Host details")) {
                if (internet.published) {
                    ImGui::Text("Join code: %s", internet.code.c_str());
                    if (!internet.route.empty())
                        ImGui::Text("Last connection: %s", internet.route.c_str());
                }
                bool admit = lan.allow_mismatch();
                if (ImGui::Checkbox("Admit different files", &admit))
                    lan.set_allow_mismatch(admit);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Let in players whose gameplay files differ from yours.\n"
                                      "Units and maps may not match. They have to join again.");
                ImGui::TextUnformatted("Certificate fingerprint");
                ImGui::TextUnformatted(lan.fingerprint().c_str());
                if (ImGui::Button("Copy fingerprint"))
                    ImGui::SetClipboardText(lan.fingerprint().c_str());
                for (auto& ip : lan.guests()) {
                    if (ImGui::Button(("Ban IP for session   " + ip).c_str()))
                        (void)lan.ban(ip);
                }
                ImGui::EndPopup();
            }
        } else if (ui.ok(ready ? "Not ready" : "Ready", !room.names.empty()))
            send(ready ? Action::Wait : Action::Ready);
        leave = ui.back("Leave") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        ui.end();
    }
    ImGui::GetStyle() = saved_style;
    ImGui::GetIO().ConfigFlags = flags;
    if (!game.quit && !leave)
        game.internet.start_drain();
    return !game.quit && !leave;
}

bool wait_setup(Game& game, drivers::Renderer& gpu,
                const std::function<bool(viewer::SetupProgress&)>& poll) {
    Screen ui(game, gpu);
    auto saved_style = ImGui::GetStyle();
    auto flags = ImGui::GetIO().ConfigFlags;
    style();
    bool cancelled = false;
    while (!game.quit && !cancelled) {
        viewer::SetupProgress progress;
        if (!poll(progress))
            break;
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        ui.begin();
        if (game.files.exists("base:UI/Game/Loading/bg_multiplayer.dds"))
            ui.image("Loading/bg_multiplayer");
        else
            ui.image("Loading/bg_freeplay");
        ui.image("Loading/background");
        ui.label("Loading ...", 230, 260, 138, 28, 14.f, kCyan, 1);
        const float frac = progress.fraction >= 0.f
                               ? std::clamp(progress.fraction, 0.f, 1.f)
                               : (0.25f + 0.75f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.f)));
        if (frac > 0.f)
            ui.image("Loading/progressbar", 374, 272, 390.f * frac, 7);
        ui.label(progress.status, 252, 345, 517, 28, 13.5f);
        if (!progress.detail.empty())
            ui.label(progress.detail, 252, 382, 517, 24, 12.f, kBlue);
        if (game.active != 0)
            ui.label(game.mods[game.active].info.name, 252, 414, 517, 22, 11.5f, kBlue);
        if (ui.back("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            cancelled = true;
        ui.end();
    }
    ImGui::GetStyle() = saved_style;
    ImGui::GetIO().ConfigFlags = flags;
    return !game.quit && !cancelled;
}

bool confirm_mismatch(Game& game, drivers::Renderer& gpu, const std::string& reason) {
    Screen ui(game, gpu);
    auto saved_style = ImGui::GetStyle();
    auto flags = ImGui::GetIO().ConfigFlags;
    style();
    bool decided = false;
    bool accept = false;
    while (!game.quit && !decided) {
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        ui.begin();
        ui.image("MainMenu/background_notice");
        ui.label("Gameplay files differ", 244, 310, 534, 28, 15.f, kGold, 0);
        auto* draw = ImGui::GetWindowDrawList();
        const auto pos = ui.point(268, 352);
        draw->AddText(ui.font, 12.5f * ui.scale, {pos.x + 1, pos.y + 1}, IM_COL32(0, 12, 38, 220),
                      reason.c_str(), nullptr, 488.f * ui.scale);
        draw->AddText(ui.font, 12.5f * ui.scale, pos, IM_COL32_WHITE, reason.c_str(), nullptr,
                      488.f * ui.scale);
        ui.label("Accept the risk and proceed anyway?", 244, 428, 534, 24, 13.f, kBlue, 0);
        if (ui.ok("Accept risk")) {
            accept = true;
            decided = true;
        }
        if (ui.back("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            accept = false;
            decided = true;
        }
        ui.end();
        if (!decided)
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    ImGui::GetStyle() = saved_style;
    ImGui::GetIO().ConfigFlags = flags;
    return !game.quit && accept;
}
} // namespace oe::game
