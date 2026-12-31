#pragma once
// Native `.script` compiler: disk cache, background batch builder with per-function error
// isolation, and dynamic library loader for LegacyScriptHost. Free of CINT headers: the host
// reflects the metadata, and supplies the slot addresses when a library is loaded.
//
// Threads: every public function is called from the script thread. Worker threads only
// transpile, run the compiler and install files into the cache; they see nothing but the
// BuildJob they were given. POSIX only; on Windows nothing is available and scripts run in CINT.
//
// The cache holds, by the hash of a job's inputs: the library, `.meta` (function counts and the
// first compile error), `.disabled` (functions left out after errors) and `.failed` (a build
// that failed, so that it is not tried on every start).

#include "native_runtime.hpp"
#include "native_transpiler.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace oe::script::native {

// The headers generated code includes, and a hash of the code generator, both embedded at
// build time (embed_native_headers.cmake).
std::string_view embedded_legacy_api_header();
std::string_view embedded_native_runtime_header();
std::string_view embedded_generator_id();

// One library to build.
struct BuildJob {
    std::vector<ScriptInput> scripts;      // script_index is the position here
    std::vector<std::uint32_t> script_ids; // the host's id of each
    std::string key;                       // cache key, from NativeCompiler::key
};

struct BuildResult {
    BuildJob job;
    bool ok = false;
    bool cache_hit = false; // answered by the cache, also when the answer is "failed before"
    std::size_t functions_total = 0;
    std::size_t functions_native = 0;
    std::string first_error; // the first error line of the compiler, or why nothing was built
    double milliseconds = 0;
};

// Owns one loaded shared library and its bound slot tables.
struct LoadedBatch {
    void* dl_handle = nullptr;
    const OeNativeModuleInfo* info = nullptr;
    std::vector<std::uint32_t> script_ids;
    std::vector<void*> slot_ptrs;
    std::vector<std::ptrdiff_t> slot_offsets;
    // By script index: a slot of this script could not be resolved (it was unloaded), so none
    // of its functions may be called.
    std::vector<bool> unbound;

    LoadedBatch() = default;
    ~LoadedBatch();
    LoadedBatch(const LoadedBatch&) = delete;
    LoadedBatch& operator=(const LoadedBatch&) = delete;
};

// Resolves a slot of OeNativeModuleInfo::slots against live CINT memory; false if it cannot.
using SlotResolver = std::function<bool(std::uint32_t script_id, const OeNativeSlotDesc& desc,
                                        void*& out_ptr, std::ptrdiff_t& out_offset)>;

class NativeCompiler {
public:
    // Empty `cache_dir`: the user's cache folder. Empty `compiler`: OE_SCRIPT_COMPILER, else
    // the system's. Looks for the compiler (a few short child processes) and checks the folder.
    NativeCompiler(const std::string& cache_dir, const std::string& compiler);
    // Kills running compilers and joins the workers; does not wait for a compile.
    ~NativeCompiler();
    NativeCompiler(const NativeCompiler&) = delete;
    NativeCompiler& operator=(const NativeCompiler&) = delete;

    // True when there is a C++20 compiler and a cache folder that only this user can write.
    bool available() const;
    // Why not, when not.
    const std::string& problem() const;

    std::string key(const std::vector<ScriptInput>& scripts) const;
    // What the cache knows: a library (ok, cache_hit), an earlier failure (cache_hit only), or
    // nothing (neither).
    BuildResult find_cached(BuildJob job) const;
    // Removes a cached library that does not load.
    void discard(const std::string& key) const;
    // Remembers that a built library cannot be loaded by this program.
    void mark_failed(const std::string& key, const std::string& why) const;

    void submit(BuildJob job);
    bool has_finished() const; // cheap: one atomic read
    bool busy() const;         // jobs queued, running or finished and not taken
    std::vector<BuildResult> take_finished();
    void wait(); // until no job is queued or running

    // Loads and binds a built library; nullptr if it cannot be (RTLD_NOW: every symbol of the
    // program it calls must be there).
    std::unique_ptr<LoadedBatch> load(const std::string& key, const std::vector<std::uint32_t>& script_ids,
                                      const OeNativeRuntime* runtime, const SlotResolver& resolve_slot,
                                      std::string* diag_out) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace oe::script::native
