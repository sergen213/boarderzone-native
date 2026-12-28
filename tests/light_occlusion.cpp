#include "snow.hpp"
#include "light_occlusion.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
namespace render = hr::render;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void terrain_ranges() {
    boarder::LightOcclusion depth;
    depth.enabled = true;
    const glm::vec3 eye(0), forward(0, 0, -1);
    const glm::vec3 center(1.5f, 0, -4), first(0, 0, -8), second(6, 0, -8);
    std::array<render::Vertex, 6> vertices;
    vertices[0].position = {-1, -1, -4};
    vertices[1].position = {1, -1, -4};
    vertices[2].position = {0, 1, -4};
    for (unsigned i = 0; i < 3; ++i) {
        vertices[i + 3].position = vertices[i].position + glm::vec3(3, 0, 0);
    }
    std::array indices{0u, 1u, 2u};
    depth.begin(eye, forward, .1f);
    depth.submit_terrain(vertices, indices, center, 4);
    check(!depth.visible(first) && depth.visible(second), "Unselected terrain blocked a marker");

    depth.begin(eye, forward, .1f);
    indices = {3u, 4u, 5u};
    depth.submit_terrain(vertices, indices, center, 4);
    check(depth.visible(first) && !depth.visible(second), "Camera change retained stale terrain topology");

    depth.begin(eye, forward, .1f);
    for (unsigned i = 3; i < 6; ++i) vertices[i].position.x += 2;
    depth.submit_terrain(vertices, indices, center, 5);
    check(depth.visible(second) && !depth.visible({10, 0, -8}), "Terrain ray used the previous visible vertex positions");
}

void snow_stream_shadow() {
    // Include snow.hpp as the renderer does: world.hpp brings in Qt before snow_stream.hpp.
    std::array<boarder::StreamPoint, 7> points{};
    points.front().position = {1, 0, 0};
    std::array<float, 4> vertices{};
    boarder::emit_stream_shadow(points, {.5f, 1.f}, {7, 0, 0}, .5f, .15f,
                                [](double, double) { return 0.; },
                                [&](unsigned row, glm::vec3 position, float) {
                                    vertices.at(row) = position.x;
                                });
    check(vertices == std::array{1.f, 3.f, 5.f, 7.f}, "Snow stream shadow lost projected vertices");
}
} // namespace

int main() try {
    snow_stream_shadow();
    terrain_ranges();
    boarder::LightOcclusion depth;
    depth.enabled = true;
    const glm::vec3 eye{12, 4, 10}, forward{0, 0, -1}, marker = eye + forward * 8.f;
    depth.begin(eye, forward, .1f);
    std::array<render::Vertex, 3> vertices;
    vertices[0].position = {-1, -1, 0};
    vertices[1].position = {1, -1, 0};
    vertices[2].position = {0, 1, 0};
    vertices[0].uv0 = {0, 0};
    vertices[1].uv0 = {1, 0};
    vertices[2].uv0 = {.5f, 1};
    constexpr std::array indices{2u, 1u, 0u, 0u, 1u, 2u};
    render::DrawItem panel;
    panel.mesh = 1;
    panel.indexCount = 3;
    depth.mesh(panel.mesh, vertices, indices, true);
    const auto place = [&](float distance) {
        const auto center = eye + forward * distance;
        panel.model[3] = glm::vec4(center, 1);
        depth.submit(panel, center, 2);
    };
    place(3);
    check(depth.visible(marker), "An unsubmitted range or a culled backface blocked the marker");
    panel.firstIndex = 3;
    place(.05f);
    place(8.5f);
    panel.material.depthWrite = false;
    place(3);
    check(depth.visible(marker), "Near-clipped, behind-marker or transparent geometry blocked the ray");
    panel.material.depthWrite = true;
    place(4);
    check(!depth.visible(marker) && depth.visible(marker + glm::vec3(2, 1, 0)), "Incorrect panel silhouette");
    depth.begin(eye, forward, .1f);
    check(depth.visible(marker), "Visibility retained a previous frame's occluders");
    panel.material.baseTexture = 1;
    constexpr std::uint8_t pixels[]{255, 255, 255, 0, 0, 0, 0, 1};
    depth.cutout(1, 2, 1, pixels);
    for (auto blend : {render::BlendMode::AlphaTest, render::BlendMode::AlphaCoverage,
                       render::BlendMode::SumCoverage}) {
        depth.begin(eye, forward, .1f);
        panel.material.blend = blend;
        place(4);
        check(depth.visible(marker - glm::vec3(.5f, 0, 0)) && !depth.visible(marker + glm::vec3(.5f, 0, 0)),
              "A depth-writing cutout ignored its texture coordinates or a nonzero alpha byte");
    }
    depth.begin(eye, forward, .1f);
    for (auto& vertex : vertices) vertex.position.x += 1.5f;
    depth.mesh(panel.mesh, vertices, indices, true);
    place(4);
    check(depth.visible(marker), "Animated blocker retained its previous pose");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
