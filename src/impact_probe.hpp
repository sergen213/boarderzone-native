#pragma once

#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

// Coast into an installed Village Easy truck and wait for automatic recovery.
nlohmann::json check_impact(const Installation& game);
} // namespace boarder
