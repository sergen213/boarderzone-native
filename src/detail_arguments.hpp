#pragma once
#include "original_graphics.hpp"

#include <string>
#include <string_view>

namespace boarder {
// Only Custom carries a base preset and overrides on the command line.
std::string detail_argument(const OriginalGraphics& graphics);
OriginalGraphics parse_detail_argument(std::string_view argument);
} // namespace boarder
