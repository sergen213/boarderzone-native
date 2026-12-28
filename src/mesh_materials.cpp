#include "mesh_materials.hpp"

#include <stdexcept>

namespace boarder {
namespace {
// Material_Config uses HTL's exact identifiers and reads every assignment
// in file order. Only the subsequent HX name comparison ignores case.
std::string material_string(const Settings& material, std::string_view name) {
    std::string value = "not_defined";
    for (const auto& field : material)
        if (field.name == name) value = text(field);
    return value;
}

std::string lowercase(std::string value) {
    for (auto& c : value)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}
} // namespace

MeshMaterials::MeshMaterials(const surrender::Database& database, const surrender::Mesh& mesh,
                             const Settings& materials, std::size_t limit) {
    // HMG_3DE 1001322d prepends each block. 1000485e scans the entire
    // reversed list, keeping its last match, or its head if none match.
    std::map<std::string, std::uint32_t> names;
    for (const auto& item : materials) {
        if (item.name != "material") continue;
        if (entries.size() >= limit) throw std::runtime_error("Too many materials: " + mesh.name);
        names.try_emplace(lowercase(material_string(item.children, "material_name")), entries.size());
        entries.push_back(&item.children);
    }
    if (entries.empty()) throw std::runtime_error("Missing materials: " + mesh.name);
    const auto count = static_cast<std::uint32_t>(entries.size());
    // The limit bounds configured slots, not raw IDs sharing a slot.
    for (const auto id : mesh.material_ids)
        material_by_id.try_emplace(id, count);
    // 100046ca counts ID transitions. A mixed mesh needs multiple configured
    // entries for per-face assignment; the model-wide path requires a uniform ID.
    const bool model_default = count == 1 && material_by_id.size() > 1;
    for (auto& [id, slot] : material_by_id) {
        const auto label = database.material_names.find(id);
        if (model_default || label == database.material_names.end()) {
            if (entries.size() == count) entries.push_back(nullptr);
            continue;
        }
        const auto match = names.find(label->second);
        slot = match == names.end() ? count - 1 : match->second;
    }
}

std::string environment_texture(const Settings& material) {
    auto path = material_string(material, "envmap_texture");
    if (path == "not_defined") path.clear();
    return path;
}

std::string mesh_texture_format(const Settings& material, bool reflection) {
    auto format = material_string(material, reflection ? "envmap_tex_format" : "tex_format");
    // HMG Get_Texture falls back to 8888 for unknown explicit names,
    // including an empty string. Only not_defined selects automatic depth.
    if (format.empty()) format = "8888";
    return format;
}

bool mesh_mipmaps(const Settings& material) {
    bool enabled = true;
    for (const auto& field : material)
        if (field.name == "material_mipmap") enabled = number(field) != 0;
    return enabled;
}
} // namespace boarder
