#pragma once

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/particle.hpp"

namespace oe::codec::legacy {

Result<model::ParticleEffect> read_particle_effect(ByteView data);

} // namespace oe::codec::legacy
