// Tags (oe/sim/tags.hpp): the store both ways, the commands, lifetime, limits, views and the
// tag filter of spatial queries.
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "x.e4p", name, at, 0, PlayerId{1}});
    return id;
}

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

std::vector<std::uint32_t> sorted_ids(std::span<const ObjectId> ids) {
    std::vector<std::uint32_t> out;
    for (const ObjectId id : ids) {
        out.push_back(id.value);
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("sim tags: both directions agree with a reference as tags and objects come and go") {
    Simulation sim(SimSetup{});
    std::mt19937 random{7};
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    const std::vector<std::string> names{"a", "b", "c", "kh.medic", "kh.station"};
    std::vector<ObjectId> objects;
    std::map<std::string, std::set<std::uint32_t>> expected;
    for (int i = 0; i < 40; ++i) {
        objects.push_back(spawn(sim, ObjectKind::Object, "o", {0, 0, 0}));
    }
    for (int step = 0; step < 3000; ++step) {
        CAPTURE(step);
        const std::size_t pick = below(objects.size());
        const ObjectId id = objects[pick];
        const std::string& name = names[below(names.size())];
        switch (below(10)) {
        case 0:
            sim.execute(cmd::Remove{id});
            for (auto& [tag, set] : expected) {
                set.erase(id.value);
            }
            objects[pick] = spawn(sim, ObjectKind::Object, "o", {0, 0, 0});
            break;
        case 1:
        case 2:
        case 3:
            sim.execute(cmd::RemoveTag{id, name});
            expected[name].erase(id.value);
            break;
        default:
            sim.execute(cmd::AddTag{id, name});
            expected[name].insert(id.value);
            break;
        }
        const World& w = sim.world();
        std::size_t total = 0;
        for (const std::string& tag : names) {
            const std::set<std::uint32_t>& set = expected[tag];
            total += set.size();
            CHECK(sorted_ids(w.tags().with(w.data().key_id(tag))) ==
                  std::vector<std::uint32_t>(set.begin(), set.end()));
            CHECK(w.has_tag(id, tag) == (set.count(id.value) != 0));
        }
        CHECK(w.tags().total() == total);
        REQUIRE(w.tag_view()->entries.size() == total);
    }
    CHECK(std::is_sorted(sim.world().tag_view()->entries.begin(), sim.world().tag_view()->entries.end()));
}

TEST_CASE("sim tags: they die with the object and survive a new prototype") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", {0, 0, 0});
    sim.execute(cmd::AddTag{car, "kh.command"});
    sim.execute(cmd::ChangePrototype{car, "other.e4p"});
    CHECK(sim.world().has_tag(car, "kh.command"));
    CHECK_FALSE(sim.world().has_tag(car, "KH.command")); // case counts
    sim.execute(cmd::Remove{car});
    CHECK(sim.world().tags().total() == 0);
    CHECK(sim.world().tags().with(sim.world().data().key_id("kh.command")).empty());
}

TEST_CASE("sim tags: limits, bad tags and who may write") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", {0, 0, 0});
    sim.tick();
    CHECK(valid_tag("a"));
    CHECK(valid_tag("fire station 3"));
    CHECK_FALSE(valid_tag(""));
    CHECK_FALSE(valid_tag("a,b"));
    CHECK_FALSE(valid_tag(" a"));
    CHECK_FALSE(valid_tag("a\t"));
    CHECK_FALSE(valid_tag(std::string(kMaxDataKeyLength + 1, 'x')));

    sim.execute(cmd::AddTag{car, "a,b"});
    sim.execute(cmd::AddTag{ObjectId{9999}, "a"});
    sim.execute({PlayerId{1}, cmd::AddTag{car, "a"}});
    CHECK(rejections(sim) == 3);
    CHECK(sim.world().tags().total() == 0);

    for (std::size_t i = 0; i < kMaxTagsPerObject; ++i) {
        sim.execute(cmd::AddTag{car, "t" + std::to_string(i)});
    }
    sim.execute(cmd::AddTag{car, "t0"}); // had already: fine
    CHECK(rejections(sim) == 0);
    sim.execute(cmd::AddTag{car, "one too many"});
    CHECK(rejections(sim) == 1);
    CHECK(sim.world().tags().size(car) == kMaxTagsPerObject);
    CHECK(sim.world().check_tag(car, "one too many") == TagStatus::TooManyTags);
    sim.execute(cmd::RemoveTag{car, "never given"});
    sim.execute({PlayerId{1}, cmd::RemoveTag{car, "t0"}});
    CHECK(rejections(sim) == 1);
    CHECK(sim.world().has_tag(car, "t0"));
}

