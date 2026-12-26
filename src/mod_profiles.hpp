#pragma once

#include "installation.hpp"

namespace boarder {
struct ModEntry {
    std::string id;
    fs::path directory; // Absolute in memory, relative to the profile when read from disk.
    bool enabled = true;
    std::string version = "1.0.0";
    std::string min_native = "0.0.0";
    std::map<std::string, std::string> dependencies; // ID -> minimum version
};

struct ModProfile {
    std::string name;
    std::vector<ModEntry> mods; // Last enabled entry wins.
};

struct ModReport {
    std::vector<std::string> courses;
    std::map<std::string, std::vector<std::string>> conflicts; // Resource key -> IDs in load order
};

// Loading only checks the format so the manager can repair a broken load order or moved directory.
void validate_mod_entry(const ModEntry& mod);
ModProfile load_mod_profile(const fs::path& file);
void save_mod_profile(const fs::path& file, const ModProfile& profile, const fs::path& game_root);
ModReport inspect_mod_profile(const fs::path& game_root, const ModProfile& profile);
// Pass the result to Installation(game_root, overlays) to check the actual resource trees.
std::vector<fs::path> profile_overlays(const fs::path& profile);
} // namespace boarder
