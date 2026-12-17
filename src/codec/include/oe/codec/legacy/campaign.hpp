#pragma once
// Legacy Specs/campaign.xml reader -> model::Campaign.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/campaign.hpp"

namespace oe::codec::legacy {

// Also tutorial entries. A mission without a map or a script is left out.
Result<model::Campaign> read_campaign(ByteView data);

} // namespace oe::codec::legacy
