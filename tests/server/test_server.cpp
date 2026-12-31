// The game server with clients over local connections (docs/multiplayer.md).

#include "oe/crash/script_errors.hpp"
#include "oe/codec/dialog.hpp"
#include "oe/model/ui.hpp"
#include "oe/net/client.hpp"
#include "oe/server/mod_config.hpp"
#include "oe/server/server.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace oe;

namespace {

struct Player {
    std::unique_ptr<net::GameClient> client;

    Player(server::GameServer& server, const char* name, bool host) {
        auto [mine, theirs] = net::make_local_connection();
        server.connect(std::move(theirs), host);
        client = std::make_unique<net::GameClient>(std::move(mine), name);
    }
    // The newest state the server sent (what the picture shows is a few ticks behind it).
    const sim::Snapshot& state() const { return *client->view().newest; }
};

// One tick, and everyone takes in what it sent.
void step(server::GameServer& server, std::initializer_list<Player*> players, int ticks = 1) {
    for (int i = 0; i < ticks; ++i) {
        server.step();
        for (Player* p : players) {
            REQUIRE(p->client->update());
        }
    }
}

Bytes whole(const net::SharedState& state) {
    Bytes out;
    net::write_shared(nullptr, state, out);
    return out;
}

// The client's copy is what the server sent, and its player parts are the player's own.
void check_replicated(server::GameServer& server, const Player& player) {
    const net::SharedState copy{player.state(), player.client->object_list()};
    CHECK(whole(copy) == whole(server.replicated()));
    CHECK(*copy.objects == *server.replicated().objects);
    sim::Snapshot own;
    server.simulation().write_player(player.client->player(), {}, own);
    CHECK(player.state().selected == own.selected);
    CHECK(player.state().groups == own.groups);
    CHECK(player.state().messages == own.messages);
    CHECK(player.state().camera_jump == own.camera_jump);
    REQUIRE(static_cast<bool>(player.state().script_ui) == static_cast<bool>(own.script_ui));
    if (own.script_ui) {
        CHECK(*player.state().script_ui == *own.script_ui);
    }
}

bool selected(const Player& p, sim::ObjectId id) {
    return std::binary_search(p.state().selected.begin(), p.state().selected.end(), id);
}

std::unique_ptr<server::GameServer> flat_server(const vfs::Vfs& vfs, sim::ControlPolicy policy) {
    server::ServerOptions options;
    options.map = "flat";
    options.scripts = false;
    options.money = 1000;
    options.policy = policy;
    options.log = [](const std::string&) {};
    auto server = server::GameServer::create(vfs, std::move(options));
    REQUIRE(server);
    return std::move(*server);
}

} // namespace

TEST_CASE("server: host selects the fire mode for every client, including late arrivals") {
    const vfs::Vfs vfs;
    for (bool original : {true, false}) {
        server::ServerOptions options;
        CHECK(options.original_fire);
        options.map = "flat";
        options.scripts = false;
        options.original_fire = original;
        auto created = server::GameServer::create(vfs, options);
        REQUIRE(created);
        auto& server = **created;
        Player host(server, "host", true);
        server.poll();
        REQUIRE(host.client->update());
        step(server, {&host});
        Player guest(server, "guest", false);
        server.poll();
        REQUIRE(guest.client->update());
        REQUIRE(guest.client->joined());
        CHECK(host.client->welcome().original_fire == original);
        CHECK(guest.client->welcome().original_fire == original);
    }
}

TEST_CASE("server: vehicle seats separate crew and transports and validate disembarkation") {
    const vfs::Vfs vfs;
    auto game = flat_server(vfs, sim::ControlPolicy::Owner);
    Player host(*game, "host", true), guest(*game, "guest", false);
    step(*game, {&host, &guest});
    auto& s = game->simulation();
    const auto spawn = [&](sim::ObjectKind kind) {
        const auto id = s.world().next_id();
        s.execute(sim::cmd::Spawn{kind, "", "", {}, 0, guest.client->player()});
        return id;
    };
    const auto van = spawn(sim::ObjectKind::Vehicle);
    const auto crew = spawn(sim::ObjectKind::Person);
    const auto suspect = spawn(sim::ObjectKind::Person);
    s.execute(sim::cmd::SetMaxPassengers{van, 6});
    s.execute(sim::cmd::SetMaxTransports{van, 4});
    s.execute(sim::cmd::AddPassenger{van, crew});
    s.execute(sim::cmd::AddTransport{van, suspect});
    step(*game, {&host, &guest});
    const net::RequestCommandBar request{{van}, 0};
    host.client->send(request);
    guest.client->send(request);
    step(*game, {&host, &guest});
    CHECK(host.client->command_bar().passengers.empty());
    const auto& bar = guest.client->command_bar();
    REQUIRE(bar.passengers.size() == 6);
    REQUIRE(bar.transports.size() == 4);
    CHECK(bar.passengers[0] == crew);
    CHECK_FALSE(bar.passengers[1]);
    CHECK(bar.transports[0] == suspect);
    CHECK_FALSE(bar.transports[1]);
    REQUIRE(guest.state().find(crew));
    CHECK((guest.state().find(crew)->flags & sim::kInVehicle) != 0);
    host.client->send(net::Disembark{van, crew});
    guest.client->send(net::Disembark{van, suspect});
    step(*game, {&host, &guest}, 30);
    CHECK(s.world().mover(crew)->vehicle == van);
    CHECK(s.world().mover(suspect)->vehicle == van);
    guest.client->send(net::Disembark{van, crew});
    step(*game, {&host, &guest}, 30);
    guest.client->send(request);
    step(*game, {&host, &guest});
    REQUIRE(bar.passengers.size() == 6);
    CHECK_FALSE(bar.passengers[0]);
    REQUIRE(bar.transports.size() == 4);
    CHECK(bar.transports[0] == suspect);

    // A mod can establish a carry link without the usual boarding sequence.
    // Only the linked occupant comes out, regardless of type or seat order.
    const auto patient = spawn(sim::ObjectKind::Person);
    s.execute(sim::cmd::AddPassenger{van, crew});
    s.execute(sim::cmd::AddTransport{van, patient});
    s.execute(sim::cmd::SetCarried{patient, crew, true});
    SUBCASE("a scripted exit of the patient alone breaks the carry") {
        s.execute(sim::cmd::LeaveVehicle{patient});
        step(*game, {&host, &guest});
        CHECK(s.world().mover(crew)->vehicle == van);
        CHECK_FALSE(s.world().mover(crew)->linked);
        CHECK_FALSE(s.world().mover(patient)->vehicle);
        CHECK((s.world().flags(s.world().slot(patient)) & sim::kCarried) == 0);
    }
    SUBCASE("the carrier leaves with the patient") {
        guest.client->send(net::Disembark{van, crew});
        step(*game, {&host, &guest});
        CHECK_FALSE(s.world().mover(crew)->vehicle);
        CHECK_FALSE(s.world().mover(patient)->vehicle);
        CHECK(s.world().mover(crew)->linked == patient);
        CHECK(s.world().mover(van)->transports == std::vector{suspect});
        CHECK(s.world().mover(suspect)->vehicle == van);
    }
}

TEST_CASE("server: two clients join and stay in step with it") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true), guest(*server, "guest", false);
    server->poll();
    REQUIRE(host.client->update());
    REQUIRE(guest.client->update());
    REQUIRE(host.client->joined());
    REQUIRE(guest.client->joined());
    CHECK(host.client->player() == sim::kHostPlayer);
    CHECK(guest.client->player() == sim::PlayerId{2});
    CHECK(host.client->host());
    CHECK_FALSE(guest.client->host());
    CHECK(guest.state().money == 1000);
    guest.client->command(sim::cmd::ReportCamera{{100, 200, 300}, {0, 0.6f, -0.8f}, {1, 0, 0}});
    step(*server, {&host, &guest});
    REQUIRE(host.client->cameras(host.state()).size() == 1);
    CHECK(host.client->cameras(host.state())[0].player == guest.client->player());
    CHECK(host.client->cameras(host.state())[0].name == "guest");
    CHECK(host.client->cameras(host.state())[0].eye.x == 100);
    CHECK(host.client->cameras(host.state())[0].up.x == 1);
    CHECK(guest.client->cameras(guest.state()).empty());

    host.client->game_command(
        sim::cmd::Spawn{sim::ObjectKind::Person, "", "a", {0, 0, 0}, 0, sim::kHostPlayer});
    host.client->game_command(
        sim::cmd::Spawn{sim::ObjectKind::Person, "", "b", {200, 0, 0}, 0, sim::PlayerId{2}});
    step(*server, {&host, &guest});
    REQUIRE(host.state().objects.size() == 2);
    const sim::ObjectId a = host.state().objects[0].id, b = host.state().objects[1].id;
    host.client->game_command(sim::cmd::SetCommandable{a, true});
    host.client->game_command(sim::cmd::SetCommandable{b, true});
    REQUIRE(guest.client->object(a));
    CHECK(guest.client->object(a)->name == "a");

    // Each player selects and groups for itself.
    host.client->command(sim::cmd::SetSelected{a, true});
    guest.client->command(sim::cmd::SetSelected{b, true});
    guest.client->command(sim::cmd::SetGroup{1, {b}});
    host.client->command(sim::cmd::MoveTo{a, {600, 0, 0}});
    guest.client->command(sim::cmd::MoveTo{b, {200, 600, 0}});
    step(*server, {&host, &guest}, 20);
    CHECK(selected(host, a));
    CHECK_FALSE(selected(host, b));
    CHECK(selected(guest, b));
    CHECK_FALSE(selected(guest, a));
    CHECK(guest.state().groups[0] == std::vector<sim::ObjectId>{b});
    CHECK(host.state().groups[0].empty());
    CHECK(host.state().find(a)->position.x > 50);
    CHECK(guest.state().find(b)->position.y > 50);
    check_replicated(*server, host);
    check_replicated(*server, guest);

    // What only the host may do is refused for others.
    guest.client->game_command(sim::cmd::SetMoney{9});
    guest.client->command(sim::cmd::SetGameSpeed{0});
    guest.client->control(net::ControlKind::Pause);
    step(*server, {&host, &guest}, 2);
    CHECK(guest.state().money == 1000);
    CHECK(guest.state().game_speed == 1);
    CHECK_FALSE(guest.client->paused());

    // Script data reaches both, without the private keys.
    const sim::DataOwner data_owner = sim::DataOwner::of(a);
    host.client->game_command(sim::cmd::SetDataPrivate{"t.secret"});
    host.client->game_command(sim::cmd::SetData{data_owner, "t.secret", sim::data_int(1)});
    host.client->game_command(sim::cmd::SetData{data_owner, "t.name", sim::data_string("alpha")});
    host.client->game_command(sim::cmd::AddData{data_owner, "t.count", 2});
    // A player may not write it.
    guest.client->command(sim::cmd::SetData{data_owner, "t.name", sim::data_string("guest")});
    step(*server, {&host, &guest}, 2);
    for (const Player* p : {&host, &guest}) {
        REQUIRE(p->state().data);
        const auto [first, last] = p->state().data->of(data_owner);
        REQUIRE(last - first == 2);
        CHECK(p->state().data->key_name(first[0].key) == "t.name");
        CHECK(first[0].value == sim::data_string("alpha"));
        CHECK(first[1].value == sim::data_int(2));
    }
    check_replicated(*server, guest);

    // A third joins a running game and gets the same state.
    Player late(*server, "late", false);
    step(*server, {&host, &guest, &late});
    REQUIRE(late.client->joined());
    CHECK(late.client->player() == sim::PlayerId{3});
    check_replicated(*server, late);
    REQUIRE(late.state().data);
    CHECK(*late.state().data == *host.state().data);
    check_replicated(*server, host);

    // Leaving drops the player's selection; the next one gets the number again.
    guest.client.reset();
    step(*server, {&host, &late});
    CHECK_FALSE(server->simulation().is_selected(b, sim::PlayerId{2}));
    Player next(*server, "next", false);
    step(*server, {&host, &late, &next});
    CHECK(next.client->player() == sim::PlayerId{2});
}

TEST_CASE("server: global and player data, and a player who leaves and rejoins") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true), guest(*server, "guest", false);
    step(*server, {&host, &guest});
    const sim::DataOwner game = sim::DataOwner::global();
    const sim::DataOwner one = sim::DataOwner::player(sim::kHostPlayer);
    const sim::DataOwner two = sim::DataOwner::player(sim::PlayerId{2});
    host.client->game_command(sim::cmd::SetDataPrivate{"t.secret"});
    host.client->game_command(sim::cmd::SetData{game, "t.secret", sim::data_int(1)});
    host.client->game_command(sim::cmd::AddData{game, "t.count", 1});
    host.client->game_command(sim::cmd::AddData{game, "t.count", 1});
    host.client->game_command(sim::cmd::SetData{one, "t.name", sim::data_string("alpha")});
    host.client->game_command(sim::cmd::SetData{two, "t.name", sim::data_string("bravo")});
    host.client->game_command(sim::cmd::SetData{two, "t.secret", sim::data_int(2)});
    // A player may not write its own values either.
    guest.client->command(sim::cmd::SetData{two, "t.name", sim::data_string("guest")});
    step(*server, {&host, &guest}, 2);

    // The one value of an owner that a client sees.
    const auto only = [](const Player& p, sim::DataOwner owner) {
        REQUIRE(p.state().data);
        const auto [first, last] = p.state().data->of(owner);
        REQUIRE(last - first == 1);
        return first->value;
    };
    for (const Player* p : {&host, &guest}) {
        CHECK(only(*p, game) == sim::data_int(2));
        CHECK(only(*p, one) == sim::data_string("alpha"));
        CHECK(only(*p, two) == sim::data_string("bravo"));
    }
    check_replicated(*server, guest);

    // The leaver's values stay, and so its number is not given to somebody else.
    guest.client.reset();
    step(*server, {&host});
    CHECK(server->simulation().world().data().size(two) == 2);
    Player other(*server, "other", false);
    step(*server, {&host, &other});
    CHECK(other.client->player() == sim::PlayerId{3});
    CHECK(only(other, two) == sim::data_string("bravo"));

    // The same name gets the number, and with it the values, back.
    Player back(*server, "guest", false);
    step(*server, {&host, &other, &back});
    CHECK(back.client->player() == sim::PlayerId{2});
    CHECK(only(back, two) == sim::data_string("bravo"));
    CHECK(server->simulation().world().data().size(two) == 2);
    check_replicated(*server, back);

    // A number that holds nothing is reused as before.
    other.client.reset();
    step(*server, {&host, &back});
    Player next(*server, "next", false);
    step(*server, {&host, &back, &next});
    CHECK(next.client->player() == sim::PlayerId{3});
}

