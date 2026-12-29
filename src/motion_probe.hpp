#pragma once

#include "installation.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// The revision is the installation's already measured data_revision().
nlohmann::json check_motion_reference(const Installation& game, const fs::path& trace, std::string_view revision);
} // namespace boarder
