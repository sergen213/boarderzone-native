#include "installation.hpp"
#include "board_config.hpp"
#include "config.hpp"
#include "course_materials.hpp"
#include "media.hpp"
#include "surrender/hx.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

namespace boarder {
std::string course_content_directory(std::string_view config) {
    std::string base(config.substr(0, config.rfind('/') + 1));
    if (base.ends_with("/halfpipe/") || base.ends_with("/ramp/")) base += "easy/";
    return base;
}

CourseMode course_mode(std::string_view config) {
    if (!config.starts_with("data/levels/") || !config.ends_with("/resource_config.txt") ||
        config.starts_with("data/levels/special/")) return CourseMode::Preview;
    if (config == "data/levels/practice/tracks/easy/resource_config.txt") return CourseMode::Practice;
    if (config.ends_with("/halfpipe/resource_config.txt")) return CourseMode::Halfpipe;
    if (config.ends_with("/ramp/resource_config.txt")) return CourseMode::BigAir;
    return config.contains("/tracks/") ? CourseMode::Downhill : CourseMode::Preview;
}

std::string resource_key(std::string_view name) {
    std::string key(name);
    for (char& letter : key) {
        if (letter == '\\') letter = '/';
        else if (letter >= 'A' && letter <= 'Z') letter += 'a' - 'A';
    }
    if (key.empty() || key.front() == '/' || key.back() == '/' || key.contains("//") ||
        key.contains(':') || key.contains('\0')) throw std::runtime_error("Invalid game path: " + key);
    for (const auto& part : fs::path(key))
        if (part == ".." || part == ".") throw std::runtime_error("Unsafe game path: " + key);
    return key;
}

// The game inserts quality directories immediately before the material's leaf.
// Return the actual indexed entry so aliases and overlays share a cache key.
const TextureFile& texture_file(const Installation& game, std::string_view path, TextureChoice choice) {
    using namespace std::string_view_literals;
    constexpr auto very_low = "vlores/"sv, low = "lores/"sv, medium = "medres/"sv, high = "hires/"sv;
    constexpr std::string_view resolutions[] = {very_low, low, medium, high};
    constexpr auto indexed = "256/"sv, color = "24bit/"sv, compressed = "compressed/"sv;
    const auto resolution = resolutions[static_cast<unsigned>(choice.resolution)];
    // 16-bit is a conversion after loading, not a separate source directory.
    const auto depth = choice.depth == TextureDepth::indexed ? indexed :
                       choice.depth == TextureDepth::compressed ? compressed : color;

    const auto key = resource_key(path);
    const auto leaf = key.rfind('/') + 1;
    const bool jpeg = key.ends_with(".jpg");
    const auto& files = game.files();
    std::string candidate;
    candidate.reserve(key.size() + medium.size() + compressed.size());
    candidate.assign(key, 0, leaf);
    const auto find = [&](std::string_view size, std::string_view format) -> const TextureFile* {
        candidate.resize(leaf);
        candidate.append(size).append(format);
        // The 3D engine changes JPG to TGA only inside a 256 directory.
        const bool palette_jpeg = jpeg && (candidate.ends_with("/256/") || candidate == indexed);
        candidate.append(key, leaf);
        if (palette_jpeg) candidate.replace(candidate.size() - 3, 3, "tga");
        const auto entry = files.find(candidate);
        return entry == files.end() ? nullptr : &*entry;
    };

    // Both editions put the bare name second, ahead of all substitutes.
    if (auto file = find(resolution, depth)) return *file;
    if (auto file = find({}, {})) return *file;
    if (resolution != medium) {
        if (depth == indexed)
            if (auto file = find(resolution, color)) return *file;
        if (resolution == very_low)
            if (auto file = find(low, depth)) return *file;
        if (depth != color)
            if (auto file = find(medium, depth)) return *file;
    }
    // Shared last resorts are depth-major, not nearest-resolution first.
    for (auto format : {color, indexed})
        for (auto size : {medium, low, high, very_low})
            if (auto file = find(size, format)) return *file;
    // On a miss the engine returns the original path. This differs from the
    // bare probe only when the material itself named a JPG in a 256 directory.
    if (jpeg && std::string_view(key).substr(0, leaf).ends_with(indexed))
        if (auto entry = files.find(key); entry != files.end()) return *entry;
    throw std::runtime_error("Missing texture: " + key);
}

// Studio may have been interrupted between writing and publishing its
// recovery file. Neither name is a resource, even in an otherwise empty project.
static bool studio_metadata(std::string_view path) {
    constexpr std::string_view name = ".boarder-studio-recovery", prefix = ".studio-";
    if (path.starts_with(prefix)) {
        path.remove_prefix(prefix.size());
        const auto separator = path.find_first_not_of("0123456789");
        if (!separator || separator == path.npos || path[separator] != '-') return false;
        path.remove_prefix(separator + 1);
    }
    if (path == name) return true;
    if (!path.starts_with(name)) return false;
    path.remove_prefix(name.size());
    for (std::string_view tool : {".scene.", ".terrain.", ".materials.", ".route.", ".sound."}) {
        if (!path.starts_with(tool)) continue;
        path.remove_prefix(tool.size());
        return !path.empty() && path.size() <= 20 && path.find_first_not_of("0123456789") == path.npos;
    }
    return false;
}

Installation::Installation(const fs::path& root) {
    if (!fs::is_directory(root)) throw std::runtime_error("Select an installed game folder: " + root.string());
    base_root_ = fs::canonical(root);
    struct PendingDirectory {
        int depth;
        std::string key;
    };
    std::vector<PendingDirectory> pending;
    const auto leave = [&](int depth) {
        while (!pending.empty() && pending.back().depth >= depth) {
            empty_directories_.insert(std::move(pending.back().key));
            pending.pop_back();
        }
    };
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        leave(it.depth());
        const auto& entry = *it;
        const auto status = entry.symlink_status();
        const auto relative = entry.path().lexically_relative(root);
        if (fs::is_directory(status)) {
            pending.push_back({it.depth(), resource_key(relative.native())});
            continue;
        }
        if (!fs::is_regular_file(status)) throw std::runtime_error("Not a regular game file: " + entry.path().string());
        if (studio_metadata(relative.native())) continue;
        auto key = resource_key(relative.native());
        if (!resources_.emplace(std::move(key), entry.path()).second)
            throw std::runtime_error("Ambiguous game paths differing only by case: " + entry.path().string());
        // This indexed file proves the existence of all open ancestors.
        pending.clear();
    }
    leave(0);
}

