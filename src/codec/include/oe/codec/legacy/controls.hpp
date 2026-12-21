#pragma once

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/controls.hpp"

#include <string_view>

namespace oe::codec::legacy {

// Key name without the device prefix. Unknown names return InputKey::Count.
model::InputKey keyboard_key(std::string_view name);
model::ControlMap default_controls();
Result<model::ControlMap> read_controls(ByteView data);

} // namespace oe::codec::legacy
