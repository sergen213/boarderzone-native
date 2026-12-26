#pragma once
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;
nlohmann::json check_loopback_race(const Installation& game);
} // namespace boarder
