#include "ride_meters.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <stdexcept>
#include <utility>

namespace boarder {
RideMeterOffsets ride_meter_offsets(float jump, float spin, float flip) {
    // Both editions G 100455fd..100457fb. The player getters at 100850d0,
    // 10085150 and 10085160 expose load (+00), flip (+68), then spin (+64).
    // The controller retains these loads through a charged jump, even
    // when 100969af aborts the trick into state 8. Entry to state 1 clears
    // the axes and load timer (1009626c..72); nothing fades them here.
    // Visibility uses the unrounded half-load. Direction uses the stored
    // float (100456a8, 1004577f), so even a half-load rounded to -0 is
    // visible on the positive strip. Unordered comparisons hide the strip.
    const auto axis = [](float load, float& negative, float& positive) {
        if (std::abs(load) > 0) {
            const float scroll = .5f * load;
            if (scroll < 0) negative = 1 + scroll;
            else positive = 1 - scroll;
        }
    };
    // G 1011d695 (EU 1011d5f5) adds 1 - scroll to the original UVs.
    RideMeterOffsets offsets;
    if (std::abs(jump) > 0) offsets.jump = 1 - .5f * jump;
    axis(flip, offsets.flip_up, offsets.flip_down);
    axis(spin, offsets.spin_right, offsets.spin_left);
    return offsets;
}

glm::vec3 ride_meter_position(glm::vec3 point, float scale, glm::vec3 location) {
    // G 1011d232..1011d310 (EU 1011d192..1011d270): invert and correct
    // model Y before translating in clip space. Keep Z for the ribbon sort.
    point *= scale;
    point.y *= -4.f / 3;
    point += location;
    return {(1 + point.x) * 512, (1 + point.y) * 384, point.z};
}

std::vector<std::pair<float, std::size_t>> ride_meter_face_order(std::span<const glm::vec3> positions,
                                                                std::span<const surrender::Triangle> faces) {
    std::vector<std::pair<float, std::size_t>> order;
    order.reserve(faces.size());
    for (std::size_t i = 0; i < faces.size(); ++i) {
        // G 1011d3c1..1011d3f3 (EU 1011d321..1011d353): keep the two
        // differences wide until the opposite edge midpoint is stored.
        const auto& face = faces[i];
        const double z0 = positions[face[0]].z;
        const double z1 = positions[face[1]].z;
        const double z2 = positions[face[2]].z;
        order.emplace_back(float(z0 + ((z1 - z0) + (z2 - z0)) * .5), i);
    }
    // Equal keys go right at insertion; reverse traversal draws the last face first.
    std::ranges::sort(order, std::greater{});
    return order;
}

RideMeters::RideMeters(const CourseSource& source) {
    const auto settings = read_settings(source.game.require("data/general/system_classes.txt"));
    const auto& display = block(settings, "on_screen_display");
    const auto location = vector3(display, "loc");
    const float scale = number(display, "scale");
    std::map<std::string, surrender::Database> models;

    auto load = [&](render::DrawItem& plane, const std::string& name) {
        const auto config = read_settings(source.game.require("data/hud/meters/tricnf_" + name + ".txt"));
        const auto materials = read_settings(source.game.require("data/hud/meters/matlist_" + name + ".txt"));
        const auto& material = block(materials, "material");
        const auto label = resource_key(text(material, "material_name"));
        const auto file = text(config, "hx_file");
        auto [entry, inserted] = models.try_emplace(resource_key(file));
        if (inserted) entry->second = surrender::load_hx(source.game.require(file));
        const auto& model = entry->second;
        const auto mesh = std::ranges::find(model.meshes, text(config, "hx_mesh_name_lod0"), &surrender::Mesh::name);
        if (mesh == model.meshes.end() || mesh->triangles.empty() || mesh->triangles.size() > 256 ||
            mesh->texture_coordinates.size() != mesh->triangles.size() ||
            mesh->material_ids.size() != mesh->triangles.size())
            throw std::runtime_error("Invalid HUD meter mesh: " + name);

        const auto model_scale = vector3(config, "scale");
        std::vector<glm::vec3> positions;
        positions.reserve(mesh->positions.size());
        for (const auto& point : mesh->positions) {
            const auto p = ride_meter_position(source.model_axes.position(*mesh, point, model_scale), scale, location);
            extent_ = glm::max(extent_, glm::vec2(p));
            positions.push_back(p);
        }

        for (const auto id : mesh->material_ids) {
            const auto binding = model.material_names.find(id);
            if (binding == model.material_names.end() || resource_key(binding->second) != label)
                throw std::runtime_error("Unbound HUD meter material: " + name);
        }
        const auto order = ride_meter_face_order(positions, mesh->triangles);
        std::vector<render::Vertex> vertices;
        vertices.reserve(order.size() * 3);
        for (const auto& [depth, i] : order) {
            const auto& uv = mesh->texture_coordinates[i];
            for (int k = 0; k < 3; ++k) {
                const auto& p = positions[mesh->triangles[i][k]];
                auto& vertex = vertices.emplace_back();
                vertex.position = {p.x, p.y, 0};
                vertex.uv0 = {uv[2 * k], 1 - uv[2 * k + 1]};
            }
        }
        auto& paint = plane.material;
        paint.baseOffset = {1, 1}; // Frame has no scroll. The strips change only U.
        // HMG_3DE passes the authored pixel format and chooses point
        // mip selection: bilinear within one level, not trilinear.
        paint.baseTexture = source.textures.texture(text(material, "texture"), text(material, "tex_format", ""));
        paint.mipFilter = number(material, "material_mipmap", 1) != 0 ? render::MipFilter::Point : render::MipFilter::None;
        paint.blend = render::BlendMode::AlphaBlend;
        paint.cull = render::CullMode::None;
        paint.lit = paint.depthTest = paint.depthWrite = paint.anisotropic = false;
        paint.fog = render::FogMode::None;
        render::MeshDesc desc;
        desc.vertices = vertices;
        desc.debugName = name;
        plane.mesh = source.renderer.createMesh(desc);
        if (!plane.mesh) throw std::runtime_error("Cannot upload HUD meter: " + name);
    };
    load(frames_, "frames");
    load(jump_, "jump");
    load(spin_left_, "spin_left");
    load(spin_right_, "spin_right");
    load(flip_up_, "flip_up");
    load(flip_down_, "flip_down");
    if (!(extent_.x > 0 && extent_.y > 0)) throw std::runtime_error("Invalid HUD meter bounds");
}

void RideMeters::draw(render::IRenderer& renderer, int width, int height, float pixels_per_unit, float readout_bottom,
                      float jump, float spin, float flip) const {
    // Keep the meters below the speed and trick rows at every HUD scale.
    const float scale = std::min({pixels_per_unit, (height - readout_bottom * pixels_per_unit) / extent_.y,
                                  .5f * width / extent_.x});
    render::SceneParams scene;
    scene.shadows = false;
    scene.projection[0][0] = 2 * scale / width;
    scene.projection[1][1] = 2 * scale / height;
    scene.projection[3] = {-1, -1, 0, 1};

    // G 1004556d: only a ghost player hides the frame. Its three
    // getters (10080660, 1007fd00, 1007fd10) all return zero, so the
    // replay path skips this pass entirely.
    renderer.setScene(scene);
    const auto offsets = ride_meter_offsets(jump, spin, flip);
    auto fill = [&](render::DrawItem& strip, float u) {
        if (u == 0) return;
        strip.material.baseOffset.x = u;
        renderer.draw(strip);
    };
    // G 100455bf..100457fb prepends the frame, jump, flip and spin
    // in that order. The overlay draws the active list from its head.
    fill(spin_left_, offsets.spin_left);
    fill(spin_right_, offsets.spin_right);
    fill(flip_up_, offsets.flip_up);
    fill(flip_down_, offsets.flip_down);
    fill(jump_, offsets.jump);
    renderer.draw(frames_);
}
} // namespace boarder