Installation::Installation(const fs::path& root, const std::vector<fs::path>& overlays)
    : Installation(root) {
    if (overlays.empty()) return;
    if (overlays.size() > 128) throw std::runtime_error("At most 128 asset overlays can be active");
    std::vector<fs::path> roots{base_root_};
    constexpr std::string_view allowed_roots[] = {"data/", "testdata/", "images/", "editor_data/",
                                                  "menu_editor_data/", "supreme/"};
    constexpr std::string_view allowed_types[] = {".jpg", ".jpeg", ".txt", ".hx", ".au", ".dat",
        ".skl", ".skn", ".bin", ".bin1", ".bin2", ".bin3", ".adp", ".wav", ".vue", ".lst", ".chs",
        ".mat", ".opt", ".cnf", ".phy", ".avi", ".hms"};
    for (const auto& folder : overlays) {
        if (fs::is_symlink(folder)) throw std::runtime_error("Overlay must not be a link: " + folder.string());
        const auto path = fs::canonical(folder);
        for (const auto& existing : roots) {
            const auto shared = std::mismatch(path.begin(), path.end(), existing.begin(), existing.end());
            if (shared.first == path.end() || shared.second == existing.end())
                throw std::runtime_error("Game and overlay directories must be disjoint: " + folder.string());
        }
        roots.push_back(path);
        // Index separately so even a last-wins overlay cannot contain ambiguous aliases.
        Installation layer(path);
        if (layer.resources_.empty()) throw std::runtime_error("Empty asset overlay: " + path.string());
        for (const auto& [key, file] : layer.resources_) {
            if (!std::ranges::any_of(allowed_roots, [&](auto prefix) { return key.starts_with(prefix); }) ||
                (!has_targa_extension(key) &&
                 !std::ranges::any_of(allowed_types, [&](auto suffix) { return key.ends_with(suffix); })))
                throw std::runtime_error("Not an overlay asset: " + key);
            for (auto slash = key.find('/'); slash != std::string::npos; slash = key.find('/', slash + 1))
                if (resources_.contains(key.substr(0, slash)))
                    throw std::runtime_error("Overlay directory shadows a file: " + key);
            if (contains_directory(key))
                throw std::runtime_error("Overlay file shadows a directory: " + key);
        }
        // Move map nodes, retaining the overlay's spelling and never copying the underlying data.
        while (!layer.resources_.empty()) {
            auto asset = layer.resources_.extract(layer.resources_.begin());
            resources_.erase(asset.key());
            resources_.insert(std::move(asset));
        }
    }
}

