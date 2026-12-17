#include "oe/sim/mod_config.hpp"

#include <utility>

namespace oe::sim {

void ConfigTable::declare(std::vector<model::ConfigSetting> settings) {
    list_.settings.clear();
    index_.clear();
    for (model::ConfigSetting& s : settings) {
        if (list_.settings.size() >= model::kMaxConfigSettings) {
            break;
        }
        if (index_.emplace(s.key, list_.settings.size()).second) {
            list_.settings.push_back(std::move(s));
        }
    }
    view_.reset();
}

const model::ConfigSetting* ConfigTable::find(std::string_view key) const {
    const auto it = index_.find(key);
    return it != index_.end() ? &list_.settings[it->second] : nullptr;
}

std::shared_ptr<const model::ConfigList> ConfigTable::view() const {
    if (!view_) {
        view_ = std::make_shared<const model::ConfigList>(list_);
    }
    return view_;
}

} // namespace oe::sim
