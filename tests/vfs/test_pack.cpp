#include "oe/vfs/pack.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace fs = std::filesystem;
using namespace oe::vfs;

namespace {

struct PackDir {
    fs::path path;
    PackDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("oe_pack_test_" + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~PackDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::size_t files() const {
        return static_cast<std::size_t>(
            std::distance(fs::directory_iterator(path), fs::directory_iterator()));
    }
};

oe::Bytes bytes(const std::string& text) { return oe::Bytes(text.begin(), text.end()); }

oe::Bytes slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return oe::Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spill(const fs::path& file, const oe::Bytes& data) {
    std::ofstream(file, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void write_sample(const fs::path& file) {
    auto writer = PackWriter::create(file);
    REQUIRE(writer);
    ContentHash hash{};
    hash[3] = 7;
    REQUIRE(writer->add("Models/Big.v3o", oe::Bytes(100'000, 'x'), PackCodec::Store));
    REQUIRE(writer->add("Specs\\Text.xml", bytes(std::string(5000, 'a')), PackCodec::Deflate, hash));
    REQUIRE(writer->add("empty.txt", {}, PackCodec::Deflate));
    writer->set_meta("name", "sample");
    writer->set_meta("version", "1");
    writer->set_meta("version", "2");
    REQUIRE(writer->finish());
}

} // namespace

TEST_CASE("Pack: round trip with both codecs, lookup by folded key and meta") {
    PackDir temp;
    const auto file = temp.path / "sample.oemod";
    write_sample(file);
    CHECK(temp.files() == 1);
    auto pack = PackMount::open(file);
    REQUIRE(pack);

    const auto* stored = (*pack)->find("models/big.v3o");
    REQUIRE(stored);
    CHECK(*stored == "Models/Big.v3o");
    CHECK_FALSE((*pack)->find("models/none.v3o"));
    auto big = (*pack)->read_raw("models/big.v3o");
    REQUIRE(big);
    CHECK(*big == oe::Bytes(100'000, 'x'));
    auto text = (*pack)->read_raw("specs/text.xml");
    REQUIRE(text);
    CHECK(*text == bytes(std::string(5000, 'a')));
    auto empty = (*pack)->read_raw("empty.txt");
    REQUIRE(empty);
    CHECK(empty->empty());
    CHECK_FALSE((*pack)->read_limited("models/big.v3o", 99'999));

    const auto* info = (*pack)->info("specs/text.xml");
    REQUIRE(info);
    CHECK(info->codec == PackCodec::Deflate);
    CHECK(info->size == 5000);
    CHECK(info->stored < 5000);
    CHECK(info->hash[3] == 7);
    CHECK((*pack)->info("models/big.v3o")->hash == ContentHash{});
    CHECK((*pack)->meta().at("name") == "sample");
    CHECK((*pack)->meta().at("version") == "2");
    CHECK((*pack)->folder_name() == "sample");

    std::size_t count = 0;
    (*pack)->for_each([&](const std::string&) { ++count; });
    CHECK(count == 3);
}

TEST_CASE("Pack: a stored entry is viewed in place and page aligned") {
    PackDir temp;
    const auto file = temp.path / "sample.oemod";
    write_sample(file);
    auto pack = PackMount::open(file);
    REQUIRE(pack);
    const auto first = (*pack)->view("models/big.v3o");
    const auto second = (*pack)->view("models/big.v3o");
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->data() == second->data());
    CHECK(first->size() == 100'000);
    CHECK(reinterpret_cast<std::uintptr_t>(first->data()) % 4096 == 0);
    CHECK_FALSE((*pack)->view("specs/text.xml"));
    CHECK_FALSE((*pack)->view("nothing"));
}

TEST_CASE("Pack: duplicate and unsafe paths are refused") {
    PackDir temp;
    auto writer = PackWriter::create(temp.path / "a.oemod");
    REQUIRE(writer);
    REQUIRE(writer->add("Maps/A.e4m", bytes("1"), PackCodec::Store));
    CHECK_FALSE(writer->add("maps\\a.e4m", bytes("2"), PackCodec::Store));
    for (const char* bad : {"", "/etc/passwd", "\\a", "C:/a", "a/../b", "..", "."}) {
        CHECK_FALSE(writer->add(bad, bytes("x"), PackCodec::Store));
    }
    REQUIRE(writer->finish());
    CHECK_FALSE(writer->add("late", bytes("x"), PackCodec::Store));
}

TEST_CASE("Pack: an unfinished writer leaves no file and keeps the old target") {
    PackDir temp;
    const auto file = temp.path / "a.oemod";
    {
        auto writer = PackWriter::create(file);
        REQUIRE(writer);
        REQUIRE(writer->add("a", bytes("x"), PackCodec::Store));
    }
    CHECK(temp.files() == 0);
    spill(file, bytes("old"));
    { auto writer = PackWriter::create(file); }
    CHECK(temp.files() == 1);
    CHECK(slurp(file) == bytes("old"));
}

TEST_CASE("Pack: truncated files and damaged headers or directories are refused") {
    PackDir temp;
    const auto file = temp.path / "a.oemod";
    write_sample(file);
    const oe::Bytes good = slurp(file);
    for (const std::size_t length : {std::size_t{0}, std::size_t{8}, std::size_t{55}, good.size() / 2,
                                     good.size() - 1}) {
        spill(file, oe::Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)));
        CHECK_FALSE(PackMount::open(file));
    }
    oe::ByteReader header(good);
    header.skip(16);
    const auto directory = static_cast<std::size_t>(*header.u64());
    REQUIRE(directory < good.size());
    for (std::size_t i = 0; i < good.size(); i = i + 1 == 56 ? directory : i + 1) {
        oe::Bytes bad = good;
        bad[i] = static_cast<std::uint8_t>(bad[i] ^ 0x5A);
        spill(file, bad);
        CHECK_FALSE(PackMount::open(file));
    }
}

TEST_CASE("Pack: a pack above a folder wins and open_mount picks the kind") {
    PackDir temp;
    const auto folder = temp.path / "base";
    fs::create_directories(folder);
    spill(folder / "shared.txt", bytes("base"));
    spill(folder / "only.txt", bytes("only"));
    const auto file = temp.path / "Mod.OEMOD";
    {
        auto writer = PackWriter::create(file);
        REQUIRE(writer);
        REQUIRE(writer->add("Shared.txt", bytes("pack"), PackCodec::Store));
        REQUIRE(writer->finish());
    }
    auto below = open_mount(folder);
    auto above = open_mount(file);
    REQUIRE(below);
    REQUIRE(above);
    CHECK(dynamic_cast<DirectoryMount*>(below->get()));
    CHECK(dynamic_cast<PackMount*>(above->get()));
    CHECK_FALSE(open_mount(folder / "only.txt"));
    CHECK_FALSE(open_mount(temp.path / "missing.oemod"));

    Vfs vfs;
    vfs.add_mount("base", std::move(*below));
    vfs.add_mount("mod", std::move(*above));
    auto shared = vfs.read("mod:shared.TXT");
    REQUIRE(shared);
    CHECK(*shared == bytes("pack"));
    auto only = vfs.read("only.txt");
    REQUIRE(only);
    CHECK(*only == bytes("only"));
}
