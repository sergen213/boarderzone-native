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
    panel.material.blend = render::BlendMode::AlphaTest;
    panel.material.baseTexture = 1;
    constexpr std::uint8_t pixels[]{255, 255, 255, 0, 0, 0, 0, 1};
    depth.cutout(1, 2, 1, pixels);
    place(4);
    check(depth.visible(marker - glm::vec3(.5f, 0, 0)) && !depth.visible(marker + glm::vec3(.5f, 0, 0)),
          "Alpha-tested cutout ignored its texture coordinates or a nonzero alpha byte");
    depth.begin(eye, forward, .1f);
    for (auto& vertex : vertices) vertex.position.x += 1.5f;
    depth.mesh(panel.mesh, vertices, indices, true);
    place(4);
    check(depth.visible(marker), "Animated blocker retained its previous pose");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
