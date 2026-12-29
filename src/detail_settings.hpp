#pragma once
#include "original_graphics.hpp"

class QSettings;

namespace boarder {
// The launcher can edit the selected preset separately from its saved Custom settings.
OriginalGraphics read_original_graphics(const QSettings& settings);
void save_original_graphics(QSettings& settings, const OriginalGraphics& graphics);
} // namespace boarder