TEST_CASE("server: overlapping notice numbers and navigator reports are private to each player") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true), guest(*server, "guest", false);
    step(*server, {&host, &guest});
    auto& ui = server->simulation().script_presentation();
    auto& local = ui.player(host.client->player());
    auto& remote = ui.player(guest.client->player());
    local.navigator.notice_id = remote.navigator.notice_id = 1;
    local.navigator.notice = "Local";
    remote.navigator.notice = "Remote";
    step(*server, {&host, &guest});
    REQUIRE(host.client->navigator().notice == "Local");
    REQUIRE(guest.client->navigator().notice == "Remote");

    net::NavigatorReport reply;
    reply.answered_notice = 1;
    reply.accepted = true;
    reply.selected_vehicle = "RW";
    reply.mouse_x = 88;
    guest.client->send(reply);
    step(*server, {&host, &guest});
    CHECK(host.client->navigator().notice == "Local");
    CHECK(host.client->navigator().selected_vehicle.empty());
    CHECK(local.mouse_x == 0);
    CHECK(guest.client->navigator().notice.empty());
    CHECK(guest.client->navigator().notice_ok);
    CHECK(guest.client->navigator().selected_vehicle == "RW");
    CHECK(remote.mouse_x == 88);
}

TEST_CASE("server: each client gets its own and everybody's script interface") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true), guest(*server, "guest", false);
    step(*server, {&host, &guest});
    const auto make = [&](std::uint32_t parent, model::WidgetKind kind, const char* text, sim::PlayerId who) {
        const std::uint32_t id = server->simulation().world().script_ui().next_id();
        model::Widget w;
        w.kind = kind;
        w.text = text;
        host.client->game_command(sim::cmd::CreateWidget{0, parent, "", 0, who, {}, std::move(w)});
        step(*server, {&host, &guest});
        return id;
    };
    const auto shared = make(0, model::WidgetKind::Panel, "All", {});
    const auto box = make(shared, model::WidgetKind::Checkbox, "Sirens", {});
    const auto mine = make(0, model::WidgetKind::Panel, "Guest", sim::PlayerId{2});
    const auto button = make(mine, model::WidgetKind::Button, "Go", sim::PlayerId{2});

    const auto ids = [](const Player& p) {
        std::vector<std::uint32_t> out;
        if (p.state().script_ui) {
            for (const model::Widget& w : p.state().script_ui->widgets) {
                out.push_back(w.id);
            }
        }
        return out;
    };
    CHECK(ids(host) == std::vector<std::uint32_t>{shared, box});
    CHECK(ids(guest) == std::vector<std::uint32_t>{shared, box, mine, button});
    check_replicated(*server, host);
    check_replicated(*server, guest);

    // A tick on the shared panel is seen by both; the host cannot press what only the guest sees.
    guest.client->command(sim::cmd::UiInput{box, model::UiInputKind::Toggle, 1});
    host.client->command(sim::cmd::UiInput{button, model::UiInputKind::Click, 0});
    step(*server, {&host, &guest});
    REQUIRE(host.state().script_ui);
    CHECK(host.state().script_ui->widgets.at(1).checked);
    CHECK(guest.state().script_ui->widgets.at(1).checked);

    // A player may not change or make elements itself.
    guest.client->command(sim::cmd::SetWidget{shared, model::WidgetProperty::Text, 0, 0, "mine"});
    guest.client->command(sim::cmd::DestroyWidget{shared, 0});
    step(*server, {&host, &guest});
    CHECK(host.state().script_ui->widgets.at(0).text == "All");

    // One who joins later gets everybody's, with the state they are in.
    Player late(*server, "late", false);
    step(*server, {&host, &guest, &late});
    CHECK(ids(late) == std::vector<std::uint32_t>{shared, box});
    CHECK(late.state().script_ui->widgets.at(1).checked);
    check_replicated(*server, late);

    host.client->game_command(sim::cmd::DestroyWidget{shared, 0});
    step(*server, {&host, &guest, &late});
    CHECK(ids(host).empty());
    CHECK(ids(guest) == std::vector<std::uint32_t>{mine, button});
    check_replicated(*server, guest);
}

TEST_CASE("server: a menu that pauses stops the game for one player only, never in multiplayer") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true);
    step(*server, {&host});
    model::Widget w;
    w.kind = model::WidgetKind::Panel;
    w.text = "Management";
    w.pause = true;
    host.client->game_command(sim::cmd::CreateWidget{0, 0, "", 0, {}, {}, std::move(w)});
    step(*server, {&host}, 3);
    CHECK(server->simulation().menu_paused());
    const std::uint64_t stopped = server->simulation().tick_count();
    step(*server, {&host}, 5);
    CHECK(server->simulation().tick_count() == stopped);

    // A second player joins: the game runs for both.
    Player guest(*server, "guest", false);
    step(*server, {&host, &guest}, 3);
    CHECK_FALSE(server->simulation().menu_paused());
    CHECK(server->simulation().tick_count() > stopped);

    // It leaves: the menu stops the game again.
    guest.client.reset();
    step(*server, {&host}, 3);
    CHECK(server->simulation().menu_paused());
}

TEST_CASE("server: every client gets the host's saved mod settings") {
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "oe_server_config_test";
    fs::remove_all(temp);
    fs::create_directories(temp / "mymod");
    fs::create_directories(temp / "saved");
    {
        std::ofstream out(temp / "mymod" / "oeconfig.toml", std::ios::binary);
        out << "[[setting]]\nkey = \"m.count\"\ntype = \"int\"\ndefault = 4\nmax = 9\n";
    }
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(temp / "mymod");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    std::string log;
    const auto make = [&] {
        server::ServerOptions options;
        options.map = "flat";
        options.scripts = false;
        options.log = [&log](const std::string& text) { log += text + "\n"; };
        options.config_dir = temp / "saved";
        auto server = server::GameServer::create(vfs, std::move(options));
        REQUIRE(server);
        return std::move(*server);
    };
    const auto count = [](const Player& p) {
        REQUIRE(p.state().config);
        REQUIRE(p.state().config->settings.size() == 2);
        return p.state().config->settings[1].value.integer;
    };
    {
        auto server = make();
        Player host(*server, "host", true), guest(*server, "guest", false);
        step(*server, {&host, &guest});
        CHECK(count(host) == 4);
        CHECK(count(guest) == 4);
        CHECK_FALSE(fs::exists(temp / "saved" / "mymod.toml"));
        check_replicated(*server, guest);
    }
    {
        // What the options page saves before the next game.
        auto settings = server::load_mod_config(vfs, temp / "saved", [](const std::string&) {});
        REQUIRE(settings.size() == 2);
        CHECK(settings[0].key == "oe.park_on_shoulders");
        CHECK(settings[0].value.integer == 1);
        settings[0].value.integer = 0;
        settings[1].value.integer = 7;
        server::save_mod_config(temp / "saved", settings, [](const std::string&) {});
        CHECK(fs::exists(temp / "saved" / "mymod.toml"));
        auto server = make();
        Player host(*server, "host", true), guest(*server, "guest", false);
        step(*server, {&host, &guest});
        CHECK(host.state().config->settings[0].value.integer == 0);
        CHECK(count(host) == 7);
        CHECK(count(guest) == 7);
    }
    {
        std::ofstream out(temp / "saved" / "mymod.toml", std::ios::binary | std::ios::trunc);
        out << "[values]\n\"m.count\" = \"many\"\n";
    }
    log.clear();
    {
        auto server = make();
        Player host(*server, "host", true);
        step(*server, {&host});
        CHECK(count(host) == 4);
        CHECK(log.find("does not fit") != std::string::npos);
    }
    fs::remove_all(temp);
}

TEST_CASE("server: errors of a mod's scripts are collected with their code, for one game") {
    namespace fs = std::filesystem;
    const fs::path mod = fs::temp_directory_path() / "oe_server_script_errors_test" / "mymod";
    fs::remove_all(mod);
    fs::create_directories(mod / "Scripts" / "Game" / "Command");
    fs::create_directories(mod / "Scripts" / "OpenEmery");
    std::ofstream(mod / "Scripts" / "Game" / "Command" / "Broken.script")
        << "object Broken : CommandScript\n{\n\tBroken()\n\t{\n\t\tNotThere(1);\n\t}\n};\n";
    std::ofstream(mod / "Scripts" / "OpenEmery" / "start.script")
        << "bool OnLoad()\n{\n\tGameObject *car = 0;\n\tcar->SetName(\"x\");\n\treturn true;\n}\n";
    const auto start = [](const vfs::Vfs& vfs) {
        server::ServerOptions options;
        options.map = "flat";
        options.log = [](const std::string&) {};
        return server::GameServer::create(vfs, std::move(options)).ok();
    };
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(mod);
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    REQUIRE(start(vfs));
    CHECK(crash::script_error_count() == 2);
    const auto errors = crash::script_errors();
    REQUIRE(errors.list().size() == 2);
    CHECK(errors.list()[0].line == 5);
    CHECK(errors.list()[0].text.starts_with("Function NotThere"));
    REQUIRE(errors.list()[0].code.lines.size() == 7);
    CHECK(errors.list()[0].code.lines[4] == "        NotThere(1);");
    CHECK(errors.list()[1].line == 4);
    CHECK(errors.list()[1].running == "OnLoad");
    REQUIRE(start(vfs::Vfs{})); // the next game begins without them
    CHECK(crash::script_error_count() == 0);
    fs::remove_all(mod.parent_path());
}

TEST_CASE("server: command scripts read the game's texts while they load, and every button shows") {
    // KH's alarm board (FOXAlarmMenuFIRE*.script) gives each vehicle's button its own group,
    // read from a game text in the command's constructor. Without the texts while the scripts
    // loaded, every button of a station shared one group and the bar showed one per station.
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "oe_server_strings_test";
    fs::remove_all(temp);
    const fs::path mod = temp / "mymod";
    fs::create_directories(mod / "Specs");
    fs::create_directories(mod / "Strings");
    fs::create_directories(mod / "Scripts" / "Game" / "Command");
    const auto write = [](const fs::path& path, const char* text) {
        std::ofstream out(path, std::ios::binary);
        out << text;
    };
    write(mod / "Specs" / "metastrings.xml", R"(<meta><file name="mod:Strings/slots.xml"/></meta>)");
    write(mod / "Strings" / "slots.xml",
          R"(<strings><string name="A_int">7</string><string name="B_int">12</string></strings>)");
    std::string script;
    const char* names[] = {"AlarmA", "AlarmB", "AlarmC", "AlarmD", "AlarmE", "AlarmF", "AlarmG"};
    for (int i = 0; i < 7; ++i) {
        // A and B take their group from the texts (12352, 12357); the rest have their own, after
        // them (the bar is sorted by group), and with them the bar has more than a row.
        const std::string group =
            i < 2 ? std::string("Math::atoi(number) + 12345") : std::to_string(12360 + i);
        const std::string key = i == 1 ? "B_int" : "A_int";
        script += std::string("object ") + names[i] + " : CommandScript\n{\n\t" + names[i] +
                  "()\n\t{\n\t\tchar number[3];\n\t\tGame::GetGameString(\"" + key +
                  "\", number, 3);\n\t\tSetGroupID(" + group +
                  ");\n\t\tSetGroupLeader(true);\n\t\tSetRestrictions(RESTRICT_SELFEXECUTE);\n\t}\n"
                  "\tbool CheckTarget(GameObject *Caller, Actor *Target, int childID) { return true; }\n"
                  "\tvoid PushActions(GameObject *Caller, Actor *Target, int childID) { }\n};\n";
    }
    write(mod / "Scripts" / "Game" / "Command" / "alarm.script", script.c_str());

    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(mod);
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    server::ServerOptions options;
    options.map = "flat";
    options.policy = sim::ControlPolicy::Shared;
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    server::GameServer& server = **created;
    Player host(server, "host", true);
    step(server, {&host});
    host.client->game_command(
        sim::cmd::Spawn{sim::ObjectKind::Person, "", "desk", {0, 0, 0}, 0, sim::kHostPlayer});
    step(server, {&host});
    REQUIRE_FALSE(host.state().objects.empty());
    const sim::ObjectId desk = host.state().objects.front().id;
    host.client->game_command(sim::cmd::SetCommandable{desk, true});
    for (const char* name : names) {
        host.client->game_command(sim::cmd::AssignCommand{desk, name});
    }
    step(server, {&host});
    host.client->send(net::RequestCommandBar{{desk}, 0});
    step(server, {&host});
    std::vector<std::string> shown;
    for (const auto& b : host.client->command_bar().buttons) {
        shown.push_back(b.name);
    }
    CHECK(shown == std::vector<std::string>(std::begin(names), std::end(names)));
    fs::remove_all(temp);
}

