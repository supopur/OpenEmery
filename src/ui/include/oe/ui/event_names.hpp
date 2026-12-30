#pragma once
// What the interface calls a free play event (docs/legacy/ui.md "Names of free play events").
#include "oe/model/ui.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace oe::ui {

// The title of an event in the task list: `type` is the event's name ("EFPEventCivilcarDefect",
// empty for one a script shows), `key` its dispatcher line (a text id or a text). Never blank
// while either says anything.
std::string event_title(const model::StringTable& strings, std::string_view type, const std::string& key);

// A ticker line: `text` as it is, except a dispatcher line (ID_SUPERV_...) that has no text, for
// which `title` is asked. May be empty: then there is nothing to announce.
std::string ticker_text(const model::StringTable& strings, const std::string& text,
                        const std::function<std::string()>& title);

} // namespace oe::ui
