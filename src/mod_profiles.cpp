#include "mod_profiles.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <set>
#include <stdexcept>
#include <system_error>

namespace boarder {
namespace {
using nlohmann::json;
constexpr std::size_t max_profile_bytes = 1024 * 1024;
constexpr std::size_t max_mods = 128;

bool valid_text(std::string_view text, std::size_t limit) {
    return text.size() <= limit && text.find_first_not_of(' ') != text.npos &&
           std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}

void validate_id(std::string_view id) {
    constexpr std::string_view letters = "abcdefghijklmnopqrstuvwxyz0123456789";
    if (id.empty() || id.size() > 64 || !letters.contains(id.front()) ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != id.npos)
        throw std::runtime_error("Use a mod ID of 1–64 lowercase letters, digits, dots, hyphens or underscores, starting with a letter or digit.");
}

using Version = std::array<unsigned, 3>;
Version version(std::string_view text) {
    Version result{};
    const auto* next = text.data();
    const auto* end = next + text.size();
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto [after, error] = std::from_chars(next, end, result[i]);
        const bool last = i + 1 == result.size();
        const bool separator = last ? after == end : after != end && *after == '.';
        if (error != std::errc{} || !separator || (after - next > 1 && *next == '0'))
            throw std::runtime_error("Expected a version such as 1.0.0, without leading zeros.");
        next = last ? after : after + 1;
    }
    return result;
}

void validate_metadata(const ModProfile& profile) {
    if (!valid_text(profile.name, 128)) throw std::runtime_error("Enter a profile name of up to 128 bytes without control characters.");
    if (profile.mods.size() > max_mods) throw std::runtime_error("A profile can contain at most 128 mods.");
    std::set<std::string_view> ids;
    for (const auto& mod : profile.mods) {
        validate_mod_entry(mod);
        if (!ids.insert(mod.id).second) throw std::runtime_error("Duplicate mod ID: " + mod.id);
    }
}

std::vector<fs::path> resolve_overlays(const ModProfile& profile) {
    std::vector<fs::path> overlays;
    std::map<std::string_view, Version> loaded;
    const auto native_version = version(BOARDERZONE_VERSION);
    for (const auto& mod : profile.mods) {
        if (!mod.enabled) continue;
        if (version(mod.min_native) > native_version)
            throw std::runtime_error(mod.id + " needs Boarder Zone Native " + mod.min_native + " or newer. This build is " BOARDERZONE_VERSION ".");
        for (const auto& [id, minimum] : mod.dependencies) {
            const auto dependency = loaded.find(id);
            if (dependency == loaded.end()) {
                const auto required = std::ranges::find(profile.mods, id, &ModEntry::id);
                if (required == profile.mods.end())
                    throw std::runtime_error("Add " + id + ", required by " + mod.id + ".");
                if (!required->enabled)
                    throw std::runtime_error("Enable " + id + ", required by " + mod.id + ".");
                throw std::runtime_error("Move " + id + " above " + mod.id + " in the load order.");
            }
            if (dependency->second < version(minimum))
                throw std::runtime_error(mod.id + " needs " + id + " " + minimum + " or newer.");
        }
        if (!fs::is_directory(fs::symlink_status(mod.directory)))
            throw std::runtime_error("Select a real directory for " + mod.id + ": " + mod.directory.string());
        loaded.emplace(mod.id, version(mod.version));
        overlays.push_back(mod.directory);
    }
    return overlays;
}

void check_fields(const json& object, std::initializer_list<std::string_view> allowed) {
    if (!object.is_object()) throw std::runtime_error("Expected a JSON object in the mod profile.");
    for (const auto& [key, value] : object.items())
        if (std::ranges::find(allowed, key) == allowed.end())
            throw std::runtime_error("Unknown mod profile field: " + key.substr(0, 64));
}

json read_document(const fs::path& file) {
    if (!fs::is_regular_file(fs::symlink_status(file))) throw std::runtime_error("Select a regular profile file: " + file.string());
    const auto size = fs::file_size(file);
    if (size > max_profile_bytes) throw std::runtime_error("Mod profile exceeds 1 MiB.");
    std::string text(size, '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(text.data(), size) || text.contains('\0')) throw std::runtime_error("Cannot read text profile: " + file.string());
    std::vector<std::set<std::string>> fields;
    return json::parse(text, [&](int depth, json::parse_event_t event, json& item) {
        if (depth > 4) throw std::runtime_error("Excessive nesting in mod profile.");
        if (event == json::parse_event_t::object_start) fields.emplace_back();
        if (event == json::parse_event_t::object_end) fields.pop_back();
        if (event == json::parse_event_t::key && !fields.back().insert(item.get_ref<const std::string&>()).second)
            throw std::runtime_error("Duplicate field in mod profile.");
        return true;
    });
}

// Compare path components, not text: "mods-local" is not inside "mods".
bool inside(const fs::path& path, const fs::path& folder) {
    return std::ranges::mismatch(folder, path).in1 == folder.end();
}

fs::path save_destination(const fs::path& file, const ModProfile& profile, const fs::path& game_root) {
    if (file.extension() != ".json") throw std::runtime_error("Save the profile as a .json file.");
    const auto parent = fs::canonical(fs::absolute(file).parent_path());
    const auto protect = [&](const fs::path& root, bool enabled) {
        std::error_code error;
        const auto directory = fs::weakly_canonical(root, error);
        // A disabled loop cannot name a directory. Still protect every resolvable mod root.
        if (!enabled && error == std::errc::too_many_symbolic_link_levels) return;
        if (error) throw fs::filesystem_error("Cannot check profile destination", root, error);
        if (inside(parent, directory))
            throw std::runtime_error("Save the profile outside the game and mod directories: " + directory.string());
    };
    protect(game_root, true);
    for (const auto& mod : profile.mods) protect(mod.directory, mod.enabled);
    const auto destination = parent / file.filename();
    // Never truncate unrelated files or follow a link placed at the destination.
    if (fs::exists(fs::symlink_status(destination))) load_mod_profile(destination);
    return destination;
}
} // namespace

void validate_mod_entry(const ModEntry& mod) {
    validate_id(mod.id);
    if (!mod.directory.is_absolute() || !valid_text(mod.directory.native(), 4095))
        throw std::runtime_error("Select an absolute directory for " + mod.id + ".");
    version(mod.version);
    version(mod.min_native);
    if (mod.dependencies.size() >= max_mods) throw std::runtime_error("Too many dependencies for " + mod.id + ".");
    for (const auto& [id, minimum] : mod.dependencies) {
        validate_id(id);
        if (id == mod.id) throw std::runtime_error(id + " cannot depend on itself.");
        version(minimum);
    }
}

ModProfile load_mod_profile(const fs::path& file) try {
    const auto document = read_document(file);
    check_fields(document, {"format", "name", "mods"});
    if (!document.at("format").is_number_unsigned() || document.at("format") != 1)
        throw std::runtime_error("Unsupported mod profile format. Expected format 1.");
    ModProfile profile;
    profile.name = document.at("name").get<std::string>();
    const auto& entries = document.at("mods");
    if (!entries.is_array() || entries.size() > max_mods) throw std::runtime_error("Expected an array of at most 128 mods.");
    const auto base = fs::canonical(fs::absolute(file).parent_path());
    for (const auto& entry : entries) {
        check_fields(entry, {"id", "directory", "enabled", "version", "min_native", "dependencies"});
        auto& mod = profile.mods.emplace_back();
        mod.id = entry.at("id").get<std::string>();
        const auto directory = entry.at("directory").get<std::string>();
        if (!valid_text(directory, 4095)) throw std::runtime_error("Invalid mod directory.");
        mod.directory = base / directory;
        mod.enabled = entry.at("enabled").get<bool>();
        mod.version = entry.at("version").get<std::string>();
        mod.min_native = entry.value("min_native", mod.min_native);
        if (entry.contains("dependencies")) {
            const auto& dependencies = entry.at("dependencies");
            if (!dependencies.is_object() || dependencies.size() >= max_mods)
                throw std::runtime_error("Expected an object of at most 127 dependency versions.");
            for (const auto& [id, minimum] : dependencies.items()) mod.dependencies.emplace(id, minimum.get<std::string>());
        }
    }
    validate_metadata(profile);
    return profile;
} catch (const json::exception& error) {
    throw std::runtime_error("Invalid mod profile " + file.string() + ": " + error.what());
}

std::vector<fs::path> profile_overlays(const fs::path& profile) {
    return resolve_overlays(load_mod_profile(profile));
}

void save_mod_profile(const fs::path& file, const ModProfile& profile, const fs::path& game_root) {
    validate_metadata(profile);
    Installation(game_root, resolve_overlays(profile));
    const auto destination = save_destination(file, profile, game_root);
    const auto parent = destination.parent_path();
    json entries = json::array();
    for (const auto& mod : profile.mods) {
        const auto directory = inside(mod.directory, parent) ? mod.directory.lexically_relative(parent) : mod.directory;
        entries.push_back({{"id", mod.id}, {"directory", directory.string()}, {"enabled", mod.enabled},
                           {"version", mod.version}, {"min_native", mod.min_native}, {"dependencies", mod.dependencies}});
    }
    const json document{{"format", 1}, {"name", profile.name}, {"mods", std::move(entries)}};
    const auto text = document.dump(2) + '\n';
    if (text.size() > max_profile_bytes) throw std::runtime_error("Mod profile exceeds 1 MiB.");
    const fs::path temporary = destination.string() + ".saving";
    std::ofstream output(temporary, std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create temporary file: " + temporary.string());
    output.write(text.data(), text.size());
    output.close();
    std::error_code error;
    if (output) fs::rename(temporary, destination, error);
    if (!output || error) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw std::runtime_error("Cannot save profile: " + destination.string() + (error ? ": " + error.message() : ""));
    }
}

ModReport inspect_mod_profile(const fs::path& game_root, const ModProfile& profile) {
    validate_metadata(profile);
    ModReport report;
    {
        // The course viewer uses the mounted keys, not the player or board catalog.
        const Installation game(game_root, resolve_overlays(profile));
        const auto& files = game.files();
        constexpr auto levels = "data/levels/";
        for (auto asset = files.lower_bound(levels); asset != files.end() && asset->first.starts_with(levels); ++asset)
            if (asset->first.ends_with("/resource_config.txt")) report.courses.push_back(asset->first);
    }
    std::map<std::string, std::string_view> first_owner;
    for (const auto& mod : profile.mods) {
        if (!mod.enabled) continue;
        const Installation layer(mod.directory);
        for (const auto& [key, path] : layer.files()) {
            const auto [owner, first] = first_owner.try_emplace(key, mod.id);
            if (first) continue;
            auto& providers = report.conflicts[key];
            if (providers.empty()) providers.emplace_back(owner->second);
            providers.push_back(mod.id);
        }
    }
    return report;
}
} // namespace boarder