TEST_CASE("server: the target highlight names exactly the objects the command's CheckTarget accepts") {
    // A medic's Treat takes persons that carry the flag "Hurt". The server answers a client's
    // RequestTargets with those near the centre, nearest first, and never the medic itself.
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "oe_server_targets_test";
    fs::remove_all(temp);
    const fs::path mod = temp / "mymod";
    fs::create_directories(mod / "Scripts" / "Game" / "Command");
    {
        std::ofstream out(mod / "Scripts" / "Game" / "Command" / "treat.script", std::ios::binary);
        out << "object Treat : CommandScript\n{\n\tTreat() { SetValidTargets(ACTOR_PERSON); SetSelfClickActivation(true); }\n"
               "\tbool CheckTarget(GameObject *Caller, Actor *Target, int childID)\n\t{\n"
               "\t\tGameObject obj(Target);\n\t\treturn obj.HasCommand(\"Hurt\");\n\t}\n"
               "\tvoid PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->AssignCommand(\"Treated\"); }\n};\n";
        out << "object Poke : CommandScript\n{\n\tPoke() { SetValidTargets(ACTOR_PERSON); }\n"
               "\tbool CheckTarget(GameObject *Caller, Actor *Target, int childID)\n\t{\n"
               "\t\tGameObject obj(Target);\n\t\treturn obj.HasCommand(\"Hurt\");\n\t}\n"
               "\tvoid PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->AssignCommand(\"Poked\"); }\n};\n";
    }
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(mod);
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    server::ServerOptions options;
    options.map = "flat";
    options.policy = sim::ControlPolicy::Shared;
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    server::GameServer& server = **created;
    Player host(server, "host", true);
    step(server, {&host});
    // One at a time, so that each id is the world's next.
    const auto spawn = [&](sim::ObjectKind kind, const char* name, float x, bool hurt) {
        const sim::ObjectId id = server.simulation().world().next_id();
        host.client->game_command(sim::cmd::Spawn{kind, "", name, {x, 0, 0}, 0, sim::kHostPlayer});
        step(server, {&host});
        REQUIRE(server.simulation().world().exists(id));
        if (hurt) {
            host.client->game_command(sim::cmd::AssignCommand{id, "Hurt"});
        }
        return id;
    };
    using K = sim::ObjectKind;
    const sim::ObjectId medic = spawn(K::Person, "medic", 0, true);
    const sim::ObjectId hurt = spawn(K::Person, "hurt", 500, true);
    const sim::ObjectId fine = spawn(K::Person, "fine", 300, false);
    const sim::ObjectId car = spawn(K::Vehicle, "car", 200, true);
    const sim::ObjectId hurt2 = spawn(K::Person, "hurt2", 1500, true);
    const sim::ObjectId far = spawn(K::Person, "far", 30000, true);
    host.client->game_command(sim::cmd::SetCommandable{medic, true});
    host.client->game_command(sim::cmd::AssignCommand{medic, "Treat"});
    step(server, {&host});
    (void)fine;
    (void)car;
    (void)far;

    host.client->send(net::RequestTargets{5, {medic}, "Treat", {0, 0, 0}, 4000, 0});
    step(server, {&host});
    REQUIRE(host.client->targets_serial() == 1);
    CHECK(host.client->targets().serial == 5);
    CHECK(host.client->targets().command == "Treat");
    CHECK(host.client->targets().objects == std::vector<sim::ObjectId>{hurt, hurt2});

    // Always an answer: a radius over the limit is cut to it (`far` stays out), a command the
    // unit lacks or no unit gives an empty list.
    host.client->send(net::RequestTargets{6, {medic}, "Treat", {0, 0, 0}, 1e9f, 0});
    step(server, {&host});
    CHECK(host.client->targets().serial == 6);
    CHECK(host.client->targets().objects == std::vector<sim::ObjectId>{hurt, hurt2});
    host.client->send(net::RequestTargets{7, {medic}, "Heal", {0, 0, 0}, 4000, 0});
    step(server, {&host});
    CHECK(host.client->targets().serial == 7);
    CHECK(host.client->targets().objects.empty());
    host.client->send(net::RequestTargets{8, {}, "Treat", {0, 0, 0}, 4000, 0});
    step(server, {&host});
    CHECK(host.client->targets_serial() == 4);
    CHECK(host.client->targets().serial == 8);
    CHECK(host.client->targets().objects.empty());
    // Only the medic has Treat and only `fine` has Poke: nothing in common, so each unit runs
    // its own default. Once both have Treat, pointer and order agree on the shared one.
    host.client->game_command(sim::cmd::SetCommandable{fine, true});
    host.client->game_command(sim::cmd::AssignCommand{fine, "Poke"});
    step(server, {&host});
    const std::vector<sim::ObjectId> pair{medic, fine};
    const net::Click patient{hurt, {500, 0, 0}, false, {}, {}};
    host.client->send(net::RequestPointer{pair, "", patient, 0});
    host.client->send(net::Order{pair, "", patient, false, 0});
    step(server, {&host});
    CHECK(host.client->pointer().valid);
    const auto marked = [&](sim::ObjectId id, const char* mark) {
        const auto& w = server.simulation().world();
        return w.find_command(w.slot(id), mark) != nullptr;
    };
    const auto treated = [&](sim::ObjectId id) { return marked(id, "Treated"); };
    CHECK(treated(medic));
    CHECK(marked(fine, "Poked"));
    CHECK_FALSE(treated(fine));
    CHECK_FALSE(marked(medic, "Poked"));
    (void)host.client->take_order_results();
    host.client->game_command(sim::cmd::RemoveCommand{medic, "Treated"});
    host.client->game_command(sim::cmd::AssignCommand{fine, "Treat"});
    step(server, {&host});
    const net::Click self{fine, {300, 0, 0}, false, {}, {}};
    host.client->send(net::RequestPointer{pair, "", self, 0});
    host.client->send(net::Order{pair, "", self, false, 0});
    step(server, {&host});
    CHECK(host.client->pointer().valid);
    CHECK(host.client->pointer().label == "Treat");
    const auto results = host.client->take_order_results();
    REQUIRE(results.size() == 1);
    CHECK(results.front().activate == "Treat");
    CHECK(results.front().selection == pair);
    CHECK_FALSE(treated(medic));
    CHECK_FALSE(treated(fine));
    host.client->send(net::Order{pair, "Treat", patient, false, 0});
    step(server, {&host});
    CHECK(treated(medic));
    CHECK(treated(fine));
    // A unit named several times gets the order once.
    (void)host.client->take_order_results();
    host.client->send(net::Order{{medic, medic, medic}, "Treat", patient, false, 0});
    step(server, {&host});
    const auto once = host.client->take_order_results();
    REQUIRE(once.size() == 1);
    CHECK(once.front().deselect == std::vector<sim::ObjectId>{medic});
    fs::remove_all(temp);
}

TEST_CASE("server: with the owner policy a player commands only its own units") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Owner);
    Player host(*server, "host", true), guest(*server, "guest", false);
    step(*server, {&host, &guest});
    host.client->game_command(
        sim::cmd::Spawn{sim::ObjectKind::Person, "", "a", {0, 0, 0}, 0, sim::kHostPlayer});
    step(*server, {&host, &guest});
    const sim::ObjectId a = host.state().objects.front().id;
    host.client->game_command(sim::cmd::SetCommandable{a, true});

    // Whatever issuer the client writes, the command is the connection's player's.
    guest.client->send(net::SendCommand{false, {sim::kHostPlayer, sim::cmd::MoveTo{a, {900, 0, 0}}}});
    step(*server, {&host, &guest});
    const auto& events = guest.state().events;
    CHECK(std::any_of(events.begin(), events.end(), [](const sim::Event& e) {
        const auto* rejected = std::get_if<sim::event::CommandRejected>(&e);
        return rejected && rejected->issuer == sim::PlayerId{2};
    }));
    step(*server, {&host, &guest}, 10);
    CHECK(host.state().find(a)->position.x == doctest::Approx(0));
    CHECK_FALSE(server->simulation().may_command(sim::PlayerId{2}, a));
    CHECK(server->simulation().may_command(sim::kHostPlayer, a));
    host.client->command(sim::cmd::SetSelected{a, true});
    host.client->command(sim::cmd::SetGroup{1, {a}});
    guest.client->command(sim::cmd::SetGroup{1, {a}});
    step(*server, {&host, &guest});
    CHECK(selected(host, a));
    CHECK(host.state().groups[0] == std::vector{a});
    CHECK(guest.state().groups[0].empty());
    host.client->game_command(sim::cmd::SetOwner{a, guest.client->player()});
    step(*server, {&host, &guest});
    CHECK_FALSE(selected(host, a));
    CHECK(host.state().groups[0].empty());
    CHECK(server->simulation().may_command(guest.client->player(), a));
}

TEST_CASE("server: frozen control teams authorize orders across sixteen seats") {
    const vfs::Vfs vfs;
    server::ServerOptions options;
    options.map = "flat";
    options.scripts = false;
    options.max_players = 16;
    options.multiplayer = true;
    options.policy = sim::ControlPolicy::Owner;
    options.teams.resize(16);
    options.teams[4] = options.teams[15] = 2;
    CHECK_FALSE(server::GameServer::create(vfs, options)); // open seats may be recycled
    options.lobby.emplace();
    for (unsigned i = 2; i < 16; ++i) options.lobby->push_back(std::to_string(i));
    CHECK_FALSE(server::GameServer::create(vfs, options)); // missing a frozen identity
    options.lobby->push_back("2");
    CHECK_FALSE(server::GameServer::create(vfs, options)); // duplicate identity
    options.lobby->back() = "16";
    options.teams[0] = 17;
    CHECK_FALSE(server::GameServer::create(vfs, options));
    options.teams[0] = 0;
    auto created = server::GameServer::create(vfs, options);
    REQUIRE(created);
    auto& game = (*created)->simulation();
    const sim::PlayerId owner{16}, partner{5}, outsider{6};
    const auto unit = game.world().next_id();
    game.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "team unit", {}, 0, owner});
    game.execute(sim::cmd::SetCommandable{unit, true});
    CHECK(game.may_command(owner, unit));
    CHECK(game.may_command(partner, unit));
    CHECK_FALSE(game.may_command(outsider, unit));
    CHECK_FALSE(game.may_command(sim::kHostPlayer, unit));
    CHECK_FALSE(game.may_command(sim::kNoPlayer, unit));
    CHECK_FALSE(game.may_command(sim::PlayerId{64}, unit));
    for (const auto issuer : {partner, outsider}) {
        game.execute(sim::CommandMessage{issuer, sim::cmd::SetSelected{unit, true}});
        game.execute(sim::CommandMessage{issuer, sim::cmd::SetGroup{1, {unit}}});
    }
    sim::Snapshot view;
    game.write_player(outsider, {}, view);
    CHECK(view.selected.empty());
    CHECK(view.groups[0].empty());
    game.write_player(partner, {}, view);
    CHECK(view.selected == std::vector{unit});
    CHECK(view.groups[0] == std::vector{unit});
    game.execute(sim::cmd::SetOwner{unit, partner});
    game.write_player(partner, {}, view);
    CHECK(view.selected == std::vector{unit});
    CHECK(view.groups[0] == std::vector{unit});
    game.execute(sim::cmd::SetOwner{unit, owner});
    game.write_player(partner, {}, view);
    CHECK(view.selected == std::vector{unit});
    CHECK(view.groups[0] == std::vector{unit});
    game.execute(sim::cmd::SetOwner{unit, outsider});
    CHECK_FALSE(game.may_command(partner, unit));
    CHECK_FALSE(game.may_command(sim::kHostPlayer, unit)); // zeroes are private
    CHECK(game.may_command(outsider, unit));
    game.write_player(partner, {}, view);
    CHECK(view.selected.empty());
    CHECK(view.groups[0].empty());
    game.execute(sim::cmd::SetOwner{unit, sim::kNoPlayer});
    CHECK_FALSE(game.may_command(outsider, unit));
}

