#pragma once
// Legacy Specs/fp_params_*.xml reader -> model::FreeplayParams.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/freeplay.hpp"

namespace oe::codec::legacy {

Result<model::FreeplayParams> read_freeplay_params(ByteView data);

} // namespace oe::codec::legacy
