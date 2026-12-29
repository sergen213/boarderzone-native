#pragma once
#include "surface.hpp"
#include "world_config.hpp"

namespace boarder {
// The index in both lists is the material ID. An empty mask is a reset,
// not an absent palette slot.
struct CourseMaterials {
    enum class Use { Runtime, Editing };
    CourseMaterials(const Installation& game, const Settings& settings, Use use = Use::Runtime);
    MaterialMap load(const Installation& game, const HeightField& grid) const;

    std::vector<std::string> configs, masks;
    std::string binary;
private:
    enum class Source { Binary, Masks, MasksOverBase };
    Source source(const Installation& game) const;
    std::string list;
    glm::vec2 scale;
};
} // namespace boarder
