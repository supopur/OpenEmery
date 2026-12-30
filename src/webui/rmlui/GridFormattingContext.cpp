#include "GridFormattingContext.h"

#include "ContainerBox.h"
#include "FlexFormattingContext.h"
#include "LayoutDetails.h"
#include "RmlUi/Core/ComputedValues.h"
#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementScroll.h"
#include "RmlUi/Core/ElementText.h"
#include "RmlUi/Core/Math.h"
#include "RmlUi/Core/Property.h"
#include "RmlUi/Core/StringUtilities.h"
#include "RmlUi/Core/StyleSheetSpecification.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace Rml {
namespace {

// A page can ask for any number of tracks; more than these are cut.
constexpr int kMaxLine = 256;
constexpr size_t kMaxTracks = 1024;

// ---- Reading the values ------------------------------------------------------------------------

struct Size {
    enum Kind { Length, Fr, Auto, MinContent, MaxContent, FitContent } kind = Auto;
    NumericValue length; // Length, FitContent
    float fr = 0;
};
struct TrackSize {
    Size min, max;
};
struct TrackList {
    std::vector<TrackSize> tracks;
    std::vector<StringList> names{1}; // of the lines: one more than there are tracks
    int repeat_at = -1, repeat_tracks = 0; // repeat(auto-fill | auto-fit, ...), here once
    bool repeat_fit = false;
};
struct Area {
    int row = 0, column = 0, row_end = 0, column_end = 0;
};
struct Areas {
    int rows = 0, columns = 0;
    std::map<String, Area> named;
};
struct Line {
    enum Kind { Auto, Number, Span, Name } kind = Auto;
    int number = 0;
    String name;
};

bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

// Splits at white space, or at `separator`, outside of brackets.
StringList split(const String& text, char separator) {
    StringList out(1);
    int depth = 0;
    for (const char c : text) {
        depth += c == '(' || c == '[' ? 1 : c == ')' || c == ']' ? -1 : 0;
        if (depth <= 0 && (separator == ' ' ? is_space(c) : c == separator)) {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    for (String& s : out) {
        s = StringUtilities::StripWhitespace(s);
    }
    if (separator == ' ') {
        out.erase(std::remove(out.begin(), out.end(), String()), out.end());
    }
    return out;
}

bool is_identifier(const String& s) {
    if (s.empty() || s == "auto" || s == "span" || s == "none" || std::isdigit(static_cast<unsigned char>(s[0]))) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || (c & 0x80);
    });
}

bool read_integer(const String& s, int& out) {
    char* end = nullptr;
    const long value = std::strtol(s.c_str(), &end, 10);
    if (s.empty() || *end) {
        return false;
    }
    out = static_cast<int>(std::clamp(value, -long(kMaxLine), long(kMaxLine)));
    return true;
}

// The text between the brackets of name(...).
bool read_function(const String& s, const char* name, String& inside) {
    const String start = String(name) + "(";
    if (s.size() <= start.size() || s.compare(0, start.size(), start) != 0 || s.back() != ')') {
        return false;
    }
    inside = s.substr(start.size(), s.size() - start.size() - 1);
    return true;
}

bool read_length(const String& s, NumericValue& out) {
    PropertyParser* parser = StyleSheetSpecification::GetParser("length_percent");
    Property property;
    if (!parser || !parser->ParseValue(property, s, {})) {
        return false;
    }
    out = property.GetNumericValue();
    return out.number >= 0;
}

bool read_size(const String& s, Size& out) {
    if (s == "auto" || s == "min-content" || s == "max-content") {
        out.kind = s == "auto" ? Size::Auto : s == "min-content" ? Size::MinContent : Size::MaxContent;
        return true;
    }
    if (s.size() > 2 && s.compare(s.size() - 2, 2, "fr") == 0) {
        char* end = nullptr;
        out.kind = Size::Fr;
        out.fr = std::strtof(s.c_str(), &end);
        return end == s.c_str() + s.size() - 2 && out.fr >= 0 && std::isfinite(out.fr);
    }
    out.kind = Size::Length;
    return read_length(s, out.length);
}

bool read_track(const String& s, TrackSize& out) {
    String inside;
    if (read_function(s, "minmax", inside)) {
        const StringList parts = split(inside, ',');
        return parts.size() == 2 && read_size(parts[0], out.min) && read_size(parts[1], out.max) &&
               out.min.kind != Size::Fr;
    }
    if (read_function(s, "fit-content", inside)) {
        out.max.kind = Size::FitContent;
        return read_length(StringUtilities::StripWhitespace(inside), out.max.length);
    }
    if (!read_size(s, out.max)) {
        return false;
    }
    if (out.max.kind != Size::Fr) { // 1fr is minmax(auto, 1fr)
        out.min = out.max;
    }
    return true;
}

void append(TrackList& list, const TrackList& more) {
    StringList& joint = list.names.back();
    joint.insert(joint.end(), more.names[0].begin(), more.names[0].end());
    list.names.insert(list.names.end(), more.names.begin() + 1, more.names.end());
    list.tracks.insert(list.tracks.end(), more.tracks.begin(), more.tracks.end());
}

bool read_tracks(const String& text, TrackList& out, bool may_repeat = true) {
    if (text == "none") {
        return may_repeat;
    }
    const StringList words = split(text, ' ');
    for (const String& word : words) {
        String inside;
        if (word.front() == '[') {
            if (word.back() != ']') {
                return false;
            }
            for (const String& name : split(word.substr(1, word.size() - 2), ' ')) {
                if (!is_identifier(name)) {
                    return false;
                }
                out.names.back().push_back(name);
            }
        } else if (read_function(word, "repeat", inside)) {
            const size_t comma = inside.find(',');
            TrackList part;
            if (!may_repeat || comma == String::npos || !read_tracks(inside.substr(comma + 1), part, false) ||
                part.tracks.empty()) {
                return false;
            }
            const String how = StringUtilities::StripWhitespace(inside.substr(0, comma));
            int count = 1;
            if (how == "auto-fill" || how == "auto-fit") {
                const bool sized = std::all_of(part.tracks.begin(), part.tracks.end(), [](const TrackSize& t) {
                    return t.min.kind == Size::Length || t.max.kind == Size::Length;
                });
                if (out.repeat_at >= 0 || !sized) {
                    return false;
                }
                out.repeat_at = static_cast<int>(out.tracks.size());
                out.repeat_tracks = static_cast<int>(part.tracks.size());
                out.repeat_fit = how == "auto-fit";
            } else if (!read_integer(how, count) || count < 1) {
                return false;
            }
            for (int i = 0; i < count && out.tracks.size() < kMaxTracks; ++i) {
                append(out, part);
            }
        } else {
            TrackSize track;
            if (!read_track(word, track)) {
                return false;
            }
            if (out.tracks.size() < kMaxTracks) {
                out.tracks.push_back(track);
                out.names.emplace_back();
            }
        }
    }
    return !out.tracks.empty();
}

bool read_areas(const String& text, Areas& out) {
    if (text == "none") {
        return true;
    }
    std::vector<StringList> rows;
    for (size_t i = 0; i < text.size();) {
        if (is_space(text[i])) {
            ++i;
            continue;
        }
        const size_t end = text[i] == '"' || text[i] == '\'' ? text.find(text[i], i + 1) : String::npos;
        if (end == String::npos) {
            return false;
        }
        rows.push_back(split(text.substr(i + 1, end - i - 1), ' '));
        if (rows.back().empty() || rows.back().size() != rows[0].size()) {
            return false;
        }
        i = end + 1;
    }
    if (rows.empty() || rows.size() > size_t(kMaxLine) || rows[0].size() > size_t(kMaxLine)) {
        return false;
    }
    out.rows = static_cast<int>(rows.size());
    out.columns = static_cast<int>(rows[0].size());
    std::map<String, int> cells;
    for (int r = 0; r < out.rows; ++r) {
        for (int c = 0; c < out.columns; ++c) {
            const String& name = rows[size_t(r)][size_t(c)];
            if (name.find_first_not_of('.') == String::npos) {
                continue;
            }
            if (!is_identifier(name)) {
                return false;
            }
            const auto [it, added] = out.named.try_emplace(name, Area{r, c, r + 1, c + 1});
            Area& a = it->second;
            a.column = std::min(a.column, c);
            a.row_end = r + 1;
            a.column_end = std::max(a.column_end, c + 1);
            ++cells[name];
        }
    }
    return std::all_of(out.named.begin(), out.named.end(), [&](const auto& entry) { // rectangles only
        const Area& a = entry.second;
        return cells[entry.first] == (a.row_end - a.row) * (a.column_end - a.column);
    });
}

bool read_line(const String& text, Line& out) {
    const StringList words = split(text, ' ');
    if (words.size() == 2 && words[0] == "span") {
        out.kind = Line::Span;
        return read_integer(words[1], out.number) && out.number > 0;
    }
    if (words.size() != 1) {
        return false;
    }
    if (words[0] == "auto") {
        return true;
    }
    if (read_integer(words[0], out.number)) {
        out.kind = Line::Number;
        return out.number != 0;
    }
    out.kind = Line::Name;
    out.name = words[0];
    return is_identifier(out.name);
}

String property_text(Element* element, PropertyId id) {
    const Property* property = element->GetProperty(id);
    return property ? property->Get<String>() : String();
}

// ---- Placing the items ---------------------------------------------------------------------------

struct Range {
    int start = 0, span = 1;
    bool fixed = false;
    int end() const { return start + span; }
};
struct Item {
    Element* element = nullptr;
    std::array<Range, 2> at;      // columns, rows
    int justify = 4, align = 4;   // Start, End, Center, Baseline, Stretch
    std::array<float, 3> width_contribution{-1, -1, -1}; // with margins: narrowest, widest, automatic minimum
    Box box;
    UniquePtr<LayoutBox> layout;  // as measured
    float measured = -1;          // content height
};
enum Alignment { Start, End, Center, Baseline, Stretch };

struct Axis {
    TrackList list;
    int count = 0; // of the explicit grid
    const Areas* areas = nullptr;
    bool rows = false;

