#pragma once

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/ui.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec {

// Resolve the layout and its dependencies through the caller's mounted files.
struct DialogControl {
    enum class Kind { Label, Checkbox, Button };
    std::string name, caption;
    Kind kind = Kind::Label;
};
struct DialogLayout {
    model::UiDialog dialog;
    std::vector<DialogControl> controls;
};
using DialogFileReader = std::function<std::optional<Bytes>(std::string_view)>;
Result<DialogLayout> load_dialog(const std::string& path, const DialogFileReader& read);

} // namespace oe::codec
