#pragma once
// The Emergency 4 script dialect, turned into the C++ that CINT understands, the way
// the original engine does it before it hands a script to its interpreter
// (docs/legacy/engine.md, "Script preprocessing"):
//
//   object Name : Base { ... };
// becomes
//   class CLASS_Name : public Base { public: ... }; CLASS_Name Name;
//
// with the constructor `Name()` renamed and given the base initializer
// `Base("CLASS_Name", "Name")` (one is added when the script has none), and the
// whole file wrapped in its own namespace that also defines `const int PROCESS_ID`.
// Line numbers are kept: every change stays on the line it replaces.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::script {

struct LegacyObjectDecl {
    std::string name;       // "VcmdRapidDeployment"
    std::string base;       // "CommandScript", "MissionScript", "EditorScript"
    int line = 0;           // 1-based line of the `object` keyword
    bool had_constructor = false;
};

struct PreprocessedScript {
    std::string source;         // C++ for CINT
    std::string namespace_name; // "_<file stem>_<hash>"
    std::vector<LegacyObjectDecl> objects;
    std::vector<std::string> warnings; // dialect problems that were worked around
};

// `text` is the script as UTF-8. `path` names the script (used for the namespace name).
PreprocessedScript preprocess_legacy_script(std::string_view text, std::string_view path, int process_id);

// A script that the original engine has already preprocessed (the layout of its
// `.pscript` cache files, which some mods also ship under `.script` names; see
// docs/formats/pscript.md). `data` is the file after container unwrapping. Returns
// nothing if `data` does not have that layout. The source is used as it is, except that
// the namespace and PROCESS_ID get this host's values.
std::optional<PreprocessedScript> read_preprocessed_legacy_script(std::string_view data, std::string_view path,
                                                                  int process_id);

// A script preprocessed ahead of time, kept beside it in a baked mod as `<script><suffix>`
// (docs/formats/baked.md). It holds exactly what preprocess_legacy_script() would give; the
// namespace and PROCESS_ID are filled in at load. It is tied to the source's bytes, so a script
// that changed (or a higher mod's script of the same name) is preprocessed again.
// **Change the magic in legacy_preprocess.cpp whenever the preprocessor's output changes.**
inline constexpr std::string_view kCompiledScriptSuffix = ".oec";
// `raw` is the script file after container unwrapping. Empty when there is nothing to gain (the
// file is already preprocessed by the original).
std::string write_compiled_legacy_script(std::string_view raw);
std::optional<PreprocessedScript> read_compiled_legacy_script(std::string_view compiled, std::string_view raw,
                                                              std::string_view path, int process_id);

// Class name the original gives an object: "CLASS_" + name.
std::string legacy_object_class_name(std::string_view object_name);

} // namespace oe::script
