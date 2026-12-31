#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace oe::vfs;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("oe_vfs_test_" + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    void write(const std::string& rel, const oe::Bytes& data) const {
        const fs::path p = path / fs::path(std::u8string(reinterpret_cast<const char8_t*>(rel.data()), rel.size()));
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                 static_cast<std::streamsize>(data.size()));
    }
    void write(const std::string& rel, const std::string& text) const { write(rel, oe::Bytes(text.begin(), text.end())); }
};

std::string str(const oe::Bytes& b) { return std::string(b.begin(), b.end()); }

} // namespace

TEST_CASE("is_os_metadata checks the AppleDouble magic, not only the name") {
    const oe::Bytes apple = {0x00, 0x05, 0x16, 0x07, 0, 2};
    const oe::Bytes proto = {0x2A, 0x00, 0x00, 0x00};
    CHECK(is_os_metadata("._rtw.e4p", apple));
    CHECK_FALSE(is_os_metadata("._1.e4pe4p", proto)); // a real prototype in a mod
    CHECK(is_os_metadata(".DS_Store", {}));
    CHECK(is_os_metadata("Thumbs.db", {}));
    CHECK_FALSE(is_os_metadata("rtw.e4p", apple));
}

TEST_CASE("case-insensitive lookup, mod overlay and container unwrap") {
    TempDir base, mod;
    base.write("Specs/Materials.xml", "base materials");
    base.write("Models/Vehicles/rtw.v3o", "base rtw");
    base.write("Lang/čeština.txt", "utf8 name");
    mod.write("specs/materials.xml", "mod materials");
    const std::string packed = "packed in mod";
    mod.write("Models/packed.v3o", wrap_container({reinterpret_cast<const std::uint8_t*>(packed.data()), packed.size()}));
    mod.write("Models/._packed.v3o", oe::Bytes{0x00, 0x05, 0x16, 0x07, 0, 0});
    mod.write("Prototypes/._1.e4pe4p", oe::Bytes{0x2A, 0, 0, 0});

    auto bm = DirectoryMount::open(base.path);
    auto mm = DirectoryMount::open(mod.path);
    REQUIRE(bm.ok());
    REQUIRE(mm.ok());
    CHECK((*mm)->stats().skipped_os_metadata == 1);

    Vfs vfs;
    vfs.add_mount("base", std::move(*bm));
    vfs.add_mount("mod", std::move(*mm));

    ReadInfo info;
    auto m = vfs.read("SPECS\\MATERIALS.XML", &info);
    REQUIRE(m.ok());
    CHECK(str(*m) == "mod materials");
    CHECK(info.mount_name == "mod");

    auto r = vfs.read("mod:/models/vehicles/RTW.V3O");
    REQUIRE(r.ok());
    CHECK(str(*r) == "base rtw");

    auto p = vfs.read("models\\packed.V3O", &info);
    REQUIRE(p.ok());
    CHECK(str(*p) == packed);
    CHECK(info.was_container);
    auto raw = vfs.read_raw("models/packed.v3o");
    REQUIRE(raw.ok());
    CHECK(is_container(*raw));

    CHECK(vfs.exists("lang/čeština.txt"));
    CHECK(vfs.exists("Prototypes/._1.e4pe4p"));
    CHECK_FALSE(vfs.exists("Models/._packed.v3o"));
    // "base:" skips the mods: the base game's file, not the mod's override.
    auto b = vfs.read("base:/Specs/Materials.xml", &info);
    REQUIRE(b.ok());
    CHECK(str(*b) == "base materials");
    CHECK(info.mount_name == "base");
    CHECK_FALSE(vfs.exists("base:Models/packed.v3o"));
    CHECK_FALSE(vfs.exists("lang:Specs/Materials.xml")); // unknown device for now
    CHECK_FALSE(vfs.read("missing.txt").ok());

    CHECK(vfs.list().size() == 5);
}

