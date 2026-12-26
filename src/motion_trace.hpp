#pragma once
#include "installation.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
nlohmann::json verify_motion(const Installation& game, std::string_view course, std::string_view player,
                             const fs::path& trace, const fs::path& input_output = {});
nlohmann::json verify_ride(const Installation& game, std::string_view course, std::string_view player,
                           std::string_view board, std::string_view weather, const fs::path& trace, bool goofy);
nlohmann::json play_recorded_input(const fs::path& recording);
} // namespace boarder