TEST_CASE("server: the host pauses and steps the server's clock") {
    const vfs::Vfs vfs;
    auto server = flat_server(vfs, sim::ControlPolicy::Shared);
    Player host(*server, "host", true);
    server->poll();
    REQUIRE(host.client->update());
    host.client->control(net::ControlKind::Pause);
    server->start();
    const auto wait_for = [&](auto&& done) {
        for (int i = 0; i < 400; ++i) {
            REQUIRE(host.client->update());
            if (done()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    REQUIRE(wait_for([&] { return host.client->paused(); }));
    const std::uint64_t tick = host.state().tick;
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    REQUIRE(host.client->update());
    CHECK(host.state().tick == tick);
    host.client->control(net::ControlKind::Step);
    REQUIRE(wait_for([&] { return host.state().tick == tick + 1; }));
    host.client->control(net::ControlKind::TimeScale, 10);
    host.client->control(net::ControlKind::Resume);
    REQUIRE(wait_for([&] { return host.state().tick > tick + 20; }));
    CHECK(host.client->time_scale() == doctest::Approx(10));
    CHECK(host.client->view().alpha >= 0);
    CHECK(host.client->view().alpha <= 1.5f); // a late state is extrapolated for half a tick at most
    server->stop();
    server->stop(); // twice is fine
}

TEST_CASE("server: a free play game keeps two clients in step" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) {
        game /= "Data";
    }
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = "Maps/freeplay.e4m";
    options.traffic = true;
    options.money = 100000;
    options.time_of_day = 22 * 3600.0f;
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    server::GameServer& server = **created;
    Player host(server, "host", true), guest(server, "guest", false);
    server.poll();
    REQUIRE(host.client->update());
    REQUIRE(guest.client->update());
    REQUIRE(host.client->joined());
    CHECK_FALSE(host.client->welcome().burnables.empty());
    CHECK(host.client->objects().size() > 100);
    check_replicated(server, guest);

    // A squad on the road, at night, with its blue lights on; a house on fire; a bought unit.
    host.client->send(net::SpawnSquad{{0, 0, 0}, false, false, false, {}});
    step(server, {&host, &guest});
    REQUIRE(host.client->squad().labels.size() == 7);
    const auto unit = [&](std::string_view label) {
        for (const auto& [name, id] : host.client->squad().labels) {
            if (name == label) {
                return id;
            }
        }
        return sim::ObjectId{};
    };
    const sim::ObjectId engine = unit("squad_tlf"), medic = unit("squad_pm1");
    const Vec3 start = host.state().find(engine)->position;
    host.client->command(sim::cmd::SetSelected{engine, true});
    guest.client->command(sim::cmd::SetSelected{medic, true});
    host.client->game_command(sim::cmd::SetLight{engine, sim::LightKind::Blue, 1});
    host.client->send(net::RequestCommandBar{{engine}, 0});
    host.client->send(
        net::Order{{engine}, "", {{}, {start.x + 3000, start.y, start.z}, false, {}, {}}, false, 0});
    for (const net::Burnable& b : host.client->welcome().burnables) {
        if (b.object && b.kind == sim::ObjectKind::House) {
            host.client->game_command(sim::cmd::Ignite{b.object, sim::kNoFire, 0});
            break;
        }
    }
    step(server, {&host, &guest}, 40);
    CHECK_FALSE(host.client->command_bar().buttons.empty());
    CHECK_FALSE(host.client->take_order_results().empty());
    CHECK_FALSE(guest.state().fire_emitters.empty());
    CHECK_FALSE(guest.state().lights.empty());
    CHECK(selected(host, engine));
    CHECK_FALSE(selected(guest, engine));
    const Vec3 now = guest.state().find(engine)->position;
    CHECK(std::hypot(now.x - start.x, now.y - start.y) > 100);
    for (int i = 0; i < 5; ++i) {
        step(server, {&host, &guest}, 20);
        check_replicated(server, host);
        check_replicated(server, guest);
    }
}

TEST_CASE("server: a mod's siren command reaches every client as a looping sound" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    const std::filesystem::path mod = game.parent_path().parent_path() / "mods" / "Kralovske Hradiste mod";
    if (std::filesystem::is_directory(game / "Data")) {
        game /= "Data";
    }
    if (!std::filesystem::exists(mod)) {
        MESSAGE("skipped, mod not found: ", mod.string());
        return;
    }
    vfs::Vfs vfs;
    for (const auto& [name, folder] : {std::pair{"base", game}, std::pair{"mod1", mod}}) {
        auto mount = vfs::DirectoryMount::open(folder);
        REQUIRE(mount);
        vfs.add_mount(name, std::move(*mount));
    }
    server::ServerOptions options;
    options.map = "flat";
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    server::GameServer& server = **created;
    Player host(server, "host", true), guest(server, "guest", false);
    step(server, {&host, &guest});
    host.client->game_command(sim::cmd::Spawn{sim::ObjectKind::Vehicle,
                                              "mod:Prototypes/Vehicles/__ Polizei/DP_50_01.e4p", "P_1",
                                              {0, 0, 0}, 0, sim::kHostPlayer});
    step(server, {&host, &guest});
    REQUIRE(host.state().objects.size() == 1);
    const sim::ObjectId car = host.state().objects.front().id;
    host.client->game_command(sim::cmd::AssignCommand{car, "VCmdSiren"});
    host.client->game_command(sim::cmd::SetLight{car, sim::LightKind::Blue, 1});
    // The player orders it on the vehicle itself, as its button does.
    host.client->send(net::Order{{car}, "VCmdSiren", {}, true, 0});
    step(server, {&host, &guest}, 4);
    const auto looping = [](const Player& p) {
        return std::any_of(p.state().sounds.begin(), p.state().sounds.end(),
                           [](const sim::ScriptSound& s) { return s.loop; });
    };
    CHECK(looping(host));
    CHECK(looping(guest));
    CHECK_FALSE(guest.state().lights.empty());
    check_replicated(server, guest);
}

namespace {

std::unique_ptr<server::GameServer> mod_server(vfs::Vfs& vfs, const std::filesystem::path& mod_dir,
                                               const char* map, bool multiplayer,
                                               std::vector<std::string>* errors,
                                               std::uint32_t seed, bool traffic = false) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data"))
        game /= "Data";
    auto base = vfs::DirectoryMount::open(game);
    auto mod = vfs::DirectoryMount::open(mod_dir);
    REQUIRE(base);
    REQUIRE(mod);
    vfs.add_mount("base", std::move(*base));
    vfs.add_mount("mod", std::move(*mod));
    server::ServerOptions options;
    options.random_seed = seed;
    options.traffic = traffic;
    options.map = map;
    options.multiplayer = multiplayer;
    if (multiplayer) options.policy = sim::ControlPolicy::Owner;
    options.log = [errors](const std::string& message) {
        if (errors && (message.starts_with("script error:") ||
                       message.find("refused for unit") != std::string::npos)) {
            errors->push_back(message);
        }
    };
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    return std::move(*created);
}

std::unique_ptr<server::GameServer> freeplay_mod(vfs::Vfs& vfs, const char* mod_dir, bool multiplayer = true,
                                                 std::vector<std::string>* errors = nullptr,
                                                 std::uint32_t seed = 0) {
    return mod_server(vfs, mod_dir, multiplayer ? "Maps/multiplayer.e4m" : "Maps/freeplay.e4m",
                      multiplayer, errors, seed);
}

std::filesystem::path montana_dir() {
    const auto* game = std::getenv("OE_GAME_DIR");
    if (!game) return {};
    const auto* mods = std::getenv("OE_MODS_DIR");
    const auto root = mods ? std::filesystem::path(mods)
                           : std::filesystem::path(game).parent_path().parent_path() / "mods";
    for (const char* name : {"Montana", "Montana Mod 2.5 Public"}) {
        const auto dir = root / name;
        if (std::filesystem::exists(dir / "Maps/00_missionscript_freeplay.e4m")) return dir;
    }
    return {};
}

const model::Widget& dialog_widget(const Player& host, std::string_view dialog) {
    CAPTURE(dialog);
    REQUIRE(host.state().script_ui);
    const auto& widgets = host.state().script_ui->widgets;
    const auto panel = std::ranges::find_if(widgets, [&](const model::Widget& w) {
        return w.kind == model::WidgetKind::Dialog && w.icon.ends_with(dialog);
    });
    REQUIRE(panel != widgets.end());
    return *panel;
}

void dialog_click(vfs::Vfs& files, server::GameServer& game, Player& host,
                  std::string_view dialog, std::string_view button) {
    CAPTURE(button);
    const auto& panel = dialog_widget(host, dialog);
    const auto read = [&](std::string_view path) -> std::optional<Bytes> {
        auto bytes = files.read(path);
        if (!bytes) return {};
        return std::move(*bytes);
    };
    const auto layout = codec::load_dialog(panel.icon, read);
    REQUIRE(layout);
    int node = -1;
    const auto find = [&](auto& visit, const model::UiElement& e) -> bool {
        ++node;
        if (e.id == button) return true;
        for (const auto& child : e.children)
            if (visit(visit, child)) return true;
        return false;
    };
    REQUIRE(find(find, layout->dialog.root));
    host.client->command(sim::cmd::UiInput{panel.id, model::UiInputKind::Click, node});
    step(game, {&host}, 2);
}

void montana_incident(vfs::Vfs& files, server::GameServer& game, Player& host, int type, int difficulty, int id) {
    const auto police = game.simulation().world().find_by_name("police_station_controlpanel");
    REQUIRE(police);
    host.client->send(net::Order{{police}, "DebugScript", {}, true, 0});
    step(game, {&host}, 2);
    const auto click = [&](std::string_view button) {
        dialog_click(files, game, host, "DebugMenu.xml", button);
    };
    for (int i = 0; i < type; ++i) click("btnDebugCallTypeUp");
    for (int i = 0; i < difficulty; ++i) click("btnDebugCallDifficultyUp");
    for (int i = 0; i < id; ++i) click("btnSubEventUp");
    click("btnOkDebug");
}
} // namespace

TEST_CASE("server: Stuttgart incident buttons dispatch the Wache 2 group to the scene" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_STUTTGART_DIR"))) {
    vfs::Vfs files;
    std::vector<std::string> errors;
    auto game = mod_server(files, std::getenv("OE_STUTTGART_DIR"), "Maps/stuttgart.e4m", false, &errors, 42);
    Player host(*game, "host", true);
    step(*game, {&host});
    auto& s = game->simulation();
    const auto& world = s.world();
    const auto dispo = world.find_by_name("dispo");
    REQUIRE(dispo);
    // The first call arrives after 10 to 14 simulation seconds.
    for (int i = 0; i < 600 && s.time() < 16; ++i) s.tick();
    step(*game, {&host}, 2);
    const auto hidden = [&](std::string_view dialog, std::string_view id) {
        return std::ranges::any_of(dialog_widget(host, dialog).items, [&](const auto& item) {
            return item.text == id && (item.user & model::kDialogHidden);
        });
    };
    const auto click = [&](std::string_view dialog, std::string_view button) {
        dialog_click(files, *game, host, dialog, button);
    };
    REQUIRE_FALSE(hidden("GuiCMD.xml", "list0"));
    const auto before = host.state().camera_jump;
    click("GuiCMD.xml", "b_camfly0");
    CHECK(host.state().camera_jump == before + 1);
    click("GuiCMD.xml", "bmeldung0");
    REQUIRE(selected(host, dispo));
    REQUIRE(hidden("GuiAlarm.xml", "alarm_fw"));

    // Right-clicking the ground runs the dispatcher's default command.
    net::Click target;
    target.position = {250, 300, 0};
    host.client->send(net::Order{host.state().selected, "", target});
    step(*game, {&host}, 2);
    const auto marker = world.find_by_name("target");
    REQUIRE(marker);
    CHECK(world.position(world.slot(marker)).x == target.position.x);
    CHECK(world.position(world.slot(marker)).y == target.position.y);
    for (int i = 0; i < 30; ++i) s.tick();
    step(*game, {&host}, 2);
    REQUIRE_FALSE(hidden("GuiAlarm.xml", "alarm_fw"));
    click("GuiAlarm.xml", "lz2");
    click("GuiAlarm.xml", "setalarm");
    step(*game, {&host}, 4);
    CHECK(hidden("GuiAlarm.xml", "alarm_fw"));
    // The mission tags each vehicle with the selected incident's target ID.
    const auto incident = world.user_data(world.slot(marker));
    REQUIRE(incident > 0);
    std::vector<sim::ObjectId> units;
    for (const char* name : {"2101", "2331", "2441", "2442"}) {
        const auto unit = world.find_by_name(name);
        REQUIRE(unit);
        CHECK(world.user_data(world.slot(unit)) == incident);
        units.push_back(unit);
    }

    // Let the crew board and the convoy drive. This click is inside a blocked
    // area, so the units have to stop around it, each in a different place.
    std::vector<float> response_speed(units.size());
    for (int tick = 0; tick < static_cast<int>(100 / s.dt()); ++tick) {
        s.tick();
        bool done = true;
        for (std::size_t i = 0; i < units.size(); ++i) {
            const auto* mover = world.mover(units[i]);
            REQUIRE(mover);
            if (!mover->actions.empty()) {
                const auto& action = mover->actions.front();
                if (action.type == sim::Action::Type::Move && sim::distance_xy(action.target, target.position) < 1)
                    response_speed[i] = mover->params.max_speed;
                done = false;
            }
            // Empty queues are normal while the crew walks to the station.
            if (response_speed[i] == 0) done = false;
        }
        if (done) break;
    }
    for (std::size_t i = 0; i < units.size(); ++i) {
        const auto slot = world.slot(units[i]);
        CAPTURE(world.name(slot));
        CHECK(response_speed[i] == doctest::Approx(i == 0 ? 700.f : 650.f));
        CHECK(world.mover(units[i])->actions.empty());
        CHECK(sim::distance_xy(world.position(slot), target.position) < 1500);
    }
    CHECK(errors.empty());
}

TEST_CASE("server: Montana stages police incidents through its mission and debug menu" *
          doctest::skip(montana_dir().empty())) {
    vfs::Vfs files;
    std::vector<std::string> errors;
    auto game = mod_server(files, montana_dir(), "Maps/00_missionscript_freeplay.e4m", false, &errors, 43);
    Player host(*game, "host", true);
    auto& s = game->simulation();
    const auto& world = s.world();
    step(*game, {&host}, 6);
    SUBCASE("hostage taking") {
        montana_incident(files, *game, host, 3, 2, 3);
        REQUIRE(s.has_mission_objective("OBJECTIVE_NEGOTIATE"));
        sim::ObjectId hostage, suspect;
        for (const auto& person : s.persons().all()) {
            if (person.message_group == "Witness_Hostage") hostage = person.id;
            if (person.role == sim::PersonRole::Gangster &&
                person.behaviour == static_cast<int>(sim::GangsterBehaviour::GuardHostage))
                suspect = person.id;
        }
        REQUIRE(hostage);
        REQUIRE(suspect);
        REQUIRE(world.mover(hostage));
        REQUIRE(world.mover(suspect));
        const auto house = world.mover(hostage)->house;
        REQUIRE(house);
        for (int tick = 0; tick < static_cast<int>(15 / s.dt()) && !world.mover(suspect)->house; ++tick)
            s.tick();
        REQUIRE(world.mover(suspect)->house == house);
        sim::Snapshot view;
        s.write_snapshot(view);
        for (const auto id : {suspect, hostage}) {
            REQUIRE(view.find(id));
            CHECK((view.find(id)->flags & sim::kHidden) != 0);
        }
    }
    SUBCASE("burglarized house") {
        montana_incident(files, *game, host, 3, 0, 2);
        REQUIRE(s.has_mission_objective("OBJECTIVE_SEARCH_BLDG2"));
        sim::ObjectId house;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.find_command(slot, "DummyBuildingSearchPolice") &&
                world.find_command(slot, "DummyIsCalloutObj")) house = world.id(slot);
        }
        REQUIRE(house);
        const auto marker = world.find_by_name(std::to_string(house.value) + "_searchBuildingLoadDummy");
        REQUIRE(marker);
        const auto at = world.position(world.slot(house));
        const auto origin = world.position(world.slot(marker));
        CHECK(origin.x == doctest::Approx(at.x));
        CHECK(origin.y == doctest::Approx(at.y));
        CHECK((world.flags(world.slot(marker)) & sim::kHidden) != 0);
        sim::Snapshot view;
        s.write_snapshot(view);
        int staged = 0;
        for (const auto& person : s.persons().all()) {
            const auto slot = world.slot(person.id);
            if (person.role != sim::PersonRole::Gangster ||
                world.user_data(slot) != static_cast<int>(house.value)) continue;
            ++staged;
            REQUIRE(view.find(person.id));
            CHECK((view.find(person.id)->flags & sim::kHidden) != 0);
            CHECK((world.flags(slot) & sim::kUnplaced) != 0);
        }
        CHECK(staged >= 1);
        CHECK(staged <= 3);
    }
}

