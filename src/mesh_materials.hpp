#pragma once

#include "surrender/hx.hpp"
#include "world_config.hpp"

namespace boarder {
// The settings outlive these views. A null entry means the renderer's
// untextured default, not a missing file or an arbitrary image from the list.
struct MeshMaterials {
    std::vector<const Settings*> entries;
    std::map<std::uint32_t, std::uint32_t> material_by_id;

    MeshMaterials(const surrender::Database& database, const surrender::Mesh& mesh,
                  const Settings& materials, std::size_t limit);
    const Settings* find(std::uint32_t id) const { return entries[material_by_id.at(id)]; }
};

std::string environment_texture(const Settings& material);
std::string mesh_texture_format(const Settings& material, bool reflection = false);
bool mesh_mipmaps(const Settings& material);
} // namespace boarder
