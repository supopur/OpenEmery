#pragma once

#include "oe/codec/native/map.hpp"
#include "oe/codec/native/prototype.hpp"

namespace oe::codec::native {

// Each map file has its own compressed range. A previous bake is only a cache, never authoritative.
Result<Bytes> bake_map(const FileSet& files, ByteView previous = {}, std::size_t* reused = nullptr,
                       NativeMap* decoded = nullptr);
Result<NativeMap> read_baked_map(ByteView bytes);
Result<Bytes> bake_prototype(const model::PrototypeDefinition& resolved, ByteView previous = {},
                             std::size_t* reused = nullptr);
Result<Table> read_baked_prototype(ByteView bytes);
std::string baked_prototype_path(std::string_view path);

} // namespace oe::codec::native
