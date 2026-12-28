#include "light_occlusion.hpp"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace boarder {
namespace render = hr::render;

void LightOcclusion::mesh(render::MeshHandle handle, std::span<const render::Vertex> vertices,
                          std::span<const std::uint32_t> indices, bool textured) {
    if (!enabled) return;
    auto& page = pages_[handle];
    // Dynamic pages (cloth, skin and board) change pose, not topology or UVs.
    if (page.indices.empty()) {
        page.indices.assign(indices.begin(), indices.end());
        page.positions.resize(vertices.size());
        if (textured) {
            page.uv.reserve(vertices.size());
            for (const auto& vertex : vertices) page.uv.push_back(vertex.uv0);
        }
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) page.positions[i] = vertices[i].position;
}

void LightOcclusion::cutout(render::TextureHandle texture, unsigned width, unsigned height, const std::uint8_t* rgba) {
    if (!enabled) return;
    auto& cutout = cutouts_[texture];
    cutout.width = width;
    cutout.height = height;
    cutout.mask.resize(std::size_t(width) * height);
    for (std::size_t i = 0; i < cutout.mask.size(); ++i) cutout.mask[i] = rgba[i * 4 + 3] != 0;
}

bool LightOcclusion::Coverage::covers(glm::vec2 uv) const {
    const auto repeat = [](double coordinate, unsigned size) {
        return unsigned((coordinate - std::floor(coordinate)) * size) % size;
    };
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    return mask[std::size_t(repeat(uv.y, height)) * width + repeat(uv.x, width)];
}

void LightOcclusion::begin(glm::vec3 eye, glm::vec3 forward, float near_clip) {
    eye_ = eye;
    forward_ = forward;
    near_ = near_clip;
    blockers_.clear();
}

void LightOcclusion::submit(const render::DrawItem& draw, glm::vec3 center, float radius) {
    if (!enabled || !draw.material.depthWrite) return;
    const auto& mesh = pages_.at(draw.mesh);
    auto indices = std::span(mesh.indices).subspan(draw.firstIndex);
    if (draw.indexCount) indices = indices.first(draw.indexCount);
    const Coverage* coverage = nullptr;
    const auto blend = draw.material.blend;
    if (blend == render::BlendMode::AlphaCoverage || blend == render::BlendMode::SumCoverage ||
        blend == render::BlendMode::AlphaTest) {
        const auto found = cutouts_.find(draw.material.baseTexture);
        if (found != cutouts_.end()) coverage = &found->second;
    }
    blockers_.push_back({center - eye_, radius * radius, &mesh, coverage, {}, indices, draw.model, draw.material.cull});
}

void LightOcclusion::submit_terrain(std::span<const render::Vertex> vertices, std::span<const std::uint32_t> indices,
                                    glm::vec3 center, float radius) {
    if (!enabled) return;
    blockers_.push_back({center - eye_, radius * radius, nullptr, nullptr, vertices, indices, glm::mat4(1),
                         render::CullMode::Back});
}

bool LightOcclusion::visible(glm::vec3 sample) const {
    const auto direction = sample - eye_;
    const float depth = glm::dot(forward_, direction);
    if (!(depth >= near_ && depth > 0)) return false;
    const float minimum = near_ / depth;
    const float inverse_squared = 1.f / glm::dot(direction, direction);
    for (const auto& blocker : blockers_) {
        const float closest = std::clamp(glm::dot(blocker.from_eye, direction) * inverse_squared, minimum, 1.f);
        const auto separation = blocker.from_eye - closest * direction;
        if (glm::dot(separation, separation) > blocker.radius_squared) continue;
        const auto indices = blocker.indices;
        const auto position = [&](std::size_t i) {
            const auto index = indices[i];
            return blocker.mesh ? glm::vec3(blocker.model * glm::vec4(blocker.mesh->positions[index], 1))
                                : blocker.terrain_vertices[index].position;
        };
        // Intersect the finite camera-to-marker segment. The aperture test
        // belongs to the marker, not to every pixel of the resulting sprite.
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            const auto a = position(i), ab = position(i + 1) - a, ac = position(i + 2) - a;
            const auto p = glm::cross(direction, ac);
            const float determinant = glm::dot(ab, p);
            if (determinant == 0 || (blocker.cull == render::CullMode::Back && determinant < 0) ||
                (blocker.cull == render::CullMode::Front && determinant > 0)) continue;
            const auto offset = eye_ - a;
            const float u = glm::dot(offset, p) / determinant;
            if (!(u >= 0 && u <= 1)) continue;
            const auto q = glm::cross(offset, ab);
            const float v = glm::dot(direction, q) / determinant;
            if (!(v >= 0 && u + v <= 1)) continue;
            const float distance = glm::dot(ac, q) / determinant;
            if (!(distance >= minimum && distance < 1)) continue;
            if (!blocker.coverage) return false;
            const auto& uv = blocker.mesh->uv;
            if (blocker.coverage->covers((1 - u - v) * uv[indices[i]] + u * uv[indices[i + 1]] + v * uv[indices[i + 2]]))
                return false;
        }
    }
    return true;
}
} // namespace boarder
