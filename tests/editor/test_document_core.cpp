#include "oe/editor/open_document.hpp"
#include "oe/editor/test_document.hpp"

#include <doctest/doctest.h>

#include <map>
#include <random>

using namespace oe;
using namespace oe::editor;

namespace {

// A folder of its own, removed afterwards.
struct TempDir {
    std::filesystem::path path;
    TempDir() : path(std::filesystem::temp_directory_path() / ("oe-test-" + to_string(make_element_id()))) {
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

// One random edit: add, delete, rename, drag (several merged moves) or a transaction of edits.
void edit(std::mt19937& random, TestDocument& d, CommandStack& history, bool nested = false) {
    const auto pick = [&] { return d.markers()[random() % d.markers().size()].id; };
    const auto kind = d.markers().empty() ? 0u : random() % (nested ? 4u : 5u);
    history.seal();
    switch (kind) {
    case 0:
        history.push(add_marker({make_element_id(), "m" + std::to_string(random() % 1000), 0, 0}));
        break;
    case 1:
        history.push(remove_marker(d, pick()));
        break;
    case 2:
        history.push(rename_marker(d, pick(), "r" + std::to_string(random())));
        break;
    case 3: {
        const ElementId id = pick();
        for (std::uint32_t i = 0, n = 1 + static_cast<std::uint32_t>(random() % 5); i < n; ++i) {
            history.push(move_marker(d, id, static_cast<float>(random() % 100), static_cast<float>(i)));
        }
        break;
    }
    default:
        history.begin("group");
        for (std::uint32_t i = 0, n = 1 + random() % 4; i < n; ++i) {
            edit(random, d, history, true);
        }
        history.end();
        break;
    }
    history.seal();
}

std::unique_ptr<OpenDocument> open(const std::filesystem::path& file) {
    auto d = OpenDocument::open(std::make_unique<TestDocument>(), file, {});
    REQUIRE_MESSAGE(d, d.error().message);
    return std::move(*d);
}

TestDocument& markers(OpenDocument& d) {
    return static_cast<TestDocument&>(d.document());
}

} // namespace

TEST_CASE("element ids have a text form of 13 characters") {
    for (int i = 0; i < 100; ++i) {
        const ElementId id = make_element_id();
        CHECK(to_string(id).size() == 13);
        CHECK(parse_element_id(to_string(id)) == id);
    }
    CHECK(to_string({~std::uint64_t{0}}) == "fzzzzzzzzzzzz");
    CHECK_FALSE(parse_element_id("zzzzzzzzzzzzz"));
    CHECK_FALSE(parse_element_id("short"));
}

TEST_CASE("editor history: random edits undo to the exact start and redo to the exact end") {
    TempDir dir;
    for (const std::size_t cap : {std::size_t{1} << 30, std::size_t{2000}}) { // the second spills
        CAPTURE(cap);
        std::mt19937 random(1234);
        TestDocument d;
        CommandStack history(d, {cap, dir.path / "steps"});
        history.push(add_marker({make_element_id(), "first", 1, 2}));
        history.mark_saved();
        const Bytes start = d.write();
        std::map<std::size_t, Bytes> seen{{history.position(), start}};
        for (int i = 0; i < 600; ++i) {
            if (random() % 4 == 0) {
                history.jump(1 + random() % history.size()); // not below the first, saved, step
                REQUIRE(d.write() == seen.at(history.position()));
            } else {
                edit(random, d, history);
                seen[history.position()] = d.write();
                seen.erase(seen.upper_bound(history.position()), seen.end());
            }
        }
        CHECK(history.take_problem() == "");
        const std::size_t end = history.size();
        history.jump(end);
        const Bytes last = d.write();
        history.jump(1);
        CHECK(d.write() == start);
        CHECK_FALSE(history.dirty());
        history.jump(0);
        CHECK(d.markers().empty());
        CHECK(history.dirty()); // before the saved state is a change too
        history.jump(end);
        CHECK(d.write() == last);
        if (cap == 2000) {
            CHECK(history.steps_on_disk() > 0);
        }
    }
}

TEST_CASE("editor history: a drag is one step, and saving or a new drag ends it") {
    TestDocument d;
    CommandStack history(d, {});
    const ElementId id = make_element_id();
    history.push(add_marker({id, "a", 0, 0}));
    history.seal();
    for (int i = 1; i <= 10; ++i) {
        history.push(move_marker(d, id, static_cast<float>(i), 0));
    }
    CHECK(history.size() == 2);
    history.mark_saved();
    history.push(move_marker(d, id, 20, 0)); // must not join the saved step
    CHECK(history.size() == 3);
    CHECK(history.dirty_parts() == std::vector<std::string>{"markers/" + to_string(id)});
    REQUIRE(history.undo());
    CHECK_FALSE(history.dirty());
    CHECK(d.find(id)->x == 10);
    REQUIRE(history.undo());
    CHECK(d.find(id)->x == 0);
    CHECK(history.dirty());
}

TEST_CASE("editor history: undo restores the selection a step changed, and only that") {
    TestDocument d;
    CommandStack history(d, {});
    const ElementId a = make_element_id(), b = make_element_id();
    history.push(add_marker({a, "a", 0, 0}));
    history.push(add_marker({b, "b", 0, 0}));
    CHECK(d.selection().primary() == b);
    history.push(remove_marker(d, b));
    CHECK(d.selection().empty());
    REQUIRE(history.undo());
    CHECK(d.selection().primary() == b);
    history.push(move_marker(d, a, 5, 5));
    d.selection().set(a);
    REQUIRE(history.undo()); // the move did not touch the selection
    CHECK(d.selection().primary() == a);
}

TEST_CASE("editor history: an aborted transaction leaves nothing") {
    TestDocument d;
    CommandStack history(d, {});
    const Bytes before = d.write();
    history.begin("paste");
    history.push(add_marker({make_element_id(), "a", 0, 0}));
    history.push(add_marker({make_element_id(), "b", 0, 0}));
    history.abort();
    CHECK(d.write() == before);
    CHECK(history.size() == 0);
    CHECK_FALSE(history.dirty());
    CHECK(d.selection().empty());
}

TEST_CASE("editor history: 100000 steps stay under the memory cap and all come back") {
    TempDir dir;
    constexpr std::size_t kCap = std::size_t{48} << 20;
    constexpr std::size_t kSteps = 100000;
    TestDocument d;
    CommandStack history(d, {kCap, dir.path / "steps"});
    const ElementId id = make_element_id();
    history.push(add_marker({id, "a", 0, 0}));
    const Bytes start = d.write();
    const std::string padding(500, 'x'); // a rename holds two names: about 1 KB a step, 100 MB in all
    std::size_t most = 0;
    for (std::size_t i = 0; i < kSteps; ++i) {
        history.seal();
        history.push(rename_marker(d, id, padding + std::to_string(i)));
        most = std::max(most, history.memory_used());
    }
    CHECK(most <= kCap);
    CHECK(history.steps_on_disk() > kSteps / 4);
    const Bytes end = d.write();
    history.jump(1);
    CHECK(history.memory_used() <= kCap);
    CHECK(d.write() == start);
    history.jump(history.size());
    CHECK(history.memory_used() <= kCap);
    CHECK(d.write() == end);
    CHECK(history.take_problem() == "");
}

TEST_CASE("editor recovery replays the journal to the same state") {
    TempDir dir;
    const auto file = dir.path / "markers.oetest";
    std::mt19937 random(99);
    Bytes left;
    {
        auto d = open(file);
        CHECK_FALSE(d->recovery_available());
        auto& doc = markers(*d);
        for (int i = 0; i < 40; ++i) {
            edit(random, doc, d->history());
        }
        REQUIRE(d->save());
        CHECK_FALSE(d->dirty());
        // Back past what was saved, forward again in part, then new edits over the redo steps.
        d->history().jump(d->history().size() - 10);
        d->history().jump(d->history().size() - 4);
        for (int i = 0; i < 40; ++i) {
            edit(random, doc, d->history());
            if (i % 7 == 0) {
                d->history().undo();
            }
        }
        CHECK(d->take_problems().empty());
        left = doc.write();
        // A second editor is kept off while this one has the document.
        CHECK_FALSE(OpenDocument::open(std::make_unique<TestDocument>(), file, {}));
    } // closed without saving or giving up: as after a crash
    {
        auto d = open(file);
        REQUIRE(d->recovery_available());
        CHECK(markers(*d).write() != left);
        d->recover();
        CHECK(markers(*d).write() == left);
        CHECK(d->dirty());
        CHECK(d->history().can_undo());
        edit(random, markers(*d), d->history()); // and the journal goes on
        d->history().undo();
        left = markers(*d).write();
    }
    // A crash in the middle of writing a record.
    const auto journal = dir.path / ".oe-editor" / "recovery" / "markers.oetest" / "journal.bin";
    std::FILE* out = open_file(journal, "ab");
    REQUIRE(out);
    std::fputs("\x40\x00\x00\x00half", out);
    std::fclose(out);
    {
        auto d = open(file);
        REQUIRE(d->recovery_available());
        d->recover();
        CHECK(markers(*d).write() == left);
        REQUIRE(d->save());
    }
    auto d = open(file);
    CHECK_FALSE(d->recovery_available());
    CHECK(markers(*d).write() == left);
}

TEST_CASE("editor recovery offers the autosave when the journal is missing or unreadable") {
    TempDir dir;
    const auto file = dir.path / "markers.oetest";
    const auto recovery = dir.path / ".oe-editor" / "recovery" / file.filename();
    const auto journal = recovery / "journal.bin";
    const auto autosave = recovery / "autosave.bin";
    Bytes saved, edited;
    {
        auto d = open(file);
        d->history().push(add_marker({make_element_id(), "saved", 1, 2}));
        REQUIRE(d->save());
        saved = markers(*d).write();
        d->history().push(add_marker({make_element_id(), "edited", 3, 4}));
        edited = markers(*d).write();
        d->tick(31);
    }
    REQUIRE(std::filesystem::exists(autosave));
    SUBCASE("missing journal") {
        REQUIRE(std::filesystem::remove(journal));
    }
    SUBCASE("damaged header") {
        REQUIRE(write_file_atomic(journal, Bytes{1, 2, 3}));
    }
    SUBCASE("torn first change") {
        std::filesystem::resize_file(journal, std::filesystem::file_size(journal) - 1);
    }
    {
        auto d = open(file);
        REQUIRE(d->recovery_available());
        CHECK(d->recovery_is_autosave());
        CHECK(markers(*d).write() == saved);
        CHECK_FALSE(d->save());
    } // closing without an answer must leave the snapshot for the next run
    {
        auto d = open(file);
        REQUIRE(d->recovery_is_autosave());
        d->recover();
        CHECK_FALSE(d->recovery_available());
        CHECK(markers(*d).write() == edited);
        const auto copy = read_file(recovery / "file-before-recovery");
        REQUIRE(copy.ok());
        CHECK(*copy == saved);
        CHECK(d->dirty());
        CHECK_FALSE(d->history().can_undo());
    }
    auto d = open(file); // another crash before saving or making any further edits
    REQUIRE(d->recovery_available());
    CHECK_FALSE(d->recovery_is_autosave());
    d->recover();
    CHECK(markers(*d).write() == edited);
    REQUIRE(d->save());
    CHECK_FALSE(std::filesystem::exists(autosave));
}

TEST_CASE("editor saving over a file changed since it was read keeps that version") {
    TempDir dir;
    const auto file = dir.path / "a.toml";
    auto copy = file;
    copy += ".bak";
    const Bytes first{1}, theirs{2}, ours{3};

    auto kept = write_keeping_newer(file, std::nullopt, first);
    REQUIRE(kept.ok());
    CHECK_FALSE(*kept);
    kept = write_keeping_newer(file, first, ours); // unchanged since
    REQUIRE(kept.ok());
    CHECK_FALSE(*kept);
    CHECK_FALSE(std::filesystem::exists(copy));

    REQUIRE(write_file_atomic(file, theirs).ok());
    kept = write_keeping_newer(file, ours, first);
    REQUIRE(kept.ok());
    CHECK(*kept);
    const auto saved = read_file(copy);
    REQUIRE(saved.ok());
    CHECK(*saved == theirs);
    const auto now = read_file(file);
    REQUIRE(now.ok());
    CHECK(*now == first);
}

TEST_CASE("editor recovery keeps an unreadable autosave until explicitly discarded") {
    TempDir dir;
    const auto file = dir.path / "markers.oetest";
    const auto recovery = dir.path / ".oe-editor" / "recovery" / file.filename();
    std::filesystem::create_directories(recovery);
    REQUIRE(write_file_atomic(recovery / "autosave.bin", Bytes{1, 2, 3}));
    auto d = open(file);
    REQUIRE(d->recovery_is_autosave());
    const Bytes original = markers(*d).write();
    d->recover();
    CHECK(d->recovery_available());
    CHECK(std::filesystem::exists(recovery / "autosave.bin"));
    CHECK(markers(*d).write() == original);
    d->discard_recovery();
    CHECK_FALSE(d->recovery_available());
    CHECK_FALSE(std::filesystem::exists(recovery / "autosave.bin"));
    CHECK_FALSE(d->dirty());
}

TEST_CASE("editor recovery: a file changed since, giving changes up, and a damaged journal") {
    TempDir dir;
    const auto file = dir.path / "markers.oetest";
    Bytes mine;
    {
        auto d = open(file);
        const auto id = make_element_id();
        d->history().push(add_marker({id, "mine", 1, 1}));
        d->history().push(move_marker(markers(*d), id, 2, 2)); // one drag, two pushes
        d->history().push(move_marker(markers(*d), id, 3, 3));
        mine = markers(*d).write();
    }
    TestDocument other; // as a git pull would
    other.insert({make_element_id(), "theirs", 2, 2});
    REQUIRE(write_file_atomic(file, other.write()));
    {
        auto d = open(file);
        REQUIRE(d->recovery_available());
        CHECK(d->recovery_changes() == 2);
        d->recover();
        CHECK(markers(*d).write() == mine);
        CHECK(d->dirty());
        CHECK(std::filesystem::exists(dir.path / ".oe-editor" / "recovery" / "markers.oetest" /
                                      "file-before-recovery"));
        d->discard_changes();
    }
    {
        auto d = open(file);
        CHECK_FALSE(d->recovery_available());
        CHECK(markers(*d).write() == other.write());
        d->history().push(add_marker({make_element_id(), "again", 0, 0}));
    }
    {
        auto d = open(file);
        REQUIRE(d->recovery_available());
        d->discard_recovery();
        CHECK(markers(*d).write() == other.write());
    }
    REQUIRE(write_file_atomic(dir.path / ".oe-editor" / "recovery" / "markers.oetest" / "journal.bin",
                              Bytes{1, 2, 3}));
    auto d = open(file);
    CHECK_FALSE(d->recovery_available());
    CHECK_FALSE(d->take_problems().empty());
    // A file that cannot be read is not opened, and stays as it is.
    REQUIRE(write_file_atomic(dir.path / "broken.oetest", Bytes{9, 9}));
    CHECK_FALSE(OpenDocument::open(std::make_unique<TestDocument>(), dir.path / "broken.oetest", {}));
    CHECK(std::filesystem::file_size(dir.path / "broken.oetest") == 2);
}
