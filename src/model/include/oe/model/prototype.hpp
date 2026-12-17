#pragma once
// A whole prototype as the engine and the editor hold it, whatever file it came from: every
// property of the legacy `.e4p` (the tree), its lamps as lights, and the light setup (groups,
// patterns, beacons) that used to be a sidecar. Format-free; `codec/legacy` fills it from an
// `.e4p`, `codec/native` reads and writes `*.oeproto.toml` (docs/formats/native-prototype.md).

#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"
#include "oe/model/property_tree.hpp"

#include <string>
#include <vector>

namespace oe::model {

struct PrototypeDefinition {
    // The prototype this one is a variant of ("mod:Prototypes/x.oeproto.toml", or a legacy file);
    // "" for a prototype of its own. The fields below are then the resolved (complete) values.
    std::string extends;
    // Where a conversion came from ("legacy:Prototypes/Vehicles/x.e4p"); informational.
    std::string origin;
    // Every property of the prototype except `<lights>`: the property tree of the legacy file, which
    // the engine's readers (units, fire, model, children) still take their values from.
    PropertyDocument tree;
    // The prototype's own lamps, in file order. A lamp is deleted by taking it out of the list.
    std::vector<Light> lamps;
    // Emergency lights, beacons, patterns and groups; lights that `legacy`-take over lamps by id.
    LightSetup setup;
};

} // namespace oe::model
