#include "oe/model/key_settings.hpp"

#include <doctest/doctest.h>

#include <set>
#include <string>

using namespace oe::model;
using C = Control;
using K = InputKey;

TEST_CASE("key settings: a key has one action and a choice equal to the map is not kept") {
    ControlMap map;
    map[K::W] = map[K::Up] = C::Up;
    map[K::N] = C::JumpToSquad;
    map[K::Escape] = C::SwitchMenu;
    KeyChoices choices;
    CHECK(keys_of(map, choices, C::Up) == KeySlots{K::W, K::Up});

    CHECK(choose_key(choices, map, C::JumpToSquad, 1, K::W) == C::Up);
    CHECK(keys_of(map, choices, C::JumpToSquad) == KeySlots{K::N, K::W});
    CHECK(keys_of(map, choices, C::Up) == KeySlots{kNoKey, K::Up});
    const ControlMap now = with_key_choices(map, choices);
    CHECK(now[K::W] == C::JumpToSquad);
    CHECK(now[K::Up] == C::Up);

    CHECK(choose_key(choices, map, C::Up, 0, K::W) == C::JumpToSquad);
    CHECK(choices.empty());

    choose_key(choices, map, C::JumpToSquad, 0, kNoKey);
    CHECK(with_key_choices(map, choices)[K::N] == C::None);
    choose_key(choices, map, C::JumpToSquad, 0, K::Escape); // stays the menu
    CHECK(with_key_choices(map, choices)[K::Escape] == C::SwitchMenu);
}

TEST_CASE("key settings: the key moves when its own action takes it into the other slot") {
    ControlMap map;
    map[K::N] = C::JumpToSquad;
    KeyChoices choices;
    CHECK(choose_key(choices, map, C::JumpToSquad, 1, K::N) == C::None);
    CHECK(keys_of(map, choices, C::JumpToSquad) == KeySlots{kNoKey, K::N});
}

TEST_CASE("key settings: names read back and ids are unique") {
    for (int i = 0; i < static_cast<int>(K::Count); ++i) {
        const auto key = static_cast<K>(i);
        if (key_can_be_chosen(key)) {
            CHECK(key_by_name(key_name(key)) == key);
        }
    }
    std::set<std::string> ids;
    for (const KeyAction& a : key_actions()) {
        CHECK(ids.insert(a.id).second);
        CHECK(find_key_action(a.control) == &a);
    }
}