TEST_CASE("server: Montana dispatches an engineer and clears the electric box call" *
          doctest::skip(montana_dir().empty())) {
    vfs::Vfs files;
    std::vector<std::string> errors;
    auto game = mod_server(files, montana_dir(), "Maps/00_missionscript_freeplay.e4m", false, &errors, 42);
    Player host(*game, "host", true);
    auto& s = game->simulation();
    const auto& world = s.world();
    // Mission initialization runs before the first navigator report.
    step(*game, {&host}, 6);
    const auto click = [&](std::string_view dialog, std::string_view button) {
        dialog_click(files, *game, host, dialog, button);
    };
    const auto dispatch = [&](const char* button, const char* name) {
        CAPTURE(name);
        click("VehicleMenuButtons.xml", button);
        const auto id = world.find_by_name(name);
        REQUIRE(id);
        REQUIRE(selected(host, id));
        return id;
    };
    dispatch("btnOpenVehicleMenuFD", "mpfd_dispatcher");
    dispatch("btnOpenVehicleMenuEMS", "ems_dispatcher");
    dispatch("btnOpenVehicleMenuPD", "mppd_dispatcher");
    montana_incident(files, *game, host, 4, 0, 1); // technical incident 1
    REQUIRE(s.has_mission_objective("OBJECTIVE_EBOX"));
    const auto sparks = world.find_by_name("eBoxParticle");
    REQUIRE(sparks);
    const sim::ObjectId box{static_cast<std::uint32_t>(world.user_data(world.slot(sparks)))};
    REQUIRE(world.exists(box));
    const auto position = world.position(world.slot(box));
    const auto tec = dispatch("btnOpenVehicleMenuTEC", "tec_dispatcher");
    net::Click ground{};
    ground.position = position;
    host.client->send(net::Order{{tec}, "PcmdCallEngineer", ground});
    step(*game, {&host}, 2);
    const auto van = world.find_by_name("EngineerTruck01");
    REQUIRE(world.mover(van));
    REQUIRE(world.mover(van)->passengers.size() == 1);
    const auto engineer = world.mover(van)->passengers.front();
    // Wait for the mod's dispatched truck to reach the scene before unloading.
    const auto arrived = [&] {
        const auto at = world.position(world.slot(van));
        return !(world.flags(world.slot(van)) & (sim::kHidden | sim::kUnplaced)) &&
               std::hypot(position.x - at.x, position.y - at.y) < 1000;
    };
    for (int i = 0; i < static_cast<int>(120 / s.dt()) && !arrived(); ++i) s.tick();
    REQUIRE(arrived());
    host.client->send(net::Order{{van}, "EmptyCar", {}, true, 0});
    step(*game, {&host}, 2);
    for (int i = 0; i < 100 && world.mover(engineer)->vehicle; ++i) s.tick();
    REQUIRE_FALSE(world.mover(engineer)->vehicle);
    net::Click target{};
    target.scenery = true;
    target.position = target.floor = position;
    target.target = sparks;
    target.behind = {box};
    host.client->send(net::Order{{engineer}, "", target});
    step(*game, {&host}, 2);
    const auto& actions = world.mover(engineer)->actions;
    REQUIRE(std::ranges::any_of(actions, [&](const sim::Action& a) {
        return a.type == sim::Action::Type::Order && a.mode == static_cast<unsigned>(sim::OrderKind::Use) &&
               a.other == box;
    }));
    const auto working = [&] {
        const auto& queue = world.mover(engineer)->actions;
        return !queue.empty() && queue.front().type == sim::Action::Type::Order &&
               queue.front().mode == static_cast<unsigned>(sim::OrderKind::Use) && queue.front().phase == 1;
    };
    for (int i = 0; i < static_cast<int>(30 / s.dt()) && !working(); ++i) s.tick();
    REQUIRE(working());
    const auto started = s.time();
    while (working() && s.time() - started < 17) s.tick();
    CHECK(s.time() - started == doctest::Approx(15).epsilon(0.02));
    // The mission checks the objective on a separate interval timer.
    for (int i = 0; i < static_cast<int>(10 / s.dt()) && s.has_mission_objective("OBJECTIVE_EBOX"); ++i)
        s.tick();
    for (const auto& error : errors) MESSAGE(error);
    CHECK(errors.empty());
    CHECK_FALSE(s.has_mission_objective("OBJECTIVE_EBOX"));
    CHECK_FALSE(world.exists(sparks));
    CHECK((s.object_flags(box) & 4u) == 0);
    CHECK_FALSE(world.find_command(world.slot(box), "DummyIsCalloutObj"));
}

TEST_CASE("server: DSI siren switches on the selected vehicle and the arrow dispatches a staffed van" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_DSI_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = mod_server(vfs, std::getenv("OE_DSI_DIR"), "Maps/SOM_Base.e4m", false, &errors, 42);
    Player host(*game, "host", true);
    step(*game, {&host});
    auto& s = game->simulation();
    const auto& world = s.world();
    const auto van = world.find_by_name("ATV01");
    const auto officer = world.find_by_name("ATP01");
    REQUIRE(van);
    REQUIRE(officer);
    REQUIRE(s.selectable_by(host.client->player(), van));
    REQUIRE(s.selectable_by(host.client->player(), officer));
    const auto click = [&](const char* dialog, int node) {
        REQUIRE(host.state().script_ui);
        const auto& widgets = host.state().script_ui->widgets;
        const auto panel = std::find_if(widgets.begin(), widgets.end(), [&](const model::Widget& w) {
            return w.kind == model::WidgetKind::Dialog && w.icon.ends_with(dialog);
        });
        REQUIRE(panel != widgets.end());
        host.client->command(sim::cmd::UiInput{panel->id, model::UiInputKind::Click, node});
        step(*game, {&host}, 2);
    };
    host.client->command(sim::cmd::SetSelected{van, true});
    step(*game, {&host});
    REQUIRE(selected(host, van));
    click("H-ECU.xml", 1);
    CHECK(world.find_command(world.slot(van), "DummyHasSiren"));
    CHECK(world.find_command(world.slot(van), "Dummy_Lights"));
    click("H-ECU.xml", 1);
    CHECK_FALSE(world.find_command(world.slot(van), "DummyHasSiren"));

    // Wait for the alert. Clicking the arrow before any unit is ready gives a hint.
    while (s.time() < 31) s.tick();
    step(*game, {&host});
    click("ChangeMap.xml", 2);
    CHECK(std::any_of(s.messages().begin(), s.messages().end(), [](const auto& m) {
        return m.text.find("at least 1 vehicle") != std::string::npos;
    }));
    net::Click target;
    target.target = van;
    target.position = world.position(world.slot(van));
    host.client->send(net::Order{{officer}, "EnterCar", target, false, 0});
    step(*game, {&host});
    for (int i = 0; i < 500 && world.mover(van)->passengers.empty(); ++i) s.tick();
    for (const auto& error : errors) FAIL_CHECK(error);
    REQUIRE_FALSE(world.mover(van)->passengers.empty());
    host.client->send(net::Order{{van}, "VCMDGetReady", {}, true, 0});
    step(*game, {&host}, 2);
    click("ChangeMap.xml", 2);
    for (int i = 0; i < 60 && !game->map_change_pending(); ++i) game->step();
    REQUIRE(game->map_change_pending());
    auto map = game->advance_map();
    REQUIRE(map);
    CHECK(map->find("SOM_Mission") != std::string::npos);
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: DDR rally recruit survives idle time and reaches the speaker" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_DDR_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = mod_server(vfs, std::getenv("OE_DDR_DIR"), "Maps/tut/t03.e4m", false, &errors, 42, true);
    Player host(*game, "host", true);
    step(*game, {&host});
    auto& s = game->simulation();
    const auto& world = s.world();
    REQUIRE(host.state().script_ui);
    const auto& widgets = host.state().script_ui->widgets;
    const auto dialog = std::find_if(widgets.begin(), widgets.end(), [](const auto& w) {
        return w.kind == model::WidgetKind::Dialog;
    });
    REQUIRE(dialog != widgets.end());
    host.client->command(sim::cmd::UiInput{dialog->id, model::UiInputKind::Click, 2});
    step(*game, {&host});
    for (int i = 0; i < 180; ++i) s.tick();

    // Pick a passerby on the street west of the patrol, outside the rally.
    sim::ObjectId officer{}, civilian{};
    for (const auto& m : world.movers()) {
        const auto pos = world.position(m.slot);
        if (!officer && world.find_command(m.slot, "PCmdRecruit")) officer = m.id;
        if (m.traffic && !m.vehicle_like() && pos.x < -5000 && pos.y < -4000) civilian = m.id;
    }
    REQUIRE(officer);
    REQUIRE(civilian);
    REQUIRE(s.money() == 100);
    net::Click target;
    target.target = civilian;
    target.position = world.position(world.slot(civilian));
    host.client->send(net::Order{{officer}, "PCmdRecruit", target, false, 0});
    step(*game, {&host});
    for (int i = 0; i < 1200 && s.money() != 0; ++i) s.tick();
    REQUIRE(s.money() == 0);
    for (int i = 0; i < 100; ++i) s.tick();
    REQUIRE(world.exists(civilian));
    REQUIRE(s.selectable_by(host.client->player(), civilian));
    REQUIRE(world.find_command(world.slot(civilian), "MoveTo"));

    net::Click speaker;
    speaker.position = {1100, -2480, world.position(world.slot(officer)).z};
    host.client->send(net::Order{{civilian}, "MoveTo", speaker, false, 0});
    step(*game, {&host});
    for (int i = 0; i < 1200 && !s.has_mission_objective("DDRMOD_T03_Maruders"); ++i) s.tick();
    CHECK(world.exists(civilian));
    CHECK(s.has_mission_objective("DDRMOD_T03_Maruders"));
    CHECK(s.has_mission_objective("DDRMOD_T03_Bus"));
    CHECK_FALSE(s.has_mission_objective("DDRMOD_T03_Stop"));
    CHECK(errors.empty());
}

