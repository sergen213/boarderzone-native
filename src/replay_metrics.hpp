#pragma once
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;
nlohmann::json verify_replay(const Installation& game, std::string_view course_config,
                             std::string_view recording);
} // namespace boarder
