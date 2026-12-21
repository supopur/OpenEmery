#include "oe/ui/ticker.hpp"

#include <algorithm>

namespace oe::ui {

void Ticker::add(const std::string& text, float width, const std::function<float(const std::string&)>& measure) {
    if (text.empty() || items_.size() >= kMostItems) {
        return;
    }
    Item item;
    item.text = text;
    item.x = width; // from the right edge
    if (!items_.empty()) {
        const float end = items_.back().x + items_.back().width;
        if (end >= width) { // the last one is still coming in: follow right behind it
            item.x = end;
            item.text = "   +   " + text;
        }
    }
    item.width = measure(item.text);
    items_.push_back(std::move(item));
}

void Ticker::advance(double seconds, float speed) {
    const float step = speed * static_cast<float>(std::clamp(seconds, 0.0, kLongestStep));
    for (Item& item : items_) {
        item.x -= step;
    }
    while (!items_.empty() && items_.front().x + items_.front().width <= 0) {
        items_.pop_front();
    }
}

} // namespace oe::ui