bool Installation::contains_directory(std::string_view key) const {
    if (key.empty() || empty_directories_.contains(key)) return true;
    auto prefix = std::string(key);
    prefix += '/';
    const auto next = resources_.lower_bound(prefix);
    return next != resources_.end() && next->first.starts_with(prefix);
}

const fs::path& Installation::require(std::string_view name) const {
    const auto found = resources_.find(resource_key(name));
    if (found == resources_.end()) throw std::runtime_error("Missing game file: " + std::string(name));
    return found->second;
}

fs::path default_installation() {
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data == '/')
        return fs::path(data) / "boarderzone-native/game";
    if (const char* home = std::getenv("HOME"); home && *home == '/')
        return fs::path(home) / ".local/share/boarderzone-native/game";
    throw std::runtime_error("Set HOME or specify --game-dir PATH");
}

namespace {
constexpr auto players = "data/characters/player_types.txt";
constexpr auto boards = "data/boards/board_types.txt";
} // namespace

std::string game_edition(const Installation& installation) {
    const auto& files = installation.files();
    const bool boarder_zone = files.contains("boarderz.exe"), supreme = files.contains("supreme.exe");
    if (boarder_zone && supreme) return "Unknown";
    if (boarder_zone) return "Boarder Zone";
    if (supreme) return "Supreme Snowboarding";
    if (const auto marker = files.find("boarderzone-edition.txt"); marker != files.end()) {
        std::ifstream input(marker->second, std::ios::binary);
        char name[sizeof("Supreme Snowboarding\n")];
        input.read(name, sizeof(name));
        if (input.bad()) return "Unknown";
        const std::string_view value(name, input.gcount());
        if (value == "Boarder Zone\n") return "Boarder Zone";
        if (value == "Supreme Snowboarding\n") return "Supreme Snowboarding";
    }
    return "Unknown";
}

std::optional<std::string> saved_language_line(const Installation& installation) {
    const auto& files = installation.files();
    const auto file = files.find("saved_data/language.txt");
    if (file == files.end()) return std::nullopt;
    std::ifstream input(file->second, std::ios::binary);
    char name[128];
    if (!input.getline(name, sizeof(name))) return std::nullopt;
    // getline counts the delimiter only if it consumed one before EOF.
    return std::string(name, input.gcount() - !input.eof());
}

namespace {
template<class Visitor>
void visit_settings(const std::vector<Setting>& entries, const Visitor& visit) {
    for (const auto& entry : entries) {
        visit_settings(entry.children, visit);
        visit(entry);
    }
}
} // namespace

