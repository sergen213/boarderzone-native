#pragma once

#include <filesystem>
#include <optional>

namespace boarder {

struct LauncherPayload {
    std::filesystem::path executable;
    bool appimage;
};

std::optional<std::filesystem::path> running_appimage();
std::optional<std::filesystem::path> adjacent_launcher_file(const std::filesystem::path& name);
LauncherPayload install_launcher_payload(const std::filesystem::path& launcher_directory);

} // namespace boarder
