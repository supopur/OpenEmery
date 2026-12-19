#pragma once

#include "oe/codec/native/markers.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/vfs/vfs.hpp"

#include <map>
#include <string>
#include <vector>

namespace oe::script::detail {

// Immutable after first use, scoped to one mounted game.
struct ConfigRows {
    struct MarkerIndex {
        codec::native::Markers list;
        std::map<std::string, int, std::less<>> by_name, by_item;
    };
    const vfs::Vfs& files;
    mutable std::map<std::string, MarkerIndex, std::less<>> markers;
    struct Rows {
        std::vector<codec::native::Table> data;
        std::map<std::string, int, std::less<>> index;
    };
    std::map<std::string, Rows, std::less<>> tables;
    explicit ConfigRows(const vfs::Vfs& vfs);
    const Rows* lookup(const char* name) const;
};

const ConfigRows& config_rows();

} // namespace oe::script::detail