Catalog inspect_installation(const Installation& installation, CatalogChecks checks) {
    Catalog catalog;
    const bool check_configs = checks == CatalogChecks::ActiveConfigs;
    catalog.edition = game_edition(installation);
    const auto& files = installation.files();
    catalog.language = "Unknown";
    if (const auto saved = saved_language_line(installation)) {
        // Keep the reported disc selection's spelling and original line semantics.
        const std::string_view line(saved->c_str());
        catalog.language = line.substr(0, line.find('\r'));
    }
    for (const std::string track : {"booty", "check", "fast", "grind", "hell", "imontv", "mynd", "reality", "technik"}) {
        const auto name = "data/music/" + track + ".adp";
        if (!files.contains(name)) catalog.missing_disc_media.push_back(name);
    }
    for (const auto* movie : {"data/intro/intro.avi", "data/anims/gold.hms", "data/anims/pokaal.hms",
                              "data/anims/silver.hms", "data/anims/snow.hms"})
        if (!files.contains(movie)) catalog.missing_disc_media.emplace_back(movie);
    auto exists = [&](const std::string& key) {
        if (files.contains(key)) return true;
        catalog.missing.push_back(key);
        return false;
    };
    for (const auto& [key, path] : files) {
        catalog.bytes += fs::file_size(path);
        if (key.starts_with("data/levels/") && key.ends_with("/resource_config.txt"))
            catalog.tracks.push_back(key);
    }
    const auto inspect_config = [&](std::string_view key, auto&& inspect) {
        try {
            inspect();
        } catch (const std::runtime_error& error) {
            if (!check_configs) throw;
            catalog.invalid_configs.try_emplace(std::string(key), error.what());
        }
    };
    std::map<std::string_view, const fs::path*> rider_configs;
    const auto read_roster = [&](const std::string& key, std::string_view field, std::vector<std::string>& roster) {
        if (!exists(key)) return;
        inspect_config(key, [&] {
            visit_settings(read_settings(files.at(key)), [&](const Setting& entry) {
                if (!entry.name.ends_with("_config_file")) return;
                const auto value = text(entry);
                if (value.empty() && entry.name != field) return;
                if (value.empty()) throw std::runtime_error("Empty " + entry.name);
                auto target = resource_key(value);
                const auto file = files.find(target);
                if (file == files.end()) catalog.missing.push_back(target);
                else if (check_configs && key == players &&
                         (entry.name == field || entry.name == "bone_config_file" || entry.name == "mesh_config_file"))
                    rider_configs.try_emplace(file->first, &file->second);
                if (entry.name == field) roster.push_back(std::move(target));
            });
            if (roster.empty()) throw std::runtime_error("No roster entries in " + key);
        });
    };
    read_roster(players, "player_config_file", catalog.characters);
    read_roster(boards, "board_config_file", catalog.boards);
    for (const auto& [key, path] : rider_configs)
        inspect_config(key, [&] { read_settings(*path); });

    std::set<std::string_view> checked_boards, checked_triangles;
    for (const auto& board : catalog.boards) {
        if (!files.contains(board) || !checked_boards.insert(board).second) continue;
        inspect_config(board, [&] {
            const BoardConfig config(installation, board);
            const auto reference = [&](const std::string& value, std::string_view field) {
                if (!value.empty() && value != "not_defined") return resource_key(value);
                if (check_configs) throw std::runtime_error("Missing board setting: " + std::string(field));
                return std::string{};
            };
            const auto material = reference(config.material_file, "mat_file");
            if (!material.empty()) exists(material);
            const auto triangle = reference(config.triangle_file, "tri_file");
            if (triangle.empty() || !exists(triangle)) return;
            const auto file = files.find(triangle);
            if (!checked_triangles.insert(file->first).second) return;
            inspect_config(file->first, [&] {
                const auto settings = read_settings(file->second);
                const auto mesh = reference(board_triangle_hx_file(settings), "hx_file");
                if (!mesh.empty()) exists(mesh);
                if (check_configs) {
                    first_board_mesh(settings);
                    board_triangle_scale(settings);
                }
            });
        });
    }
    for (const std::string environment : {"alpine", "forest", "village"}) {
        for (const std::string difficulty : {"easy", "medium", "hard"}) {
            const auto directory = "data/levels/" + environment + "/tracks/" + difficulty + "/";
            const auto config = directory + "resource_config.txt";
            if (!exists(config)) continue;
            inspect_config(config, [&] {
                // Only interpret quoted paths in the stock resource indexes.
                const auto settings = read_settings(files.at(config));
                visit_settings(settings, [&](const Setting& entry) {
                    if (entry.value.size() <= 2 || entry.value.front() != '"' || entry.value.back() != '"') return;
                    if (entry.name.ends_with("_file")) exists(resource_key(text(entry)));
                    if (entry.name != "material_binary_map") return;
                    const auto key = resource_key(text(entry));
                    if (files.contains(key)) return;
                    const auto list = text(settings, "materials_file", "");
                    if (!list.empty() && files.contains(resource_key(list))) {
                        const CourseMaterials palette(installation, settings);
                        bool named = false;
                        for (const auto& mask : palette.masks)
                            if (!mask.empty()) {
                                named = true;
                                exists(resource_key(mask));
                            }
                        if (named) return;
                    }
                    catalog.missing.push_back(key);
                });
            });
            exists(directory + "object_data.txt");
            for (const auto light : {"night", "sunset", "day", "cloudy"}) exists(directory + light + "/level_data.txt");
        }
    }
    std::ranges::sort(catalog.missing);
    const auto duplicates = std::ranges::unique(catalog.missing);
    catalog.missing.erase(duplicates.begin(), duplicates.end());
    return catalog;
}

void verify_installation(const Installation& installation) {
    const auto catalog = inspect_installation(installation, CatalogChecks::ActiveConfigs);
    if (!catalog.invalid_configs.empty()) {
        const auto& [key, error] = *catalog.invalid_configs.begin();
        throw std::runtime_error("Invalid configuration " + key + ": " + error);
    }
    if (!catalog.missing.empty())
        throw std::runtime_error("Missing " + std::to_string(catalog.missing.size()) + " required files, starting with " + catalog.missing.front());
    bool has_mesh = false;
    for (const auto& [key, path] : installation.files()) {
        if (key.ends_with(".hx")) has_mesh |= !surrender::load_hx(path).meshes.empty();
        if (key.starts_with("data/levels/") && key.ends_with("/resource_config.txt"))
            read_terrain(installation, key);
    }
    if (!has_mesh) throw std::runtime_error("No SurRender mesh resources found");
}
} // namespace boarder
