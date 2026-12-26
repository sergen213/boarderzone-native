#pragma once
#include "original_graphics.hpp"

#include <string>
#include <string_view>

namespace boarder {
// Only Custom carries overrides on the command line. Other presets omit the draft.
std::string detail_argument(const OriginalGraphics& graphics);
OriginalGraphics parse_detail_argument(std::string_view argument);
} // namespace boarder
