#include "oe/studio/history.hpp"

#include <utility>

namespace oe::studio {

bool History::edit(Project& project, std::string_view label, std::string_view merge,
                   const std::function<void(Project&)>& change) {
    Project before = project;
    change(project);
    if (project == before) return false;
    ++revision_;
    redo_.clear();
    if (!sealed_ && !merge.empty() && !undo_.empty() && undo_.back().merge == merge) {
        return true; // the step already holds what was before the drag
    }
    undo_.push_back({std::string(label), std::string(merge), std::move(before)});
    if (undo_.size() > cap_) undo_.erase(undo_.begin());
    sealed_ = false;
    return true;
}

bool History::undo(Project& project) {
    if (undo_.empty()) return false;
    Step step = std::move(undo_.back());
    undo_.pop_back();
    std::swap(project, step.other);
    redo_.push_back(std::move(step));
    sealed_ = true;
    ++revision_;
    return true;
}

bool History::redo(Project& project) {
    if (redo_.empty()) return false;
    Step step = std::move(redo_.back());
    redo_.pop_back();
    std::swap(project, step.other);
    undo_.push_back(std::move(step));
    sealed_ = true;
    ++revision_;
    return true;
}

void History::clear() {
    undo_.clear();
    redo_.clear();
    sealed_ = true;
}

} // namespace oe::studio
