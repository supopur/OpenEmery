#pragma once
// The rows a page of the interface reads as `data` (ui::HudPage and its panels), in storage that is kept
// from frame to frame.

#include "oe/model/ui_document.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::ui {

class PageRows {
  public:
    // Sets the fields of one row in order; what is left of an older, longer row goes at the end.
    class Fields {
      public:
        explicit Fields(model::UiRow& row) : list_(row.fields) {}
        ~Fields() { list_.resize(at_); }
        Fields(const Fields&) = delete;
        Fields& operator=(const Fields&) = delete;

        Fields& flag(const char* name, bool v) { return whole(name, v ? 1 : 0, model::UiValueType::Bool); }
        Fields& number(const char* name, std::int32_t v) { return whole(name, v, model::UiValueType::Int); }
        Fields& text(const char* name, std::string_view v) {
            next(name, model::UiValueType::Text).text = v;
            return *this;
        }

      private:
        Fields& whole(const char* name, std::int32_t v, model::UiValueType type) {
            next(name, type).integer = v;
            return *this;
        }
        model::UiField& next(const char* name, model::UiValueType type) {
            if (at_ == list_.size()) {
                list_.emplace_back();
            }
            model::UiField& f = list_[at_++];
            if (f.name != name) {
                f = {};
                f.name = name;
            }
            f.type = type;
            return f;
        }
        std::vector<model::UiField>& list_;
        std::size_t at_ = 0;
    };

    void begin() { used_ = 0; }
    // The next row: `data.<table>` is the list of a table's rows, each with `number` as its id. The rows of
    // table "" are the values of `data` itself; each needs its own number.
    Fields add(const char* table, std::int32_t number) {
        if (used_ == rows_.size()) {
            rows_.emplace_back();
        }
        model::UiRow& r = rows_[used_++];
        r.table = table;
        r.row = number;
        return Fields(r);
    }
    const std::vector<model::UiRow>& finish() {
        rows_.resize(used_);
        return rows_;
    }

  private:
    std::vector<model::UiRow> rows_;
    std::size_t used_ = 0;
};

std::string page_thousands(std::int64_t v); // "75 000"
std::string page_clock(double seconds);     // since midnight: "07:30"
std::string page_time_left(double seconds); // "4:05", "1:04:05"
std::int32_t page_percent(float share);     // 0..1; one percent is left as long as there is any

} // namespace oe::ui
