#include "game.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <sstream>

namespace oe::game {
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
    const auto select_map = [&] {
        if (ImGui::BeginCombo("Map", game.maps[network_map].c_str())) {
            for (std::size_t i = 0; i < game.maps.size(); ++i)
                if (ImGui::Selectable(game.maps[i].c_str(), i == network_map))
                    network_map = i;
            ImGui::EndCombo();
        }
    };
    if (hosting || direct) {
        ImGui::GetWindowDrawList()->AddRectFilled(point(241, 245), point(786, 482), IM_COL32(0, 39, 76, 166),
                                                  3);
        label(hosting ? "Host Game" : "Join by address", 380, 187, 372, 35, 18);
        at(299, 254, 307);
        input("Player name", game.prefs.player, "Your name", 64);
        at(299, 288, 307);
        select_map();
        if (hosting) {
            at(299, 319, 125);
            input("Port", port, "42140", 5);
            at(523, 319);
            ImGui::Checkbox("Advertise on LAN", &advertise);
            at(299, 360);
            ImGui::Checkbox("Challenge mode", &challenge);
            at(299, 393, 307);
            input("Blocked IPs", bans, "Comma-separated addresses");
            label("Up to four players. Anyone who can reach the port can join.", 247, 442, 532, 32, 15);
        } else {
            at(299, 324, 307);
            input("Address", address, "host:42140");
            at(299, 363, 307);
            input("Fingerprint", pin, "Optional host pin", 64);
            label("Without a pin, the first connection trusts the network.", 250, 422, 528, 42, 15);
        }
    } else {
        at(394, 191);
        if (ImGui::Button("Host Game", {116 * scale, 29 * scale}))
            game.page = Page::Host;
        at(523, 191);
        if (ImGui::Button("Direct IP", {116 * scale, 29 * scale}))
            game.page = Page::Direct;
        at(652, 191);
        if (ImGui::Button("Refresh", {116 * scale, 29 * scale}))
            refresh();
        label("Local network", 250, 250, 522, 30, 17);
        at(248, 282);
        ImGui::BeginChild("rooms", {528 * scale, 103 * scale});
        if (hosts.empty())
            ImGui::TextWrapped("%s", scan.valid()
                                         ? "Searching for games..."
                                         : "No games found. Host a game or enter a direct IP address.");
        for (const auto& entry : hosts) {
            auto found = std::find_if(game.maps.begin(), game.maps.end(),
                                      [&](const auto& name) { return vfs::fold_case(name) == entry.map; });
            bool compatible = found != game.maps.end() && entry.protocol == net::kProtocolVersion;
            ImGui::BeginDisabled(!compatible);
            auto text = entry.endpoint + "    " + entry.map + (compatible ? "" : " (incompatible)");
            if (ImGui::Selectable(text.c_str(), entry.endpoint == address)) {
                if (address != entry.endpoint)
                    pin.clear();
                address = entry.endpoint;
                network_map = static_cast<std::size_t>(found - game.maps.begin());
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        at(300, 399, 301);
        input("Player name", game.prefs.player, "Your name", 64);
        at(300, 441, 301);
        input("Fingerprint", pin, "Optional host pin", 64);
    }
    if (back()) {
        previous();
        return;
    }
    if (!ok(hosting ? "Host Game" : "Join Game", !game.prefs.player.empty() && (hosting || !address.empty())))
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

bool lobby(Game& game, drivers::Renderer& gpu, net::GameClient& client, net::Lan& lan) {
    // The session has already joined. The server holds tick zero until it accepts Start.
    Screen ui(game, gpu);
    auto saved_style = ImGui::GetStyle();
    auto flags = ImGui::GetIO().ConfigFlags;
    style();
    char chat[257]{};
    bool leave = false, focus_chat = false;
    using Action = net::LobbyAction;
    auto send = [&](Action action, sim::PlayerId target = sim::kNoPlayer, std::string text = {}) {
        client.send(net::LobbyRequest{action, target, std::move(text)});
    };
    std::string last;
    while (!game.quit && !leave) {
        if (auto result = client.update(); !result) {
            game.message = result.error().message;
            leave = true;
            break;
        }
        auto& room = client.lobby();
        if (!room.active)
            break;
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        ui.begin();
        ui.panel("Multiplayer/lobby_bg", "Multiplayer");
        ui.label(room.challenge ? "Challenge" : "Endless Game", 385, 187, 382, 32, 17);
        ui.label(client.welcome().map, 389, 218, 380, 23, 14);
        ui.label("Player name", 258, 256, 275, 22, 15, IM_COL32_WHITE, true);
        ui.label("Ready", 545, 256, 100, 22, 15);
        bool ready = false, all = true;
        float y = 282;
        for (const auto& player : room.players) {
            bool me = player.id == client.player();
            if (me)
                ready = player.ready;
            all = all && player.ready;
            auto suffix = player.id == sim::kHostPlayer ? " (host)" : me ? " (you)" : "";
            ui.label(player.name + suffix, 258, y, 280, 20, 16, IM_COL32_WHITE, true);
            ui.image(player.ready ? "Multiplayer/lobby_ready_green" : "Multiplayer/lobby_ready_red", 587,
                     y + 2, 16, 16);
            if (client.host() && !me) {
                ui.at(665, y);
                if (ImGui::InvisibleButton(("kick" + std::to_string(player.id.value)).c_str(),
                                           {102 * ui.scale, 19 * ui.scale}))
                    send(Action::Kick, player.id);
                ui.image(ImGui::IsItemHovered() ? "Multiplayer/mp_kick_ov" : "Multiplayer/mp_kick_off", 665,
                         y + 3, 102, 14);
                ui.label("Kick", 665, y, 102, 19, 14);
            }
            y += 21;
        }
        ui.at(251, 373);
        ImGui::BeginChild("chat", {526 * ui.scale, 80 * ui.scale});
        for (auto& line : room.chat)
            ImGui::TextWrapped("%s", line.c_str());
        if (!room.chat.empty() && last != room.chat.back()) {
            last = room.chat.back();
            ImGui::SetScrollHereY(1);
        }
        ImGui::EndChild();
        ui.at(251, 455, 437);
        if (focus_chat) {
            ImGui::SetKeyboardFocusHere();
            focus_chat = false;
        }
        bool enter = ImGui::InputTextWithHint("##chat", "Message", chat, sizeof chat,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button("Send", {75 * ui.scale, 0}) || enter) && chat[0]) {
            send(Action::Chat, sim::kNoPlayer, chat);
            chat[0] = 0;
            focus_chat = true;
        }
        if (client.host()) {
            if (ui.ok("Start", all))
                send(Action::Start);
            ui.at(416, 507);
            if (ImGui::SmallButton("Host details"))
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
        } else if (ui.ok(ready ? "Not ready" : "Ready"))
            send(ready ? Action::Wait : Action::Ready);
        leave = ui.back("Leave") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        ui.end();
    }
    ImGui::GetStyle() = saved_style;
    ImGui::GetIO().ConfigFlags = flags;
    return !game.quit && !leave;
}
} // namespace oe::game
