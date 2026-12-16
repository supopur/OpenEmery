#include "oe/editor/selection.hpp"

#include <algorithm>
#include <random>

namespace oe::editor {
namespace {

constexpr std::string_view kDigits = "0123456789abcdefghjkmnpqrstvwxyz";
constexpr std::size_t kIdLength = 13; // 5 bits each: 65, one more than needed

} // namespace

ElementId make_element_id() {
    thread_local std::mt19937_64 random = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    ElementId id;
    while (!id) {
        id.value = random();
    }
    return id;
}

std::string to_string(ElementId id) {
    std::string out(kIdLength, '0');
    std::uint64_t v = id.value;
    for (std::size_t i = kIdLength; i-- > 0; v >>= 5) {
        out[i] = kDigits[v & 31];
    }
    return out;
}

std::optional<ElementId> parse_element_id(std::string_view text) {
    if (text.size() != kIdLength || kDigits.find(text[0]) > 15) { // the first digit has 4 bits
        return std::nullopt;
    }
    ElementId id;
    for (const char c : text) {
        const auto digit = kDigits.find(c);
        if (digit == std::string_view::npos) {
            return std::nullopt;
        }
        id.value = (id.value << 5) | digit;
    }
    return id;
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
