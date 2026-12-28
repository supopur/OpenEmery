#pragma once
// A map's roads as text: network/roads.toml (docs/formats/native-map.md "Roads").

#include "oe/codec/native/toml.hpp"
#include "oe/model/road.hpp"

namespace oe::codec::native {

// The keys of the network, without the file's own (schema, kind).
void put_roads(Table& out, const model::RoadNetwork& roads);
// Fails on a value out of its range, on two things with one id and on a segment without its nodes.
// Keys it does not know are skipped at the top (the map keeps them) and refused inside the lists.
Result<model::RoadNetwork> roads_from(const Table& table);

} // namespace oe::codec::native
