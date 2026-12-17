#pragma once
// The settings mods declare (`namespace OEConfig`, docs/sim.md "Mod settings") with the host's
// values. Part of the World: declared once at load and not changed while the game runs; read by
// views (model::ConfigList, one for all players).

#include "oe/model/mod_config.hpp"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace oe::sim {

class ConfigTable {
  public:
    // Replaces the settings (load time). Of two with one key the first stays.
    void declare(std::vector<model::ConfigSetting> settings);

    const model::ConfigSetting* find(std::string_view key) const;
    bool empty() const { return list_.settings.empty(); }
    const model::ConfigList& list() const { return list_; }
    // The same pointer until the next declare.
    std::shared_ptr<const model::ConfigList> view() const;

  private:
    model::ConfigList list_;
    std::map<std::string, std::size_t, std::less<>> index_;
    mutable std::shared_ptr<const model::ConfigList> view_;
};

} // namespace oe::sim
