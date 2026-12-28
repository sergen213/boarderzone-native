#include "ride_map.hpp"
#include "live_ride.hpp"
#include "replay_transform.hpp"
#include "ride_forces.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace boarder {
RideMap::Rider RideMap::Rider::live(unsigned slot, const LiveRide& ride) {
    // G 10087fde/10087fe5: local and AI Physics +08 read the published
    // velocity, not launch momentum or the result of this tick's contacts.
    return {slot, ride.frame().position, ride.published_velocity()};
}

std::size_t RideMap::Rider::ghost_end(std::span<const TrackPoint> points) {
    // At unit speed with the reference nearest-even mode, G 1009ebb8
    // converts tick - .5 to 0, 0, 2, 2, ... . Only those segment starts
    // undergo the zero-position test. The first advance after seek is tick 1.
    std::size_t index = 0;
    for (; index < points.size() - 1; index += 2) {
        const auto& p = points[index];
        if (p.x == 0 && p.y == 0 && p.z == 0) break;
    }
    return index == 0 ? 1 : index;
}

RideMap::Rider RideMap::Rider::ghost(unsigned slot, std::span<const TrackPoint> points,
                                   std::size_t sample, std::size_t end) {
    // G 1009ec2c..1009ecea: a secondary ghost rolls back one tick,
    // then switches only the segment index to N-2. The map gets the
    // segment's velocity but the interpolated position (10087fde, 100880a0).
    const auto tick = std::min(sample, end - 1);
    const auto index = sample < end ? sample - sample % 2 : points.size() == 1 ? 0 : points.size() - 2;
    return {slot, interpolate_position(points, index, float(tick) - float(index)), replay_velocity(points, index)};
}

RideMap::Layout RideMap::Layout::make(glm::vec2 samples, float spacing, glm::vec2 anchor,
                                      float extent, float item_size) {
    // G 1001fd76–1001fe20 (both editions): the texture spans the sample
    // counts, not the last sample positions. Scale the shorter side first.
    const glm::vec2 metres = samples * spacing;
    const glm::vec2 aspect = metres / std::max(metres.x, metres.y);
    const glm::vec2 size = aspect * extent;
    return {{512 * (1 - anchor.x), 384 * (1 - anchor.y)},
            {512 * size.x, 384 * (size.y * (4.f / 3))}, metres, 512 * item_size};
}

float RideMap::Layout::fit(int width, int height, float pixels_per_unit, float clock_bottom) const {
    // Reserve the rotated square's half diagonal even when a rider is on
    // the map boundary. Never change scale as a rider turns or moves.
    const float reach = marker_size * .70710678f;
    const float available = height - clock_bottom * pixels_per_unit;
    if (available <= 0) return 0;
    return std::min({pixels_per_unit, width * .5f / (inset.x + size.x + reach),
                     available / (inset.y + size.y + reach)});
}

RideMap::Quad RideMap::Layout::marker(const Rider& rider) const {
    // G 10087fda–100880aa (both): only horizontal velocity matters.
    auto direction = travel_direction({rider.velocity.x, 0, rider.velocity.z});
    if (direction.x == 0 && direction.z == 0) direction.z = 1;

    // G 10020880: project X and Z independently from the lower left.
    // G US 1011c630 / EU 1011c590: U = heading cross +Z, V = -heading.
    const glm::vec2 heading = glm::vec2(direction.x, -direction.z) * marker_size;
    const glm::vec2 origin(-inset.x - size.x, -inset.y);
    const glm::vec2 fraction = glm::vec2(rider.position.x, -rider.position.z) / metres;
    return {origin + fraction * size, {heading.y, -heading.x}, -heading};
}

RideMap::RideMap(const CourseSource& source) {
    if (!find_setting(source.level, "Map")) return;
    const auto& map = block(source.level, "Map");

    // G US 100e1710 / EU 100e1670: anchor in [-1,1] screen coordinates.
    layout_ = Layout::make({source.grid.columns, source.grid.rows}, source.grid.spacing,
                           {number(map, "right_x_loc", .95f), number(map, "bottom_y_loc", .95f)},
                           number(map, "size", .75f), number(map, "item_size", .05f));
    if (layout_.size.x <= 0 || layout_.marker_size <= 0)
        throw std::runtime_error("Invalid Map dimensions: " + source.config);

    // G 10020400 / 10020700: plrN uses the count before increment.
    map_ = source.textures.texture(source.directory + "map.tga");
    for (unsigned i = 0; i < markers_.size(); ++i)
        markers_[i] = source.textures.texture("data/general/map/plr" + std::to_string(i) + ".tga");

    // Canvas sprites are axis-aligned. Share one screen-space quad so the
    // boards can rotate continuously without resampling or uploading per tick.
    const render::Vertex vertices[] = {
        {.position = {-.5f, -.5f, 0}, .uv0 = {0, 0}},
        {.position = { .5f, -.5f, 0}, .uv0 = {1, 0}},
        {.position = {-.5f,  .5f, 0}, .uv0 = {0, 1}},
        {.position = { .5f,  .5f, 0}, .uv0 = {1, 1}},
    };
    render::MeshDesc mesh;
    mesh.vertices = vertices;
    mesh.topology = render::PrimitiveTopology::TriangleStrip;
    mesh.debugName = "Track_Map";
    quad_ = source.renderer.createMesh(mesh);
    if (!quad_) throw std::runtime_error("Cannot upload track map quad");
}

void RideMap::draw(render::IRenderer& renderer, int width, int height, float pixels_per_unit,
                   float clock_bottom, std::span<const Rider> riders) const {
    if (!map_) return;
    const float scale = layout_.fit(width, height, pixels_per_unit, clock_bottom);
    if (scale <= 0) return;
    render::SceneParams overlay;
    overlay.shadows = false;
    overlay.projection[0][0] = 2 * scale / width;
    overlay.projection[1][1] = -2 * scale / height;
    overlay.projection[3] = {1, -1, 0, 1};
    renderer.setScene(overlay);

    render::DrawItem item;
    item.mesh = quad_;
    auto& material = item.material;
    material.blend = render::BlendMode::AlphaBlend;
    material.cull = render::CullMode::None;
    material.depthTest = material.depthWrite = material.lit = material.anisotropic = false;
    material.fog = render::FogMode::None;
    auto picture = [&](render::TextureHandle texture, Quad quad) {
        const auto& [center, across, down] = quad;
        material.baseTexture = texture;
        item.model[0] = {across.x, across.y, 0, 0};
        item.model[1] = {down.x, down.y, 0, 0};
        item.model[3] = {center.x, center.y, 0, 1};
        renderer.draw(item);
    };
    const auto size = layout_.size;
    picture(map_, {-layout_.inset - size * .5f, {size.x, 0}, {0, size.y}});
    // sr.dll 100591f7 prepends siblings; 10057686 visits older siblings
    // first. The forward pass at 1005e90d blends later slots on top.
    for (const auto& rider : riders)
        picture(markers_.at(rider.slot), layout_.marker(rider));
}
} // namespace boarder
