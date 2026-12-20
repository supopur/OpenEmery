#include "game.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <sstream>

namespace oe::game {
namespace {
constexpr auto kBlue = IM_COL32(185, 234, 255, 255);
constexpr auto kDim = IM_COL32(140, 170, 190, 255);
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
    const bool direct = game.page == Page::Direct;
    panel(hosting  ? "Multiplayer/createserver_bg"
          : direct ? "Multiplayer/matchmaking_directip_bg"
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
                      "_ov", "_cl", "_off"))
        game.page = Page::Network;
    label("Join Game", 385, 187, 135, 18, 11.5f,
          !hosting ? IM_COL32_WHITE : IM_COL32(215, 236, 250, 220), 0);

    if (sprite_button("##mp_tab_host", "Multiplayer/mp_server", 520, 186, 135, 37, true, hosting, "_off",
                      "_ov", "_cl", "_off"))
        game.page = Page::Host;
    label("Host Game", 520, 187, 135, 18, 11.5f,
          hosting ? IM_COL32_WHITE : IM_COL32(215, 236, 250, 220), 0);

    if (network_map >= game.maps.size())
        network_map = 0;

    // Compact frame padding and opaque background for inputs sitting inside baked-in PDA slots.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * scale, 1 * scale});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(8, 56, 104, 245));

    if (hosting) {
        // Visibility row (y = 260)
        if (sprite_button("##vis_l", "Multiplayer/matchmaking_mode_left", 350, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            advertise = !advertise;
        label(advertise ? "LAN server" : "Private server", 420, 260, 186, 20, 11.5f, IM_COL32_WHITE, 0);
        if (sprite_button("##vis_r", "Multiplayer/matchmaking_mode_right", 610, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            advertise = !advertise;

        // Three baked-in input rows: Name (286), Port (312), Blocked IPs (338).
        label("Name:", 200, 285, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 286, 195);
        input("##host_name", game.prefs.player, "Your name", 64);

        label("Port:", 200, 311, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 312, 195);
        input("##host_port", port, "42140", 5);

        label("Blocked IPs:", 200, 337, 200, 20, 11.5f, IM_COL32_WHITE, 1);
        at(413, 338, 195);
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

        label("Up to 4 players. Anyone who can reach the port can join.", 253, 425, 510, 20, 11.5f, kBlue,
              -1);
    } else {
        // Join mode switcher: LAN <-> Direct IP (y = 260).
        if (sprite_button("##jmode_l", "Multiplayer/matchmaking_mode_left", 400, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            game.page = direct ? Page::Network : Page::Direct;
        label(direct ? "Direct IP" : "LAN", 470, 260, 86, 20, 11.5f, IM_COL32_WHITE, 0);
        if (sprite_button("##jmode_r", "Multiplayer/matchmaking_mode_right", 560, 260, 66, 20, true, false,
                          "_off", "_ov", "_cl", "_off"))
            game.page = direct ? Page::Network : Page::Direct;

        if (direct) {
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

        label("Pin:", 510, 462, 115, 18, 11.5f, IM_COL32_WHITE, 1);
        at(628, 462, 156);
        input("##join_pin", pin, "Optional host pin", 64);
    }

    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    if (back()) {
        previous();
        return;
    }
    if (!ok(hosting ? "Create" : "Join", !game.prefs.player.empty() && (hosting || !address.empty())))
        return;
    std::vector<std::string> args{"--player", game.prefs.player};
    if (hosting) {
        args.insert(args.end(), {"--lan-host", "--port", port});
        if (!advertise)
            args.push_back("--no-discovery");
        if (challenge)
            args.push_back("--challenge");
        std::istringstream addresses(bans);
        for (std::string ip; std::getline(addresses, ip, ',');) {
            if (!ip.empty())
                args.insert(args.end(), {"--ban-ip", ip});
        }
    } else {
        args.insert(args.end(), {"--join", address});
        if (!pin.empty())
            args.insert(args.end(), {"--pin", pin});
    }
    game.play(game.maps[network_map], args);
}

bool lobby(Game& game, drivers::Renderer& gpu, net::Lobby& client, net::Lan& lan) {
    Screen ui(game, gpu);
    auto saved_style = ImGui::GetStyle();
    auto flags = ImGui::GetIO().ConfigFlags;
    style();
    char chat[257]{};
    bool leave = false, focus_chat = false;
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
        ui.begin();
        ui.panel("Multiplayer/lobby_bg", "Multiplayer");
        ui.label(room.challenge ? "Challenge" : "Endless Game", 398, 187, 364, 30, 13.5f);
        ui.label(game.loading_map, 398, 220, 364, 18, 11.5f, kBlue);
        ui.label("Player name", 253, 259, 300, 17, 11.5f, IM_COL32_WHITE, -1);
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
            ui.label(room.names[i] + suffix, 253, y, 300, 20, 12.f, IM_COL32_WHITE, -1);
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
            if (ui.ok("Start", all)) {
                if(auto start=client.start();!start){
                    game.message=start.error().message;
                    leave=true;
                }
            }
            if (ui.pda_button("Host details", 456, 507, 112, 22))
                ImGui::OpenPopup("Host details");
            if (ImGui::BeginPopup("Host details")) {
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
    return !game.quit && !leave;
}
} // namespace oe::game
