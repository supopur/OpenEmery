#pragma once
// The legacy script API as data: one entry per function, scope and constant, generated
// with the bindings (src/script/generated/legacy_api_table.cpp), plus a call counter per
// function. Tools use it to report coverage; the engine never needs it to run scripts.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace oe::legacy_api {

struct FunctionInfo {
    const char* scope;     // "" for global functions, else class or namespace name
    const char* name;      // "GetName", "~Actor", ...
    const char* signature; // "const char* Actor::GetName()"
    bool implemented;      // false: the generated neutral stub runs
};

struct ScopeInfo {
    const char* name;
    const char* kind; // "class", "struct", "union", "namespace"
    const char* base; // first base class, or ""
};

struct ConstantInfo {
    const char* scope; // namespace, or "" for global enumerators and variables
    const char* name;
};

extern const std::size_t kFunctionCount;
extern const FunctionInfo kFunctions[];
extern const std::size_t kScopeCount;
extern const ScopeInfo kScopes[];
extern const std::size_t kConstantCount;
extern const ConstantInfo kConstants[];

// Calls from scripts, per kFunctions entry. Scripts run on one thread.
extern std::uint64_t g_call_counts[];

// A default-constructed object of a legacy API class ("GameObject"), shared and never
// destroyed, or null for an unknown name. For tools that call scripts with dummy
// arguments (oe-tool scripts); the address can go into an oe::script::ObjectRef.
void* neutral_object(std::string_view class_name);

} // namespace oe::legacy_api
