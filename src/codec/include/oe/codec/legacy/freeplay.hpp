#pragma once
// Legacy Specs/fp_params_*.xml reader -> model::FreeplayParams, and Specs/freeplaybase*.xml
// (the vehicles owned at the start of free play).

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/freeplay.hpp"

#include <vector>

namespace oe::codec::legacy {

Result<model::FreeplayParams> read_freeplay_params(ByteView data);
// <freeplaybase><vehicle prototype="..." count="..."/>...: the starting fleet, in file order.
Result<std::vector<model::FreeplayBaseVehicle>> read_freeplay_base(ByteView data);

} // namespace oe::codec::legacy
