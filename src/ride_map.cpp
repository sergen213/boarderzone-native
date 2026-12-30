#include "ride_map.hpp"
#include "live_ride.hpp"
#include "remote_rider.hpp"
#include "ride_forces.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string>

namespace boarder {
RideMap::Rider RideMap::Rider::live(unsigned slot, const LiveRide& ride) {
    // G 1008809d passes the same zero Paint fraction to Geometry as the
    // model. Physics +08 at 10087fde still supplies published velocity.
    return {slot, ride.draw_origin(), ride.published_velocity()};
}

const std::optional<RideMap::Rider>& RideMap::RemoteMarker::update(unsigned slot, const RemoteRider& rider) {
    // G 10082f50 skips the marker update before a sample and after recovery
    // clears the timestamp. The existing picture stays in place meanwhile.
    // G 10083050/10083090 select the predicted pose and capped sample estimate.
    if (rider.has_sample())
        marker_ = Rider{slot, rider.body().position, rider.estimated_velocity()};
    return marker_;
}

RideMap::Rider RideMap::Rider::ghost(unsigned slot, const TrackPoint& body, std::span<const TrackPoint> points,
                                    std::size_t segment) {
    // G 10087fde / 100880a0: use segment velocity, not a difference of
    // successive positions (which would give zero in the held state).
    return {slot, {body.x, body.y, body.z}, replay_velocity(points, segment)};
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

    // G 100201e3 / 10020665 pass 0 as the last Get_Texture argument.
    // HMG 10012a2a reads that byte for setMipmap, not the preceding 1.
    // The stock 4444 request selects RGBA8: sr 100320c5 chooses from
    // srDD_OpenGL 10006010, whose only RGBA entry is 10006060.
    const auto picture = [&](std::string_view path, std::string_view format) {
        if (format == "4444") format = "8888";
        return source.textures.texture(path, format, {}, false);
    };
    const auto path = source.directory + "map.tga";
    // G 10020082..100200ee: probe the bare path before asking for a texture,
    // which may then resolve a quality variant. Failure only omits the picture.
    const auto file = source.game.files().find(path);
    if (file != source.game.files().end() && std::ifstream(file->second, std::ios::binary))
        map_ = picture(path, text(map, "texture_format", "4444"));

    // G 100205d3 / 10020680: plrN always requests 4444, not the course map format.
    for (unsigned i = 0; i < markers_.size(); ++i)
        markers_[i] = picture("data/general/map/plr" + std::to_string(i) + ".tga", "4444");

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
    if (!quad_ || (!map_ && riders.empty())) return;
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
    if (map_) picture(map_, {-layout_.inset - size * .5f, {size.x, 0}, {0, size.y}});
    // G 1002088b uses the layout even when the map's own picture is absent.
    // sr.dll 100591f7 prepends siblings; 10057686 visits older siblings
    // first. The forward pass at 1005e90d blends later slots on top.
    for (const auto& rider : riders)
        picture(markers_.at(rider.slot), layout_.marker(rider));
}
} // namespace boarder
