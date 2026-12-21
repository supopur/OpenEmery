#include "oe/codec/legacy/controls.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

using namespace oe;
using K = model::InputKey;
using C = model::Control;

TEST_CASE("controls: file replaces defaults and explicit bindings win over WASD") {
    const auto parse = [](std::string_view text) {
        return codec::legacy::read_controls({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    };
    CHECK_FALSE(parse("<wrong/>"));
    const auto map = parse(R"(<keys>
        <binding key="Keyboard0.W" action="Down"/>
        <binding key="Keyboard0.W" action="SwitchPause"/>
        <binding key="Keyboard0.F1" action="GroupOne"/>
        <binding key="Keyboard0.1" action="GroupOne"/>
        <binding key="Keyboard0.1" action="Unknown"/>
        <binding key="Keyboard1.F9" action="LoadGame"/>
        <binding key="Mouse0.Button1" action="LeftClick"/>
    </keys>)");
    REQUIRE(map);
    CHECK((*map)[K::W] == C::SwitchPause);
    CHECK((*map)[K::A] == C::Left);
    CHECK((*map)[K::S] == C::Down);
    CHECK((*map)[K::D] == C::Right);
    CHECK((*map)[K::Escape] == C::SwitchMenu);
    CHECK((*map)[K::F1] == C::GroupOne);
    CHECK((*map)[K::Num1] == C::GroupOne);
    CHECK((*map)[K::F9] == C::None);
    CHECK((*map)[K::P] == C::None);
    CHECK(map->right == C::LeftClick);
    CHECK(map->left == C::None);
    const auto fallback = codec::legacy::default_controls();
    CHECK(fallback[K::Space] == C::JumpToIdleSquad);
    CHECK(fallback[K::W] == C::Up);
    CHECK(fallback[K::F1] == C::SwitchBaseFireDept);
}

TEST_CASE("controls: installed base bindings and optional AUBMP override" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data" / "Specs");
    REQUIRE(mount);
    vfs.add_mount("base", std::move(*mount));
    auto file = vfs.read("keys.xml");
    REQUIRE(file);
    const auto base = codec::legacy::read_controls(*file);
    REQUIRE(base);
    const auto count = [](const model::ControlMap& map) {
        int total = 0;
        for (auto action : map.keys) total += action != C::None;
        for (auto action : {map.left, map.right, map.wheel_up, map.wheel_down}) total += action != C::None;
        return total;
    };
    CHECK(count(*base) == 46 + 4 + 1); // file, WASD, Escape
    CHECK((*base)[K::Space] == C::OnVoice);
    CHECK((*base)[K::M] == C::JumpToIdleSquad);
    CHECK((*base)[K::F1] == C::SwitchBaseFireDept);
    CHECK((*base)[K::F9] == C::LoadGame);
    CHECK((*base)[K::W] == C::Up);
    CHECK((*base)[K::Up] == C::Up);
    CHECK((*base)[K::KeypadPlus] == C::ZoomIn);
    CHECK((*base)[K::Keypad0] == C::SendHome);
    CHECK((*base)[K::Num0] == C::OnKey0);
    CHECK((*base)[K::KeypadEnter] == C::CenterCamZ);
    CHECK((*base)[K::Enter] == C::CenterCamZ);
    CHECK(base->wheel_up == C::ScrollUp);
    CHECK(base->wheel_down == C::ScrollDown);
    if (const char* mod = std::getenv("OE_AUBMP_DIR")) {
        auto override_mount = vfs::DirectoryMount::open(std::filesystem::path(mod) / "Specs");
        REQUIRE(override_mount);
        vfs.add_mount("mod", std::move(*override_mount));
        auto data = vfs.read("keys.xml");
        REQUIRE(data);
        const auto aubmp = codec::legacy::read_controls(*data);
        REQUIRE(aubmp);
        CHECK(count(*aubmp) == 49 + 1); // file already includes WASD
        CHECK((*aubmp)[K::F1] == C::GroupOne);
        CHECK((*aubmp)[K::F5] == C::GroupFive);
        CHECK((*aubmp)[K::F9] == C::None);
        CHECK((*aubmp)[K::W] == C::Up);
    }
}
