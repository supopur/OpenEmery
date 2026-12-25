#include "oe/drivers/mod_session.hpp"
#include "oe/drivers/mod_shaders.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

using namespace oe;
using namespace oe::drivers;

namespace {

// The engine's own program of a stage, as a mod's pack would carry it.
ModShader engine_shader(std::string_view name) {
    const BuiltinStage* s = find_builtin_stage(name);
    REQUIRE(s);
    ModShader out;
    out.stage = std::string(name);
    out.spirv.assign(s->spirv.begin(), s->spirv.end());
    out.msl = s->msl.empty() ? "fragment void main0() {}" : std::string(s->msl);
    out.samplers = s->samplers;
    out.storage_buffers = s->storage_buffers;
    out.uniform_buffers = s->uniform_buffers;
    return out;
}

std::string refusal(std::string_view stage, const Bytes& pack) {
    const auto parsed = parse_mod_shader(stage, pack);
    return parsed ? std::string() : parsed.error().message;
}

std::uint32_t word(const Bytes& b, std::size_t i) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + i * 4, 4);
    return v;
}

// Changes operand `operand` of the first instruction `op` that `matches`.
template <class F> void patch_spirv(Bytes& spirv, std::uint32_t op, std::size_t operand, std::uint32_t value, F matches) {
    for (std::size_t i = 5; i * 4 < spirv.size();) {
        const std::uint32_t first = word(spirv, i), count = first >> 16;
        REQUIRE(count > 0);
        if ((first & 0xffff) == op && matches(i)) {
            std::memcpy(spirv.data() + (i + 1 + operand) * 4, &value, 4);
            return;
        }
        i += count;
    }
    FAIL("no such instruction");
}

ModShaderCandidate mod(const std::string& name, std::initializer_list<std::string_view> stages) {
    ModShaderCandidate out;
    out.mod = name;
    for (const auto stage : stages) {
        out.files.push_back({std::string(stage), pack_mod_shader(engine_shader(stage))});
    }
    return out;
}

const auto everyone = [](const std::string&) { return true; };

} // namespace

TEST_CASE("mod shaders: every engine stage passes its own validation") {
    for (const BuiltinStage& s : builtin_stages()) {
        CAPTURE(std::string(s.name));
        CHECK(refusal(s.name, pack_mod_shader(engine_shader(s.name))) == "");
    }
}

TEST_CASE("mod shaders: the stage table covers the shader folder") {
    std::set<std::string> files, table;
    for (const auto& e : std::filesystem::directory_iterator(OE_SHADER_DIR)) {
        const auto ext = e.path().extension();
        if (ext == ".vert" || ext == ".frag") {
            files.insert(e.path().filename().string());
        }
    }
    for (const BuiltinStage& s : builtin_stages()) {
        table.insert(std::string(s.name));
    }
    CHECK(files == table);
    std::ifstream in(std::filesystem::path(OE_SHADER_DIR) / "mod_interface.version");
    std::uint32_t version = 0;
    in >> version;
    CHECK(version == kModInterfaceVersion);
}

TEST_CASE("mod shaders: damaged and foreign packs are refused with a reason") {
    const Bytes good = pack_mod_shader(engine_shader("tonemap.frag"));
    CHECK(refusal("tonemap.frag", good) == "");
    CHECK(refusal("tonemap.frag", {}) != "");
    Bytes old = good;
    old[3] = '1';
    CHECK(refusal("tonemap.frag", old).find("older engine") != std::string::npos);
    CHECK(refusal("tonemap.frag", pack_mod_shader(engine_shader("tonemap.frag"), kModInterfaceVersion + 1))
              .find("interface") != std::string::npos);
    Bytes flipped = good;
    flipped[kModShaderHeader + 100] ^= 1;
    CHECK(refusal("tonemap.frag", flipped).find("checksum") != std::string::npos);
    for (const std::size_t size : {std::size_t{4}, std::size_t{39}, good.size() - 1}) {
        CAPTURE(size);
        CHECK(refusal("tonemap.frag", Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size))) != "");
    }
    CHECK(refusal("nothing.frag", good) != "");
    CHECK(refusal("mesh.frag", good) != ""); // another stage's program
    CHECK(refusal("fullscreen.vert", good) != "");

    ModShader bad = engine_shader("tonemap.frag");
    bad.spirv.resize(bad.spirv.size() - 4);
    CHECK(refusal("tonemap.frag", pack_mod_shader(bad)) != "");
    bad = engine_shader("tonemap.frag");
    bad.samplers += 1;
    CHECK(refusal("tonemap.frag", pack_mod_shader(bad)).find("counts") != std::string::npos);
    bad = engine_shader("tonemap.frag");
    bad.msl += "\nfragment void x(texture2d<float> t [[texture(9)]]) {}";
    CHECK(refusal("tonemap.frag", pack_mod_shader(bad)).find("beyond") != std::string::npos);
    bad = engine_shader("tonemap.frag");
    bad.msl += "\nfragment void x(device float* p [[buffer(0)]]) {}";
    CHECK(refusal("tonemap.frag", pack_mod_shader(bad)).find("writable") != std::string::npos);
}

