#pragma once
#include "installation.hpp"
#include <nlohmann/json.hpp>

namespace boarder {
std::string data_revision(const Installation& game);
nlohmann::json inspect_file(const fs::path& path);
nlohmann::json inspect_archive(const fs::path& source, std::string_view disc_language = {});
nlohmann::json inspect_terrain(const Installation& game, std::string_view config);
nlohmann::json inventory(const Installation& game);
struct SelfTestOptions {
    bool audio = false;
    bool loopback = false;
    bool gameplay = false;
    fs::path motion_trace{};
};
nlohmann::json self_test(const fs::path& root, const SelfTestOptions& options);
void preview_mesh(const fs::path& path, const std::string& renderer, const fs::path& capture);
} // namespace boarder
