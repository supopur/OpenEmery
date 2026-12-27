#include "oe/editor/map_files.hpp"
#include "oe/vfs/path.hpp"

#include "oe/editor/file_io.hpp"
#include "oe/editor/serialize.hpp"

#include <algorithm>
#include <cmath>
#include <system_error>

namespace oe::editor {
namespace {

namespace fs = std::filesystem;
using codec::native::FileSet;

constexpr const char* kPending = ".oesave"; // the list of a save under way
constexpr const char* kStaged = ".oenew";
constexpr std::string_view kMagic = "OEMAPSET";
constexpr std::size_t kMaxFiles = 100000;
constexpr std::size_t kMaxFile = std::size_t{256} << 20;

fs::path at(const fs::path& folder, const std::string& relative) {
    return folder / fs::path(std::u8string(relative.begin(), relative.end()));
}

fs::path staged(const fs::path& file) {
    fs::path out = file;
    out += kStaged;
    return out;
}

// The map files that are there, by their path in the folder.
std::vector<std::string> list_map_files(const fs::path& folder) {
    std::vector<std::string> out;
    std::error_code error;
    for (fs::recursive_directory_iterator it(folder, error), end; it != end && !error; it.increment(error)) {
        if (!it->is_regular_file(error)) {
            continue;
        }
        const auto relative = it->path().lexically_relative(folder).generic_u8string();
        std::string name(relative.begin(), relative.end());
        if (codec::native::is_map_file(name)) {
            out.push_back(std::move(name));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Folders under chunks/ and elsewhere that a removal left empty.
void remove_empty_parents(const fs::path& folder, fs::path file) {
    std::error_code error;
    for (auto parent = file.parent_path(); parent != folder && !parent.empty();
         parent = parent.parent_path()) {
        if (!fs::is_empty(parent, error) || error || !fs::remove(parent, error)) {
            break;
        }
    }
}

class FolderStore final : public DocumentStore {
  public:
    explicit FolderStore(fs::path folder) : folder_(std::move(folder)) {}

    bool exists() override {
        std::error_code error;
        return fs::exists(folder_ / codec::native::kMapFile, error) || fs::exists(folder_ / kPending, error);
    }
    Result<Bytes> load() override {
        auto files = read_map_folder(folder_);
        if (!files) {
            return files.error();
        }
        return pack_map_files(*files);
    }
    Result<void> save(ByteView data) override {
        auto files = unpack_map_files(data);
        if (!files) {
            return files.error();
        }
        auto saved = save_map_folder(folder_, *files);
        if (!saved) {
            return saved.error();
        }
        return {};
    }

  private:
    fs::path folder_;
};

} // namespace

Result<void> finish_map_save(const fs::path& folder) {
    std::error_code error;
    if (!fs::exists(folder / kPending, error)) {
        return {};
    }
    const auto list = read_file(folder / kPending, kMaxFile);
    if (!list) {
        return list.error();
    }
    const std::string text(list->begin(), list->end());
    for (std::size_t from = 0; from < text.size();) {
        const std::size_t end = text.find('\n', from);
        if (end == std::string::npos) {
            break; // the list is written whole or not at all
        }
        const std::string line = text.substr(from, end - from);
        from = end + 1;
        if (line.size() < 3 || line[1] != ' ') {
            continue;
        }
        const std::string relative = line.substr(2);
        if (!codec::native::is_map_file(relative)) {
            continue; // never touch anything else
        }
        const fs::path file = at(folder, relative);
        if (line[0] == 'w' && fs::exists(staged(file), error)) {
            fs::rename(staged(file), file, error);
            if (error) {
                return make_error("cannot replace " + relative + ": " + error.message());
            }
        } else if (line[0] == 'd') {
            fs::remove(file, error);
            if (error) {
                return make_error("cannot remove " + relative + ": " + error.message());
            }
            remove_empty_parents(folder, file);
        }
    }
    fs::remove(folder / kPending, error);
    return {};
}

bool is_native_map(std::string_view path) {
    constexpr std::string_view kName = "/map.toml";
    return path.size() > kName.size() && vfs::fold_case(path.substr(path.size() - kName.size())) == kName;
}

int clamp_map_chunks(int chunks) {
    return std::clamp(chunks, kMinMapChunks, kMaxMapChunks);
}

float map_chunks_metres(int chunks) {
    return static_cast<float>(chunks) * codec::native::kMapChunkSize / 50.0f;
}

MapChunks shape_map(MapChunks size, float ratio) {
    size = {clamp_map_chunks(size.width), clamp_map_chunks(size.depth)};
    if (!(ratio > 0) || !std::isfinite(ratio)) {
        return size;
    }
    const float area = static_cast<float>(size.width) * static_cast<float>(size.depth);
    float width = std::sqrt(area * ratio), depth = std::sqrt(area / ratio);
    // A side over the limit shrinks both, so that the shape stays.
    const float over = std::max(width, depth) / static_cast<float>(kMaxMapChunks);
    if (over > 1) {
        width /= over;
        depth /= over;
    }
    return {clamp_map_chunks(static_cast<int>(std::lround(width))),
            clamp_map_chunks(static_cast<int>(std::lround(depth)))};
}

const char* map_name_problem(std::string_view name) {
    if (name.empty()) {
        return "Enter a name";
    }
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) {
            return "Not allowed: / \\ : * ? \" < > |";
        }
    }
    if (name.front() == ' ' || name.front() == '.' || name.back() == ' ' || name.back() == '.') {
        return "No space or dot at either end";
    }
    return nullptr;
}

std::string free_map_name(const std::function<bool(const std::string&)>& taken, const std::string& base) {
    std::string name = base;
    for (int i = 2; i < 10000 && taken(name); ++i) {
        name = base + "_" + std::to_string(i);
    }
    return name;
}

codec::native::NativeMap flat_native_map(const NewMapOptions& options) {
    constexpr std::uint32_t kCells = 32; // of a chunk, along each side
    constexpr float kSpacing = codec::native::kMapChunkSize / kCells;
    const auto width = static_cast<std::uint32_t>(clamp_map_chunks(options.width_chunks));
    const auto depth = static_cast<std::uint32_t>(clamp_map_chunks(options.depth_chunks));
    codec::native::NativeMap native;
    model::Heightfield& t = native.map.terrain;
    t.width = width * kCells + 1;
    t.height = depth * kCells + 1;
    t.spacing = kSpacing;
    t.origin = {-0.5f * codec::native::kMapChunkSize * static_cast<float>(width),
                -0.5f * codec::native::kMapChunkSize * static_cast<float>(depth)};
    // The format stores sixteenths of a unit, and no negative zero.
    float ground = std::isfinite(options.ground_height) ? options.ground_height : 0.0f;
    ground = std::round(std::clamp(ground, -kMaxNewGround, kMaxNewGround) * 16.0f) / 16.0f;
    if (ground == 0.0f) {
        ground = 0.0f;
    }
    t.heights.assign(std::size_t{t.width} * t.height, ground);
    native.map.start_time = std::isfinite(options.start_time) ? std::clamp(options.start_time, 0.0, 86399.0) : 12 * 3600.0;
    native.map.time_gradient = options.time_gradient;
    return native;
}

Result<FileSet> read_map_folder(const fs::path& folder, bool finish) {
    if (auto r = finish ? finish_map_save(folder) : Result<void>(); !r) {
        return r.error();
    }
    FileSet files;
    for (const auto& name : list_map_files(folder)) {
        auto data = read_file(at(folder, name), kMaxFile);
        if (!data) {
            return data.error();
        }
        files.emplace(name, std::move(*data));
        if (files.size() > kMaxFiles) {
            return make_error("too many files in the map's folder");
        }
    }
    if (!files.contains(codec::native::kMapFile)) {
        files.clear();
    }
    return files;
}

Result<std::size_t> save_map_folder(const fs::path& folder, const FileSet& files) {
    if (auto r = finish_map_save(folder); !r) {
        return r.error();
    }
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) {
        return make_error("cannot create the map's folder: " + error.message());
    }
    std::string list;
    std::vector<fs::path> written;
    const auto give_up = [&](Error why) {
        for (const auto& file : written) {
            fs::remove(staged(file), error);
        }
        return why;
    };
    for (const auto& [name, data] : files) {
        if (!codec::native::is_map_file(name)) {
            return give_up(Error{"not a file of a map: " + name});
        }
        const fs::path file = at(folder, name);
        if (const auto old = read_file(file, kMaxFile); old && *old == data) {
            continue;
        }
        fs::create_directories(file.parent_path(), error);
        if (error) {
            return give_up(Error{"cannot create a folder for " + name + ": " + error.message()});
        }
        if (auto r = write_file_atomic(staged(file), data); !r) {
            return give_up(r.error());
        }
        written.push_back(file);
        list += "w " + name + "\n";
    }
    std::size_t changes = written.size();
    for (const auto& name : list_map_files(folder)) {
        if (!files.contains(name)) {
            list += "d " + name + "\n";
            ++changes;
        }
    }
    if (changes == 0) {
        return changes;
    }
    // From here the save happens.
    if (auto r = write_file_atomic(folder / kPending,
                                   ByteView(reinterpret_cast<const std::uint8_t*>(list.data()), list.size()));
        !r) {
        return give_up(r.error());
    }
    if (auto r = finish_map_save(folder); !r) {
        return r.error();
    }
    return changes;
}

Bytes pack_map_files(const FileSet& files) {
    ByteWriter out;
    out.bytes(ByteView(reinterpret_cast<const std::uint8_t*>(kMagic.data()), kMagic.size()));
    out.u32(static_cast<std::uint32_t>(files.size()));
    for (const auto& [name, data] : files) {
        out.text(name);
        out.u32(static_cast<std::uint32_t>(data.size()));
        out.bytes(data);
    }
    return out.take();
}

bool is_packed_map(ByteView data) {
    return data.size() >= kMagic.size() && std::equal(kMagic.begin(), kMagic.end(), data.begin());
}

Result<FileSet> unpack_map_files(ByteView data) {
    const auto damaged = [] { return make_error("a packed map is damaged"); };
    if (!is_packed_map(data)) {
        return damaged();
    }
    ByteReader in(data);
    in.bytes(kMagic.size());
    const auto count = in.u32();
    if (!count || *count > kMaxFiles) {
        return damaged();
    }
    FileSet files;
    for (std::uint32_t i = 0; i < *count; ++i) {
        auto name = read_text(in);
        const auto size = in.u32();
        const auto bytes = size ? in.bytes(*size) : std::nullopt;
        if (!name || !bytes) {
            return damaged();
        }
        files.emplace(std::move(*name), Bytes(bytes->begin(), bytes->end()));
    }
    return files;
}

std::shared_ptr<DocumentStore> map_folder_store(fs::path folder) {
    return std::make_shared<FolderStore>(std::move(folder));
}

} // namespace oe::editor
