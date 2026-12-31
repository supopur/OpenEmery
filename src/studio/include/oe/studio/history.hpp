#pragma once
// Undo and redo of a project. A step keeps the project as it was before it; films are small, so this
// covers every edit without a command per kind.

#include "oe/studio/project.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::studio {

class History {
  public:
    explicit History(std::size_t steps = 200) : cap_(steps > 0 ? steps : 1) {}

    // Runs `change` on the project. No step if it changed nothing (false). Edits with the same,
    // not empty, `merge` key one after another are one step, until seal().
    bool edit(Project& project, std::string_view label, std::string_view merge,
              const std::function<void(Project&)>& change);
    void seal() { sealed_ = true; } // a drag ended
    bool undo(Project& project);
    bool redo(Project& project);
    void clear();

    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    std::string_view undo_label() const { return undo_.empty() ? std::string_view{} : undo_.back().label; }
    std::string_view redo_label() const { return redo_.empty() ? std::string_view{} : redo_.back().label; }
    // Counts every change; compare with the value at saving or autosaving.
    std::uint64_t revision() const { return revision_; }

  private:
    struct Step {
        std::string label, merge;
        Project other; // to swap in: before the step, or after it once undone
    };
    std::vector<Step> undo_, redo_;
    std::size_t cap_;
    std::uint64_t revision_ = 0;
    bool sealed_ = true;
};

} // namespace oe::studio
