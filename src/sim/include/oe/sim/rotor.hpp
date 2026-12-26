#pragma once

#include "oe/model/compat.hpp"

#include <string>

namespace oe::sim {

// Sound selection and duration probing must resolve the same mounted clip.
enum class RotorClip { Start, Loop, Stop };
std::string rotor_path(const model::CompatRules& rules, bool technical, RotorClip clip);

} // namespace oe::sim
