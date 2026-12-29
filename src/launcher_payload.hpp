#pragma once

#include <filesystem>
#include <optional>

namespace boarder {

struct LauncherPayload {
    std::filesystem::path executable;
    bool appimage;
};

std::optional<std::filesystem::path> running_appimage();
LauncherPayload install_launcher_payload(const std::filesystem::path& launcher_directory);

} // namespace boarder
