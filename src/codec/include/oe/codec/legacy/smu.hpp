#pragma once
// Smutpatch vertex files (.smu). See docs/formats/smu.md.
//
// A headerless array of 40-byte vertex records; an empty file is a valid empty
// mesh. The writer reproduces original files byte for byte (float bits are copied,
// never computed).

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/decal.hpp"

#include <cstddef>

namespace oe::codec::legacy {

inline constexpr std::size_t kSmuRecordSize = 40;

// Fails if the size is not a multiple of the record size or if a padding float is
// not 0x00000000 (it is in every known file, so anything else is not a .smu file
// we understand and could not be written back).
Result<model::DecalMesh> read_smu(ByteView data);

Bytes write_smu(const model::DecalMesh& mesh);

} // namespace oe::codec::legacy
