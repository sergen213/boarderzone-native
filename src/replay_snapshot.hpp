#pragma once
#include <filesystem>

class QImage;

namespace boarder {
// Save a new PNG under Pictures/Boarder Zone, or throw std::runtime_error.
std::filesystem::path save_replay_snapshot(const QImage& frame);
} // namespace boarder
