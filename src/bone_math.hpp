#pragma once

#include "media_reader.hpp"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>

namespace boarder::bone {
struct Transform {
    glm::quat rotation;
    glm::vec3 position;
};

// Import SKL keys in authored space. Only after key reduction, rotate each
// retained root key into rider space. The root's translation is not rotated.
Transform decode(const media::Key& key);
void rotate_root(Transform& root);

// t is the weight of b. Both key sampling and frame interpolation normalize
// even at endpoints; selecting one child of a clip tree is a separate step.
glm::quat nlerp(const glm::quat& a, const glm::quat& b, float t);
glm::vec3 lerp(const glm::vec3& a, const glm::vec3& b, float t);
Transform blend(const Transform& a, const Transform& b, float t);
// The key optimizer accumulates its hemisphere test in a different order.
glm::quat reduction_rotation(const glm::quat& a, const glm::quat& b, float t);

// A global frame uses a matrix, not a repeatedly normalized quaternion.
struct Frame {
    glm::mat3 basis;
    glm::vec3 position;
};

glm::mat3 basis(const glm::quat& rotation);
Frame root_frame(const Transform& root);
Frame compose(const Frame& parent, const Transform& child);
} // namespace boarder::bone
