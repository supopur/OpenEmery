#include "oe/editor/pick_list.hpp"

#include "oe/vfs/path.hpp"

#include <utility>

namespace oe::editor {

void PickList::set(std::vector<std::string> items) {
    items_ = std::move(items);
    folded_.clear();
    folded_.reserve(items_.size());
    for (const std::string& item : items_) {
        folded_.push_back(vfs::fold_case(item));
    }
    stale_ = true;
}

const std::vector<std::uint32_t>& PickList::matches(std::string_view query) {
    if (!stale_ && query == query_) {
        return matches_;
    }
    stale_ = false;
    query_ = query;
    const auto wanted = vfs::fold_case(query_);
    matches_.clear();
    for (std::size_t i = 0; i < folded_.size(); ++i) {
        if (folded_[i].find(wanted) != std::string::npos) {
            matches_.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return matches_;
}

} // namespace oe::editor
