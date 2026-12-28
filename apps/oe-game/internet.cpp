#include "game.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>

namespace oe::game {
namespace {
int number(const std::string& field) {
    int value = 0;
    const auto* end = field.data() + field.size();
    auto result = std::from_chars(field.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end ? value : 0;
}
} // namespace

std::size_t MenuLogic::find_map(const std::string& key) const {
    auto found = std::find_if(game.maps.begin(), game.maps.end(),
                              [&](const auto& name) { return vfs::fold_case(name) == key; });
    return static_cast<std::size_t>(found - game.maps.begin());
}

void MenuLogic::launch_network(std::string endpoint, std::string fingerprint) {
    std::vector<std::string> args{"--player", game.prefs.player};
    const bool online = bool(game.internet.helper);
    if (online)
        args.push_back("--online-bridge");
    if (game.page == Page::Host) {
        args.push_back("--lan-host");
        if (!online)
            args.insert(args.end(), {"--port", port});
        if (hosting_mode != Hosting::Lan)
            args.push_back("--no-discovery");
        if (challenge)
            args.push_back("--challenge");
        std::istringstream addresses(bans);
        for (std::string ip; std::getline(addresses, ip, ',');) {
            const auto first = ip.find_first_not_of(" \t");
            if (first != std::string::npos)
                args.insert(args.end(),
                            {"--ban-ip", ip.substr(first, ip.find_last_not_of(" \t") - first + 1)});
        }
    } else {
        args.insert(args.end(), {"--join", endpoint});
        if (!fingerprint.empty())
            args.insert(args.end(), {"--pin", fingerprint});
    }
    game.play(game.maps[network_map], args);
}

void MenuLogic::request_online(drivers::OnlineProcess::Fields request) {
    game.message.clear();
    listing = request.front() == "list";
    if (listing) {
        listed = false;
        rooms.clear();
        selected_room.clear();
    }
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    auto proc = drivers::OnlineProcess::start(request);
    if (proc)
        pending = std::move(*proc);
    else
        game.message = proc.error().message;
}

Result<void> MenuLogic::read_online() {
    if (std::chrono::steady_clock::now() > deadline)
        return make_error("Directory timed out. Try again.");
    while (pending) {
        auto response = pending->poll();
        if (!response)
            return response.error();
        if (!*response)
            return {};
        const auto& f = **response;
        if (listing && f[0] == "room" && f.size() == 9 && rooms.size() < 128) {
            rooms.push_back({f[1], f[2], f[3], f[4], f[8], number(f[5]), number(f[6]), f[7] == "true"});
        } else if (listing && f[0] == "done") {
            listed = true;
            pending.reset();
        } else if (!listing && f[0] == "host" && f.size() == 2 && game.page == Page::Host) {
            game.internet.helper = std::move(pending);
            game.internet.bridge = {f[1], password};
            launch_network();
        } else if (!listing && f[0] == "join" && f.size() == 7 && game.page != Page::Host) {
            if (number(f[5]) != net::kProtocolVersion)
                return make_error("The host uses a different game version.");
            auto map_index = find_map(f[4]);
            if (map_index == game.maps.size())
                return make_error("Map missing. Load the same mod as the host.");
            if (f[6] == "true" && password.empty())
                return make_error("This room needs a password.");
            network_map = map_index;
            game.internet.helper = std::move(pending);
            game.internet.bridge = {f[1], f[6] == "true" ? password : ""};
            launch_network(f[2], f[3]);
        } else
            return make_error("Unexpected internet helper response. Check the build.");
    }
    return {};
}

Result<void> Internet::update() {
    while (helper) {
        auto response = helper->poll();
        if (!response)
            return response.error();
        if (!*response)
            break;
        const auto& f = **response;
        if (f[0] == "registered" && f.size() == 2) {
            code = f[1];
            published = true;
            offline = false;
        } else if (f[0] == "offline") {
            offline = true;
            published = false;
        } else if (f[0] == "route" && f.size() == 2)
            route = f[1];
        else
            return make_error("Unexpected online status.");
    }
    return {};
}

void Internet::start_drain() {
    if (!helper || drain.joinable())
        return;
    drain = std::jthread([process = helper.get()](std::stop_token stop) {
        while (!stop.stop_requested()) {
            auto line = process->poll();
            if (!line)
                return;
            if (!*line)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
}

void Menu::browser() {
    if (sprite_button("##online_refresh", "Multiplayer/matchmaking_refresh", 660, 262, 109, 16, !pending,
                      false, "_off", "_ov", "_cl", "_off"))
        request_online({"list"});
    label("Refresh", 660, 261, 109, 17, 11.f);
    label("Public servers", 267, 284, 202, 17, 11.f);
    label("Map", 470, 284, 185, 17, 11.f);
    label("Players", 659, 284, 104, 17, 11.f);
    if (rooms.empty()) {
        const char* status = pending  ? "Contacting directory..."
                             : listed ? "No public games found"
                                      : "Could not load public games. Click Refresh to retry.";
        label(status, 260, 305, 505, 24, 12.f);
    } else {
        at(254, 304);
        ImGui::BeginChild("internet_rooms", {516 * scale, 98 * scale});
        for (const auto& room : rooms) {
            const bool version = room.protocol == net::kProtocolVersion;
            const bool installed = find_map(room.map) != game.maps.size();
            const bool full = room.players >= 4;
            const bool compatible = version && installed && !full;
            const float top = ImGui::GetCursorScreenPos().y;
            ImGui::BeginDisabled(!compatible);
            if (ImGui::Selectable(("##" + room.id).c_str(), room.id == selected_room, 0, {0, 20 * scale})) {
                if (selected_room != room.id)
                    password.clear();
                selected_room = room.id;
            }
            const auto color = compatible ? IM_COL32_WHITE : IM_COL32(162, 185, 206, 255);
            auto cell = [&](float x, float w, const std::string& text) {
                auto* draw = ImGui::GetWindowDrawList();
                const float left = point(x, 0).x;
                draw->PushClipRect({left, top}, {left + w * scale, top + 20 * scale}, true);
                draw->AddText(font, 12 * scale, {left, top + 3 * scale}, color, text.c_str());
                draw->PopClipRect();
            };
            cell(262, 203, (room.locked ? "[Locked] " : "") + room.name);
            cell(472, 190, room.map);
            cell(668, 81,
                 !version     ? "Version"
                 : !installed ? "No map"
                 : full       ? "Full"
                              : std::to_string(room.players) + "/4");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s\n%s\n%s\n%s", room.name.c_str(), room.map.c_str(), room.mods.c_str(),
                                  room.locked ? "Password required" : "Open");
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        auto it =
            std::find_if(rooms.begin(), rooms.end(), [&](const auto& r) { return r.id == selected_room; });
        if (it != rooms.end())
            label(it->mods + (it->locked ? "  /  Password required" : "  /  Open"), 260, 404, 494, 18, 11.5f);
    }
}
} // namespace oe::game
