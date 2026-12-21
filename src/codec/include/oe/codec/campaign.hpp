#pragma once

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/campaign.hpp"

#include <functional>
#include <optional>
#include <string_view>

namespace oe::codec {

// Campaign data is optional. An unreadable file yields no campaign, malformed data an error.
Result<std::optional<model::Campaign>> load_campaign(
    const std::function<Result<Bytes>(std::string_view)>& read);

} // namespace oe::codec
