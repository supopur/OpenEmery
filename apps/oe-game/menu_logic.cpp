// What both interfaces of the menus share (MenuLogic, game.hpp). The network part is in internet.cpp.
#include "game.hpp"
#include "oe/codec/legacy/controls.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/server/mod_config.hpp"
#include "oe/vfs/path.hpp"
#include "sim_view.hpp"

#include <algorithm>

namespace oe::game {
namespace {
// The vehicles the deployment page may offer. The server refuses at the start what needs a target
// (server.cpp call_unit): units called to a target, and water bombers.
std::vector<const model::UnitEntry*> deployable(const model::UnitCatalog& catalog,
                                                const codec::legacy::FileReader& read) {
    std::vector<const model::UnitEntry*> out;
    for (const auto& u : catalog.units) {
        if (!u.vehicle || u.hidden || u.target_only || u.prototype.empty())
            continue;
        const auto data = codec::legacy::prototype_data(read, u.prototype);
        if (data.unit && data.unit->type == model::vehicle_type::kLf &&
            data.unit->mover_class == model::MoverClass::Airplane) {
            continue;
        }
        out.push_back(&u);
    }
    return out;
}
} // namespace

void MenuLogic::previous() {
    if (pending) {
        pending.reset();
        if (!listing)
            return;
    }
    if (!game.message.empty()) {
        game.message.clear();
        return;
    }
    switch (game.page) {
    case Page::Debriefing:
    case Page::Briefing:
        game.page = Page::Campaign;
        break;
    case Page::Home:
        game.page = Page::Quit;
        break;
    case Page::Host:
    case Page::Direct:
        join_mode = Joining::Lan;
        password.clear();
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

void MenuLogic::install_mod(const std::string& archive) {
    const fs::path folder = Game::user_mods_folder();
    if (folder.empty()) {
        install_note = "There is no folder to install mods into.";
        return;
    }
    install_note.clear();
    installing = std::async(std::launch::async, [file = path_of(archive), folder] {
        return codec::legacy::install_e4mod(file, folder);
    });
}

void MenuLogic::finish_install() {
    if (!installing.valid() || installing.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    const auto done = installing.get();
    if (!done) {
        install_note = "Not installed: " + done.error().message;
        return;
    }
    chosen = game.add_mod(done->folder);
    install_note = done->previous.empty() ? "Installed " + done->mod_name + "."
                                          : "Updated " + done->mod_name + "; the old copy is kept.";
}

void MenuLogic::refresh() {
    if (scan.valid())
        return;
    hosts.clear();
    address.clear();
    scan = std::async(std::launch::async, [] { return net::discover_lan(); });
}

void MenuLogic::default_network_map() {
    for (std::size_t i = 0; i < game.maps.size(); ++i) {
        const auto k = vfs::fold_case(game.maps[i]);
        if (k.starts_with("maps/multiplayer.")) {
            network_map = i;
            break;
        }
        if (k.starts_with("maps/freeplay."))
            network_map = i;
    }
}

void MenuLogic::take_folder(const std::string& folder) {
    if (game.page == Page::Setup) {
        game.discover(path_of(folder));
        if (game.page == Page::Home)
            game.save_preferences();
    } else if (game.page == Page::Mods) {
        // The answer of either dialog: a folder to add, or an archive to install.
        const fs::path answer = path_of(folder);
        std::error_code ec;
        if (fs::is_regular_file(answer, ec) && vfs::fold_case(utf8(answer.extension())) == ".e4mod") {
            if (!installing.valid())
                install_mod(folder);
        } else {
            chosen = game.add_mod(answer);
        }
    }
}

bool MenuLogic::internet() const {
    return game.page == Page::Host ? (hosting_mode == Hosting::Public || hosting_mode == Hosting::Private)
                                   : (join_mode == Joining::Public || join_mode == Joining::Code);
}

void MenuLogic::poll_network() {
    if (pending) {
        if (auto status = read_online(); !status) {
            game.message = status.error().message;
            pending.reset();
        }
    }
    if (scan.valid() && scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = scan.get();
        if (result)
            hosts = std::move(*result);
        else
            game.message = result.error().message;
    }
}

void MenuLogic::submit_network() {
    const bool hosting = game.page == Page::Host;
    if (!internet()) {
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
    } else if (join_mode == Joining::Code) {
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

model::ControlMap Game::key_map() const {
    model::ControlMap map = codec::legacy::default_controls();
    if (const auto xml = files.read("Specs/keys.xml")) {
        if (const auto own = codec::legacy::read_controls(*xml))
            map = *own;
    }
    return model::with_engine_keys(map);
}

void MenuLogic::reset_page() {
    auto& p = draft;
    Preferences fresh;
    if (tab == 0) {
        p.fullscreen = fresh.fullscreen;
        p.width = fresh.width;
        p.height = fresh.height;
        p.vsync = fresh.vsync;
        p.hud = fresh.hud;
        p.new_interface = fresh.new_interface;
        p.mod_interface.erase(game.mod_key(game.active));
        p.vehicle_pictures = fresh.vehicle_pictures;
        p.people_pictures = fresh.people_pictures;
        p.service_pictures = fresh.service_pictures;
        p.scale = fresh.scale;
        p.edge_scroll = fresh.edge_scroll;
        p.original_fire = fresh.original_fire;
        p.traffic = fresh.traffic;
        p.unstuck_vehicles = fresh.unstuck_vehicles;
        p.blue_lights_full_response = fresh.blue_lights_full_response;
        p.squad_always_run = fresh.squad_always_run;
        p.player = fresh.player;
    } else if (tab == 1) {
        p.graphics = fresh.graphics;
    } else if (tab == 2) {
        p.audio = fresh.audio;
        p.master = fresh.master;
        p.volume = fresh.volume;
        p.doppler = fresh.doppler;
    } else if (tab == kControlsTab) {
        p.keys.clear();
    } else if (tab == 4) {
        p.record = fresh.record;
        p.record_minutes = fresh.record_minutes;
    } else {
        for (auto& s : p.mod)
            s.value = s.def;
    }
}

bool MenuLogic::apply_settings() {
    const auto& p = draft;
    if (auto saved = render::save_graphics_settings(game.graphics_file, p.graphics); !saved) {
        game.message = saved.error().message;
        return false;
    }
    game.message.clear();
    server::save_mod_config(viewer::mod_settings_folder(), p.mod,
                            [&](const auto& msg) { game.message = msg; });
    if (!game.message.empty())
        return false;
    bool resize =
        p.fullscreen != game.prefs.fullscreen || p.width != game.prefs.width || p.height != game.prefs.height;
    game.prefs = p;
    if (!game.save_preferences())
        return false;
    if (resize)
        drivers::configure_window(*game.window, p.fullscreen, p.width, p.height);
    shader_trust.reset();
    return true;
}

void MenuLogic::begin_mission() {
    const auto& m = game.missions[mission];
    game.deployment.clear();
    if (m.deployment_budget <= 0) {
        game.operation = mission;
        game.play(m.map);
        return;
    }
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = game.files.read(path);
        if (!bytes)
            return std::nullopt;
        return std::move(*bytes);
    };
    deployment = codec::legacy::load_unit_catalog(game.files.list(), read, nullptr, m.index);
    deployment_choices = deployable(*deployment, read);
}
} // namespace oe::game
