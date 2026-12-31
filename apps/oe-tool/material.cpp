#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/materials/ball.hpp"
#include "oe/materials/convert.hpp"
#include "oe/materials/import.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

std::filesystem::path utf8(const std::string& path) {
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

std::optional<float> scalar(const std::string& text) {
    float number = 0;
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(number)) return {};
    return number;
}

constexpr std::uint32_t kMaxSide = 8192; // the engine refuses larger maps
constexpr std::uintmax_t kMaxFile = std::uintmax_t{256} << 20;

// `gray16`, if given, gets the samples of a 16-bit PNG, which the 8-bit picture would round away.
oe::Result<oe::model::Image> read_map(const std::string& file, std::vector<std::uint16_t>* gray16) {
    std::error_code ec;
    const auto length = std::filesystem::file_size(utf8(file), ec);
    if (ec || length > kMaxFile) return oe::make_error("cannot open image, or larger than 256 MB");
    std::ifstream in(utf8(file), std::ios::binary);
    if (!in) return oe::make_error("cannot open image");
    const oe::Bytes bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto too_large = [](std::uint32_t w, std::uint32_t h) { return !w || !h || w > kMaxSide || h > kMaxSide; };
    if (oe::codec::image::is_dds(bytes)) {
        auto tex = oe::codec::image::read_dds(bytes);
        if (!tex) return tex.error();
        if (too_large(tex->width, tex->height)) return oe::make_error("expected dimensions from 1 to 8192");
        return oe::codec::image::decode_level(*tex, std::max(tex->width, tex->height));
    }
    // The size from the header, before anything is decoded.
    const auto size = oe::codec::image::image_size(bytes);
    if (!size) return size.error();
    if (too_large(size->width, size->height)) return oe::make_error("expected dimensions from 1 to 8192");
    if (gray16 && bytes.size() > 24 && bytes[0] == 0x89 && bytes[24] == 16) {
        auto gray = oe::codec::image::read_gray_png(bytes, 16);
        if (!gray) return gray.error();
        *gray16 = std::move(gray->samples);
    }
    return oe::codec::image::read_image(bytes);
}

bool write_map(const std::filesystem::path& path, const oe::model::Image& image) {
    auto png = oe::codec::image::write_png(image);
    if (!png) return false;
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    out.close();
    return out.good();
}

std::uint8_t channel(float v) {
    return static_cast<std::uint8_t>(std::lround(255 * std::clamp(v, 0.0f, 1.0f)));
}

} // namespace

int cmd_material_pack(const std::vector<std::string>& args, const std::string& out) {
    if (args.size() != 7 || out.empty()) {
        std::fprintf(stderr, "material-pack --out <base> <normal or strength> <height> <roughness> "
                             "<metallic> <occlusion> <emission> <f0>\n");
        return 2;
    }
    const auto fail = [](const std::string& message) {
        std::fprintf(stderr, "material-pack: %s\n", message.c_str());
        return 1;
    };
    // Each input is an image or an explicit constant. Do not select defaults by asset name.
    std::array<oe::model::Image, 7> inputs;
    std::array<float, 7> values{};
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint16_t> fine_height;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        std::error_code ec;
        const bool is_file = std::filesystem::is_regular_file(utf8(args[i]), ec); // a file named "1" is a file
        if (const auto value = scalar(args[i]); value && !is_file) {
            if (i != 0 && (*value < 0 || *value > 1)) return fail("expected channel in [0,1]");
            values[i] = *value;
            continue;
        }
        auto img = read_map(args[i], i == 1 ? &fine_height : nullptr);
        if (!img) return fail(args[i] + ": " + img.error().message);
        if (w && (img->width != w || img->height != h)) return fail("image sizes must match");
        w = img->width;
        h = img->height;
        inputs[i] = std::move(*img);
    }
    if (!w) w = h = 1;
    const auto sample = [&](std::size_t i, std::size_t pixel) {
        return inputs[i].width ? inputs[i].rgba[pixel * 4] / 255.0f : values[i];
    };
    const auto height = [&](std::uint32_t x, std::uint32_t y) {
        const std::size_t i = std::size_t{y % h} * w + (x % w);
        return fine_height.empty() ? sample(1, i) : static_cast<float>(fine_height[i]) / 65535.0f;
    };
    oe::model::Image surface{w, h, oe::Bytes(std::size_t{w} * h * 4)};
    oe::model::Image response = surface;
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto i = y * w + x;
            auto* p = surface.rgba.data() + i * 4;
            if (inputs[0].width) {
                p[0] = inputs[0].rgba[i * 4];
                p[1] = inputs[0].rgba[i * 4 + 1];
            } else {
                const float dx = (height(x + w - 1, y) - height(x + 1, y)) * (0.5f * values[0]);
                const float dy = (height(x, y + h - 1) - height(x, y + 1)) * (0.5f * values[0]);
                const float len = std::hypot(dx, dy, 1.0f);
                p[0] = channel(0.5f + 0.5f * dx / len);
                p[1] = channel(0.5f + 0.5f * dy / len);
            }
            p[2] = channel(sample(1, i));
            p[3] = channel(sample(2, i));
            for (std::size_t k = 0; k < 4; ++k) response.rgba[i * 4 + k] = channel(sample(k + 3, i));
        }
    }
    // Both or neither: written beside, then renamed, so a failure does not leave half a pair.
    const std::filesystem::path targets[] = {utf8(out + ".surface.png"), utf8(out + ".response.png")};
    std::filesystem::path temporary[] = {targets[0], targets[1]};
    for (auto& path : temporary) path += ".tmp";
    std::error_code ec;
    bool written = write_map(temporary[0], surface) && write_map(temporary[1], response);
    for (std::size_t i = 0; written && i < 2; ++i) {
        std::filesystem::rename(temporary[i], targets[i], ec);
        written = !ec;
    }
    if (!written) {
        for (const auto& path : temporary) std::filesystem::remove(path, ec);
        return fail("could not write maps for " + out);
    }
    std::printf("%s: %u x %u surface and response maps\n", out.c_str(), w, h);
    return 0;
}

