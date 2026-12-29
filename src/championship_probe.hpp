#pragma once

#include <filesystem>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;
// Advances only the fresh, disposable profile created by the self-test.
nlohmann::json check_championship_series(const Installation& game, const std::filesystem::path& profile);
} // namespace boarder
