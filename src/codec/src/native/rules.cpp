#include "oe/codec/native/rules.hpp"

#include "oe/codec/native/toml.hpp"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <variant>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxWarnings = 64;
constexpr std::size_t kMaxSettings = 4096;
constexpr std::size_t kMaxName = 128;
constexpr int kMaxDepth = 6;

void warn(RulesFile& out, const std::string& where, const std::string& text) {
    if (out.warnings.size() < kMaxWarnings) {
        out.warnings.push_back(where + ": " + text);
    }
}

void flatten(const Table& table, const std::string& prefix, const std::string& where, int depth,
             RulesFile& out) {
    for (const auto& [key, value] : table.entries) {
        const std::string name = prefix.empty() ? key : prefix + "." + key;
        if (name.size() > kMaxName) {
            warn(out, where, "a name is too long");
            continue;
        }
        if (const auto* inner = std::get_if<Table>(&value.data)) {
            if (depth >= kMaxDepth) {
                warn(out, where, "'" + name + "': tables nest too deeply");
            } else {
                flatten(*inner, name, where, depth + 1, out);
            }
            continue;
        }
        RuleSetting s{where, name, 0.0, false};
        if (const auto* b = std::get_if<bool>(&value.data)) {
            s.value = *b ? 1.0 : 0.0;
            s.boolean = true;
        } else if (const auto* i = std::get_if<std::int64_t>(&value.data)) {
            s.value = static_cast<double>(*i);
        } else if (const auto* f = std::get_if<double>(&value.data)) {
            s.value = *f;
        } else {
            warn(out, where, "'" + name + "' is not a number, true or false");
            continue;
        }
        if (out.settings.size() < kMaxSettings) {
            out.settings.push_back(std::move(s));
        }
    }
}

} // namespace

RulesFile read_rules(std::span<const RulesLayer> layers) {
    RulesFile out;
    for (const RulesLayer& layer : layers) {
        if (layer.text.size() > kMaxFileBytes) {
            warn(out, layer.where, "over 256 KB, skipped");
            continue;
        }
        const auto root = parse_toml(layer.text);
        if (!root) {
            warn(out, layer.where, root.error().message);
            continue;
        }
        flatten(*root, {}, layer.where, 0, out);
    }
    return out;
}

} // namespace oe::codec::native
