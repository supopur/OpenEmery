#pragma once
// The items of a searchable picker. Names are folded once, and the matches are worked out again
// only when the search text or the items change.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

class PickList {
  public:
    // Shown in this order.
    void set(std::vector<std::string> items);
    const std::vector<std::string>& items() const { return items_; }
    // Places in items() that contain `query` (without case). Valid until the next call.
    const std::vector<std::uint32_t>& matches(std::string_view query);

  private:
    std::vector<std::string> items_, folded_;
    std::vector<std::uint32_t> matches_;
    std::string query_;
    bool stale_ = true;
};

} // namespace oe::editor
