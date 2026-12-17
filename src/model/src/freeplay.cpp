// Freeplay event parameters: the model's own reading of the <EFP*> values (used by the codec and
// the simulation alike, so it lives here and not in the legacy codec).
#include "oe/model/freeplay.hpp"

#include <charconv>
#include <cstdlib>
#include <string>

namespace oe::model {

float FreeplayEventDef::param_float(const std::string& key, float fallback) const {
    const auto it = params.find(key);
    if (it == params.end() || it->second.empty()) {
        return fallback;
    }
    char* end = nullptr;
    const float v = std::strtof(it->second.c_str(), &end);
    return (end != it->second.c_str()) ? v : fallback;
}

std::int32_t FreeplayEventDef::param_int(const std::string& key, std::int32_t fallback) const {
    const auto it = params.find(key);
    if (it == params.end() || it->second.empty()) {
        return fallback;
    }
    std::int32_t v = fallback;
    const auto [ptr, ec] = std::from_chars(it->second.data(), it->second.data() + it->second.size(), v);
    return (ec == std::errc{} && ptr != it->second.data()) ? v : fallback;
}

} // namespace oe::model
