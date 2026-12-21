#pragma once

#include "oe/vfs/vfs.hpp"

// Standalone checks require a nonempty run without script errors. The scripts survey
// allows missing campaigns. OE_CAMPAIGN_REQUIRE_SUCCESS requires wins in both modes.
int run_campaign_missions(const oe::vfs::Vfs& vfs, bool standalone);
