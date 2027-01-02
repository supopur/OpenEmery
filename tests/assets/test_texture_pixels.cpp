#include "oe/assets/assets.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/core/text.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
using namespace oe;
namespace fs = std::filesystem;

struct Folder {
    fs::path path = fs::temp_directory_path() /
                    ("oe-pixels-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { fs::create_directories(path / "Textures"); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

Bytes picture(std::uint32_t side) {
    model::Image image{side, side, Bytes(std::size_t{side} * side * 4)};
    for (std::size_t i = 0; i < image.rgba.size(); ++i) {
        image.rgba[i] = static_cast<std::uint8_t>(i * 31 + i / 997);
    }
    auto png = codec::image::write_png(image);
    REQUIRE(png);
    return std::move(*png);
}

void write(const fs::path& path, const Bytes& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

std::shared_ptr<const model::Texture> wait_for(assets::TexturePixels& pixels) {
    for (int i = 0; i < 1000; ++i) {
        if (auto all = pixels.fetch(false)) {
            return all;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return nullptr;
}

void write_prototype(const fs::path& path, const char* xml) {
    Bytes data{0xff, 0xfe};
    const auto body = text::utf8_to_utf16le(xml);
    data.insert(data.end(), body.begin(), body.end());
    write(path, data);
}

TEST_CASE("vehicle equipment keeps nested hose switches independent of its root attachment") {
    Folder temp;
    const std::string mesh = "SRF, hose, 0, 0, 0, 0, 517, 0\n"
                             "D, 0, 0, 0, 0, 0, 256, 0, 0\n"
                             "D, 100, 0, 0, 0, 0, 256, 1024, 0\n"
                             "D, 0, 100, 0, 0, 0, 256, 0, 1024\n"
                             "P, 3, 1, 2, 3, 0, 0, 0, 0, 1\n";
    write(temp.path / "hose.v3o", Bytes(mesh.begin(), mesh.end()));
    write_prototype(temp.path / "hose.e4p", R"(<Prototype ModelName="mod:hose.v3o"/>)");
    write_prototype(temp.path / "kit.e4p", R"(<Prototype><Children>
        <Child ID="10" Filename="mod:hose.e4p" Instantiate="0"/>
        <Child ID="11" Name="hose" Filename="mod:hose.e4p" Instantiate="0"/>
        <Child ID="12" Name="reel" Filename="mod:hose.e4p" Instantiate="1" BurnStatus="0"/>
    </Children></Prototype>)");
    write_prototype(temp.path / "engine.e4p", R"(<Prototype><Children>
        <Child ID="5" Name="kit" Filename="mod:kit.e4p" Instantiate="1"/>
    </Children></Prototype>)");
    fs::create_directories(temp.path / "Prototypes/Vehicles");
    write_prototype(temp.path / "bar.e4p", R"(<Prototype ModelName="mod:hose.v3o">
        <lights><light id="1" corona="1" coronatex="flash.tga"/></lights>
    </Prototype>)");
    const char* mounted = R"(<Prototype><Children>
        <Child ID="7" Name="bar" Filename="mod:bar.e4p" Instantiate="0"/>
    </Children></Prototype>)";
    write_prototype(temp.path / "Prototypes/Vehicles/truck.e4p", mounted);
    write_prototype(temp.path / "object.e4p", mounted);
    vfs::Vfs files;
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    files.add_mount("base", std::move(*mount));
    assets::AssetLoader loader(files, 1);
    const auto engine = loader.prototype("mod:engine.e4p");
    REQUIRE(engine);
    REQUIRE(engine->parts.size() == 3);
    CHECK(engine->parts[0].burn_states == 0);
    const auto& hose = engine->parts[1];
    REQUIRE(hose.mounts.size() == 1);
    CHECK(hose.mounts.front().name == "kit/hose");
    CHECK_FALSE(hose.initially_visible());
    CHECK(hose.burn_states == 7);
    CHECK(engine->parts[2].initially_visible());
    CHECK(engine->parts[2].burn_states == 7);
    const auto truck = loader.prototype("mod:Prototypes/Vehicles/truck.e4p");
    REQUIRE(truck->parts.size() == 1);
    CHECK_FALSE(truck->parts[0].child_instantiated); // preserve the file's switch
    REQUIRE(truck->lights.size() == 1);
    CHECK(truck->lights[0].attachment == "bar");
    CHECK(truck->lights[0].default_enabled);
    const auto object = loader.prototype("mod:object.e4p");
    REQUIRE(object->lights.size() == 1);
    CHECK_FALSE(object->lights[0].default_enabled);
}

TEST_CASE("particle prototypes respect every attachment switch and the fire signal") {
    Folder temp;
    write_prototype(temp.path / "effect.e4p", R"(<Prototype isparticle="1" ModelName="plume"/>)");
    write_prototype(temp.path / "stack.e4p", R"(<Prototype><Children>
        <Child ID="12" Name="flare" Filename="mod:effect.e4p" Instantiate="0"/>
        <Child ID="13" Name="steam" Filename="mod:effect.e4p" Instantiate="1"/>
    </Children></Prototype>)");
    write_prototype(temp.path / "house.e4p", R"(<Prototype><Children>
        <Child ID="5" Name="stack" Filename="mod:stack.e4p" Instantiate="1"/>
        <Child ID="6" Name="FireSignal" Filename="mod:effect.e4p" Instantiate="0"/>
    </Children></Prototype>)");
    vfs::Vfs files;
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    files.add_mount("base", std::move(*mount));
    assets::AssetLoader loader(files, 1);
    const auto house = loader.prototype("mod:house.e4p");
    REQUIRE(house);
    REQUIRE(house->particles.size() == 3);
    const auto& flare = house->particles[0];
    const auto& steam = house->particles[1];
    const auto& smoke = house->particles[2];
    REQUIRE(flare.mounts.size() == 1);
    CHECK(flare.mounts.front().name == "stack/flare");
    const std::int32_t enable[] = {flare.mounts.front().id, 6};
    const std::int32_t hide_stack[] = {5};
    CHECK_FALSE(flare.active(true, false, {}, {}));
    CHECK(flare.active(true, false, enable, {}));
    CHECK_FALSE(flare.active(true, false, enable, hide_stack));
    CHECK(steam.active(true, false, {}, {}));
    CHECK_FALSE(steam.active(true, true, {}, hide_stack));
    CHECK_FALSE(smoke.active(false, true, {}, {}));
    CHECK(smoke.active(false, true, enable, {}));
    CHECK_FALSE(smoke.active(true, false, enable, {}));
}

TEST_CASE("legacy particle default uses the base emitter sprite only if the named file is missing") {
    Folder temp;
    model::Texture bc;
    bc.format = model::PixelFormat::Bc1;
    bc.width = bc.height = 4;
    bc.mip_levels = 1;
    bc.data = Bytes(8);
    const auto dds = codec::image::write_dds_bc(bc);
    REQUIRE(dds);
    fs::create_directories(temp.path / "Emitters");
    write(temp.path / "Emitters/default.dds", *dds);
    const char* name = "base:/Textures/Particles/DEFAULT.dds";
    for (const bool present : {false, true}) {
        if (present) {
            fs::create_directories(temp.path / "Textures/Particles");
            write(temp.path / "Textures/Particles/default.dds", *dds);
        }
        vfs::Vfs files;
        auto mount = vfs::DirectoryMount::open(temp.path);
        REQUIRE(mount);
        files.add_mount("base", std::move(*mount));
        assets::AssetLoader loader(files, 1);
        const auto t = loader.texture(name);
        REQUIRE(t->ok());
        CHECK((t == loader.texture("base:Emitters/default.dds")) == !present);
        CHECK_FALSE(loader.texture("base:Textures/Particles/other.dds")->ok());
    }
}

TEST_CASE("texture pixels: the large levels are dropped and read again, the small ones stay") {
    Folder temp;
    write(temp.path / "Textures/big.png", picture(512));
    write(temp.path / "Textures/little.png", picture(64));
    const auto png = codec::image::write_png({2, 1, {0, 0, 0, 255, 255, 255, 255, 0}});
    REQUIRE(png);
    write(temp.path / "Textures/big_REFMASK.PNG", *png);
    write(temp.path / "Textures/little_refmask.dds", Bytes{0});
    const auto dds = codec::image::write_dds_bc({model::PixelFormat::Bc1, 4, 4, Bytes(8)});
    REQUIRE(dds);
    write(temp.path / "Textures/paint.dds", *dds);
    write(temp.path / "Textures/paint_refmask.png", *png);
    vfs::Vfs files;
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    files.add_mount("mod", std::move(*mount));

    std::shared_ptr<const assets::CpuTexture> big;
    {
        assets::AssetLoader loader(files, 2);
        big = loader.texture("Textures/big.png");
        const auto little = loader.texture("Textures/little.png");
        CHECK_FALSE(little->reflection_mask);
        REQUIRE(big->reflection_mask);
        CHECK(big->reflection_mask == loader.texture("Textures/big_refmask.png"));
        CHECK_FALSE(big->reflection_mask->reflection_mask);
        const auto paint = loader.texture("Textures/paint.dds");
        REQUIRE(paint->reflection_mask);
        const auto mask = paint->reflection_mask->texture();
        REQUIRE(mask);
        CHECK(mask->width == 2);
        REQUIRE(mask->data.size() == 12);
        CHECK(mask->data[8] == 128); // the black and white texels average to half strength
        REQUIRE(big->pixels);
        REQUIRE(little->pixels);
        CHECK_FALSE(little->pixels->droppable());
        CHECK(little->pixels->small() == little->texture());

        const model::Texture before = *big->texture();
        CHECK(big->pixels->shape().width == 512);
        CHECK(big->pixels->small()->width == 256);
        CHECK(big->pixels->small()->data == render::texture_from_level(big->texture(), 1).data);

        REQUIRE(big->pixels->droppable());
        const std::weak_ptr<const model::Texture> old = big->texture();
        big->pixels->drop();
        CHECK(old.expired()); // the memory is free
        const auto again = wait_for(*big->pixels);
        REQUIRE(again);
        CHECK(*again == before);
        CHECK(*big->pixels->fetch(true) == before);
        CHECK(*big->texture() == before);

        // tidy() does it by itself, some frames after everything was loaded.
        const auto other = loader.texture("textures/BIG.png");
        CHECK(other == big);
    }
    // Without the loader nothing can be read again, and nobody hangs or crashes.
    CHECK_FALSE(big->pixels->fetch(false));
    CHECK_FALSE(big->pixels->fetch(true));
    CHECK_FALSE(big->picture().valid());
    CHECK(big->pixels->small()->width == 256);
}

TEST_CASE("texture pixels: tidy drops what was loaded, after a quiet time") {
    Folder temp;
    write(temp.path / "Textures/big.png", picture(512));
    vfs::Vfs files;
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    files.add_mount("mod", std::move(*mount));
    assets::AssetLoader loader(files, 1);
    const std::weak_ptr<const model::Texture> all = loader.texture("Textures/big.png")->texture();
    loader.tidy();
    CHECK_FALSE(all.expired());
    for (int i = 0; i < 1000 && !all.expired(); ++i) {
        loader.tidy();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(all.expired());
}

TEST_CASE("texture pixels: block-compressed levels in a pack are used where they lie") {
    Folder temp;
    model::Texture bc;
    bc.format = model::PixelFormat::Bc1;
    bc.width = bc.height = 512;
    bc.mip_levels = 10;
    std::size_t bytes = 0;
    for (std::uint32_t l = 0; l < bc.mip_levels; ++l) {
        bytes += model::texture_level_size(bc.format, 512u >> l, 512u >> l);
    }
    Bytes blocks(bytes);
    for (std::size_t i = 0; i < bytes; ++i) {
        blocks[i] = static_cast<std::uint8_t>(i * 7 + i / 1013);
    }
    bc.data = std::move(blocks);
    const auto dds = codec::image::write_dds_bc(bc);
    REQUIRE(dds);
    auto writer = vfs::PackWriter::create(temp.path / "mod.oemod");
    REQUIRE(writer);
    REQUIRE(writer->add("Textures/a.dds", *dds, vfs::PackCodec::Store));
    REQUIRE(writer->finish());

    std::shared_ptr<const model::Texture> kept;
    {
        vfs::Vfs files;
        auto pack = vfs::open_mount(temp.path / "mod.oemod");
        REQUIRE(pack);
        files.add_mount("mod", std::move(*pack));
        assets::AssetLoader loader(files, 1);
        const auto t = loader.texture("Textures/a.dds");
        REQUIRE(t->pixels);
        kept = t->texture();
        CHECK(kept->data.shared());
        CHECK(t->pixels->small()->data.shared());
        CHECK_FALSE(t->pixels->droppable()); // it takes no memory
        const auto ready = wait_for(*t->pixels);
        REQUIRE(ready);
        CHECK(ready == kept);
    }
    CHECK(*kept == bc); // the mapping lives as long as somebody uses it
}

} // namespace
