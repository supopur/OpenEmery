#include "oe/editor/selection.hpp"

#include "oe/model/stable_id.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <random>

namespace oe::editor {
ElementId make_element_id() {
    thread_local std::mt19937_64 random = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    static std::atomic<std::uint64_t> last{0};
    constexpr std::int64_t kSince = 1767225600000; // 2026-01-01, in the system clock's milliseconds
    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
    const std::uint64_t made = (static_cast<std::uint64_t>(std::max<std::int64_t>(now - kSince, 1)) << 22) |
                               (random() & ((1u << 22) - 1));
    std::uint64_t before = last.load();
    std::uint64_t id;
    do {
        id = std::max(made, before + 1);
    } while (!last.compare_exchange_weak(before, id));
    return ElementId{id};
}

std::string to_string(ElementId id) {
    return model::id_text(id.value);
}

std::optional<ElementId> parse_element_id(std::string_view text) {
    const auto id = model::parse_id_text(text);
    return id ? std::optional<ElementId>(ElementId{*id}) : std::nullopt;
}

bool Selection::contains(ElementId id) const {
    return std::binary_search(ids_.begin(), ids_.end(), id);
}

void Selection::clear() {
    ids_.clear();
    primary_ = {};
}

void Selection::set(ElementId id) {
    clear();
    add(id);
}

void Selection::add(ElementId id) {
    if (!id) {
        return;
    }
    const auto at = std::lower_bound(ids_.begin(), ids_.end(), id);
    if (at == ids_.end() || *at != id) {
        ids_.insert(at, id);
    }
    primary_ = id;
}

void Selection::remove(ElementId id) {
    const auto at = std::lower_bound(ids_.begin(), ids_.end(), id);
    if (at == ids_.end() || *at != id) {
        return;
    }
    ids_.erase(at);
    if (primary_ == id) {
        primary_ = ids_.empty() ? ElementId{} : ids_.back();
    }
}

void Selection::toggle(ElementId id) {
    contains(id) ? remove(id) : add(id);
}

void Selection::assign(std::vector<ElementId> ids, ElementId primary) {
    std::erase(ids, ElementId{});
    const ElementId last = ids.empty() ? ElementId{} : ids.back();
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    ids_ = std::move(ids);
    primary_ = contains(primary) ? primary : last;
}

void Selection::add_all(std::span<const ElementId> ids) {
    if (ids.empty()) {
        return;
    }
    std::vector<ElementId> all(ids_);
    all.insert(all.end(), ids.begin(), ids.end());
    assign(std::move(all), ids.back());
}

void Selection::remove_all(std::span<const ElementId> ids) {
    std::vector<ElementId> gone(ids.begin(), ids.end());
    std::sort(gone.begin(), gone.end());
    std::erase_if(ids_, [&](ElementId id) { return std::binary_search(gone.begin(), gone.end(), id); });
    if (!contains(primary_)) {
        primary_ = ids_.empty() ? ElementId{} : ids_.back();
    }
}

} // namespace oe::editor
