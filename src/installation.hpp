#pragma once

#include "original_graphics.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
namespace fs = std::filesystem;

// Keys are normalized game-relative names. Values retain the original spelling.
std::string resource_key(std::string_view name);
// The normalized resource config sits one level above the event on ramps and halfpipes.
std::string course_content_directory(std::string_view config);
enum class CourseMode { Preview, Downhill, Practice, BigAir, Halfpipe };
CourseMode course_mode(std::string_view normalized_config);
class Installation {
public:
    explicit Installation(const fs::path& root);
    Installation(const fs::path& root, const std::vector<fs::path>& overlays);
    const fs::path& base_root() const { return base_root_; }
    const fs::path& require(std::string_view name) const;
    const std::map<std::string, fs::path>& files() const { return resources_; }
    // The key is normalized; an empty key denotes the installation root.
    bool contains_directory(std::string_view key) const;
private:
    fs::path base_root_;
    std::map<std::string, fs::path> resources_;
    std::set<std::string, std::less<>> empty_directories_;
};

using TextureFile = std::map<std::string, fs::path>::value_type;
const TextureFile& texture_file(const Installation& game, std::string_view path, TextureChoice choice = {});

struct Catalog {
    std::string edition, language;
    std::vector<std::string> tracks, characters, boards, missing, missing_disc_media;
    std::map<std::string, std::string> invalid_configs;
    std::uintmax_t bytes = 0;
};
enum class CatalogChecks { References, ActiveConfigs };
std::string game_edition(const Installation& installation);
// Bounded first line, retaining raw bytes for consumers that validate the token.
std::optional<std::string> saved_language_line(const Installation& installation);
Catalog inspect_installation(const Installation& installation, CatalogChecks checks = CatalogChecks::References);
void verify_installation(const Installation& installation);
fs::path default_installation();

// Called from the importing thread. Return false to cancel before publication.
using Progress = std::function<bool(std::string_view message, std::uintmax_t bytes)>;
void import_game(const fs::path& source, const fs::path& destination, const Progress& progress,
                 std::string_view disc_language = {});

struct HeightField {
    std::uint32_t columns, rows;
    float spacing;
    std::vector<float> heights;
};
// Editor controls before displacement, unscaled by the retained cell spacing.
HeightField read_terrain_base(const Installation& installation, std::string_view resource_config);
HeightField read_terrain(const Installation& installation, std::string_view resource_config);

int show_launcher(const fs::path& destination, int argc, char** argv, bool desktop_integration = false,
                  bool skip_art_pack = false);
} // namespace boarder
