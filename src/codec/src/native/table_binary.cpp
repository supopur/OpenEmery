// The binary form of a Table (docs/formats/baked.md "Tables"): a list of the strings that occur,
// then the tree. Keys and strings are numbers into the list, whole numbers have a variable length,
// and lists of numbers (points, meshes) are stored without a tag per number.

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace oe::codec::native {
namespace {

// Starts with a byte that no TOML file can contain.
constexpr std::uint8_t kMagic[8] = {0, 'O', 'E', 'T', 'B', 'L', '0', '1'};
constexpr int kMaxDepth = 64;

enum Tag : std::uint8_t {
    kFalse,
    kTrue,
    kInt,
    kFloat,  // a double that a float holds exactly
    kDouble,
    kString,
    kArray,
    kTable,
    kFloats,  // a list of kFloat alone
    kDoubles, // a list of doubles that floats do not all hold
    kInts,    // a list of whole numbers alone
};

bool fits_float(double v) {
    return std::bit_cast<std::uint64_t>(static_cast<double>(static_cast<float>(v))) ==
           std::bit_cast<std::uint64_t>(v);
}

class Writer {
  public:
    Bytes finish(const Table& root) {
        table(root);
        Bytes body = std::move(out_);
        out_.assign(std::begin(kMagic), std::end(kMagic));
        number(strings_.size());
        for (const std::string_view s : strings_) {
            number(s.size());
            out_.insert(out_.end(), s.begin(), s.end());
        }
        out_.insert(out_.end(), body.begin(), body.end());
        return std::move(out_);
    }

  private:
    void number(std::uint64_t v) {
        for (; v >= 0x80; v >>= 7) {
            out_.push_back(static_cast<std::uint8_t>(v | 0x80));
        }
        out_.push_back(static_cast<std::uint8_t>(v));
    }
    void whole(std::int64_t v) { // zigzag: small negative numbers stay short
        number((static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63));
    }
    void raw(std::uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }
    void as_float(double v) { raw(std::bit_cast<std::uint32_t>(static_cast<float>(v)), 4); }
    void as_double(double v) { raw(std::bit_cast<std::uint64_t>(v), 8); }
    void string(std::string_view s) {
        const auto [it, fresh] = index_.try_emplace(s, strings_.size());
        if (fresh) {
            strings_.push_back(s);
        }
        number(it->second);
    }
    void table(const Table& t) {
        number(t.entries.size());
        for (const auto& [key, value] : t.entries) {
            string(key);
            this->value(value);
        }
    }
    void array(const Array& a) {
        const auto all = [&](auto test) { return !a.empty() && std::all_of(a.begin(), a.end(), test); };
        if (all([](const Value& v) { return std::holds_alternative<double>(v.data); })) {
            const bool small = all([](const Value& v) { return fits_float(std::get<double>(v.data)); });
            out_.push_back(small ? kFloats : kDoubles);
            number(a.size());
            for (const Value& v : a) {
                small ? as_float(std::get<double>(v.data)) : as_double(std::get<double>(v.data));
            }
        } else if (all([](const Value& v) { return std::holds_alternative<std::int64_t>(v.data); })) {
            out_.push_back(kInts);
            number(a.size());
            for (const Value& v : a) {
                whole(std::get<std::int64_t>(v.data));
            }
        } else {
            out_.push_back(kArray);
            number(a.size());
            for (const Value& v : a) {
                value(v);
            }
        }
    }
    void value(const Value& v) {
        if (const auto* b = std::get_if<bool>(&v.data)) {
            out_.push_back(*b ? kTrue : kFalse);
        } else if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
            out_.push_back(kInt);
            whole(*i);
        } else if (const auto* d = std::get_if<double>(&v.data)) {
            const bool small = fits_float(*d);
            out_.push_back(small ? kFloat : kDouble);
            small ? as_float(*d) : as_double(*d);
        } else if (const auto* s = std::get_if<std::string>(&v.data)) {
            out_.push_back(kString);
            string(*s);
        } else if (const auto* a = std::get_if<Array>(&v.data)) {
            array(*a);
        } else {
            out_.push_back(kTable);
            table(std::get<Table>(v.data));
        }
    }

    Bytes out_;
    std::vector<std::string_view> strings_; // into the tree being written
    std::unordered_map<std::string_view, std::size_t> index_;
};

// Reads what a Writer wrote, and refuses anything else: a count is checked against the bytes that
// are left before room is made for it.
class Reader {
  public:
    explicit Reader(ByteView data) : in_(data) {}

    bool read(Table& root) {
        std::uint64_t count = 0;
        if (!in_.skip(sizeof kMagic) || !number(count) || count > in_.remaining()) {
            return false;
        }
        strings_.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) {
            std::uint64_t size = 0;
            if (!number(size) || size > in_.remaining()) {
                return false;
            }
            const auto s = in_.bytes(static_cast<std::size_t>(size));
            strings_.emplace_back(reinterpret_cast<const char*>(s->data()), s->size());
        }
        return table(root, 0) && in_.at_end();
    }

  private:
    bool number(std::uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const auto b = in_.u8();
            if (!b) {
                return false;
            }
            v |= std::uint64_t{*b & 0x7fu} << shift;
            if (*b < 0x80) {
                return true;
            }
        }
        return false;
    }
    bool whole(std::int64_t& v) {
        std::uint64_t u = 0;
        if (!number(u)) {
            return false;
        }
        v = static_cast<std::int64_t>((u >> 1) ^ (~(u & 1) + 1));
        return true;
    }
    bool real(double& v, bool small) {
        if (small) {
            const auto f = in_.f32();
            v = f.value_or(0);
            return f && std::isfinite(v);
        }
        const auto u = in_.u64();
        v = std::bit_cast<double>(u.value_or(0));
        return u && std::isfinite(v);
    }
    bool string(std::string_view& s) {
        std::uint64_t i = 0;
        if (!number(i) || i >= strings_.size()) {
            return false;
        }
        s = strings_[static_cast<std::size_t>(i)];
        return true;
    }
    // Every element takes at least `bytes` bytes.
    bool counted(std::uint64_t& n, std::size_t bytes) { return number(n) && n <= in_.remaining() / bytes; }

    bool table(Table& t, int depth) {
        std::uint64_t n = 0;
        if (depth > kMaxDepth || !counted(n, 2)) {
            return false;
        }
        t.entries.resize(static_cast<std::size_t>(n));
        for (auto& [key, value] : t.entries) {
            std::string_view s;
            if (!string(s) || !this->value(value, depth + 1)) {
                return false;
            }
            key = s;
        }
        return true;
    }
    bool value(Value& v, int depth) {
        const auto tag = in_.u8();
        if (!tag || depth > kMaxDepth) {
            return false;
        }
        switch (*tag) {
        case kFalse:
        case kTrue: v.data = *tag == kTrue; return true;
        case kInt: return whole(v.data.emplace<std::int64_t>());
        case kFloat:
        case kDouble: return real(v.data.emplace<double>(), *tag == kFloat);
        case kString: {
            std::string_view s;
            if (!string(s)) {
                return false;
            }
            v.data.emplace<std::string>(s);
            return true;
        }
        case kTable: return table(v.data.emplace<Table>(), depth);
        case kArray:
        case kFloats:
        case kDoubles:
        case kInts: {
            std::uint64_t n = 0;
            if (!counted(n, *tag == kFloats ? 4 : *tag == kDoubles ? 8 : 1)) {
                return false;
            }
            auto& a = v.data.emplace<Array>(static_cast<std::size_t>(n));
            return std::all_of(a.begin(), a.end(), [&](Value& one) {
                return *tag == kArray  ? value(one, depth + 1)
                       : *tag == kInts ? whole(one.data.emplace<std::int64_t>())
                                       : real(one.data.emplace<double>(), *tag == kFloats);
            });
        }
        default: return false;
        }
    }

    ByteReader in_;
    std::vector<std::string_view> strings_;
};

} // namespace

Bytes write_table_binary(const Table& root) {
    return Writer().finish(root);
}

bool is_table_binary(ByteView data) noexcept {
    return data.size() >= sizeof kMagic && std::memcmp(data.data(), kMagic, sizeof kMagic) == 0;
}

Result<Table> read_table_binary(ByteView data) {
    Table root;
    if (!is_table_binary(data) || !Reader(data).read(root)) {
        return make_error("corrupt baked table");
    }
    return root;
}

Result<Table> read_table(ByteView data) {
    return is_table_binary(data)
               ? read_table_binary(data)
               : parse_toml(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

} // namespace oe::codec::native
