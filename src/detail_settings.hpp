#pragma once
#include "original_graphics.hpp"

class QSettings;

namespace boarder {
// The editor can restore the last Custom choices even while another preset is selected.
OriginalGraphics read_original_graphics(const QSettings& settings);
void save_original_graphics(QSettings& settings, const OriginalGraphics& graphics);
} // namespace boarder
