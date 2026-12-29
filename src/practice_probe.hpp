#pragma once

#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

// Drive original standalone Practice to its authored finish and retry on the fixed clock.
nlohmann::json check_practice_event(const Installation& game);
} // namespace boarder
