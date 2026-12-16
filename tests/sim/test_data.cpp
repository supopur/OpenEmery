// Script data on objects (oe/sim/data.hpp): the store, the commands, lifetime and limits.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

} // namespace

TEST_CASE("sim data: every type reads back, and only as its own type") {
    DataStore store;
    const DataOwner o = DataOwner::of(ObjectId{5});
    REQUIRE(store.set(o, "t.int", data_int(-42)) == DataStatus::Ok);
    REQUIRE(store.set(o, "t.float", data_float(1.5f)) == DataStatus::Ok);
    REQUIRE(store.set(o, "t.bool", data_bool(true)) == DataStatus::Ok);
    REQUIRE(store.set(o, "t.string", data_string("hello")) == DataStatus::Ok);
    REQUIRE(store.set(o, "t.vector", data_vector({1, 2, 3})) == DataStatus::Ok);
    REQUIRE(store.set(o, "t.object", data_object(ObjectId{9})) == DataStatus::Ok);
    CHECK(store.size(o) == 6);
    CHECK(store.total() == 6);

    std::int32_t i = 0;
    float f = 0;
    bool b = false;
    Vec3 v;
    ObjectId ref;
    CHECK(store.get_int(o, "t.int", i));
    CHECK(i == -42);
    CHECK(store.get_float(o, "t.float", f));
    CHECK(f == 1.5f);
    CHECK(store.get_bool(o, "t.bool", b));
    CHECK(b);
    REQUIRE(store.get_string(o, "t.string"));
    CHECK(*store.get_string(o, "t.string") == "hello");
    CHECK(store.get_vector(o, "t.vector", v));
    CHECK(v == Vec3{1, 2, 3});
    CHECK(store.get_object(o, "t.object", ref));
    CHECK(ref == ObjectId{9});

    // A missing key, another type and another owner give nothing and leave `out` alone.
    i = 7;
    CHECK_FALSE(store.get_int(o, "t.missing", i));
    CHECK_FALSE(store.get_int(o, "t.float", i));
    CHECK_FALSE(store.get_int(DataOwner::of(ObjectId{6}), "t.int", i));
    CHECK(i == 7);
    CHECK_FALSE(store.get_string(o, "t.int"));
    CHECK(store.type_of(o, "t.bool") == static_cast<int>(DataType::Bool));
    CHECK(store.type_of(o, "t.missing") == -1);
    CHECK_FALSE(store.has(o, "T.INT")); // keys count case

    // Keys, sorted, by prefix.
    store.set(o, "z.other", data_int(1));
    CHECK(store.keys(o, "t.").size() == 6);
    CHECK(store.keys(o).size() == 7);
    CHECK(store.keys(o).front() == "t.bool");
    CHECK(store.keys(o).back() == "z.other");
}

TEST_CASE("sim data: strings are kept once and freed with their last use") {
    DataStore store;
    const DataOwner a = DataOwner::of(ObjectId{1}), b = DataOwner::of(ObjectId{2});
    store.set(a, "k", data_string("same"));
    store.set(b, "k", data_string("same"));
    CHECK(store.strings().size() == 1);
    store.set(a, "k", data_string("same")); // written again: still two uses
    store.remove(b, "k");
    CHECK(store.strings().size() == 1);
    store.set(a, "k", data_int(3)); // replaces the last use
    CHECK(store.strings().size() == 0);
    store.set(a, "k", data_string("x"));
    store.erase(a);
    CHECK(store.strings().size() == 0);
    CHECK(store.total() == 0);
}

TEST_CASE("sim data: add counts, saturates and refuses other types") {
    DataStore store;
    const DataOwner o = DataOwner::of(ObjectId{1});
    std::int32_t i = 0;
    CHECK(store.add(o, "n", 3) == DataStatus::Ok); // a missing key counts as 0
    CHECK(store.add(o, "n", -5) == DataStatus::Ok);
    CHECK(store.get_int(o, "n", i));
    CHECK(i == -2);
    store.set(o, "n", data_int(std::numeric_limits<std::int32_t>::max()));
    store.add(o, "n", 100);
    CHECK(store.get_int(o, "n", i));
    CHECK(i == std::numeric_limits<std::int32_t>::max());
    store.set(o, "s", data_string("1"));
    CHECK(store.add(o, "s", 1) == DataStatus::WrongType);
    CHECK(*store.get_string(o, "s") == "1");
}