    int find(const String& name) const {
        for (size_t i = 0; i < list.names.size(); ++i) {
            const StringList& names = list.names[i];
            if (std::find(names.begin(), names.end(), name) != names.end()) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    // The line a value names, from 0; false: it names none.
    bool resolve(const Line& line, bool end, int& out) const {
        if (line.kind == Line::Number) {
            out = line.number > 0 ? line.number - 1 : count + 1 + line.number;
            return true;
        }
        if (line.kind != Line::Name) {
            return false;
        }
        if (const auto it = areas->named.find(line.name); it != areas->named.end()) {
            const Area& a = it->second;
            out = rows ? (end ? a.row_end : a.row) : (end ? a.column_end : a.column);
            return true;
        }
        out = find(line.name + (end ? "-end" : "-start"));
        if (out < 0) {
            out = find(line.name);
        }
        for (const auto& [name, a] : areas->named) { // the lines an area makes
            if (out < 0 && line.name == name + "-start") {
                out = rows ? a.row : a.column;
            } else if (out < 0 && line.name == name + "-end") {
                out = rows ? a.row_end : a.column_end;
            }
        }
        return out >= 0;
    }
    Range range(Element* element, PropertyId start_id, PropertyId end_id) const {
        Line start, end;
        read_line(property_text(element, start_id), start);
        read_line(property_text(element, end_id), end);
        int from = 0, to = 0;
        const bool has_from = resolve(start, false, from), has_to = resolve(end, true, to);
        Range out;
        out.fixed = has_from || has_to;
        if (has_from && has_to) {
            if (from > to) {
                std::swap(from, to);
            }
            out.start = from;
            out.span = std::max(1, to - from);
        } else if (has_from) {
            out.start = from;
            out.span = end.kind == Line::Span ? end.number : 1;
        } else if (has_to) {
            out.span = start.kind == Line::Span ? start.number : 1;
            out.start = to - out.span;
        } else {
            out.span = start.kind == Line::Span ? start.number : end.kind == Line::Span ? end.number : 1;
        }
        out.span = std::min(out.span, kMaxLine);
        return out;
    }
};

// Which cells are taken: [major][minor], where the minor axis is the one that fills first.
class Cells {
  public:
    bool free(int major, int minor, int majors, int minors) const {
        for (int a = major; a < major + majors && a < static_cast<int>(taken_.size()); ++a) {
            const std::vector<bool>& line = taken_[size_t(a)];
            for (int b = minor; b < minor + minors && b < static_cast<int>(line.size()); ++b) {
                if (line[size_t(b)]) {
                    return false;
                }
            }
        }
        return true;
    }
    void take(int major, int minor, int majors, int minors) {
        if (taken_.size() < size_t(major + majors)) {
            taken_.resize(size_t(major + majors));
        }
        for (int a = major; a < major + majors; ++a) {
            std::vector<bool>& line = taken_[size_t(a)];
            if (line.size() < size_t(minor + minors)) {
                line.resize(size_t(minor + minors));
            }
            std::fill(line.begin() + minor, line.begin() + minor + minors, true);
        }
    }

  private:
    std::vector<std::vector<bool>> taken_;
};

// Gives every item its cells. `before`: how many tracks were added in front of the explicit grid.
void place(std::vector<Item>& items, const std::array<int, 2>& explicit_count, bool by_column, bool dense,
           std::array<int, 2>& before, std::array<int, 2>& count) {
    for (size_t axis = 0; axis < 2; ++axis) {
        before[axis] = 0;
        for (const Item& item : items) {
            before[axis] = std::max(before[axis], item.at[axis].fixed ? -item.at[axis].start : 0);
        }
        count[axis] = before[axis] + explicit_count[axis];
        for (Item& item : items) {
            Range& r = item.at[axis];
            r.start += r.fixed ? before[axis] : 0;
            count[axis] = std::max(count[axis], r.fixed ? r.end() : r.span);
        }
    }
    const size_t minor = by_column ? 1 : 0, major = 1 - minor;
    Cells cells;
    const auto put = [&](Item& item, int a, int b) {
        item.at[major].start = a;
        item.at[minor].start = b;
        cells.take(a, b, item.at[major].span, item.at[minor].span);
        count[major] = std::max(count[major], item.at[major].end());
        count[minor] = std::max(count[minor], item.at[minor].end());
    };
    for (Item& item : items) {
        if (item.at[0].fixed && item.at[1].fixed) {
            put(item, item.at[major].start, item.at[minor].start);
        }
    }
    std::map<int, int> next; // in a line of the major axis, after the last item put there
    for (Item& item : items) {
        if (item.at[major].fixed && !item.at[minor].fixed) {
            const int a = item.at[major].start;
            int b = dense ? 0 : next[a];
            while (!cells.free(a, b, item.at[major].span, item.at[minor].span)) {
                ++b;
            }
            put(item, a, b);
            next[a] = item.at[minor].end();
        }
    }
    int a = 0, b = 0;
    for (Item& item : items) {
        const Range &ra = item.at[major], &rb = item.at[minor];
        if (ra.fixed) {
            continue;
        }
        if (dense) {
            a = b = 0;
        }
        if (rb.fixed) {
            a += !dense && rb.start < b ? 1 : 0;
            b = rb.start;
            while (!cells.free(a, b, ra.span, rb.span)) {
                ++a;
            }
        } else {
            while (b + rb.span > count[minor] || !cells.free(a, b, ra.span, rb.span)) {
                if (++b + rb.span > count[minor]) {
                    b = 0;
                    ++a;
                }
            }
        }
        put(item, a, b);
        b = item.at[minor].end();
    }
}

// ---- Sizing the tracks ---------------------------------------------------------------------------

struct Track {
    Size min, max;
    float min_length = 0, max_length = 0; // of Length and FitContent
    float base = 0, limit = 0, gap = 0;   // gap: after it
    float offset = 0;
    bool open_percent = false; // a percentage of a height that the rows decide
    bool empty = false; // a track of auto-fit without items

    bool flexible() const { return max.kind == Size::Fr && !empty; }
};
enum class Room { Definite, Widest, Narrowest };

float base_size(const std::vector<Track>& tracks, int start, int span) {
    float sum = 0;
    for (int i = start; i < start + span; ++i) {
        sum += tracks[size_t(i)].base + (i + 1 < start + span ? tracks[size_t(i)].gap : 0.f);
    }
    return sum;
}

// The size of 1fr when these tracks share `space`.
float share(const std::vector<Track>& tracks, int start, int span, float space) {
    std::vector<bool> stiff(size_t(span), false);
    for (;;) {
        float left = space, sum = 0;
        for (int i = 0; i < span; ++i) {
            const Track& t = tracks[size_t(start + i)];
            left -= i + 1 < span ? t.gap : 0.f;
            if (t.flexible() && !stiff[size_t(i)]) {
                sum += t.max.fr;
            } else {
                left -= t.base;
            }
        }
        const float fr = std::max(0.f, left) / std::max(1.f, sum);
        bool again = false;
        for (int i = 0; i < span; ++i) {
            const Track& t = tracks[size_t(start + i)];
            if (t.flexible() && !stiff[size_t(i)] && fr * t.max.fr < t.base) {
                stiff[size_t(i)] = again = true;
            }
        }
        if (!again) {
            return fr;
        }
    }
}

// What an item needs: its narrowest or widest size, margins included. `automatic`: as the minimum of
// an auto track, which is 0 for what scrolls.
using Contribution = std::function<float(Item&, bool widest, bool automatic)>;

// Shares `extra` equally: each up to its limit, then what is left over the limits.
void grow_bases(const std::vector<Track*>& tracks, float extra) {
    std::vector<Track*> growing = tracks;
    while (extra > 0.01f && !growing.empty()) {
        const float each = extra / static_cast<float>(growing.size());
        std::vector<Track*> next;
        for (Track* t : growing) {
            const float more = std::min(each, t->limit - t->base);
            t->base += more;
            extra -= more;
            if (t->base < t->limit) {
                next.push_back(t);
            }
        }
        growing = std::move(next);
    }
    for (Track* t : tracks) {
        t->base += std::max(0.f, extra) / static_cast<float>(tracks.size());
        t->limit = std::max(t->limit, t->base);
    }
}

void size_tracks(std::vector<Track>& tracks, std::vector<Item>& items, size_t axis, float available, Room room,
                 bool stretch, const Contribution& contribution) {
    const int count = static_cast<int>(tracks.size());
    for (Track& t : tracks) {
        t.base = t.empty || t.min.kind != Size::Length ? 0.f : t.min_length;
        t.limit = t.empty ? 0.f : t.max.kind == Size::Length ? std::max(t.base, t.max_length) : FLT_MAX;
    }
    const auto intrinsic_min = [](const Track& t) { return !t.empty && t.min.kind != Size::Length; };
    const auto intrinsic_max = [](const Track& t) {
        return !t.empty && t.max.kind != Size::Length && t.max.kind != Size::Fr;
    };
    const auto minimum = [&](Item& item, const Track& t) {
        const float size = contribution(item, t.min.kind == Size::MaxContent, t.min.kind == Size::Auto);
        return t.min.kind == Size::Auto && t.max.kind == Size::Length ? std::min(size, t.limit) : size;
    };
    const auto maximum = [&](Item& item, const Track& t) {
        const float size = contribution(item, t.max.kind != Size::MinContent, false);
        return t.max.kind == Size::FitContent ? std::min(size, t.max_length) : size;
    };

    std::vector<Item*> wide;
    for (Item& item : items) {
        if (item.at[axis].span > 1) {
            wide.push_back(&item);
            continue;
        }
        Track& t = tracks[size_t(item.at[axis].start)];
        if (intrinsic_min(t)) {
            t.base = std::max(t.base, minimum(item, t));
        }
        if (intrinsic_max(t)) {
            t.limit = std::max(t.limit == FLT_MAX ? 0.f : t.limit, maximum(item, t));
        }
        t.limit = std::max(t.limit, t.base);
    }
    std::stable_sort(wide.begin(), wide.end(),
                     [&](const Item* a, const Item* b) { return a->at[axis].span < b->at[axis].span; });
    for (Item* item : wide) {
        const Range r = item->at[axis];
        std::vector<Track*> grow_min, grow_max;
        bool flexible = false;
        float bases = 0;
        for (int i = r.start; i < r.end(); ++i) {
            Track& t = tracks[size_t(i)];
            const float gap = i + 1 < r.end() ? t.gap : 0.f;
            flexible = flexible || t.flexible();
            bases += t.base + gap;
            if (intrinsic_min(t)) grow_min.push_back(&t);
            if (intrinsic_max(t)) grow_max.push_back(&t);
        }
        if (flexible) { // the fr tracks take the rest anyway
            continue;
        }
        if (!grow_min.empty()) {
            float extra = 0;
            for (const Track* t : grow_min) {
                extra = std::max(extra, contribution(*item, t->min.kind == Size::MaxContent,
                                                     t->min.kind == Size::Auto) - bases);
            }
            grow_bases(grow_min, extra);
        }
        if (!grow_max.empty()) {
            float extra = 0, limits = 0;
            for (int i = r.start; i < r.end(); ++i) {
                const Track& t = tracks[size_t(i)];
                limits += (t.limit == FLT_MAX ? t.base : t.limit) + (i + 1 < r.end() ? t.gap : 0.f);
            }
            for (const Track* t : grow_max) {
                extra = std::max(extra, maximum(*item, *t) - limits);
            }
            for (Track* t : grow_max) {
                const float limit = t->limit == FLT_MAX ? t->base : t->limit;
                t->limit = std::max(limit + extra / static_cast<float>(grow_max.size()), t->base);
            }
        }
    }
    for (Track& t : tracks) {
        t.limit = t.limit == FLT_MAX ? t.base : t.limit;
    }
    if (room == Room::Narrowest) {
        return;
    }

    // Up to their limits.
    if (room == Room::Widest) {
        for (Track& t : tracks) {
            t.base = t.limit;
        }
    } else {
        float left = available - base_size(tracks, 0, count);
        for (int turn = 0; turn < count && left > 0.01f; ++turn) {
            const auto growing = std::count_if(tracks.begin(), tracks.end(),
                                               [](const Track& t) { return t.base < t.limit; });
            if (growing == 0) {
                break;
            }
            const float each = left / static_cast<float>(growing);
            for (Track& t : tracks) {
                const float more = std::min(each, t.limit - t.base);
                if (more > 0) {
                    t.base += more;
                    left -= more;
                }
            }
        }
    }

    if (std::any_of(tracks.begin(), tracks.end(), [](const Track& t) { return t.flexible(); })) {
        float fr = 0;
        if (room == Room::Definite) {
            fr = share(tracks, 0, count, available);
        } else {
            for (const Track& t : tracks) {
                fr = t.flexible() ? std::max(fr, t.base / std::max(1.f, t.max.fr)) : fr;
            }
            for (Item& item : items) {
                const Range r = item.at[axis];
                if (std::any_of(tracks.begin() + r.start, tracks.begin() + r.end(),
                                [](const Track& t) { return t.flexible(); })) {
                    fr = std::max(fr, share(tracks, r.start, r.span, contribution(item, true, false)));
                }
            }
        }
        for (Track& t : tracks) {
            t.base = t.flexible() && !t.empty ? std::max(t.base, fr * t.max.fr) : t.base;
        }
    }

    if (stretch && room == Room::Definite) {
        const auto open = [](const Track& t) { return !t.empty && t.max.kind == Size::Auto; };
        const auto n = std::count_if(tracks.begin(), tracks.end(), open);
        const float left = available - base_size(tracks, 0, count);
        for (Track& t : tracks) {
            t.base += n > 0 && left > 0 && open(t) ? left / static_cast<float>(n) : 0.f;
        }
    }
}

// Where the tracks lie in `available`. `how` is a Style::AlignContent.
void lay_tracks(std::vector<Track>& tracks, float available, Style::AlignContent how) {
    const float free = available - base_size(tracks, 0, static_cast<int>(tracks.size())); // negative: they stick out
    const float left = std::max(0.f, free);
    const auto n = static_cast<float>(
        std::count_if(tracks.begin(), tracks.end(), [](const Track& t) { return !t.empty; }));
    float cursor = 0, between = 0;
    using Style::AlignContent;
    switch (how) {
    case AlignContent::FlexEnd: cursor = free; break;
    case AlignContent::Center: cursor = free / 2; break;
    case AlignContent::SpaceBetween: between = n > 1 ? left / (n - 1) : 0; break;
    case AlignContent::SpaceAround:
        between = n > 0 ? left / n : 0;
        cursor = between / 2;
        break;
    case AlignContent::SpaceEvenly: cursor = between = left / (n + 1); break;
    case AlignContent::FlexStart:
    case AlignContent::Stretch: break;
    }
    for (Track& t : tracks) {
        t.offset = cursor;
        cursor += t.base + t.gap + (t.empty ? 0.f : between);
    }
}

// ---- Sizes of what is in the grid ----------------------------------------------------------------

bool out_of_flow(const ComputedValues& computed) {
    return computed.position() == Style::Position::Absolute || computed.position() == Style::Position::Fixed;
}
bool is_flex(Style::Display d) { return d == Style::Display::Flex || d == Style::Display::InlineFlex; }
bool is_grid(Style::Display d) { return d == Style::Display::Grid || d == Style::Display::InlineGrid; }

float horizontal_edges(const Box& box) {
    return box.GetSizeAcross(BoxDirection::Horizontal, BoxArea::Margin, BoxArea::Padding);
}
float vertical_edges(const Box& box) {
    return box.GetSizeAcross(BoxDirection::Vertical, BoxArea::Margin, BoxArea::Padding);
}

// When they contradict each other, the minimum counts.
float clamp(float size, float min, float max) { return std::max(min, std::min(size, max)); }

// The box of an item in `area` (-1: not known); its content size is -1 where the content decides.
void build_box(Box& box, Vector2f area, Element* element) {
    LayoutDetails::BuildBox(box, area, element, BuildBoxMode::UnalignedBlock);
    Vector2f intrinsic;
    float ratio = 0;
    if (element->GetIntrinsicDimensions(intrinsic, ratio)) { // a picture has a size of its own
        return;
    }
    // RmlUi has raised an automatic size to min-width and min-height, as if it was a set one.
    const ComputedValues& computed = element->GetComputedValues();
    const auto open = [](const Style::LengthPercentageAuto& size, float base) {
        return size.type == Style::LengthPercentageAuto::Auto ||
               (size.type == Style::LengthPercentageAuto::Percentage && base < 0);
    };
    const Vector2f content = box.GetSize();
    box.SetContent({open(computed.width(), area.x) ? -1.f : content.x, open(computed.height(), area.y) ? -1.f : content.y});
}

float narrowest_grid(Element* element);
float narrowest(Element* element);

// With margins, borders and padding. `automatic`: the least width without a set one, which min-width
// replaces and scrolling makes 0.
float outer_width(Element* element, bool widest, bool automatic) {
    const ComputedValues& computed = element->GetComputedValues();
    Box box;
    build_box(box, {-1, -1}, element);
    float width = box.GetSize().x;
    if (width < 0) {
        const Style::Display display = computed.display();
        if (automatic && (element->GetLocalProperty(PropertyId::MinWidth) ||
                          LayoutDetails::IsScrollContainer(computed.overflow_x(), computed.overflow_y()))) {
            width = 0;
        } else if (!widest) {
            width = narrowest(element);
        } else if (is_grid(display)) {
            width = GridFormattingContext::GetMaxContentSize(element).x;
        } else if (is_flex(display)) {
            width = FlexFormattingContext::GetMaxContentSize(element).x;
        } else {
            width = LayoutDetails::GetShrinkToFitWidth(element, {-1, -1});
        }
        float min = 0, max = FLT_MAX;
        LayoutDetails::GetMinMaxWidth(min, max, computed, box, -1);
        width = clamp(width, min, max);
    }
    return width + horizontal_edges(box);
}

// The content width at which nothing but words sticks out.
float narrowest(Element* element) {
    using Style::Display;
    const ComputedValues& computed = element->GetComputedValues();
    if (is_grid(computed.display())) {
        return narrowest_grid(element);
    }
    const bool flex = is_flex(computed.display());
    const bool in_a_row = flex && computed.flex_wrap() == Style::FlexWrap::Nowrap &&
                          (computed.flex_direction() == Style::FlexDirection::Row ||
                           computed.flex_direction() == Style::FlexDirection::RowReverse);
    float sum = 0, most = 0;
    int count = 0;
    for (int i = 0; i < element->GetNumChildren(); ++i) {
        Element* child = element->GetChild(i);
        const ComputedValues& c = child->GetComputedValues();
        const Display d = c.display();
        if (d == Display::None || out_of_flow(c)) {
            continue;
        }
        if (!flex && d != Display::Block && d != Display::Flex && d != Display::Grid && d != Display::FlowRoot) {
            count = -1; // text: break it wherever it can be
            break;
        }
        const float width = outer_width(child, false, flex);
        sum += width;
        most = std::max(most, width);
        ++count;
    }
    if (count >= 0) {
        return in_a_row ? sum + static_cast<float>(std::max(0, count - 1)) * ResolveValue(computed.column_gap(), 0)
                        : most;
    }
    Box box;
    build_box(box, {-1, -1}, element);
    box.SetContent({0, box.GetSize().y});
    RootBox root(Vector2f(0, 0));
    const UniquePtr<LayoutBox> layout =
        FormattingContext::FormatIndependent(&root, element, &box, FormattingContextType::Block);
    return layout ? layout->GetShrinkToFitWidth() : 0.f;
}

// ---- The grid ------------------------------------------------------------------------------------

class Grid {
  public:
    // `container` is null when only widths are asked for.
    Grid(Element* element, ContainerBox* container) : element_(element), container_(container) {
        const ComputedValues& computed = element->GetComputedValues();
        read_areas(property_text(element, PropertyId::GridTemplateAreas), areas_);
        read_tracks(property_text(element, PropertyId::GridTemplateColumns), axes_[0].list);
        read_tracks(property_text(element, PropertyId::GridTemplateRows), axes_[1].list);
        axes_[0].areas = axes_[1].areas = &areas_;
        axes_[1].rows = true;
        const String flow = property_text(element, PropertyId::GridAutoFlow);
        by_column_ = flow.find("column") != String::npos;
        dense_ = flow.find("dense") != String::npos;

        const Property* justify_items = element->GetProperty(PropertyId::JustifyItems);
        const int justify = justify_items ? justify_items->Get<int>() : int(Stretch);
        for (int i = 0; i < element->GetNumChildren(); ++i) {
            Element* child = element->GetChild(i);
            const ComputedValues& c = child->GetComputedValues();
            // As in RmlUi's flexbox, text needs an element of its own.
            if (c.display() == Style::Display::None || rmlui_dynamic_cast<ElementText*>(child)) {
                continue;
            }
            if (out_of_flow(c)) {
                if (container_) {
                    LayoutDetails::GetContainingBlock(container_, c.position())
                        .container->AddAbsoluteElement(child, {}, element);
                }
                continue;
            }
            if (container_ && c.position() == Style::Position::Relative) {
                container_->AddRelativeElement(child);
            }
            Item item;
            item.element = child;
            const Property* own = child->GetProperty(PropertyId::JustifySelf);
            item.justify = own && own->Get<int>() > 0 ? own->Get<int>() - 1 : justify;
            const int align = static_cast<int>(c.align_self());
            item.align = align > 0 ? align - 1 : static_cast<int>(computed.align_items());
            items_.push_back(std::move(item));
        }
    }

    // Decides the columns. Width -1: as wide or narrow as `room` says.
    float columns(Vector2f available, Room room) {
        available_ = available;
        for (size_t axis = 0; axis < 2; ++axis) {
            const ComputedValues& computed = element_->GetComputedValues();
            gap_[axis] = std::max(0.f, ResolveValue(axis == 0 ? computed.column_gap() : computed.row_gap(),
                                                    std::max(0.f, available[axis])));
            repeat(axis);
        }
        const std::array<int, 2> explicit_count{axes_[0].count, axes_[1].count};
        for (Item& item : items_) {
            item.at[0] = axes_[0].range(item.element, PropertyId::GridColumnStart, PropertyId::GridColumnEnd);
            item.at[1] = axes_[1].range(item.element, PropertyId::GridRowStart, PropertyId::GridRowEnd);
        }
        std::array<int, 2> count{};
        place(items_, explicit_count, by_column_, dense_, before_, count);
        for (size_t axis = 0; axis < 2; ++axis) {
            make_tracks(axis, count[axis]);
        }
        const Style::AlignContent how = justify_content();
        size_tracks(tracks_[0], items_, 0, available.x, room, how == Style::AlignContent::Stretch,
                    [](Item& item, bool widest, bool automatic) {
                        float& known = item.width_contribution[automatic ? 2 : widest ? 1 : 0];
                        if (known < 0) {
                            known = outer_width(item.element, widest, automatic);
                        }
                        return known;
                    });
        const float used = total(0);
        lay_tracks(tracks_[0], available.x < 0 ? used : available.x, how);
        return used;
    }

    // Decides the rows; the columns are done.
    float rows(float min_height, float max_height) {
        for (Item& item : items_) {
            const float area = area_size(item, 0);
            build_box(item.box, {area, -1}, item.element);
            item.box.SetContent({width(item, area), item.box.GetSize().y});
        }
        const Style::AlignContent how = element_->GetComputedValues().align_content();
        const auto contribution = [this](Item& item, bool, bool automatic) {
            const ComputedValues& c = item.element->GetComputedValues();
            if (automatic && available_.y >= 0 && item.box.GetSize().y < 0 &&
                (item.element->GetLocalProperty(PropertyId::MinHeight) ||
                 LayoutDetails::IsScrollContainer(c.overflow_x(), c.overflow_y()))) {
                float min = 0, max = 0;
                LayoutDetails::GetMinMaxHeight(min, max, c, item.box, -1);
                return min + vertical_edges(item.box);
            }
            return measure(item) + vertical_edges(item.box);
        };
        const auto size = [&](float available) {
            size_tracks(tracks_[1], items_, 1, available, available < 0 ? Room::Widest : Room::Definite,
                        how == Style::AlignContent::Stretch, contribution);
        };
        size(available_.y);
        float height = available_.y;
        if (height < 0) {
            const float used = total(1);
            height = clamp(used, min_height, max_height);
            if (std::any_of(tracks_[1].begin(), tracks_[1].end(), [](const Track& t) { return t.open_percent; })) {
                available_.y = height;
                make_tracks(1, static_cast<int>(tracks_[1].size()));
                size(height);
            } else if (height != used) {
                size(height);
            }
        }
        lay_tracks(tracks_[1], height, how);
        return height;
    }

    struct Result {
        Vector2f visible, scrollable;
        float baseline = 0;
    };
    Result finish(Vector2f content_offset) {
        Result result;
        bool has_baseline = false;
        for (Item& item : items_) {
            const ComputedValues& computed = item.element->GetComputedValues();
            const Vector2f area{area_size(item, 0), area_size(item, 1)};
            const float item_width = item.box.GetSize().x;
            build_box(item.box, area, item.element);
            const float edges = vertical_edges(item.box);
            const bool auto_top = computed.margin_top().type == Style::Margin::Auto,
                       auto_bottom = computed.margin_bottom().type == Style::Margin::Auto;
            float height = item.box.GetSize().y;
            item.box.SetContent({item_width, height});
            if (height < 0) {
                float min = 0, max = FLT_MAX;
                LayoutDetails::GetMinMaxHeight(min, max, computed, item.box, area.y);
                height = item.align == Stretch && !auto_top && !auto_bottom ? std::max(0.f, area.y - edges)
                                                                           : measure(item);
                height = clamp(height, min, max);
                if (height != item.measured) {
                    item.layout.reset();
                }
            } else {
                item.layout.reset();
            }
            item.box.SetContent({item_width, height});
            if (!item.layout) {
                item.layout = FormattingContext::FormatIndependent(container_, item.element, &item.box,
                                                                   FormattingContextType::Block);
            }
            const Vector2f left = area - Vector2f(item_width + horizontal_edges(item.box), height + edges);
            Vector2f offset{tracks_[0][size_t(item.at[0].start)].offset, tracks_[1][size_t(item.at[1].start)].offset};
            offset.x += item.box.GetEdge(BoxArea::Margin, BoxEdge::Left) +
                        aligned(left.x, item.justify, computed.margin_left().type == Style::Margin::Auto,
                                computed.margin_right().type == Style::Margin::Auto);
            offset.y += item.box.GetEdge(BoxArea::Margin, BoxEdge::Top) +
                        aligned(left.y, item.align, auto_top, auto_bottom);
            item.element->SetOffset(content_offset + offset, element_);
            if (item.layout) {
                if (!has_baseline) { // the first item's; without text its bottom edge
                    if (!item.layout->GetBaselineOfLastLine(result.baseline)) {
                        result.baseline = item.box.GetSize(BoxArea::Border).y;
                    }
                    result.baseline += content_offset.y + offset.y;
                    has_baseline = true;
                }
                result.visible = Math::Max(result.visible, offset + item.layout->GetVisibleOverflowSize());
            }
            const Vector2f margin{item.box.GetEdge(BoxArea::Margin, BoxEdge::Right),
                                  item.box.GetEdge(BoxArea::Margin, BoxEdge::Bottom)};
            result.scrollable = Math::Max(result.scrollable, offset + item.box.GetSize(BoxArea::Border) + margin);
        }
        return result;
    }

  private:
    static float aligned(float left, int how, bool auto_before, bool auto_after) {
        if (auto_before || auto_after) {
            left = std::max(0.f, left);
            return auto_before && auto_after ? left / 2 : auto_before ? left : 0.f;
        }
        return how == End ? left : how == Center ? left / 2 : 0.f;
    }

    Style::AlignContent justify_content() const {
        // RmlUi's default is flex-start; a grid's is to fill the width.
        return element_->GetLocalProperty(PropertyId::JustifyContent)
                   ? static_cast<Style::AlignContent>(element_->GetComputedValues().justify_content())
                   : Style::AlignContent::Stretch;
    }

    float pixels(const NumericValue& value, float base) { return element_->ResolveNumericValue(value, base); }

    // Writes out repeat(auto-fill, ...) and counts the explicit tracks.
    void repeat(size_t axis) {
        Axis& a = axes_[axis];
        TrackList& list = a.list;
        first_fit_[axis] = last_fit_[axis] = 0;
        if (list.repeat_at >= 0) {
            const float available = available_[axis];
            const auto fixed = [&](const TrackSize& t) {
                float size = 0;
                for (const Size* s : {&t.max, &t.min}) {
                    if (s->kind == Size::Length) {
                        size = std::max(size, pixels(s->length, std::max(0.f, available)));
                        if (s == &t.max) break;
                    }
                }
                return size;
            };
            float once = 0, others = -gap_[axis];
            for (int i = 0; i < static_cast<int>(list.tracks.size()); ++i) {
                const bool repeats = i >= list.repeat_at && i < list.repeat_at + list.repeat_tracks;
                (repeats ? once : others) += fixed(list.tracks[size_t(i)]) + gap_[axis];
            }
            int times = 1;
            if (available >= 0 && once > 0) {
                times = static_cast<int>(std::clamp((available - others + 0.01f) / once, 1.f, float(kMaxLine)));
            }
            TrackList part;
            part.tracks.assign(list.tracks.begin() + list.repeat_at,
                               list.tracks.begin() + list.repeat_at + list.repeat_tracks);
            part.names.assign(list.names.begin() + list.repeat_at,
                              list.names.begin() + list.repeat_at + list.repeat_tracks + 1);
            TrackList all;
            all.tracks.assign(list.tracks.begin(), list.tracks.begin() + list.repeat_at);
            all.names.assign(list.names.begin(), list.names.begin() + list.repeat_at + 1);
            for (int i = 0; i < times; ++i) {
                if (i == 0) {
                    all.names.back().clear(); // `part` has the names of this line too
                }
                append(all, part);
            }
            all.tracks.insert(all.tracks.end(), list.tracks.begin() + list.repeat_at + list.repeat_tracks,
                              list.tracks.end());
            all.names.insert(all.names.end(), list.names.begin() + list.repeat_at + list.repeat_tracks + 1,
                             list.names.end());
            if (list.repeat_fit) {
                first_fit_[axis] = list.repeat_at;
                last_fit_[axis] = list.repeat_at + times * list.repeat_tracks;
            }
            list = std::move(all);
        }
        a.count = std::max(static_cast<int>(list.tracks.size()), axis == 0 ? areas_.columns : areas_.rows);
    }

    void make_tracks(size_t axis, int count) {
        TrackList automatic;
        read_tracks(property_text(element_, axis == 0 ? PropertyId::GridAutoColumns : PropertyId::GridAutoRows),
                    automatic);
        if (automatic.tracks.empty()) {
            automatic.tracks.emplace_back();
        }
        const std::vector<TrackSize>& given = axes_[axis].list.tracks;
        const int more = static_cast<int>(automatic.tracks.size()), size = static_cast<int>(given.size());
        const float available = available_[axis];
        std::vector<Track>& tracks = tracks_[axis];
        tracks.assign(size_t(count), {});
        for (int i = 0; i < count; ++i) {
            Track& t = tracks[size_t(i)];
            const int at = i - before_[axis]; // in the explicit grid
            const TrackSize& s = at >= 0 && at < size ? given[size_t(at)]
                                 : at >= size         ? automatic.tracks[size_t((at - size) % more)]
                                                      : automatic.tracks[size_t((more - (-at) % more) % more)];
            t.min = s.min;
            t.max = s.max;
            for (auto [part, length] : {std::pair(&t.min, &t.min_length), std::pair(&t.max, &t.max_length)}) {
                if (part->kind != Size::Length && part->kind != Size::FitContent) {
                    continue;
                }
                if (part->length.unit == Unit::PERCENT && available < 0) { // of what is not known
                    part->kind = Size::Auto;
                    t.open_percent = true;
                } else {
                    *length = pixels(part->length, available);
                }
            }
            t.empty = at >= first_fit_[axis] && at < last_fit_[axis];
        }
        for (const Item& item : items_) {
            for (int i = item.at[axis].start; i < item.at[axis].end(); ++i) {
                tracks[size_t(i)].empty = false;
            }
        }
        bool later = false;
        for (int i = count; i-- > 0;) {
            Track& t = tracks[size_t(i)];
            t.gap = !t.empty && later ? gap_[axis] : 0.f;
            later = later || !t.empty;
        }
    }

    float total(size_t axis) const {
        return base_size(tracks_[axis], 0, static_cast<int>(tracks_[axis].size()));
    }

    float area_size(const Item& item, size_t axis) const {
        const Track &first = tracks_[axis][size_t(item.at[axis].start)],
                    &last = tracks_[axis][size_t(item.at[axis].end() - 1)];
        return last.offset + last.base - first.offset;
    }

    // The content width of an item whose box was built for its area.
    float width(Item& item, float area) {
        const ComputedValues& computed = item.element->GetComputedValues();
        float size = item.box.GetSize().x;
        if (size >= 0) {
            return size;
        }
        const float room = std::max(0.f, area - horizontal_edges(item.box));
        const bool fills = item.justify == Stretch && computed.margin_left().type != Style::Margin::Auto &&
                           computed.margin_right().type != Style::Margin::Auto;
        if (fills) {
            size = room;
        } else {
            float& widest = item.width_contribution[1];
            if (widest < 0) {
                widest = outer_width(item.element, true, false);
            }
            Box plain;
            build_box(plain, {-1, -1}, item.element);
            const float edges = horizontal_edges(plain);
            size = widest - edges;
            if (size > room) {
                float& least = item.width_contribution[0];
                if (least < 0) {
                    least = outer_width(item.element, false, false);
                }
                size = std::min(size, std::max(room, least - edges));
            }
        }
        float min = 0, max = FLT_MAX;
        LayoutDetails::GetMinMaxWidth(min, max, computed, item.box, area);
        return clamp(size, min, max);
    }

    // The content height of an item at its width.
    float measure(Item& item) {
        if (item.box.GetSize().y >= 0) {
            return item.box.GetSize().y;
        }
        if (item.measured < 0) {
            item.layout = FormattingContext::FormatIndependent(container_, item.element, &item.box,
                                                               FormattingContextType::Block);
            float min = 0, max = FLT_MAX;
            LayoutDetails::GetMinMaxHeight(min, max, item.element->GetComputedValues(), item.box, -1);
            const float height = item.element->GetBox().GetSize().y;
            item.measured = clamp(height, min, max);
            if (item.measured != height) {
                item.layout.reset();
            }
        }
        return item.measured;
    }

    Element* element_;
    ContainerBox* container_;
    Areas areas_;
    std::array<Axis, 2> axes_;
    std::array<std::vector<Track>, 2> tracks_;
    std::array<int, 2> before_{}, first_fit_{}, last_fit_{};
    std::array<float, 2> gap_{};
    std::vector<Item> items_;
    Vector2f available_;
    bool by_column_ = false, dense_ = false;
};

float narrowest_grid(Element* element) {
    return Grid(element, nullptr).columns({-1, -1}, Room::Narrowest);
}

} // namespace

UniquePtr<LayoutBox> GridFormattingContext::Format(ContainerBox* parent_container, Element* element,
                                                   const Box* override_initial_box) {
    // RmlUi's box of a flexbox is what a grid needs: it scrolls and holds positioned elements.
    auto container = MakeUnique<FlexContainer>(element, parent_container);
    const ComputedValues& computed = element->GetComputedValues();
    const Vector2f containing_block =
        LayoutDetails::GetContainingBlock(parent_container, element->GetPosition()).size;
    Box& box = container->GetBox();
    if (override_initial_box) {
        box = *override_initial_box;
    } else {
        LayoutDetails::BuildBox(box, containing_block, element, BuildBoxMode::Block);
    }
    container->ResetScrollbars(box);
    float min_height = 0, max_height = FLT_MAX;
    LayoutDetails::GetMinMaxHeight(min_height, max_height, computed, box, containing_block.y);

    const Vector2f content = box.GetSize();
    const bool auto_height = content.y < 0;
    ElementScroll* scroll = element->GetElementScroll();
    for (int turn = 0; turn < 3; ++turn) { // a scrollbar can appear, then the other one
        const Vector2f bars{scroll->GetScrollbarSize(ElementScroll::VERTICAL),
                            scroll->GetScrollbarSize(ElementScroll::HORIZONTAL)};
        Vector2f available = Math::Max(content - bars, Vector2f(0.f));
        available.y = auto_height ? -1.f : available.y;

        Grid grid(element, container.get());
        grid.columns(available, Room::Definite);
        const float height = grid.rows(min_height, max_height);
        const Grid::Result result = grid.finish(box.GetPosition());
        if (auto_height && !container->CatchOverflow(result.visible, result.scrollable, box, max_height)) {
            continue;
        }
        Box sized = box;
        sized.SetContent({content.x, auto_height ? height + bars.y : content.y});
        const float baseline = sized.GetSizeAcross(BoxDirection::Vertical, BoxArea::Border) +
                               sized.GetEdge(BoxArea::Margin, BoxEdge::Bottom) - result.baseline;
        if (container->Close(result.visible, result.scrollable, sized, baseline)) {
            break;
        }
    }
    return container;
}

Vector2f GridFormattingContext::GetMaxContentSize(Element* element) {
    return {Grid(element, nullptr).columns({-1, -1}, Room::Widest), 0.f};
}

bool SplitGridShorthand(bool is_template, const String& value, size_t count, StringList& out) {
    out = split(value, '/');
    if (is_template) {
        if (out.size() == 1 && out[0] == "none") {
            out.push_back("none");
        }
        return out.size() == count;
    }
    if (out.empty() || out.size() > count) {
        return false;
    }
    while (out.size() < count) { // a name counts for the other side too
        const size_t i = out.size();
        const String& from = out[i == 1 ? 0 : i - 2];
        out.push_back(is_identifier(from) ? from : String("auto"));
    }
    return true;
}

namespace {
bool keep(Property& property, const String& value, bool valid) {
    if (valid) {
        property.value = Variant(value);
        property.unit = Unit::STRING;
    }
    return valid;
}
} // namespace

bool PropertyParserGridTracks::ParseValue(Property& property, const String& value, const ParameterMap&) const {
    TrackList list;
    return keep(property, value, read_tracks(value, list));
}
bool PropertyParserGridAreas::ParseValue(Property& property, const String& value, const ParameterMap&) const {
    Areas areas;
    return keep(property, value, read_areas(value, areas));
}
bool PropertyParserGridFlow::ParseValue(Property& property, const String& value, const ParameterMap&) const {
    const bool valid = value == "row" || value == "column" || value == "dense" || value == "row dense" ||
                       value == "column dense" || value == "dense row" || value == "dense column";
    return keep(property, value, valid);
}
bool PropertyParserGridLine::ParseValue(Property& property, const String& value, const ParameterMap&) const {
    Line line;
    return keep(property, value, read_line(value, line));
}

} // namespace Rml
