#pragma once
// The message line of the top panel: texts run from right to left, one behind the
// other, separated by "+". A new text joins behind the last one, so nothing that is
// already on the line ever moves differently because of it.

#include <cstddef>
#include <deque>
#include <functional>
#include <string>

namespace oe::ui {

class Ticker {
  public:
    static constexpr float kSpeed = 75.0f;       // layout units per second (the original's is **unknown**)
    // The text moves by elapsed time, not by frames. One frame counts for at most this, so that
    // a hitch delays the text instead of making it jump.
    static constexpr double kLongestStep = 0.25;
    static constexpr std::size_t kMostItems = 64; // further texts are dropped, never ones on the line

    struct Item {
        std::string text;
        float x = 0, width = 0; // left edge from the line's left edge, layout units
    };

    // `width` is the line's width, `measure` a text's width in the line's font.
    void add(const std::string& text, float width, const std::function<float(const std::string&)>& measure);
    // Moves the texts left and drops those that have left the line.
    void advance(double seconds, float speed = kSpeed);
    const std::deque<Item>& items() const { return items_; }

  private:
    std::deque<Item> items_;
};

} // namespace oe::ui
