#pragma once
// The campaign part of `oe-tool scripts`.

#include "oe/vfs/vfs.hpp"

// Starts every mission of the campaign on its map in a game server, runs it for some game
// seconds and reports what the mission scripts did and said. Returns the number that did
// not start.
int run_campaign_missions(const oe::vfs::Vfs& vfs);
