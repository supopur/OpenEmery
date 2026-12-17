#pragma once
// Legacy Audio/Soundtracks/soundtracks.xml reader -> model::Soundtrack.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/sound.hpp"

#include <vector>

namespace oe::codec::legacy {

// A piece without a file is left out.
Result<std::vector<model::Soundtrack>> read_soundtracks(ByteView data);

} // namespace oe::codec::legacy
