#include "course_materials.hpp"
#include "material_masks.hpp"
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace boarder {
namespace {
// G 100bcf30: a failed open returns candidate zero, even after a newer
// image. A failed timestamp lookup just excludes that candidate.
bool prefer_binary(const Installation& game, const fs::path& base, const std::vector<std::string>& masks) {
    std::error_code ec;
    const auto stamp = fs::last_write_time(base, ec);
    const bool dated = !ec;
    bool newer = false;
    for (const auto& mask : masks) {
        if (mask.empty()) continue;
        const auto file = game.files().find(resource_key(mask));
        if (file == game.files().end() || !std::ifstream(file->second, std::ios::binary).is_open()) return true;
        const auto modified = fs::last_write_time(file->second, ec);
        if (!ec && (!dated || modified > stamp)) newer = true;
    }
    return dated && !newer;
}

std::string_view owner(const fs::path& file, std::size_t key_size) {
    return std::string_view(file.native()).substr(0, file.native().size() - key_size);
}

// G 100b96eb divides the terrain control count by 16 before scaling.
unsigned tile_extent(unsigned controls, float scale) {
    const unsigned whole_tiles = controls / 16;
    const double tiles = whole_tiles * double(scale);
    if (!(tiles >= 1 && tiles < max_material_tiles + 1)) throw std::runtime_error("Invalid ground material tile extent");
    return static_cast<unsigned>(tiles);
}
} // namespace

CourseMaterials::CourseMaterials(const Installation& game, const Settings& settings, Use use)
    : binary(text(settings, "material_binary_map", "")), list(text(settings, "materials_file")),
      scale(ground_material_scale(settings)) {
    for (const auto& entry : read_settings(game.require(list))) {
        if (resource_key(entry.name) != "material_entry") continue;
        if (configs.size() == 16) throw std::runtime_error("Invalid ground material count");
        const auto& fields = block(entry.children, "Config_Entry");
        if (use == Use::Editing) {
            const auto unique = [](const Settings& entries, std::string_view key) {
                if (std::ranges::count_if(entries, [&](const auto& e) { return resource_key(e.name) == key; }) > 1)
                    throw std::runtime_error("Ambiguous material setting: " + std::string(key));
            };
            unique(entry.children, "config_entry");
            unique(fields, "material_file");
            unique(fields, "blend_map");
        }
        configs.push_back(ground_material_file(fields));
        auto& mask = masks.emplace_back();
        for (const auto& field : fields)
            if (field.name == "blend_map") mask = text(field);
    }
    if (configs.empty()) throw std::runtime_error("Invalid ground material count");
    if (use == Use::Editing && source(game) != Source::Binary)
        throw std::runtime_error("Cannot paint an outdated binary map: this course uses blend masks");
}

CourseMaterials::Source CourseMaterials::source(const Installation& game) const {
    const auto& files = game.files();
    const auto base = binary.empty() ? files.end() : files.find(resource_key(binary));
    const bool named = std::ranges::any_of(masks, [](const auto& mask) { return !mask.empty(); });
    if (base != files.end()) {
        const auto& [key, file] = *base;
        if (!named) return Source::Binary;
        const auto root = owner(file, key.size());
        bool complete = true;
        for (char suffix : {'1', '2', '3'}) {
            const auto mip = files.find(key + suffix);
            if (mip == files.end() || owner(mip->second, key.size() + 1) != root ||
                !std::ifstream(mip->second, std::ios::binary).is_open()) complete = false;
        }
        // Studio publishes the base as a separate overlay. Never replace
        // that edit with lower-priority masks or borrow their mip files.
        if (!complete && root != owner(game.require(list), list.size())) return Source::Binary;
        if (prefer_binary(game, file, masks)) {
            if (complete) return Source::Binary;
            // G 100c5ec9 installs the base before the next read. An empty
            // first entry resets it, so no need to retain it in that case.
            if (!masks.front().empty()) return Source::MasksOverBase;
        }
    } else if (!named && !binary.empty()) {
        throw std::runtime_error("Missing game file: " + binary);
    }
    return Source::Masks;
}

MaterialMap CourseMaterials::load(const Installation& game, const HeightField& grid) const {
    const auto selected = source(game);
    if (selected == Source::Binary) {
        MaterialMap map(game.require(binary));
        if (map.columns() != grid.columns * scale.x || map.rows() != grid.rows * scale.y)
            throw std::runtime_error("Ground material map dimensions do not match terrain: " + binary);
        return map;
    }
    std::optional<MaterialTiles> initial;
    if (selected == Source::MasksOverBase) initial.emplace(game.require(binary), configs.size());
    const auto columns = tile_extent(grid.columns, scale.x), rows = tile_extent(grid.rows, scale.y);
    auto tiles = import_material_masks(game, masks, columns, rows, initial ? &*initial : nullptr,
                                       grid.columns * grid.spacing, grid.rows * grid.spacing);
    return MaterialMap::from_masks(tiles, configs.size());
}
} // namespace boarder