TEST_CASE("archive names: the VFS lists and reads the repaired paths without renaming files") {
    TempDir temp;
    temp.write("Models/BA\u0328r/MA\u0304ller", "vehicle");
    temp.write("Models/StraS\u030ce/HE\u0304he", "road");
    auto mount = DirectoryMount::open(temp.path);
    REQUIRE(mount);
    Vfs vfs;
    vfs.add_mount("mod", std::move(*mount));
    const std::vector<std::string> names{"Models/Bär/Müller", "Models/Straße/Höhe"};
    CHECK(vfs.list() == names);
    auto vehicle = vfs.read_raw("models/bär/müller");
    auto road = vfs.read_raw("Models/Straße/Höhe");
    REQUIRE(vehicle);
    REQUIRE(road);
    CHECK(str(*vehicle) == "vehicle");
    CHECK(str(*road) == "road");
    CHECK_FALSE(fs::exists(temp.path / "Models" / u8"Bär"));
}

TEST_CASE("Unicode paths resolve both spellings and keep the original file on disk") {
    TempDir base, mod;
    base.write("Models/Brücke", "base");
    mod.write("Models/Bru\u0308cke", "overlay");
    auto bm = DirectoryMount::open(base.path);
    auto mm = DirectoryMount::open(mod.path);
    REQUIRE(bm);
    REQUIRE(mm);
    Vfs vfs;
    vfs.add_mount("base", std::move(*bm));
    vfs.add_mount("mod", std::move(*mm));
    CHECK(vfs.list() == std::vector<std::string>{"Models/Brücke"});
    auto overlay = vfs.read_raw("models/brücke");
    auto original = vfs.read_raw("base:Models/Bru\u0308cke");
    REQUIRE(overlay);
    REQUIRE(original);
    CHECK(str(*overlay) == "overlay");
    CHECK(str(*original) == "base");
    CHECK(fs::exists(mod.path / u8"Models/Bru\u0308cke"));
}

TEST_CASE("Unicode paths reject two equivalent disk names in one mount") {
    TempDir temp;
    temp.write("Brücke", "first");
    if (fs::exists(temp.path / u8"Bru\u0308cke"))
        return; // This filesystem only allows one spelling.
    temp.write("Bru\u0308cke", "second");
    auto mount = DirectoryMount::open(temp.path);
    REQUIRE_FALSE(mount);
    CHECK(mount.error().message.find("Ambiguous normalized paths") != std::string::npos);
}

TEST_CASE("opening a missing directory fails") {
    CHECK_FALSE(DirectoryMount::open("/nonexistent/openemery/dir").ok());
}

TEST_CASE("a folder of many nested folders is indexed whole and read back") {
    TempDir dir;
    std::vector<std::string> names{"top.txt", "a/one.txt", "a/b/two.txt", "a/b/c/three.txt", "a/b/c/d/four.txt",
                                   "a/z.txt", "empty.bin"};
    for (int i = 0; i < 20; ++i) {
        names.push_back("Models/kind" + std::to_string(i % 5) + "/n" + std::to_string(i) + "/File.v3o");
    }
    for (const auto& name : names) {
        dir.write(name, name == "empty.bin" ? std::string() : name);
    }
    auto mount = DirectoryMount::open(dir.path);
    REQUIRE(mount);
    CHECK((*mount)->stats().files == names.size());
    Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    for (const auto& name : names) {
        const auto data = vfs.read(name);
        REQUIRE(data);
        CHECK(str(*data) == (name == "empty.bin" ? std::string() : name));
    }
    CHECK(vfs.list().size() == names.size());
    CHECK_FALSE(vfs.mount(0).read_limited("top.txt", 3).ok());
}

TEST_CASE("Large directory reads preserve block boundaries, final bytes and size limits") {
    TempDir dir;
    oe::Bytes bytes(2 * 256 * 1024 + 17);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(i % 251);
    dir.write("large.bin", bytes);
    auto mount = DirectoryMount::open(dir.path);
    REQUIRE(mount);
    CHECK_FALSE((*mount)->read_limited("large.bin", bytes.size() - 1));
    const auto data = (*mount)->read_limited("large.bin", bytes.size());
    REQUIRE(data);
    CHECK(*data == bytes);
}
