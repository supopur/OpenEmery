#include "oe/editor/new_prototype.hpp"

#include "oe/codec/native/prototype.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <map>
#include <string>

using namespace oe;
using editor::NewPrototype;
using editor::PrototypeKind;
using editor::PrototypeStart;

namespace {
struct Files {
    std::map<std::string, std::string> content;
    codec::legacy::FileReader reader() const {
        return [this](const std::string& path) -> std::optional<Bytes> {
            const auto at = content.find(path);
            if (at == content.end()) {
                return std::nullopt;
            }
            return Bytes(at->second.begin(), at->second.end());
        };
    }
};

NewPrototype from_model() {
    NewPrototype r;
    r.name = "Big Red Box";
    r.folder = "Prototypes/Objects/Mine";
    r.file = "big_red_box";
    r.model = "Models/box.glb";
    r.bounds = Aabb{{-10, -20, 0}, {10, 20, 30}};
    return r;
}
} // namespace

TEST_CASE("new prototype file names drop accents and odd characters") {
    CHECK(editor::file_name_from("Hasi\xC4\x8Dsk\xC3\xBD v\xC5\xAFz 2") == "Hasicsky_vuz_2");
    CHECK(editor::file_name_from("  a // b.. ") == "a_b");
    CHECK(editor::file_name_from("***").empty());
}

TEST_CASE("new prototype from a model has a model and a box to collide with") {
    Files files;
    const auto made = editor::make_prototype(files.reader(), from_model());
    REQUIRE(made);
    CHECK(made->path == "Prototypes/Objects/Mine/big_red_box.oeproto.toml");
    const auto read = codec::native::read_prototype(made->text);
    REQUIRE(read);
    CHECK(read->tree.path == "mod:Prototypes/Objects/Mine/big_red_box.e4p");
    const auto* root = read->tree.root.child("Prototype");
    REQUIRE(root);
    CHECK(root->get_string("Name") == "Big Red Box");
    CHECK(root->get_string("ModelName") == "mod:Models/box.glb");
    const auto* physics = root->child("PhysicsObject");
    REQUIRE(physics);
    CHECK(physics->get_float("modelTransZ") == 15.0f);
    const auto* body = physics->child("RigidBody");
    REQUIRE(body);
    CHECK(body->child("Geom")->get_float("length") == 30.0f);
}

TEST_CASE("new prototype refuses bad requests and taken names") {
    Files files;
    auto r = from_model();
    r.folder = "Models";
    CHECK_FALSE(editor::make_prototype(files.reader(), r));
    r = from_model();
    r.file = "a/b";
    CHECK_FALSE(editor::make_prototype(files.reader(), r));
    r = from_model();
    r.model.clear();
    CHECK_FALSE(editor::make_prototype(files.reader(), r));
    files.content["mod:Prototypes/Objects/Mine/big_red_box.e4p"] = "x";
    CHECK_FALSE(editor::make_prototype(files.reader(), from_model()));
}

TEST_CASE("new prototype copy stands alone and a variant holds only its changes") {
    Files files;
    auto base = from_model();
    base.file = "base";
    base.name = "Base";
    const auto first = editor::make_prototype(files.reader(), base);
    REQUIRE(first);
    files.content["mod:Prototypes/Objects/Mine/base.oeproto.toml"] = first->text;

    NewPrototype r;
    r.source = "mod:Prototypes/Objects/Mine/base.oeproto.toml";
    r.name = "Second";
    r.folder = "Prototypes/Objects/Mine";
    r.file = "second";
    r.start = PrototypeStart::Copy;
    const auto copy = editor::make_prototype(files.reader(), r);
    REQUIRE(copy);
    const auto copied = codec::native::read_prototype(copy->text);
    REQUIRE(copied);
    CHECK(copied->extends.empty());
    CHECK(copied->tree.root.child("Prototype")->get_string("Name") == "Second");
    CHECK(copied->tree.root.child("Prototype")->get_string("ModelName") == "mod:Models/box.glb");

    r.start = PrototypeStart::Variant;
    r.model = "Models/other.glb";
    const auto variant = editor::make_prototype(files.reader(), r);
    REQUIRE(variant);
    CHECK(variant->text.find("extends") != std::string::npos);
    CHECK(variant->text.find("PhysicsObject") == std::string::npos);
    files.content["mod:Prototypes/Objects/Mine/second.oeproto.toml"] = variant->text;
    const auto opened =
        codec::legacy::open_prototype(files.reader(), "mod:Prototypes/Objects/Mine/second.oeproto.toml");
    REQUIRE(opened);
    const auto* root = opened->definition.tree.root.child("Prototype");
    REQUIRE(root);
    CHECK(root->get_string("Name") == "Second");
    CHECK(root->get_string("ModelName") == "mod:Models/other.glb");
    CHECK(root->child("PhysicsObject") != nullptr);
}

TEST_CASE("new prototype is written into the mod and never over a file") {
    const auto folder = std::filesystem::temp_directory_path() / "oe_new_prototype_test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    Files files;
    const auto made = editor::create_prototype(files.reader(), folder, from_model());
    REQUIRE(made);
    CHECK(std::filesystem::exists(folder / "Prototypes/Objects/Mine/big_red_box.oeproto.toml"));
    CHECK_FALSE(editor::create_prototype(files.reader(), folder, from_model()));
    std::filesystem::remove_all(folder);
}