TEST_CASE("sim tags: views keep their pointer while nothing changes, and hide private ones") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", {0, 0, 0});
    sim.execute(cmd::AddTag{car, "kh.open"});
    sim.execute(cmd::AddTag{car, "kh.secret"});
    const auto view = sim.world().tag_view();
    CHECK(view->entries.size() == 2);
    CHECK(sim.world().tag_view() == view);
    sim.execute(cmd::AddTag{car, "kh.open"});
    CHECK(sim.world().tag_view() == view);
    // Every tag's name is among the data keys a view gets.
    for (const TagEntry& e : view->entries) {
        CHECK_FALSE(sim.world().data().view()->key_name(e.tag).empty());
    }
    sim.execute(cmd::SetDataPrivate{"kh.secret"});
    const auto hidden = sim.world().tag_view();
    REQUIRE(hidden->entries.size() == 1);
    CHECK(sim.world().data().view()->key_name(hidden->entries.front().tag) == "kh.open");
    CHECK(sim.world().has_tag(car, "kh.secret")); // the game still knows
}

TEST_CASE("sim tags: spatial queries filtered by tag match a look at everything") {
    Simulation sim(SimSetup{});
    std::mt19937 random{11};
    const auto coordinate = [&] { return static_cast<float>(random() % 6000) - 3000.0f; };
    for (int i = 0; i < 400; ++i) {
        const ObjectKind kind = i % 3 == 0 ? ObjectKind::Vehicle : ObjectKind::Person;
        const ObjectId id = spawn(sim, kind, "x", {coordinate(), coordinate(), 0});
        if (i % 4 == 0) {
            sim.execute(cmd::AddTag{id, "medic"});
        }
        if (i % 97 == 0) {
            sim.execute(cmd::AddTag{id, "rare"});
        }
    }
    const World& w = sim.world();
    std::vector<QueryHit> out;
    for (const char* tag : {"medic", "rare", "nobody"}) {
        CAPTURE(tag);
        QueryFilter f;
        f.tag = w.data().key_id(tag);
        for (int n = 0; n < 30; ++n) {
            const Vec3 at{coordinate(), coordinate(), 0};
            std::vector<QueryHit> wanted;
            for (std::uint32_t s = 0; s < w.size(); ++s) {
                const float dx = w.position(s).x - at.x, dy = w.position(s).y - at.y;
                if (w.has_tag(w.id(s), tag) && dx * dx + dy * dy <= 1500.0f * 1500.0f) {
                    wanted.push_back({dx * dx + dy * dy, w.id(s)});
                }
            }
            std::sort(wanted.begin(), wanted.end(), [](const QueryHit& a, const QueryHit& b) {
                return a.distance_sq < b.distance_sq ||
                       (a.distance_sq == b.distance_sq && a.id.value < b.id.value);
            });
            query_radius(w, at, 1500, f, out);
            REQUIRE(out.size() == wanted.size());
            for (std::size_t i = 0; i < out.size(); ++i) {
                CHECK(out[i].id == wanted[i].id);
            }
            CHECK(query_count(w, at, 1500, f) == wanted.size());
            query_nearest(w, at, 1500, f, 1, out);
            CHECK(out.size() == (wanted.empty() ? 0u : 1u));
            if (!wanted.empty()) {
                CHECK(out.front().id == wanted.front().id);
            }
        }
    }
}
