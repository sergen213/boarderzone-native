#include "material_profile.hpp"
#include "world_config.hpp"

namespace boarder {
MaterialTextureProfile material_texture_profile(const std::vector<Setting>& settings) {
    MaterialTextureProfile profile;
    // G 100c4050 registers these exact identifiers. The config reader
    // applies each assignment before moving on to the next one.
    for (const auto& field : settings) {
        if (field.name == "texture_file") profile.file = text(field);
        else if (field.name == "texture_u") profile.scale.x = number(field);
        else if (field.name == "texture_v") profile.scale.y = number(field);
        else if (field.name == "texture_u_offset") profile.offset.x = number(field);
        else if (field.name == "texture_v_offset") profile.offset.y = number(field);
        else if (field.name == "texture_u_offset_delta") profile.velocity.x = number(field);
        else if (field.name == "texture_v_offset_delta") profile.velocity.y = number(field);
    }
    return profile;
}
} // namespace boarder
