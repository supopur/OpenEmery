#pragma once
// Shader packs (.oes) of mods: reading, validating and choosing them
// (docs/formats/oes.md, docs/modding/graphics.md). No GPU and no SDL here, so that all of it is
// tested without a device. A pack is accepted only if its interface fits the engine stage it
// replaces; anything else is refused with a reason and the built-in stage is used.
//
// What these checks cannot do: decide whether a program ends. A shader that loops for ever can
// hang the GPU; ModShaderGuard keeps such a pack from doing it at every start.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::vfs {
class Vfs;
}

namespace oe::drivers {

// Raised when the engine changes what a mod shader means without changing its layout (layout
// changes are found by comparing interfaces). src/drivers/shaders/mod_interface.version holds the
// same number for tools/compile_mod_shaders.py.
inline constexpr std::uint32_t kModInterfaceVersion = 3;
inline constexpr std::size_t kMaxModShaderBytes = std::size_t{8} << 20;
inline constexpr std::size_t kModShaderHeader = 40;

// A graphics stage of the engine that a mod may replace.
struct BuiltinStage {
    std::string_view name; // "tonemap.frag"
    ByteView spirv;
    std::string_view msl; // empty on platforms without Metal
    std::uint32_t samplers = 0, storage_buffers = 0, uniform_buffers = 0;
    bool vertex = false;
};
std::span<const BuiltinStage> builtin_stages();
const BuiltinStage* find_builtin_stage(std::string_view name);

struct ModShader {
    std::string stage;
    Bytes spirv;
    std::string msl;
    std::uint32_t samplers = 0, storage_buffers = 0, uniform_buffers = 0;
};

// The bytes of a pack with these contents (what tools/compile_mod_shaders.py writes).
Bytes pack_mod_shader(const ModShader& shader, std::uint32_t version = kModInterfaceVersion);
// Parses and validates a pack that wants to replace `stage`.
Result<ModShader> parse_mod_shader(std::string_view stage, ByteView file);

// The pack files of one mod (a mounted folder).
struct ModShaderCandidate {
    struct File {
        std::string stage;
        Result<Bytes> data;
    };
    std::string mod;
    std::vector<File> files;
};
// Highest mount first. Files over kMaxModShaderBytes are not read.
std::vector<ModShaderCandidate> find_mod_shaders(const vfs::Vfs& files);

struct ModShaderMessage {
    std::string mod, stage, text; // stage may be empty: about the whole mod
    bool problem = false;
};
std::string describe(const ModShaderMessage& message);

struct ModShaderSet {
    struct Stage {
        std::string mod;
        ModShader shader;
    };
    std::vector<Stage> stages;
    std::vector<ModShaderMessage> messages;
    std::vector<std::string> mods; // every mod that ships packs, trusted or not
    const Stage* find(std::string_view stage) const;
};

// A mod's packs are used together or not at all, so that a frame is never lit by half a mod: all of
// them must pass, and none may replace a stage a higher mod has taken. A refused mod leaves the
// next one below it to be tried.
ModShaderSet select_mod_shaders(const std::vector<ModShaderCandidate>& mods,
                                const std::function<bool(const std::string&)>& trusted);

// The mods the player allowed to run GPU code, by folder name; one per line in a file.
std::vector<std::string> read_trusted_mods(const std::filesystem::path& file);
Result<void> write_trusted_mods(const std::filesystem::path& file, const std::vector<std::string>& mods);

// Marks that mod shaders are running. The marker is removed by stop() (and by the destructor); one
// left behind means the program died while they ran: a hung GPU or a driver crash.
class ModShaderGuard {
  public:
    ModShaderGuard() = default; // without a file: does nothing
    explicit ModShaderGuard(std::filesystem::path marker);
    ~ModShaderGuard() { stop(); }
    ModShaderGuard(const ModShaderGuard&) = delete;
    ModShaderGuard& operator=(const ModShaderGuard&) = delete;

    bool died_before() const; // a marker of an earlier run (or an armed one of this run)
    void start();
    void stop();  // removes the marker this object wrote
    void clear(); // removes any marker: the player asks to try again

  private:
    std::filesystem::path marker_;
    bool armed_ = false;
};

} // namespace oe::drivers
