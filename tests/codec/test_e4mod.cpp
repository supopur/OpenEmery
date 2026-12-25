#include "oe/codec/legacy/e4mod.hpp"

#include <doctest/doctest.h>
#include <zlib.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

void put_u32(oe::Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}

void put_lstr(oe::Bytes& out, std::string_view s) {
    put_u32(out, static_cast<std::uint32_t>(s.size() + 1));
    out.insert(out.end(), s.begin(), s.end());
    out.push_back(0);
}

oe::Bytes zlib_compress(oe::ByteView data) {
    uLongf bound = compressBound(static_cast<uLong>(data.size()));
    oe::Bytes out(bound);
    const int rc = compress2(out.data(), &bound, data.data(), static_cast<uLong>(data.size()), Z_DEFAULT_COMPRESSION);
    REQUIRE(rc == Z_OK);
    out.resize(bound);
    return out;
}

void append_chunked_payload(oe::Bytes& out, oe::ByteView data) {
    if (data.empty()) {
        const auto c = zlib_compress({});
        put_u32(out, static_cast<std::uint32_t>(c.size()));
        put_u32(out, 0);
        out.insert(out.end(), c.begin(), c.end());
        return;
    }
    std::size_t off = 0;
    while (off < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(65535, data.size() - off);
        const auto c = zlib_compress(data.subspan(off, chunk));
        put_u32(out, static_cast<std::uint32_t>(c.size()));
        put_u32(out, static_cast<std::uint32_t>(chunk));
        out.insert(out.end(), c.begin(), c.end());
        off += chunk;
    }
}

void patch_u32(oe::Bytes& out, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

} // namespace

TEST_CASE("e4mod reads index, windows-1252 names, zero-byte and multi-chunk files") {
    oe::Bytes archive;
    // Header: "E4MP" + 5 bytes
    archive.insert(archive.end(), {'E', '4', 'M', 'P', 0x00, 0x01, 0x01, 0x00, 0x00});

    // Root dir ("TestMod"): 1 subdir ("Wei\xdf"), 1 file ("empty.txt")
    put_lstr(archive, "TestMod");
    put_u32(archive, 1);
    put_lstr(archive, "Wei\xdf");
    put_u32(archive, 1);
    put_lstr(archive, "empty.txt");
    const std::size_t off_empty = archive.size();
    put_u32(archive, 0);
    put_u32(archive, 0);

    // Subdir ("Wei\xdf"): 0 subdirs, 1 file ("T\xfcr.bin")
    put_lstr(archive, "Wei\xdf");
    put_u32(archive, 0);
    put_u32(archive, 1);
    put_lstr(archive, "T\xfcr.bin");
    const std::size_t off_big = archive.size();
    put_u32(archive, 0);
    const std::uint32_t big_size = 70000;
    put_u32(archive, big_size);

    // 4-byte tree terminator
    put_u32(archive, 0);

    // Payloads
    patch_u32(archive, off_empty, static_cast<std::uint32_t>(archive.size()));
    append_chunked_payload(archive, {});

    oe::Bytes big_data(big_size);
    for (std::size_t i = 0; i < big_data.size(); ++i) {
        big_data[i] = static_cast<std::uint8_t>((i * 31u + 7u) & 0xFFu);
    }
    patch_u32(archive, off_big, static_cast<std::uint32_t>(archive.size()));
    append_chunked_payload(archive, big_data);

    auto pkg = oe::codec::legacy::read_e4mod_index(archive);
    REQUIRE(pkg);
    CHECK(pkg->mod_name == "TestMod");
    REQUIRE(pkg->dirs.size() == 1);
    CHECK(pkg->dirs[0] == "Wei\xc3\x9f");
    REQUIRE(pkg->files.size() == 2);
    CHECK(pkg->files[0].path == "empty.txt");
    CHECK(pkg->files[0].size == 0);
    CHECK(pkg->files[1].path == "Wei\xc3\x9f/T\xc3\xbcr.bin");
    CHECK(pkg->files[1].size == big_size);

    auto empty_out = oe::codec::legacy::read_e4mod_file(archive, pkg->files[0]);
    REQUIRE(empty_out);
    CHECK(empty_out->empty());

    auto big_out = oe::codec::legacy::read_e4mod_file(archive, pkg->files[1]);
    REQUIRE(big_out);
    CHECK(*big_out == big_data);

    // Disk extraction round-trip
    const auto tmp = std::filesystem::temp_directory_path() / "oe_test_e4mod";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    const auto archive_path = tmp / "test.e4mod";
    {
        std::ofstream f(archive_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size()));
    }
    auto stats = oe::codec::legacy::extract_e4mod(archive_path, tmp / "out");
    REQUIRE(stats);
    CHECK(stats->mod_name == "TestMod");
    CHECK(stats->files_written == 2);
    CHECK(stats->bytes_written == big_size);
    CHECK(std::filesystem::exists(tmp / "out" / "TestMod" / "empty.txt"));
    std::filesystem::remove_all(tmp, ec);
}