namespace {

namespace native = oe::codec::native;
namespace materials = oe::materials;

std::string text_of(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

int material_error(const std::string& command, const std::string& message) {
    std::fprintf(stderr, "%s: %s\n", command.c_str(), message.c_str());
    return 1;
}

// A name below Materials/, with folders: "Ground/cobblestone".
bool usable_material_name(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.back() == '/' || name.find("//") != std::string::npos) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
               c == '/';
    });
}

int import_material(const std::vector<std::string>& args, bool force) {
    const std::string command = "material-import";
    std::error_code ec;
    auto source = std::filesystem::weakly_canonical(utf8(args[0]), ec);
    if (ec) return material_error(command, "cannot open " + args[0]);
    if (source.filename().empty()) source = source.parent_path(); // "folder/"
    const auto mod = utf8(args[1]);
    if (!std::filesystem::is_directory(mod, ec)) return material_error(command, args[1] + " is not a folder");
    auto files = materials::open_source(source);
    if (!files) return material_error(command, files.error().message);
    auto proposal = materials::propose(std::move(*files), text_of(source.filename()));
    if (!proposal) return material_error(command, proposal.error().message);
    const std::string name = args.size() > 2 ? args[2] : proposal->name;
    if (!usable_material_name(name)) return material_error(command, "a name is letters, digits, _, - and /");

    // As the editor does: a folder of its own with the material and its pictures.
    const std::string folder = "Materials/" + name;
    const std::string file = folder + "/" + name.substr(name.find_last_of('/') + 1) +
                             std::string(native::kMaterialSuffix);
    if (!force) {
        std::vector<std::string> targets{file};
        for (const auto& picture : proposal->files) targets.push_back(folder + "/" + picture.name);
        for (const auto& target : targets) {
            if (std::filesystem::exists(mod / utf8(target), ec)) {
                return material_error(command, target + " exists; --force overwrites");
            }
        }
    }
    std::filesystem::create_directories(mod / utf8(folder), ec);
    if (ec) return material_error(command, "cannot create " + folder + ": " + ec.message());
    for (const auto& picture : proposal->files) {
        if (auto saved = oe::editor::write_file_atomic(mod / utf8(folder + "/" + picture.name), picture.data); !saved) {
            return material_error(command, picture.name + ": " + saved.error().message);
        }
    }
    auto material = proposal->material;
    for (oe::model::MapRef* map : {&material.base_color, &material.normal, &material.roughness, &material.metallic,
                                   &material.height, &material.occlusion, &material.alpha, &material.emission}) {
        if (!map->empty()) map->path = folder + "/" + map->path;
    }
    const std::string text = native::write_material(material, file);
    if (auto saved = oe::editor::write_file_atomic(mod / utf8(file), oe::Bytes(text.begin(), text.end())); !saved) {
        return material_error(command, file + ": " + saved.error().message);
    }
    for (const auto& note : proposal->notes) std::printf("%s\n", note.c_str());
    for (const auto& unused : proposal->unused) std::printf("not used: %s\n", unused.c_str());
    std::printf("%s: %zu pictures\n", file.c_str(), proposal->files.size());
    return 0;
}