TEST_CASE("sim data: limits refuse and change nothing") {
    DataStore store;
    const DataOwner o = DataOwner::of(ObjectId{1});
    CHECK(store.set(o, "", data_int(1)) == DataStatus::BadKey);
    CHECK(store.set(o, std::string(kMaxDataKeyLength + 1, 'k'), data_int(1)) == DataStatus::BadKey);
    CHECK(store.set(o, std::string(kMaxDataKeyLength, 'k'), data_int(1)) == DataStatus::Ok);
    CHECK(store.set(o, "s", data_string(std::string(kMaxDataString + 1, 'x'))) == DataStatus::TooLong);
    CHECK(store.set(o, "f", data_float(std::numeric_limits<float>::quiet_NaN())) == DataStatus::BadValue);
    CHECK(store.set(o, "v", data_vector({0, std::numeric_limits<float>::infinity(), 0})) ==
          DataStatus::BadValue);
    CHECK(store.size(o) == 1);

    for (std::size_t i = store.size(o); i < kMaxDataKeys; ++i) {
        REQUIRE(store.set(o, "k" + std::to_string(i), data_int(1)) == DataStatus::Ok);
    }
    CHECK(store.set(o, "one.more", data_int(1)) == DataStatus::TooManyKeys);
    CHECK(store.set(o, "k1", data_int(2)) == DataStatus::Ok); // a key it has can still change
    CHECK(store.set(DataOwner::of(ObjectId{2}), "one.more", data_int(1)) == DataStatus::Ok);

    DataStore names;
    for (std::size_t i = 0; i < kMaxDataKeyNames; ++i) {
        REQUIRE(names.set(DataOwner::of(ObjectId{static_cast<std::uint32_t>(i + 1)}), "n" + std::to_string(i),
                          data_int(1)) == DataStatus::Ok);
    }
    CHECK(names.set(o, "new.name", data_int(1)) == DataStatus::TooManyNames);
    CHECK(names.set_private("new.name") == DataStatus::TooManyNames);
    CHECK(names.set(o, "n1", data_int(1)) == DataStatus::Ok); // a known name on another object
}

TEST_CASE("sim data: the view leaves out private keys and is the same while nothing changes") {
    DataStore store;
    const DataOwner a = DataOwner::of(ObjectId{8}), b = DataOwner::of(ObjectId{3});
    REQUIRE(store.set_private("secret") == DataStatus::Ok);
    store.set(a, "secret", data_string("arson"));
    store.set(a, "open", data_int(1));
    store.set(b, "open", data_int(2));
    const std::shared_ptr<const DataView> view = store.view();
    REQUIRE(view->entries.size() == 2);
    CHECK(view->entries[0].owner == b); // by owner
    CHECK(view->entries[1].owner == a);
    CHECK(view->key_name(view->entries[0].key) == "open");
    CHECK(std::find(view->keys.begin(), view->keys.end(), "secret") == view->keys.end());
    const auto [first, last] = view->of(a);
    CHECK(last - first == 1);
    CHECK(store.view() == view);
    store.set(a, "open", data_int(1)); // the same value
    CHECK(store.view() == view);
    store.set(a, "open", data_int(5));
    CHECK(store.view() != view);
    // A key made private later leaves the view; the server keeps the value.
    store.set_private("open");
    CHECK(store.view()->entries.empty());
    CHECK(store.has(a, "open"));
    CHECK(store.is_private("open"));
}

TEST_CASE("sim data: commands write, a deleted object loses its data, a prototype swap keeps it") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {100, 0, 0});
    const DataOwner owner = DataOwner::of(car);
    sim.execute(cmd::SetData{owner, "kh.siren", data_bool(true)});
    sim.execute(cmd::SetData{owner, "kh.driver", data_object(man)});
    sim.execute(cmd::AddData{owner, "kh.calls", 2});
    sim.execute(cmd::AddData{owner, "kh.calls", 3});
    std::int32_t calls = 0;
    CHECK(sim.world().data().get_int(owner, "kh.calls", calls));
    CHECK(calls == 5);
    sim.execute(cmd::RemoveData{owner, "kh.calls"});
    CHECK_FALSE(sim.world().data().has(owner, "kh.calls"));
    CHECK(rejections(sim) == 0);

    sim.execute(cmd::ChangePrototype{car, "other.e4p"});
    CHECK(sim.world().data().has(owner, "kh.siren"));

    // A reference keeps its id; readers check that the object still exists (ids are never
    // reused).
    sim.execute(cmd::Remove{man});
    ObjectId ref;
    REQUIRE(sim.world().data().get_object(owner, "kh.driver", ref));
    CHECK(ref == man);
    CHECK_FALSE(sim.world().exists(ref));

    sim.execute(cmd::Remove{car});
    CHECK(sim.world().data().size(owner) == 0);
    CHECK(sim.world().data().total() == 0);
}

TEST_CASE("sim data: passengers removed with their vehicle lose their data") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {100, 0, 0});
    sim.execute(cmd::SetData{DataOwner::of(man), "k", data_int(1)});
    sim.execute(cmd::AddPassenger{car, man});
    REQUIRE(sim.world().data().total() == 1);
    sim.execute(cmd::Remove{car});
    REQUIRE_FALSE(sim.world().exists(man));
    CHECK(sim.world().data().total() == 0);
}

TEST_CASE("sim data: players and missing objects cannot write, limits are reported") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    sim.tick();
    sim.execute({PlayerId{1}, cmd::SetData{DataOwner::of(car), "k", data_int(1)}});
    sim.execute({PlayerId{1}, cmd::SetDataPrivate{"k"}});
    sim.execute(cmd::SetData{DataOwner::of(ObjectId{9999}), "k", data_int(1)});
    sim.execute(cmd::SetData{DataOwner::of(car), "", data_int(1)});
    CHECK(rejections(sim) == 4);
    CHECK(sim.world().data().total() == 0);
    CHECK_FALSE(sim.world().data().is_private("k"));
}
