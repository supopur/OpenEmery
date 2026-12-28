// OpenEmery OE namespace (api/openemery/core.json): what this build has, so that a mod can
// check before it uses it (docs/modding/openemery-api.md "OE"). Answers come from the
// generated function table, so they cannot go out of step with the bindings.
#include "legacy_api.hpp"
#include "oe/script/legacy_api_table.hpp"

#include <cstddef>
#include <string_view>

namespace oe::legacy_api::OE {
namespace {

// Goes up when a change to the native API can break a script that worked before (a function
// removed, or its parameters or meaning changed). New functions do not raise it.
constexpr int kApiVersion = 1;

} // namespace

// `name` is a namespace ("OEWater") or one function ("OEWater::Connect"), case-sensitive.
bool HasFeature(const char* name) {
    if (!name) {
        return false;
    }
    const std::string_view wanted = name;
    const std::size_t split = wanted.find("::");
    const bool whole = split == std::string_view::npos;
    const std::string_view scope = whole ? wanted : wanted.substr(0, split);
    const std::string_view function = whole ? std::string_view{} : wanted.substr(split + 2);
    if (scope.empty() || (!whole && function.empty())) {
        return false;
    }
    for (std::size_t i = 0; i < kFunctionCount; ++i) {
        const FunctionInfo& f = kFunctions[i];
        if (f.implemented && scope == f.scope && (whole || function == f.name)) {
            return true;
        }
    }
    return false;
}

int ApiVersion() {
    return kApiVersion;
}

} // namespace oe::legacy_api::OE