TEST_CASE("server: DDR medical tutorial releases the camera and hands control to the worker" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_DDR_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = mod_server(vfs, std::getenv("OE_DDR_DIR"), "Maps/tut/t02.e4m", false, &errors, 42);
    Player host(*game, "host", true);
    step(*game, {&host});
    auto& s = game->simulation();
    REQUIRE(s.mission_status().cutscene);
    REQUIRE(s.mission_status().black_bars);

    SUBCASE("watch the medical introduction") {
        while (s.mission_status().cutscene && s.time() < 130) s.tick();
    }
    SUBCASE("skip using the tutorial dialog") {
        REQUIRE(host.state().script_ui);
        const auto& widgets = host.state().script_ui->widgets;
        const auto dialog = std::find_if(widgets.begin(), widgets.end(), [](const auto& w) {
            return w.kind == model::WidgetKind::Dialog;
        });
        REQUIRE(dialog != widgets.end());
        host.client->command(sim::cmd::UiInput{dialog->id, model::UiInputKind::Click, 2});
        step(*game, {&host}, 2);
    }
    REQUIRE_FALSE(s.mission_status().cutscene);
    // Both paths start a second, slow-motion cutscene at the construction site.
    for (int i = 0; i < 220 && !s.mission_status().cutscene; ++i) s.tick();
    REQUIRE(s.mission_status().cutscene);
    CHECK(s.mission_status().black_bars);
    for (int i = 0; i < 220 && !s.has_mission_objective("DDRMOD_T02_Blocked"); ++i) s.tick();
    REQUIRE(s.has_mission_objective("DDRMOD_T02_Blocked"));
    for (int i = 0; i < 80; ++i) s.tick();
    step(*game, {&host}, 2);
    CHECK_FALSE(host.state().mission.black_bars);
    CHECK_FALSE(host.state().script_camera.cutscene);
    CHECK(host.state().script_camera.locks == 0);
    CHECK(s.game_speed() == doctest::Approx(1));
    const auto worker = s.world().find_by_name("ctrl_worker");
    REQUIRE(worker);
    host.client->command(sim::cmd::SetSelected{worker, true});
    step(*game, {&host}, 3);
    CHECK(selected(host, worker));
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: DDR firefighting tutorial hands control to the player before the first injury" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_DDR_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = mod_server(vfs, std::getenv("OE_DDR_DIR"), "Maps/tut/t01.e4m", false, &errors, 42);
    Player host(*game, "host", true);
    step(*game, {&host});
    auto& s = game->simulation();
    const auto& world = s.world();
    REQUIRE(s.mission_status().cutscene);
    REQUIRE(s.mission_status().black_bars);
    REQUIRE(s.fire().num_burning_objects() > 0);
    for (const auto* name : {"fw_lf", "fw_tlf"}) {
        const auto* truck = world.mover(world.find_by_name(name));
        REQUIRE(truck);
        CHECK(truck->passengers.size() == 5);
    }

    SUBCASE("watch the whole introduction") {
        int vehicles = 0, people = 0;
        sim::ObjectId previous{};
        // Run the long presentation without serializing every frame.
        while (s.mission_status().cutscene && s.time() < 180) {
            s.tick();
            if (s.tick_count() % 10 != 0) continue;
            const auto unit = world.find_by_name("newV_or_P");
            if (unit && unit != previous) {
                previous = unit;
                const auto kind = world.kind(world.slot(unit));
                if (kind == sim::ObjectKind::Vehicle) ++vehicles;
                if (kind == sim::ObjectKind::Person) ++people;
            }
        }
        CHECK(vehicles == 4);
        CHECK(people == 5);
        // The script spells the key differently from the language table.
        CHECK(std::any_of(s.messages().begin(), s.messages().end(), [](const auto& m) {
            return m.text.starts_with("LF16");
        }));
    }
    SUBCASE("skip using the tutorial dialog") {
        REQUIRE(host.state().script_ui);
        const auto& widgets = host.state().script_ui->widgets;
        const auto dialog = std::find_if(widgets.begin(), widgets.end(), [](const model::Widget& w) {
            return w.kind == model::WidgetKind::Dialog;
        });
        REQUIRE(dialog != widgets.end());
        host.client->command(sim::cmd::UiInput{dialog->id, model::UiInputKind::Click, 2});
    }
    step(*game, {&host}, 2);
    REQUIRE(s.mission_status().result == sim::MissionResult::Running);
    CHECK_FALSE(s.mission_status().cutscene);
    CHECK_FALSE(s.mission_status().black_bars);
    CHECK(s.mission_counter("Injured Persons") == 0);
    REQUIRE(s.has_mission_objective("DDRMOD_T01_Wave"));

    const auto woman = world.find_by_name("p_wave");
    REQUIRE(woman);
    const auto* visible = host.state().find(woman);
    REQUIRE(visible);
    CHECK((visible->flags & sim::kPublicSelection) != 0);
    CHECK((visible->flags & (sim::kCommandable | sim::kHidden | sim::kNotSelectable)) == 0);
    REQUIRE(s.selectable_by(host.client->player(), woman));
    const auto bystander = world.find_by_name("p_inside");
    REQUIRE(bystander);
    CHECK_FALSE(s.selectable_by(host.client->player(), bystander));
    host.client->command(sim::cmd::SetSelected{woman, true});
    step(*game, {&host}, 25);
    REQUIRE(selected(host, woman));
    CHECK_FALSE(s.has_mission_objective("DDRMOD_T01_Wave"));
    CHECK(s.has_mission_objective("DDRMOD_Secure"));
    REQUIRE(s.has_mission_objective("DDRMOD_Alarm"));

    net::Click phone;
    phone.target = world.find_by_name("tBox");
    REQUIRE(phone.target);
    phone.position = world.position(world.slot(phone.target));
    host.client->send(net::Order{{woman}, "PCmdTele", phone, false, 0});
    step(*game, {&host});
    const auto deadline = s.time() + 40;
    while (!s.has_mission_objective("DDRMOD_Extinguish") && s.time() < deadline) s.tick();
    CHECK(s.has_mission_objective("DDRMOD_Extinguish"));
    const auto engine = world.find_by_name("fw_lf");
    REQUIRE(engine);
    CHECK((world.flags(world.slot(engine)) & sim::kHidden) == 0);
    REQUIRE(world.mover(engine));
    REQUIRE_FALSE(world.mover(engine)->actions.empty());
    const auto arrival = s.time() + 50;
    while (s.time() < arrival && world.mover(engine) && !world.mover(engine)->actions.empty()) s.tick();
    REQUIRE(world.mover(engine));
    const auto scene = world.position(world.slot(bystander));
    const auto at = world.position(world.slot(engine));
    CHECK(std::hypot(scene.x - at.x, scene.y - at.y) < 1500);
    REQUIRE(s.selectable_by(host.client->player(), engine));

    step(*game, {&host});
    const auto crew = world.mover(engine)->passengers;
    REQUIRE(crew.size() == 5);
    host.client->send(net::Order{{engine}, "EmptyCar", {}, true, 0});
    step(*game, {&host});
    for (int i = 0; i < 100; ++i) s.tick();
    CHECK(world.mover(engine)->passengers.empty());
    for (const auto id : crew) CHECK(s.selectable_by(host.client->player(), id));
    CHECK(s.mission_status().result == sim::MissionResult::Running);
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: 112 Venlo dispatchers send staffed vehicles to the clicked streets" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_VENLO_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    // Fix the random tow truck spawn to the approach split outside navigation.
    auto game = freeplay_mod(vfs, std::getenv("OE_VENLO_DIR"), false, &errors, 42);
    auto& simulation = game->simulation();
    const auto& world = simulation.world();
    Player host(*game, "host", true);
    step(*game, {&host}, 120);

    struct Dispatch {
        int group;
        const char* command;
        const char* vehicle;
        std::size_t crew;
        Vec3 start{};
    };
    Dispatch calls[] = {{1, "AlarmGebouwbrand", "TS233231", 6},
                        {4, "AlarmAMBU", "AMBU23101", 2},
                        {3, "AlarmNoodhulp", "Touran", 2},
                        {5, "AlarmBroekmans", "Broekmans", 1}};
    float x = 0;
    for (auto& call : calls) {
        CAPTURE(std::string(call.command));
        const auto group = simulation.group(call.group);
        REQUIRE(group.size() == 1);
        REQUIRE(world.find_command(world.slot(group.front()), call.command));
        const auto street = simulation.roads().nearest({x, 0, 0}, false, 5000);
        REQUIRE(street);
        net::Click click{};
        click.position = street->point;
        host.client->send(net::Order{group, call.command, click, false, 0});
        step(*game, {&host});
        const auto id = world.find_by_name(call.vehicle);
        const auto* vehicle = world.mover(id);
        REQUIRE(vehicle);
        call.start = world.position(vehicle->slot);
        REQUIRE_FALSE(vehicle->actions.empty());
        const auto& move = vehicle->actions.back();
        CHECK(move.type == sim::Action::Type::Move);
        CHECK(move.target.x == doctest::Approx(click.position.x));
        CHECK(move.target.y == doctest::Approx(click.position.y));
        x += 800;
    }

    // The engine waits for its crew and gate for 27 seconds before moving.
    for (int i = 0; i < 700; ++i) simulation.tick();
    for (const auto& call : calls) {
        CAPTURE(std::string(call.vehicle));
        const auto* vehicle = world.mover(world.find_by_name(call.vehicle));
        REQUIRE(vehicle);
        CHECK(vehicle->passengers.size() == call.crew);
        const auto now = world.position(vehicle->slot);
        CHECK(std::hypot(now.x - call.start.x, now.y - call.start.y) > 500);
    }
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: Helmond opens with a map fire and dispatches a staffed 821 through the operator" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_HELMOND_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = freeplay_mod(vfs, std::getenv("OE_HELMOND_DIR"), false, &errors, 42);
    auto& simulation = game->simulation();
    const auto& world = simulation.world();
    // Before even the first tick of the free play director.
    std::vector<sim::ObjectId> burning;
    simulation.fire().burning_objects(burning);
    REQUIRE(burning.size() == 1);
    CHECK(world.name(world.slot(burning.front())) == "bomb");

    Player host(*game, "host", true);
    step(*game, {&host}, 120);
    const auto desk = world.find_by_name("disponent");
    REQUIRE(desk);
    REQUIRE(simulation.selectable_by(host.client->player(), desk));
    host.client->command(sim::cmd::SetSelected{desk, true});
    const auto enabled = [&](const char* command) {
        host.client->send(net::RequestCommandBar{{desk}, 0});
        step(*game, {&host});
        const auto& buttons = host.client->command_bar().buttons;
        return std::any_of(buttons.begin(), buttons.end(),
                           [&](const auto& b) { return b.enabled && b.name == command; });
    };
    REQUIRE(enabled("Menu_Alarmering_BRW_INDV"));
    host.client->send(net::Order{{desk}, "Menu_Alarmering_BRW_INDV", {}, true, 0});
    step(*game, {&host});
    REQUIRE(enabled("Alarmering_BRW_821"));

    sim::ObjectId engine{};
    for (const auto& m : world.movers()) {
        if (world.prototype(m.slot).ends_with("/821.e4p")) engine = m.id;
    }
    REQUIRE(engine);
    const auto start = world.position(world.slot(engine));
    const auto street = simulation.roads().nearest({0, 0, 0}, false, 5000);
    REQUIRE(street);
    net::Click click{};
    click.position = street->point;
    host.client->send(net::Order{{desk}, "Alarmering_BRW_821", click, false, 0});
    step(*game, {&host});
    for (const auto& message : simulation.messages()) {
        CHECK(message.text.find("niet beschikbaar") == std::string::npos);
    }
    for (int i = 0; i < 700; ++i) simulation.tick();
    REQUIRE(world.mover(engine));
    CHECK(world.mover(engine)->passengers.size() == 6);
    const auto at = world.position(world.slot(engine));
    CHECK(std::hypot(at.x - start.x, at.y - start.y) > 1000);
    CHECK(std::hypot(at.x - click.position.x, at.y - click.position.y) < 300);
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: Welfordshire station panels use their saved orders and mobilise distinct crews" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_WELFORDSHIRE_DIR"))) {
    vfs::Vfs vfs;
    std::vector<std::string> errors;
    auto game = freeplay_mod(vfs, std::getenv("OE_WELFORDSHIRE_DIR"), false, &errors);
    const auto& world = game->simulation().world();
    Player host(*game, "host", true);
    step(*game, {&host}, 120);

    // All four panels share a prototype. Mountain rescue has no instance name.
    const auto fire = world.find_by_name("fire_station_controlpanel");
    const auto rambleside = world.find_by_name("fire_station_controlpanel2");
    const auto police = world.find_by_name("police_station_controlpanel");
    const sim::ObjectId mountain{28320};
    for (const auto panel : {fire, rambleside, mountain, police}) {
        REQUIRE(world.exists(panel));
        const auto slot = world.slot(panel);
        CHECK(game->simulation().selectable_by(host.client->player(), panel));
        CHECK(world.prototype(slot) == world.prototype(world.slot(fire)));
        for (const auto& command : world.commands(slot)) {
            CHECK_FALSE(command.name.starts_with("VcmdCall"));
        }
    }

    const auto order = [&](sim::ObjectId panel, const char* command, int crew = 0) {
        CAPTURE(command);
        REQUIRE(world.find_command(world.slot(panel), command));
        const auto first = world.next_id();
        host.client->send(net::Order{{panel}, command, {}, true, 0});
        step(*game, {&host}, 3);
        for (int i = 0; i < crew; ++i) {
            const sim::ObjectId person{first.value + static_cast<std::uint32_t>(i)};
            REQUIRE(world.exists(person));
            CHECK(world.kind(world.slot(person)) == sim::ObjectKind::Person);
            REQUIRE(world.mover(person));
            CHECK_FALSE(world.mover(person)->actions.empty());
        }
    };
    order(fire, "zoom");
    order(fire, "Mobilise_3_Firefighters", 3);
    order(fire, "Mobilise_1_Crew_Manager", 1);
    order(fire, "Mobilise_1_Watch_Manager", 1);
    order(fire, "Book_On");
    order(rambleside, "Mobilise_3_Firefighters_Rambleside", 3);
    order(rambleside, "Mobilise_1_Crew_Manager_Rambleside", 1);
    order(rambleside, "Mobilise_1_Watch_Manager_Rambleside", 1);
    order(rambleside, "Book_On_Rambleside");
    order(mountain, "Mobilise_Mountain_Rescue", 4);
    order(mountain, "Book_On1");

    const auto roof = [&](sim::ObjectId panel, const char* command, const char* name) {
        CAPTURE(name);
        const auto id = world.find_by_name(name);
        REQUIRE(world.exists(id));
        const auto before = world.flags(world.slot(id));
        order(panel, command);
        CHECK(((world.flags(world.slot(id)) ^ before) & sim::kHidden) != 0);
    };
    roof(fire, "VcmdRoof", "fire_station_roof");
    roof(rambleside, "VcmdRoof", "fire_station2_roof");
    roof(police, "VcmdRoof1", "police_station_roof");
    for (const auto& error : errors) FAIL_CHECK(error);
}

TEST_CASE("server: Manhattan station headings and mixed vehicle dispatch" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_MANHATTAN_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_MANHATTAN_DIR"), false);
    auto& s = game->simulation();
    const auto& world = s.world();
    Player host(*game, "host", true);
    step(*game, {&host});
    for (int i = 0; i < 80; ++i) s.tick();
    int trucks = 0;
    for (const auto& m : world.movers()) {
        if (world.prototype(m.slot).find("rescue_truck0") == std::string::npos) continue;
        ++trucks;
        CHECK(m.heading == doctest::Approx(-1.5707963f));
    }
    CHECK(trucks == 2);
    // The ladder used to turn across the following engine before either cleared the spawn.
    net::CallUnit call;
    call.unit = "LADDER";
    host.client->send(call);
    call.unit = "FIRE_ENGINE2";
    host.client->send(call);
    call.unit = "AMBULANCE02";
    call.service = static_cast<std::uint8_t>(model::Service::Ambulance);
    host.client->send(call);
    host.client->send(call);
    step(*game, {&host});
    REQUIRE(s.fleet_deployed("LADDER") == 1);
    CHECK(s.fleet_deployed("FIRE_ENGINE2") == 0);
    CHECK(s.fleet_deployed(call.unit) == 0);
    const auto first = world.find_by_name("LADDER");
    REQUIRE(first);
    const auto start = world.position(world.slot(first));
    for (int i = 0; i < 80 && s.fleet_deployed(call.unit) < 2; ++i) {
        while (s.tick_count() % 5 != 0) s.tick();
        step(*game, {&host});
    }
    REQUIRE(s.fleet_deployed("FIRE_ENGINE2") == 1);
    REQUIRE(s.fleet_deployed(call.unit) == 2);
    for (int i = 0; i < 300; ++i) s.tick();
    std::vector<std::pair<float, float>> stops;
    for (const auto& m : world.movers()) {
        const auto& name = world.name(m.slot);
        if (name != "LADDER" && name != "FIRE_ENGINE2" && name != call.unit) continue;
        const auto p = world.position(m.slot);
        CHECK(p.x > start.x + 900);
        CHECK(std::abs(p.y - start.y) < 50);
        CHECK(m.actions.empty());
        stops.emplace_back(p.x, m.params.length);
    }
    REQUIRE(stops.size() == 4);
    std::sort(stops.begin(), stops.end());
    for (std::size_t i = 1; i < stops.size(); ++i) {
        CHECK(stops[i].first - stops[i - 1].first > (stops[i].second + stops[i - 1].second) * 0.5f);
    }
}

