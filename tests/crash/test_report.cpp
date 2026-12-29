#include "oe/crash/crash.hpp"
#include "oe/crash/report.hpp"
#include "record.hpp"

#include <doctest/doctest.h>

#include <fstream>

using namespace oe;
namespace fs = std::filesystem;

namespace {
struct Folder {
    fs::path path = fs::temp_directory_path() / ("oe-crash-test-" + std::to_string(crash::process_id()));
    Folder() {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
void write(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary) << text;
}
std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace

TEST_CASE("crash report: names and addresses are hidden") {
    const crash::Private names{"/Users/novak", "novak", "Novak-PC"};
    CHECK(crash::scrub("open /Users/novak/Mods/a.e4p", names) == "open ~/Mods/a.e4p");
    CHECK(crash::scrub("NOVAK on novak-pc, novakova stays", names) == "<user> on <computer>, novakova stays");
    CHECK(crash::scrub("joined from 192.168.1.20:42140.", names) == "joined from <address>:42140.");
    CHECK(crash::scrub("driver 31.0.15.3623, version 1.2.3.4.5, build 0.1.4", names) ==
          "driver 31.0.15.3623, version 1.2.3.4.5, build 0.1.4");
    const crash::Private windows{"C:\\Users\\Eva", "Eva", "PC"};
    CHECK(crash::scrub("c:\\users\\eva\\x C:/Users/Eva/y Evakuace", windows) == "~\\x ~/y Evakuace");
    CHECK(crash::scrub("plain", {}) == "plain");
}

TEST_CASE("crash report: a function calling itself takes one line") {
    crash::Report report;
    for (const std::uint64_t address : {1, 7, 7, 7, 7, 9, 9, 3}) {
        report.frames.push_back({address, "game", address, {}});
    }
    CHECK(crash::to_text(report).find(" 0  game+0x1\n 1  game+0x7\n    the same 3 more times\n 5  game+0x9\n"
                                      " 6  game+0x9\n 7  game+0x3\n") != std::string::npos);
}

TEST_CASE("crash report: a record becomes a report") {
    Folder folder;
    const fs::path file = folder.path / "session-1.bin", log = folder.path / "game.log";
    write(log, "first\r\nsecond\n");
    auto* r = crash::map_record(file, true);
    REQUIRE(r);
    crash::put(r->name, "OpenEmery");
    crash::put(r->program_version, "0.1.4");
    const auto path = log.u8string();
    crash::put(r->log_file, {reinterpret_cast<const char*>(path.data()), path.size()});
    crash::put(r->restart[0], "/bin/game");
    crash::put(r->restart[1], "--legacy-ui");
    crash::put(r->facts[0].key, "Mod");
    crash::put(r->facts[0].value, "Hradec\xff 1.0");
    crash::put(r->facts[1].key, "Map"); // no value: left out
    r->reason = static_cast<std::uint32_t>(crash::Reason::Stack);
    r->crashed_at = 1766000000;
    r->frame_count = 100000; // a damaged count
    r->addresses[0] = 0x1234;
    r->addresses[1] = 0x5678;
    crash::put(r->frames[1].module, "oe-game");
    r->frames[1].offset = 0x78;
    r->state = static_cast<std::uint32_t>(crash::State::Crashed);
    crash::unmap_record(r);

    auto report = crash::read_record(file);
    REQUIRE(report);
    CHECK(report->reason == "A function called itself too many times");
    CHECK(report->facts.size() == 1);
    CHECK(report->facts[0].second == "Hradec? 1.0");
    CHECK(report->frames.size() == crash::kFrames);
    CHECK(report->log == std::vector<std::string>{"first", "second"});
    CHECK(report->restart == std::vector<std::string>{"/bin/game", "--legacy-ui"});
    report->player = "nothing much";
    const auto saved = crash::save(*report);
    REQUIRE(saved);
    const std::string text = read(*saved);
    CHECK(text.starts_with("OpenEmery 0.1.4 crashed\n"));
    CHECK(text.find("nothing much") != std::string::npos);
    CHECK(text.find(" 0  0x1234\n 1  oe-game+0x78\n") != std::string::npos);

    write(folder.path / "session-2.bin", "not a record");
    CHECK_FALSE(crash::read_record(folder.path / "session-2.bin"));
}

TEST_CASE("crash report: what a dead program left is shown once") {
    Folder folder;
    const auto make = [&](const char* name, crash::State state, std::uint64_t pid) {
        auto* r = crash::map_record(folder.path / name, true);
        REQUIRE(r);
        r->pid = pid;
        r->crashed_at = 1766000000;
        r->state = static_cast<std::uint32_t>(state);
        crash::unmap_record(r);
    };
    constexpr std::uint64_t kNobody = 0x3ffffff0;
    make("session-a.bin", crash::State::Crashed, kNobody);
    make("session-b.bin", crash::State::Running, kNobody);
    make("session-c.bin", crash::State::Running, crash::process_id());
    CHECK(crash::pending(folder.path) == std::vector<fs::path>{folder.path / "session-a.bin"});
    CHECK_FALSE(fs::exists(folder.path / "session-b.bin"));
    CHECK(fs::exists(folder.path / "session-c.bin"));
    crash::mark_shown(folder.path / "session-a.bin");
    CHECK(crash::pending(folder.path).empty());
}

TEST_CASE("crash report: old logs and reports are kept in number") {
    Folder folder;
    const fs::path log = folder.path / "Game.log";
    for (int i = 0; i < 5; ++i) {
        write(log, std::to_string(i));
        crash::rotate_log(log, 3);
        CHECK_FALSE(fs::exists(log));
    }
    CHECK(read(folder.path / "Game.1.log") == "4");
    CHECK(read(folder.path / "Game.3.log") == "2");
    CHECK_FALSE(fs::exists(folder.path / "Game.4.log"));

    crash::Report report;
    report.folder = folder.path;
    for (int i = 10; i < 35; ++i) {
        report.stamp = "crash-" + std::to_string(i);
        CHECK(crash::save(report));
    }
    CHECK_FALSE(fs::exists(folder.path / "crash-14.txt"));
    CHECK(fs::exists(folder.path / "crash-15.txt"));
}