TEST_CASE("e4mod rejects bad magic and path traversal") {
    const oe::Bytes bad_magic = {'B', 'A', 'D', '!', 0, 0, 0, 0, 0};
    CHECK(!oe::codec::legacy::read_e4mod_index(bad_magic));

    oe::Bytes traversal;
    traversal.insert(traversal.end(), {'E', '4', 'M', 'P', 0, 1, 1, 0, 0});
    put_lstr(traversal, "Mod");
    put_u32(traversal, 0);
    put_u32(traversal, 1);
    put_lstr(traversal, "../evil.txt");
    put_u32(traversal, 0);
    put_u32(traversal, 0);
    put_u32(traversal, 0);

    const auto tmp = std::filesystem::temp_directory_path() / "oe_test_e4mod_trav";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    const auto archive_path = tmp / "trav.e4mod";
    {
        std::ofstream f(archive_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(traversal.data()), static_cast<std::streamsize>(traversal.size()));
    }
    CHECK(!oe::codec::legacy::extract_e4mod(archive_path, tmp / "out"));
    std::filesystem::remove_all(tmp, ec);
}

namespace {

// One file "name" in the root, its single chunk claiming `chunk_size` uncompressed bytes.
oe::Bytes one_file_archive(std::string_view name, std::uint32_t declared, std::uint32_t chunk_size) {
    oe::Bytes a;
    a.insert(a.end(), {'E', '4', 'M', 'P', 0, 1, 1, 0, 0});
    put_lstr(a, "Mod");
    put_u32(a, 0);
    put_u32(a, 1);
    put_lstr(a, name);
    const std::size_t offset = a.size();
    put_u32(a, 0);
    put_u32(a, declared);
    put_u32(a, 0);
    patch_u32(a, offset, static_cast<std::uint32_t>(a.size()));
    const oe::Bytes c = zlib_compress({});
    put_u32(a, static_cast<std::uint32_t>(c.size()));
    put_u32(a, chunk_size);
    a.insert(a.end(), c.begin(), c.end());
    return a;
}

} // namespace

TEST_CASE("e4mod refuses sizes and names that ask for too much") {
    using namespace oe::codec::legacy;
    // A chunk or a file far beyond what is there is refused before it is allocated.
    for (const auto& [declared, chunk] : {std::pair{0xffffffffu, 0xffffffffu}, std::pair{16u, 0x7fffffffu},
                                         std::pair{0xffffffffu, 64u}}) {
        const oe::Bytes a = one_file_archive("a.bin", declared, chunk);
        const auto pkg = read_e4mod_index(a);
        REQUIRE(pkg);
        CHECK_FALSE(read_e4mod_file(a, pkg->files[0]));
    }

    CHECK_FALSE(read_e4mod_index(one_file_archive(std::string(kMaxE4modPath + 1, 'x'), 0, 0)));

    const auto tmp = std::filesystem::temp_directory_path() / "oe_test_e4mod_limits";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    const auto extract = [&](const oe::Bytes& a, const E4modExtractOptions& options) {
        const auto path = tmp / "a.e4mod";
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(a.data()), static_cast<std::streamsize>(a.size()));
        }
        return extract_e4mod(path, tmp / "out", options).ok();
    };
    for (const char* device : {"NUL", "con.txt", "Com1.xml", "lpt9", "aux .dds"}) {
        CAPTURE(device);
        CHECK_FALSE(extract(one_file_archive(device, 0, 0), {}));
    }
    CHECK(extract(one_file_archive("console.txt", 0, 0), {}));
    E4modExtractOptions small;
    small.max_total_bytes = 8;
    CHECK_FALSE(extract(one_file_archive("a.bin", 9, 9), small));
    std::filesystem::remove_all(tmp, ec);
}

TEST_CASE("e4mod install keeps the replaced copy and leaves it alone when the archive is damaged") {
    namespace fs = std::filesystem;
    const auto archive = [](std::string_view text) {
        oe::Bytes out{'E', '4', 'M', 'P', 0x00, 0x01, 0x01, 0x00, 0x00};
        put_lstr(out, "Town");
        put_u32(out, 0);
        put_u32(out, 1);
        put_lstr(out, "a.txt");
        const std::size_t at = out.size();
        put_u32(out, 0);
        put_u32(out, static_cast<std::uint32_t>(text.size()));
        put_u32(out, 0);
        patch_u32(out, at, static_cast<std::uint32_t>(out.size()));
        append_chunked_payload(out, oe::ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
        return out;
    };
    const fs::path root = fs::temp_directory_path() / "oe_e4mod_install_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const fs::path file = root / "town.e4mod", mods = root / "mods";
    const auto write = [&](const oe::Bytes& bytes) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    const auto text = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };

    write(archive("one"));
    auto first = oe::codec::legacy::install_e4mod(file, mods);
    REQUIRE(first);
    CHECK(first->previous.empty());
    CHECK(text(mods / "Town" / "a.txt") == "one");

    write(archive("two"));
    auto second = oe::codec::legacy::install_e4mod(file, mods);
    REQUIRE(second);
    CHECK(text(mods / "Town" / "a.txt") == "two");
    CHECK(text(second->previous / "a.txt") == "one");

    oe::Bytes cut = archive("three");
    cut.resize(cut.size() - 4);
    write(cut);
    CHECK(!oe::codec::legacy::install_e4mod(file, mods));
    CHECK(text(mods / "Town" / "a.txt") == "two");
    CHECK(!fs::exists(mods / ".installing"));
    fs::remove_all(root);
}
