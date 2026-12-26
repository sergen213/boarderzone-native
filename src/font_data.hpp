#pragma once

#include <filesystem>
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// Lowercase basename only. Other DAT files include binary trajectories.
bool is_font_data(std::string_view filename_key);
// Inspect the named file only, never open paths supplied by the font.
nlohmann::json inspect_font_data(const std::filesystem::path& file);
} // namespace boarder
