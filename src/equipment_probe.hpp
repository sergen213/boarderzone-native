#pragma once

#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

// Check the roster and equipment selection paths through a real ride's initial pose.
nlohmann::json check_equipment(const Installation& game);
} // namespace boarder
