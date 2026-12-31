#pragma once
// Pure C++20 transpiler from preprocessed Emergency 4 `.script` source into standard
// C++20 source targeting `native_runtime.hpp` and `legacy_api.hpp`.
//
// Free of CINT headers so it can be unit-tested independently and reasoned about cleanly.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oe::script::native {

// Metadata for a variable living in CINT memory (namespace global or ScriptObject member).
struct VarBinding {
    std::string name;
    // C++ type for native binding: e.g. "int", "::oe_rt::OeBool", "float", "char*", "GameObject".
    std::string cpp_type;
    std::vector<std::size_t> dims; // empty for scalar
    bool is_const = false;
    bool is_static = false;
    bool is_cstr = false; // char* / const char* / char[] (used for string-switch detection)
    bool supported = true;
    std::optional<std::int64_t> const_int;
    std::optional<double> const_float;
    std::optional<std::string> const_str;
};

struct ObjectMeta {
    std::string name;       // "TenSecondGameLoop"
    std::string class_name; // "CLASS_TenSecondGameLoop"
    std::string base;       // "CommandScript", "MissionScript", "EditorScript"
    std::vector<VarBinding> members;
};

struct ScriptInput {
    std::uint32_t script_index = 0; // 0..N-1 within the compilation batch
    std::string path;               // virtual path ("Scripts/Game/Command/FOXBFE.script")
    std::string ns;                 // preprocessed namespace ("_FOXBFE_1234abcd")
    std::string source;             // preprocessed UTF-8 source (from LegacyScriptHost)
    int process_id = 0;
    std::vector<VarBinding> globals;
    std::vector<ObjectMeta> objects;
    // Const globals visible from previously loaded scripts (CINT change 24 fallback).
    std::vector<VarBinding> cross_script_consts;
};

struct SlotRequest {
    std::uint32_t script_index = 0;
    std::string object_name; // empty for namespace globals
    std::string member_name; // empty for object base pointer
    bool is_base_ptr = false;
    bool is_offset = false;
};

struct FunctionRecord {
    std::uint32_t fn_id = 0;
    std::uint32_t script_index = 0;
    std::string object_name; // empty for free functions
    std::string func_name;
    int min_args = 0;
    int max_args = 0;
    bool exported = false; // true if exposed in OeNativeModuleInfo::functions
    bool skipped = false;  // true if skipped by transpiler or error isolation
    std::string skip_reason;
};

// A function left to CINT and why. Covers every function, constructors and helpers too.
struct SkippedFunction {
    std::uint32_t script_index = 0;
    std::string class_name; // empty for free functions
    std::string func_name;
    std::string reason;
};

struct TranspileBatchResult {
    std::string cpp_source;
    std::vector<SkippedFunction> skipped;
    std::vector<SlotRequest> slots;
    std::vector<FunctionRecord> functions;
    // Line ranges in cpp_source for each fn_id (1-based inclusive) so compiler diagnostics
    // can pinpoint and isolate a single failing function without discarding the batch.
    struct FnLineSpan {
        std::uint32_t fn_id = 0;
        int start_line = 0;
        int end_line = 0;
    };
    std::vector<FnLineSpan> fn_spans;
    struct ScriptLineSpan {
        std::uint32_t script_index = 0;
        int start_line = 0;
        int end_line = 0;
    };
    std::vector<ScriptLineSpan> script_spans;
};

// Transpiles a batch of scripts into a single C++20 translation unit.
// Any fn_id in `disabled_fns` or script_index in `disabled_scripts` is omitted cleanly
// so it falls back to CINT.
TranspileBatchResult transpile_batch(const std::vector<ScriptInput>& scripts,
                                     const std::set<std::uint32_t>& disabled_fns = {},
                                     const std::set<std::uint32_t>& disabled_scripts = {});

} // namespace oe::script::native
