#pragma once

#include <filesystem>

namespace boarder {
namespace fs = std::filesystem;

void install_desktop_entry(const fs::path& game_directory);
} // namespace boarder
