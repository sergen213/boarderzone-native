#pragma once

#include "render/renderer.h"
#include <map>
#include <vector>

namespace boarder {
// Test the original lamp and sun markers without locking the framebuffer.
// Geometry is retained by upload page, but only submitted ranges block a ray.
class LightOcclusion {
public:
    bool enabled = false;
    void mesh(hr::render::MeshHandle handle, std::span<const hr::render::Vertex> vertices,
              std::span<const std::uint32_t> indices, bool textured);
    void cutout(hr::render::TextureHandle texture, unsigned width, unsigned height, const std::uint8_t* rgba);
    void begin(glm::vec3 eye, glm::vec3 forward, float near_clip);
    void submit(const hr::render::DrawItem& draw, glm::vec3 center, float radius);
    // The terrain draw packet keeps these world-space ranges alive through the frame.
    void submit_terrain(std::span<const hr::render::Vertex> vertices, std::span<const std::uint32_t> indices,
                        glm::vec3 center, float radius);
    bool visible(glm::vec3 sample) const;

private:
    struct Mesh {
        std::vector<glm::vec3> positions;
        std::vector<glm::vec2> uv;
        std::vector<std::uint32_t> indices;
    };
    struct Coverage {
        unsigned width, height;
        std::vector<bool> mask;
        bool covers(glm::vec2 uv) const;
    };
    struct Blocker {
        glm::vec3 from_eye;
        float radius_squared;
        const Mesh* mesh;
        const Coverage* coverage;
        std::span<const hr::render::Vertex> terrain_vertices;
        std::span<const std::uint32_t> indices;
        glm::mat4 model;
        hr::render::CullMode cull;
    };
    std::map<hr::render::MeshHandle, Mesh> pages_;
    std::map<hr::render::TextureHandle, Coverage> cutouts_;
    std::vector<Blocker> blockers_;
    glm::vec3 eye_{}, forward_{};
    float near_ = 0;
};
} // namespace boarder