TEST_CASE("server: AUBMP shift control accepts both selections and only the host order" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_AUBMP_DIR"));
    auto& server = *game;
    auto& simulation = server.simulation();
    const auto& world = simulation.world();
    const auto panel = world.find_by_name("toggle");
    REQUIRE(panel);
    Player host(server, "host", true), guest(server, "guest", false);
    step(server, {&host, &guest});
    // SpawnAll selects the switch after assigning the individual dispatch panels.
    // Skip intermediate network frames and clear that selection before testing player clicks.
    for (int i = 0; i < 1200 && !simulation.is_selected(panel, sim::kHostPlayer); ++i)
        simulation.tick();
    REQUIRE(simulation.is_selected(panel, sim::kHostPlayer));
    host.client->command(sim::cmd::SetSelected{panel, false});
    step(server, {&host, &guest});
    REQUIRE_FALSE(selected(host, panel));
    REQUIRE_FALSE(selected(guest, panel));
    REQUIRE(world.find_command(world.slot(panel), "FOXCM_Schicht"));
    for (auto* player : {&host, &guest}) {
        REQUIRE(player->client->object(panel));
        CHECK(player->client->object(panel)->owner == sim::kHostPlayer);
        const auto* state = player->state().find(panel);
        REQUIRE(state);
        CHECK((state->flags & sim::kPlayerUnit) != 0);
        CHECK((state->flags & sim::kPublicSelection) != 0);
        player->client->command(sim::cmd::SetSelected{panel, true});
        player->client->send(net::RequestCommandBar{{panel}, 0});
    }
    step(server, {&host, &guest});
    CHECK(selected(host, panel));
    CHECK(selected(guest, panel));
    CHECK(guest.client->command_bar().buttons.empty());
    const auto& buttons = host.client->command_bar().buttons;
    CHECK(std::any_of(buttons.begin(), buttons.end(),
                      [](const auto& b) { return b.enabled && b.name == "FOXCM_Schicht"; }));
    const net::Order start{{panel}, "FOXCM_Schicht", {}, true, 0};
    guest.client->send(start);
    step(server, {&host, &guest});
    CHECK(world.find_command(world.slot(panel), "FOXCM_Schicht"));
    host.client->send(start);
    step(server, {&host, &guest});
    CHECK_FALSE(world.find_command(world.slot(panel), "FOXCM_Schicht"));
}

TEST_CASE("server: AUBMP Shift Debug returns dispatched police and ambulance units to their stations" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_AUBMP_DIR"), false);
    auto& simulation = game->simulation();
    const auto& world = simulation.world();
    Player host(*game, "host", true);
    step(*game, {&host});
    const auto panel = world.find_by_name("toggle");
    REQUIRE(panel);
    for (int i = 0; i < 1200 && !simulation.is_selected(panel, sim::kHostPlayer); ++i)
        simulation.tick();
    REQUIRE(simulation.is_selected(panel, sim::kHostPlayer));

    for (const std::string name : {"FuSTW_1", "1_RTW_A"}) {
        CAPTURE(name);
        const auto car = world.find_by_name(name);
        REQUIRE(car);
        const auto station = world.position(world.slot(car));
        net::Order alarm{{car}, "VCmdAlarm", {}, false, 0};
        alarm.click.position = {station.x + 3000, station.y + 2500, station.z};
        host.client->send(alarm);
        step(*game, {&host});
        for (int i = 0; i < 400; ++i) simulation.tick();
        REQUIRE(world.mover(car));
        const auto crew = world.mover(car)->passengers;
        REQUIRE(crew.size() == 2);
        CHECK(std::abs(world.position(world.slot(car)).x - station.x) > 100);
        host.client->command(sim::cmd::SetSelected{car, true});
        host.client->send(net::RequestCommandBar{{car}, net::kLeftShift});
        step(*game, {&host});
        const auto& buttons = host.client->command_bar().buttons;
        REQUIRE(std::any_of(buttons.begin(), buttons.end(),
                            [](const auto& b) { return b.enabled && b.name == "VCmdDebug"; }));
        host.client->send(net::Order{{car}, "VCmdDebug", {}, true, net::kLeftShift});
        step(*game, {&host});
        for (int i = 0; i < 80; ++i) simulation.tick();
        step(*game, {&host});
        CHECK_FALSE(host.state().find(car));
        CHECK_FALSE(world.exists(car));
        for (auto id : crew) CHECK_FALSE(world.exists(id));
        // VCmdInit itself creates the final vehicle and deletes its temporary caller.
        const auto replacement = world.find_by_name(name);
        REQUIRE(replacement);
        REQUIRE(host.state().find(replacement));
        const auto at = host.state().find(replacement)->position;
        CHECK(at.x == doctest::Approx(station.x));
        CHECK(at.y == doctest::Approx(station.y));
        CHECK(world.find_command(world.slot(replacement), "VCmdAlarm"));
    }
}

TEST_CASE("server: Rosenburg dispatchers activate separate station and alarm panels" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_ROBMP_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_ROBMP_DIR"));
    auto& server = *game;
    auto& sim = server.simulation();
    const auto& world = sim.world();
    Player host(server, "host", true), guest(server, "guest", false);
    step(server, {&host, &guest});
    for (int i = 0; i < 600; ++i) sim.tick();

    const auto confirm = [&](Player& player, const char* unit) {
        CAPTURE(unit);
        net::CallUnit call;
        call.unit = unit;
        const auto antenna = world.next_id();
        player.client->send(call);
        step(server, {&host, &guest});
        REQUIRE(world.exists(antenna));
        REQUIRE(selected(player, antenna));
        REQUIRE(world.mover(antenna));
        CHECK(world.mover(antenna)->actions.empty());
        player.client->send(net::Order{{antenna}, "VcmdConfirm", {}, true, 0});
        step(server, {&host, &guest});
        // CheckPossible assigns the panels before the temporary dispatcher expires.
        player.client->send(net::RequestCommandBar{{antenna}, 0});
        step(server, {&host, &guest});
        for (int i = 0; i < 30; ++i) sim.tick();
        step(server, {&host, &guest});
        CHECK_FALSE(world.exists(antenna));
    };
    confirm(host, "Leitstand_Feuerwehr_FF01");
    confirm(guest, "Leitstand_Feuerwehr_FF02");

    const auto check = [&](Player& player, int station) {
        for (int group : {station, 5, 6}) {
            CAPTURE(group);
            const auto& members = player.state().groups[static_cast<std::size_t>(group - 1)];
            REQUIRE(members.size() == 1);
            const auto panel = members.front();
            REQUIRE(world.exists(panel));
            const auto slot = world.slot(panel);
            CHECK(world.owner(slot) == player.client->player());
            CHECK(sim.selectable_by(player.client->player(), panel));
            const auto command = group == 6 ? "FOXCMStart" : group == 5 ? "turnLast" : "ROBAusrucken";
            CHECK(world.find_command(slot, command));
        }
    };
    check(host, 1);
    check(guest, 2);
}

TEST_CASE("server: FUBMP carrier advertises clickable trailer ramps and launches through the command bar" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_FUBMP_DIR"));
    auto& server = *game;
    auto& s = server.simulation();
    const auto& world = s.world();
    Player host(server, "host", true), peer(server, "peer", false);
    step(server, {&host, &peer});
    const auto antenna = world.next_id();
    net::CallUnit call;
    call.unit = "Leitstelle1_RD";
    call.service = static_cast<std::uint8_t>(model::Service::Ambulance);
    REQUIRE(s.fleet().find(call.unit));
    REQUIRE(s.fleet().find(call.unit)->owned == 2);
    host.client->send(call);
    step(server, {&host, &peer});
    REQUIRE(world.exists(antenna));
    REQUIRE(world.find_command(world.slot(antenna), "FOXA_116"));
    host.client->send(net::Order{{antenna}, "FOXA_116", {}, true, 0});
    step(server, {&host, &peer});
    REQUIRE(world.find_command(world.slot(antenna), "FOXA_116_alarm"));
    for (int i = 0; i < 820; ++i) s.tick();
    host.client->send(net::Order{{antenna}, "VcmdConfirm", {}, true, 0});
    step(server, {&host, &peer});
    const auto truck = world.find_by_name("16_93_01");
    REQUIRE(world.exists(truck));
    REQUIRE(s.may_command(host.client->player(), truck));
    host.client->send(net::RequestCommandBar{{truck}, 0});
    step(server, {&host, &peer});
    CHECK(host.client->command_bar().launch_areas.empty());
    const auto& stages = s.landing_stages();
    const auto ramp = std::find_if(stages.begin(), stages.end(),
                                   [](const auto& st) { return st.name == "LandingPoint2"; });
    REQUIRE(ramp != stages.end());
    net::Order alarm{{truck}, "VCmdAlarm", {}, false, 0};
    alarm.click.position = ramp->point(-2);
    host.client->send(alarm);
    step(server, {&host, &peer});
    for (int i = 0; i < 4800 && !world.mover(truck)->actions.empty(); ++i) s.tick();
    REQUIRE(world.find_command(world.slot(truck), "TrailerDropShip"));
    host.client->send(net::RequestCommandBar{{truck}, 0});
    step(server, {&host, &peer});
    const auto& bar = host.client->command_bar();
    REQUIRE(bar.units == std::vector{truck});
    const auto button = std::find_if(bar.buttons.begin(), bar.buttons.end(), [](const auto& b) {
        return b.enabled && b.possible && sim::same_command_name(b.icon, "ShipDropWater");
    });
    REQUIRE(button != bar.buttons.end());
    CHECK(button->name == "TrailerDropShip");
    REQUIRE(bar.launch_areas.size() == 3);
    net::Order launch{{truck}, button->name, {}, false, 0};
    bool found = false;
    for (const auto& area : bar.launch_areas) {
        REQUIRE(s.water_at(area.target));
        const auto surface = s.water_height(area.target.x, area.target.y);
        REQUIRE(surface);
        CHECK(area.target.z == doctest::Approx(*surface));
        const auto* stage = s.stage_at(true, area.target, true);
        REQUIRE(stage);
        CHECK(stage->centre == area.centre);
        CHECK(stage->click_radius == area.radius);
        if (stage == &*ramp) {
            found = true;
            launch.click.position = area.target;
        }
    }
    REQUIRE(found);
    host.client->send(launch);
    step(server, {&host, &peer});
    for (int i = 0; i < 4800 && !world.mover(truck)->actions.empty(); ++i) s.tick();
    const auto boat = world.find_by_name("16_94_01");
    REQUIRE(world.exists(boat));
    CHECK(s.may_command(host.client->player(), boat));
    CHECK(s.water_at(world.position(world.slot(boat))));
    host.client->send(net::RequestCommandBar{{truck}, 0});
    step(server, {&host, &peer});
    const auto& empty = host.client->command_bar();
    REQUIRE(empty.units == std::vector{truck});
    CHECK(empty.launch_areas.empty());
    CHECK(std::ranges::none_of(empty.buttons, [](const auto& b) { return b.name == "TrailerDropShip"; }));

    // A seat click sends Disembark without using the mod's ShipAnchor command.
    const auto pilot = world.next_id();
    s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "mod:Prototypes/Persons/__ FuchsRD/DLRG_M_B.e4p",
                              "pilot", ramp->point(-1.5f), 0, host.client->player()});
    s.execute(sim::cmd::AddPassenger{boat, pilot});
    REQUIRE(world.mover(pilot));
    REQUIRE(world.mover(pilot)->vehicle == boat);
    REQUIRE(s.is_player_unit(pilot));
    REQUIRE(s.may_command(host.client->player(), pilot));
    REQUIRE(s.selectable_by(host.client->player(), boat));
    REQUIRE(world.find_command(world.slot(pilot), "Dive"));
    REQUIRE_FALSE(world.find_command(world.slot(pilot), "FOX_Bin_Taucher"));
    s.execute(sim::cmd::Wait{pilot, 5});
    host.client->send(net::Disembark{boat, pilot});
    step(server, {&host, &peer});
    REQUIRE(world.mover(pilot)->vehicle == boat);
    REQUIRE_FALSE(world.mover(pilot)->actions.empty());
    CHECK(world.mover(pilot)->actions.front().type == sim::Action::Type::Wait);
    CHECK(world.mover(boat)->passengers == std::vector{pilot});

    // The same seat request works for the mod's qualified diver.
    const auto diver = world.next_id();
    s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/BFT.e4p",
                              "diver", ramp->point(-1.5f), 0, host.client->player()});
    s.execute(sim::cmd::AddPassenger{boat, diver});
    REQUIRE(world.mover(diver));
    REQUIRE(world.mover(diver)->vehicle == boat);
    REQUIRE(world.find_command(world.slot(diver), "Dive"));
    REQUIRE(world.find_command(world.slot(diver), "FOX_Bin_Taucher"));
    host.client->send(net::Disembark{boat, diver});
    step(server, {&host, &peer}, 10);
    CHECK_FALSE(world.mover(diver)->vehicle);
    CHECK(s.inside_water(diver));
    const auto position = world.position(world.slot(diver));
    const auto level = s.water_height(position.x, position.y);
    REQUIRE(level);
    CHECK(position.z == doctest::Approx(*level));
    CHECK(world.mover(boat)->passengers == std::vector{pilot});

    net::Click target{};
    target.target = truck;
    target.position = world.position(world.slot(truck));
    host.client->send(net::Order{{boat}, "ShipUpWater", target});
    step(server, {&host, &peer});
    for (int i = 0; i < 4800 && world.exists(boat); ++i) s.tick();
    REQUIRE_FALSE(world.exists(boat));
    REQUIRE(world.mover(pilot));
    CHECK_FALSE(world.mover(pilot)->vehicle);
    CHECK_FALSE(s.inside_water(pilot));
    host.client->send(net::RequestCommandBar{{truck}, 0});
    step(server, {&host, &peer});
    const auto& recovered = host.client->command_bar();
    CHECK(recovered.launch_areas.size() == 3);
    CHECK(std::ranges::any_of(recovered.buttons, [](const auto& b) {
        return b.name == "TrailerDropShip" && b.enabled && b.possible;
    }));
}

