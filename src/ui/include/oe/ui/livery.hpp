#pragma once
// Liveries: the strips behind a unit's name in the new interface (docs/presentation.md "New interface").

#include "oe/model/image.hpp"
#include "oe/model/ui.hpp"

#include <string>

namespace oe::ui {

// The title band in CSS pixels, as bar.css has it. A strip is drawn as high as the band, cut off at its right.
inline constexpr float kLiveryHeight = 51, kLiveryWidth = 424;
// Where the editor puts the ones it imports, and lists those to choose from.
inline constexpr const char* kLiveryFolder = "OpenEmery/Liveries/";

// The strip of a service, which a mod replaces by a file of the same path; empty for Service::Count.
std::string service_livery(model::Service service);
// Whether dark text reads better on the strip than white.
bool light_livery(const model::Image& strip);

} // namespace oe::ui