bool mount(oe::vfs::Vfs& files, const std::string& folder, const std::string& name) {
    auto directory = oe::vfs::DirectoryMount::open(utf8(folder));
    if (!directory) {
        std::fprintf(stderr, "%s: %s\n", folder.c_str(), directory.error().message.c_str());
        return false;
    }
    files.add_mount(name, std::move(*directory));
    return true;
}

struct Loaded {
    oe::model::SurfaceMaterial material;
    materials::TextureSet set;
};

oe::Result<Loaded> load_material(const oe::vfs::Vfs& files, const std::string& path, std::uint32_t max_side,
                                 bool compress, std::vector<std::string>& warnings) {
    const materials::FileReader read = [&](const std::string& p) { return files.read(p); };
    const native::MaterialExists exists = [&](const std::string& p) { return files.exists(p); };
    const materials::MaterialLookup lookup = [&](const std::string& p) {
        return native::read_material(p, read, exists);
    };
    auto material = native::read_material(path, read, exists, &warnings);
    if (!material) return material.error();
    auto set = materials::convert(*material, read, lookup, max_side, 0, compress);
    if (!set) return set.error();
    warnings.insert(warnings.end(), set->warnings.begin(), set->warnings.end());
    return Loaded{std::move(*material), std::move(*set)};
}

// Later folders lie on top, as mods do.
int check_materials(const std::vector<std::string>& folders) {
    oe::vfs::Vfs files;
    for (std::size_t i = 0; i < folders.size(); ++i) {
        if (!mount(files, folders[i], "folder" + std::to_string(i))) return 2;
    }
    std::size_t count = 0, broken = 0, warned = 0;
    for (const std::string& path : files.list()) {
        if (!native::is_material_path(path)) continue;
        ++count;
        std::vector<std::string> warnings;
        const auto loaded = load_material(files, path, materials::kMaxSide, true, warnings);
        for (const auto& warning : warnings) std::printf("%s: warning: %s\n", path.c_str(), warning.c_str());
        warned += warnings.size();
        if (!loaded) {
            ++broken;
            std::printf("%s: error: %s\n", path.c_str(), loaded.error().message.c_str());
            continue;
        }
        const auto& set = loaded->set;
        std::uint32_t side = 0;
        for (const auto* texture : {&set.color, &set.surface, &set.response}) {
            if (*texture) side = std::max({side, (*texture)->width, (*texture)->height});
        }
        std::printf("%s: pictures %u px, textures %u px, %.2f MB\n", path.c_str(), set.source_side, side,
                    static_cast<double>(set.bytes()) / 1e6);
    }
    std::printf("%zu materials, %zu errors, %zu warnings\n", count, broken, warned);
    return broken == 0 ? 0 : 1;
}

int draw_material(const std::vector<std::string>& args) {
    const std::string command = "material-ball";
    std::uint32_t size = 256;
    if (args.size() > 3) {
        const auto value = scalar(args[3]);
        if (!value || *value < 16 || *value > 2048) return material_error(command, "size is 16 to 2048 pixels");
        size = static_cast<std::uint32_t>(*value);
    }
    oe::vfs::Vfs files;
    if (!mount(files, args[0], "mod")) return 2;
    std::vector<std::string> warnings;
    const auto loaded = load_material(files, args[1], std::max(size, 256u), false, warnings);
    for (const auto& warning : warnings) std::fprintf(stderr, "warning: %s\n", warning.c_str());
    if (!loaded) return material_error(command, args[1] + ": " + loaded.error().message);
    if (!write_map(utf8(args[2]), materials::draw_ball(loaded->material, loaded->set, size))) {
        return material_error(command, "could not write " + args[2]);
    }
    return 0;
}

} // namespace

int cmd_material(const std::string& command, const std::vector<std::string>& args) {
    std::vector<std::string> positional;
    bool force = false;
    for (const auto& arg : args) {
        if (command == "material-import" && arg == "--force") {
            force = true;
        } else {
            positional.push_back(arg);
        }
    }
    const std::size_t n = positional.size();
    if (command == "material-import" && (n == 2 || n == 3)) return import_material(positional, force);
    if (command == "material-check" && n >= 1) return check_materials(positional);
    if (command == "material-ball" && (n == 3 || n == 4)) return draw_material(positional);
    std::fprintf(stderr, "%s: wrong arguments; see oe-tool help\n", command.c_str());
    return 2;
}