TEST_CASE("server: FUBMP dispatch station belongs to the player calling the antenna" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_FUBMP_DIR"));
    auto& server = *game;
    auto& s = server.simulation();
    const auto& world = s.world();
    REQUIRE(s.is_freeplay());
    REQUIRE(s.fleet().active);
    REQUIRE(s.fleet().find("Leitstelle_FW"));
    CHECK(s.fleet().find("Leitstelle_FW")->owned == 2);
    CHECK(s.fleet().owned_total() == 6);
    Player host(server, "host", true), guest(server, "guest", false);
    step(server, {&host, &guest});
    const auto antenna = world.next_id();
    net::CallUnit call;
    call.unit = "Leitstelle_FW";
    guest.client->send(call);
    step(server, {&host, &guest});
    REQUIRE(world.exists(antenna));
    const auto slot = world.slot(antenna);
    CHECK(world.owner(slot) == guest.client->player());
    CHECK(selected(guest, antenna));
    CHECK_FALSE(selected(host, antenna));
    REQUIRE(world.find_command(slot, "FOXA_101"));
    guest.client->send(net::RequestCommandBar{{antenna}, 0});
    const net::Order select{{antenna}, "FOXA_101", {}, true, 0};
    host.client->send(select);
    step(server, {&host, &guest});
    CHECK_FALSE(world.find_command(slot, "FOXA_101_alarm"));
    const auto& buttons = guest.client->command_bar().buttons;
    for (const char* name : {"FOXA_101", "VcmdConfirm"}) {
        CHECK(std::any_of(buttons.begin(), buttons.end(),
                          [&](const auto& b) { return b.enabled && b.name == name; }));
    }
    guest.client->send(select);
    step(server, {&host, &guest});
    REQUIRE(world.find_command(slot, "FOXA_101_alarm"));
    // The mod unlocks confirmation after its scripted vehicle spawns.
    // Advance the server without encoding 40 seconds of intermediate frames.
    for (int i = 0; i < 820; ++i)
        s.tick();
    const auto desk = world.next_id();
    guest.client->send(net::Order{{antenna}, "VcmdConfirm", {}, true, 0});
    step(server, {&host, &guest});
    REQUIRE(world.exists(desk));
    CHECK(world.name(world.slot(desk)) == "FOXAZ");
    CHECK(world.owner(world.slot(desk)) == guest.client->player());
    const auto engine = world.find_by_name("01_46_01");
    REQUIRE(world.exists(engine));
    CHECK(s.may_command(guest.client->player(), engine));
    CHECK_FALSE(s.may_command(host.client->player(), engine));
    guest.client->send(net::RequestCommandBar{{antenna}, 0});
    step(server, {&host, &guest});
    CHECK(selected(guest, desk));
    CHECK_FALSE(selected(host, desk));
    CHECK(guest.state().groups[0] == std::vector{desk});
    CHECK(host.state().groups[0].empty());
    step(server, {&host, &guest}, 25);
    CHECK_FALSE(world.exists(antenna));
    guest.client->command(sim::cmd::SetSelected{desk, false});
    step(server, {&host, &guest});
    CHECK_FALSE(selected(guest, desk));
    guest.client->command(sim::cmd::SetSelected{desk, true});
    guest.client->send(net::RequestCommandBar{{desk}, 0});
    step(server, {&host, &guest});
    CHECK(selected(guest, desk));
    CHECK_FALSE(guest.client->command_bar().buttons.empty());
    const net::Order toggle{{desk}, "FOXA_01_46_01", {}, true, 0};
    host.client->send(toggle);
    step(server, {&host, &guest});
    CHECK_FALSE(world.find_command(world.slot(desk), "FOXA_01_46_01_alarm"));
    guest.client->send(toggle);
    step(server, {&host, &guest});
    CHECK(world.find_command(world.slot(desk), "FOXA_01_46_01_alarm"));

    // A second player takes another station without disturbing the guest.
    const auto second = world.next_id();
    host.client->send(call);
    step(server, {&host, &guest});
    REQUIRE(selected(host, second));
    host.client->send(net::Order{{second}, "FOXA_102", {}, true, 0});
    step(server, {&host, &guest});
    const auto second_desk = world.next_id();
    host.client->send(net::Order{{second}, "VcmdConfirm", {}, true, 0});
    step(server, {&host, &guest});
    REQUIRE(world.exists(second_desk));
    host.client->send(net::RequestCommandBar{{second}, 0});
    step(server, {&host, &guest});
    CHECK(selected(host, second_desk));
    CHECK(selected(guest, desk));
    CHECK(guest.state().groups[0] == std::vector{desk});
    const auto second_engine = world.find_by_name("02_44_01");
    REQUIRE(world.exists(second_engine));
    CHECK(s.may_command(host.client->player(), second_engine));
    CHECK_FALSE(s.may_command(guest.client->player(), second_engine));
    CHECK_FALSE(s.may_command(host.client->player(), engine));
}

TEST_CASE("server: mission dispatch drives in from outside the playable area" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = "Maps/m01.e4m";
    options.money = 100000;
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    Player host(server, "host", true);
    step(server, {&host});
    auto& s = server.simulation();
    const auto& world = s.world();
    net::CallUnit call;
    call.unit = "RW";
    SUBCASE("drive to the clicked destination") {
        call.to_target = true;
        call.target = {-2000, -407, 0};
    }
    SUBCASE("stop at the entry") {}
    const auto id = world.next_id();
    host.client->send(call);
    step(server, {&host});
    REQUIRE(world.exists(id));
    CHECK(world.lights(id).blue);
    const auto start = world.position(world.slot(id));
    REQUIRE(world.mover(id));
    CHECK(start.x < -6200);
    // The RW enters from the west and drives 2500 units east before any onward order.
    for (int i = 0; i < 500 && world.mover(id) && !world.mover(id)->actions.empty(); ++i) {
        s.tick();
    }
    REQUIRE(world.exists(id));
    const auto end = world.position(world.slot(id));
    const Vec3 expected = call.to_target ? call.target : Vec3{start.x + 2500, start.y, 0};
    CHECK(std::hypot(end.x - expected.x, end.y - expected.y) < 200);
}

TEST_CASE("server: mission 02 starts with the tyre yard burning" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = "Maps/m02.e4m";
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    auto& s = server.simulation();
    CHECK(s.mission_counter("Burning Objects") == 3);
    CHECK(s.mission_counter("Burning Houses") == 1);
    CHECK(s.fire().is_burning(s.world().find_by_name("tireshall")));
    Player host(server, "host", true);
    step(server, {&host});
    for (int i = 0; i < 60; ++i) s.tick();
    REQUIRE(s.has_mission_objective("EXTINGUISH_FIRES"));
    CHECK_FALSE(s.is_mission_objective_accomplished("EXTINGUISH_FIRES"));

    // A stationary civilian in smoke keeps losing health until they leave.
    const auto zone = s.trigger_polygon("chokingarea");
    REQUIRE_FALSE(zone.empty());
    Vec3 at{};
    for (const auto& vertex : zone) {
        at.x += vertex.x;
        at.y += vertex.y;
    }
    at.x /= static_cast<float>(zone.size());
    at.y /= static_cast<float>(zone.size());
    at.z = s.ground_height(at.x, at.y);
    REQUIRE(s.is_in_trigger("chokingarea", at));
    const auto civilian = s.world().next_id();
    s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "smoke_test", at, 0, sim::kNoPlayer});
    REQUIRE(s.persons().find(civilian));
    const float health = s.persons().find(civilian)->health;
    for (int i = 1; i <= 3; ++i) {
        s.tick();
        const auto* person = s.persons().find(civilian);
        REQUIRE(person);
        CHECK(person->health == doctest::Approx(health - static_cast<float>(i)));
        CHECK(person->reason == sim::InjuryReason::Energy);
    }
    s.execute(sim::cmd::Remove{civilian});
    s.execute(sim::cmd::ExtinguishAll{});
    for (int i = 0; i < 60; ++i) s.tick();
    CHECK(s.is_mission_objective_accomplished("EXTINGUISH_FIRES"));
}

TEST_CASE("server: LA freeplay dispatches a CHP patrol car with its officer" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_LA_DIR"))) {
    vfs::Vfs vfs;
    auto game = freeplay_mod(vfs, std::getenv("OE_LA_DIR"), false);
    auto& s = game->simulation();
    const auto& world = s.world();
    Player host(*game, "host", true);
    step(*game, {&host});
    REQUIRE(s.fleet().find("CV_CHP"));
    REQUIRE(s.fleet().find("CV_CHP")->owned > 0);
    net::CallUnit call;
    call.unit = "CV_CHP";
    call.service = static_cast<std::uint8_t>(model::Service::Police);
    call.crew_chosen = true;
    call.crew = {"CHP_OFFICER"};
    const auto id = world.next_id();
    host.client->send(call);
    step(*game, {&host});
    REQUIRE(world.exists(id));
    REQUIRE(world.name(world.slot(id)) == call.unit);
    REQUIRE(world.mover(id));
    CHECK(world.mover(id)->passengers.size() == 1);
    const auto start = world.position(world.slot(id));
    for (int i = 0; i < 240 && world.mover(id) && !world.mover(id)->actions.empty(); ++i) s.tick();
    REQUIRE(world.exists(id));
    const auto end = world.position(world.slot(id));
    INFO(start.x << "," << start.y << " to " << end.x << "," << end.y);
    CHECK(std::hypot(end.x - start.x, end.y - start.y) == doctest::Approx(3400).epsilon(0.05));
}

TEST_CASE("server: LA mission 9 keeps its start time and bystanders answer" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_LA_DIR"))) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    auto mod = vfs::DirectoryMount::open(std::getenv("OE_LA_DIR"));
    REQUIRE(base);
    REQUIRE(mod);
    vfs.add_mount("base", std::move(*base));
    vfs.add_mount("mod", std::move(*mod));
    server::ServerOptions options;
    options.map = "Maps/lamod09.e4m";
    options.time_of_day = 17 * 3600.0f; // the map's start
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    auto& s = server.simulation();
    const auto& world = s.world();
    // The script spreads the five hours until 22:00 over 13 minutes; from midnight it was 101.
    CHECK(s.day_speed() == doctest::Approx(23));

    Player host(server, "host", true);
    step(server, {&host});
    const auto walker = world.find_by_name("walker");
    REQUIRE(walker);
    const auto at = world.position(world.slot(walker));
    const auto officer = world.next_id();
    host.client->game_command(sim::cmd::Spawn{sim::ObjectKind::Person,
                                              "mod:Prototypes/Persons/03 LA Police/lapd_officer_m.e4p",
                                              "cop", {at.x + 150, at.y, at.z}, 0, sim::kHostPlayer});
    step(server, {&host});
    REQUIRE(world.exists(officer));
    net::Click click;
    click.target = walker;
    host.client->send(net::Order{{officer}, "AskPerson", click, false, 0});
    const auto answered = [&] {
        return std::any_of(s.messages().begin(), s.messages().end(), [](const sim::TextMessage& m) {
            // The walkers' lines, one set for each place the child can be in.
            return m.text.find("child") != std::string::npos || m.text.find("kid") != std::string::npos;
        });
    };
    for (int i = 0; i < 600 && !answered(); ++i) step(server, {&host});
    CHECK(answered());
}

TEST_CASE("server: a mod's rules.toml changes the rules of its game, and scripts read and set them") {
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "oe_server_rules_test";
    fs::remove_all(temp);
    fs::create_directories(temp / "mymod" / "Scripts" / "OpenEmery");
    fs::create_directories(temp / "mymod" / "OpenEmery");
    {
        std::ofstream rules(temp / "mymod" / "OpenEmery" / "rules.toml", std::ios::binary);
        rules << "[weather]\ndry_seconds = 77\n[combat]\nreturn_fire = false\nno_such_rule = 3\n";
        std::ofstream script(temp / "mymod" / "Scripts" / "OpenEmery" / "rules.script", std::ios::binary);
        script << R"(
void OnLoad()
{
    OEData::SetGlobalFloat("test.dry", OERules::Get("weather.dry_seconds"));
    OEData::SetGlobalFloat("test.fire", OERules::Get("combat.return_fire"));
    OEData::SetGlobalBool("test.set", OERules::Set("weather.dry_seconds", 88.0f));
    OEData::SetGlobalFloat("test.after", OERules::Get("weather.dry_seconds"));
}
)";
    }
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(temp / "mymod");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    server::ServerOptions options;
    options.map = "flat";
    std::string log;
    options.log = [&](const std::string& line) { log += line + "\n"; };
    auto server = server::GameServer::create(vfs, std::move(options));
    REQUIRE(server);
    for (const std::string& note : (*server)->notes()) log += note + "\n";
    CAPTURE(log);
    CHECK(log.find("no_such_rule") != std::string::npos);
    const sim::Simulation& sim = (*server)->simulation();
    const auto global = [&](const char* key) {
        float value = -1;
        sim.world().data().get_float(sim::DataOwner::global(), key, value);
        return value;
    };
    CHECK(global("test.dry") == doctest::Approx(77));
    CHECK(global("test.after") == doctest::Approx(88));
    CHECK(global("test.fire") == 0);
    server->reset();
    fs::remove_all(temp);
}

TEST_CASE("server: startup scripts run on every map and hear the events raised for tests") {
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "oe_server_startup_test";
    fs::remove_all(temp);
    const fs::path folder = temp / "mymod" / "Scripts" / "OpenEmery";
    fs::create_directories(folder / "parts");
    const auto write = [](const fs::path& path, const char* text) {
        std::ofstream out(path, std::ios::binary);
        out << text;
    };
    write(folder / "a_broken.script", "void OnLoad() { this is not a script\n");
    write(folder / "b_good.script", R"(
void OnGo(GameObject *Obj, int Sub, int User)
{
    OEData::SetGlobalInt("test.go", User);
    OEData::SetGlobalString("test.text", OEEvent::GetText());
}
void OnLoad()
{
    OEData::SetGlobalInt("test.loaded", 1);
    OEEvent::Subscribe("Go", "OnGo");
}
)");
    write(folder / "parts" / "c_nested.script", "void OnLoad() { OEData::SetGlobalInt(\"test.nested\", 1); }\n");
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(temp / "mymod");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));

    server::ServerOptions options;
    options.map = "flat";
    options.script_events = {{"Go", 7, "a, b"}};
    options.log = [](const std::string&) {};
    auto server = server::GameServer::create(vfs, std::move(options));
    REQUIRE(server);
    CHECK(std::ranges::any_of((*server)->notes(), [](const std::string& note) {
        return note.find("startup script") != std::string::npos && note.find("a_broken") != std::string::npos;
    }));
    const auto global = [&](const char* key) {
        std::int32_t value = 0;
        (*server)->simulation().world().data().get_int(sim::DataOwner::global(), key, value);
        return value;
    };
    CHECK(global("test.loaded") == 1);
    CHECK(global("test.nested") == 0);
    CHECK(global("test.go") == 0); // raised one second after the start, not at once
    const int ticks = static_cast<int>(2.0f / (*server)->simulation().dt());
    for (int i = 0; i < ticks; ++i) {
        (*server)->step();
    }
    CHECK(global("test.go") == 7);
    const std::string* text =
        (*server)->simulation().world().data().get_string(sim::DataOwner::global(), "test.text");
    REQUIRE(text);
    CHECK(*text == "a, b");
    server->reset();
    fs::remove_all(temp);
}
