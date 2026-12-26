#pragma once

#include "installation.hpp"

namespace boarder {
// Extract untrusted data only into a new directory in the importer's private
// workspace. The caller still selects and verifies the game resources.
void extract_offline_setup(const fs::path& source, const fs::path& output,
                           std::uintmax_t byte_limit, const Progress& progress);
} // namespace boarder