TEST_CASE("mod shaders: a changed binding or layout does not reach the driver") {
    // OpDecorate (71) target Binding (33) value: move a sampler to binding 9.
    ModShader moved = engine_shader("tonemap.frag");
    patch_spirv(moved.spirv, 71, 2, 9, [&](std::size_t i) { return word(moved.spirv, i + 2) == 33; });
    CHECK(refusal("tonemap.frag", pack_mod_shader(moved)).find("does not exist") != std::string::npos);
    // OpMemberDecorate (72) type member Offset (35) value: the second vec4 somewhere else.
    ModShader shifted = engine_shader("tonemap.frag");
    patch_spirv(shifted.spirv, 72, 3, 48, [&](std::size_t i) {
        return word(shifted.spirv, i + 3) == 35 && word(shifted.spirv, i + 2) == 1;
    });
    CHECK(refusal("tonemap.frag", pack_mod_shader(shifted)).find("does not match") != std::string::npos);
}

TEST_CASE("mod shaders: a mod is used whole or not at all, and the next one gets its turn") {
    auto broken = mod("top", {"tonemap.frag", "water.frag"});
    broken.files[1].data = Bytes{1, 2, 3};
    const auto lower = mod("lower", {"tonemap.frag"});
    const auto set = select_mod_shaders({broken, lower}, everyone);
    REQUIRE(set.stages.size() == 1);
    CHECK(set.stages[0].mod == "lower");
    CHECK(set.mods == std::vector<std::string>{"top", "lower"});
    CHECK(std::any_of(set.messages.begin(), set.messages.end(), [](const ModShaderMessage& m) {
        return m.problem && m.mod == "top" && m.stage == "water.frag";
    }));
}

TEST_CASE("mod shaders: mods that replace different stages work together, the higher wins a clash") {
    const auto set = select_mod_shaders(
        {mod("a", {"tonemap.frag"}), mod("b", {"water.frag"}), mod("c", {"tonemap.frag", "ui.frag"})}, everyone);
    REQUIRE(set.find("tonemap.frag"));
    CHECK(set.find("tonemap.frag")->mod == "a");
    CHECK(set.find("water.frag"));
    CHECK_FALSE(set.find("ui.frag")); // c lost the clash, so none of it is used
}

TEST_CASE("mod shaders: an untrusted mod is not used") {
    const auto set = select_mod_shaders({mod("a", {"tonemap.frag"}), mod("b", {"water.frag"})},
                                        [](const std::string& name) { return name == "b"; });
    CHECK_FALSE(set.find("tonemap.frag"));
    CHECK(set.find("water.frag"));
}

TEST_CASE("mod shaders: found in the mounted mods, trusted per mod, off after a run that died") {
    const auto root = std::filesystem::temp_directory_path() / "oe-test-mod-shaders";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "mymod" / "OpenEmery" / "Shaders");
    std::filesystem::create_directories(root / "state");
    {
        const Bytes pack = pack_mod_shader(engine_shader("tonemap.frag"));
        std::ofstream out(root / "mymod" / "OpenEmery" / "Shaders" / "tonemap.frag.oes", std::ios::binary);
        out.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
    }
    vfs::Vfs files;
    auto mounted = vfs::DirectoryMount::open(root / "mymod");
    REQUIRE(mounted);
    files.add_mount("mod", std::move(*mounted));
    {
        ModShaderSession session(root / "state", false);
        CHECK(session.load(files, true).stages.empty()); // not trusted yet
        REQUIRE(session.mods() == std::vector<std::string>{"mymod"});
        session.set_trusted("mymod", true);
        CHECK(session.load(files, true).stages.size() == 1);
        CHECK(std::filesystem::exists(root / "state" / "mod-shaders.running"));
        CHECK(session.load(files, false).stages.empty());
    }
    CHECK_FALSE(std::filesystem::exists(root / "state" / "mod-shaders.running"));
    CHECK(read_trusted_mods(root / "state" / "trusted-shader-mods.txt") == std::vector<std::string>{"mymod"});
    std::ofstream(root / "state" / "mod-shaders.running") << "died";
    {
        ModShaderSession session(root / "state", false);
        const auto set = session.load(files, true);
        CHECK(set.stages.empty());
        CHECK_FALSE(set.messages.empty());
        session.retry();
        CHECK(session.load(files, true).stages.size() == 1);
    }
    std::filesystem::remove_all(root);
}
