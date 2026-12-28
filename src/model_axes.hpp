#pragma once

#include "surrender/hx.hpp"
#include "movement.hpp"
#include "world_config.hpp"

namespace boarder {
class Installation;
struct HeightField;

// Conversion used by the original resource handler for rigid HX models.
class ModelAxes {
public:
    explicit ModelAxes(const Installation& game);
    explicit ModelAxes(const Settings& resource_handler);
    glm::vec3 position(const surrender::Mesh& mesh, const surrender::Position& vertex, glm::vec3 scale) const;
private:
    glm::vec3 x_, y_, z_;
};

struct ModelPolicy {
    bool bake, fit;
    glm::vec3 offset{};
};
enum class ModelSource { class_part, mesh, billboard };
bool has_texture_animation(const Settings& definition);
ModelPolicy model_policy(const Settings& definition, ModelSource source, bool second);

// A placed model has one transform for all its visual and collision meshes.
class ModelPlacement {
public:
    ModelPlacement(const HeightField& terrain, glm::mat3 orientation, glm::vec3 location,
                   glm::vec3 offset, float scale, float melt_height);
    glm::vec3 fitted(glm::vec3 vertex) const;
    glm::vec3 world(glm::vec3 vertex) const;

    RideBasis rotation;
    glm::vec3 origin;
private:
    const HeightField& terrain_;
    float height_;
    RideBasis forward_, inverse_;
};
} // namespace boarder
