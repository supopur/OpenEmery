#pragma once
// Legacy Audio/Soundtracks/soundtracks.xml reader -> model::Soundtrack.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/sound.hpp"

#include <string>
#include <utility>
#include <vector>

namespace oe::codec::legacy {

// One command name and bare sample file per alternative, in document order.
Result<std::vector<std::pair<std::string, std::string>>> read_command_samples(ByteView data);

// A piece without a file is left out.
Result<std::vector<model::Soundtrack>> read_soundtracks(ByteView data);

} // namespace oe::codec::legacy
