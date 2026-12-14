#pragma once
// Skeletal animation files (.vmo). See docs/formats/vmo.md.
//
// Two variants exist, differing only in the width of the stored per-key bounding
// boxes. Both read into a SkeletalAnimationSet; the writer reproduces original
// files byte for byte when given the variant they were read with.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/animation.hpp"

namespace oe::codec::legacy {

enum class VmoVariant {
    Int16Bounds, // magic "VMOTA"
    Int32Bounds, // magic "VMOTC"
};

// Reads either variant. Fails on fields whose meaning is unknown when they differ
// from the values every known file has, since the model cannot carry them.
Result<model::SkeletalAnimationSet> read_vmo(ByteView data, VmoVariant* variant = nullptr);

// Fails if the set cannot be stored: clips with differing bone counts, key arrays
// of differing sizes, key times that do not start at 0 or decrease, bounds that are
// not integers in the variant's range, names that are not Windows-1252 or contain NUL.
Result<Bytes> write_vmo(const model::SkeletalAnimationSet& set, VmoVariant variant);

} // namespace oe::codec::legacy
