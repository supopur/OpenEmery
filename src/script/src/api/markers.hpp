#pragma once
// Position markers looked up by name, for other parts of the script API.
#include "legacy_api.hpp"
#include "oe/codec/native/markers.hpp"

namespace oe::legacy_api {
// The marker of this name on the object's prototype, in the object's own space, or null.
const codec::native::PositionMarker* find_marker(GameObject* obj, const char* name);
} // namespace oe::legacy_api
