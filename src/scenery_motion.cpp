#include "scenery_motion.hpp"
#include "world.hpp"

#include <stdexcept>

namespace boarder {
BannerStream::BannerStream(const Installation& game, const Settings& spec)
    : sequence_(game, spec), positions_(sequence_.uv.size()), normals_(positions_.size()), vertices_(positions_.size()) {
    sequence_.sample(0, positions_, normals_);
    for (std::size_t i = 0; i < vertices_.size(); ++i) {
        vertices_[i].uv0 = sequence_.uv[i];
        vertices_[i].position = positions_[i];
        vertices_[i].normal = normals_[i];
    }
}

void BannerStream::sample(float phase, const CourseScene& scene) {
    if (phase == sampled_) return;
    if (phase != sampled_.value_or(0)) sequence_.sample(phase, positions_, normals_);

    // G 10009fd3 writes transformed draw positions to a different buffer.
    // 1000a007 passes the local positions and normals to 10048710, including
    // for the lamp-grid lookup at the current frame's box center.
    SceneryBounds bounds;
    for (const auto point : positions_) bounds.include(point);
    scene.light_model(light_, MeshLighting::Path::Static, {}, bounds.center(),
                      glm::length(bounds.high - bounds.low) * .5f);
    for (std::size_t i = 0; i < vertices_.size(); ++i) {
        auto& vertex = vertices_[i];
        vertex.position = positions_[i];
        vertex.normal = normals_[i];
        vertex.color = vertex_color(light_.sample(vertex.position, vertex.normal));
    }
    sampled_ = phase;
}

ScenePart BannerStream::place(render::IRenderer& renderer, CourseScene& scene, const glm::mat4& model,
                              render::TextureHandle base, render::TextureHandle reflection) {
    render::MeshDesc desc;
    desc.vertices = vertices_;
    desc.indices = sequence_.indices;
    desc.dynamic = true;
    desc.debugName = "Animated banner";
    ScenePart part;
    part.draw.mesh = renderer.createMesh(desc);
    if (!part.draw.mesh) throw std::runtime_error("Cannot upload banner mesh");
    scene.occlusion.mesh(part.draw.mesh, vertices_, sequence_.indices, false);
    part.draw.model = model;
    part.draw.material.baseTexture = base;
    part.draw.material.lit = false;
    part.draw.material.cull = render::CullMode::None;
    part.reflection = {reflection, render::TextureCoordinates::EyeNormal};
    // G 10009a81–10009aa4 only translates the visibility sphere.
    part.center = glm::vec3(model[3]) + sequence_.center;
    part.radius = sequence_.radius;
    return part;
}

void BannerStream::update(render::IRenderer& renderer, const ScenePart& part, CourseScene& scene,
                          std::optional<float>& phase, SceneryTime time, double elapsed) {
    const auto next = time.replay ? sequence_.phase_at(time.ticks) : sequence_.advance(phase.value_or(0), elapsed, time.rate);
    if (next == phase) return;
    sample(next, scene);
    renderer.updateMesh(part.draw.mesh, vertices_, sequence_.indices);
    scene.occlusion.mesh(part.draw.mesh, vertices_, sequence_.indices, false);
    phase = next;
}

std::optional<std::size_t> SceneryMotion::load_textures(TextureLibrary& library, const Settings& spec) {
    TextureStream clip{TextureSequence(spec), {}};
    if (clip.sequence.files.empty()) return {};
    for (const auto& file : clip.sequence.files) clip.frames.push_back(library.texture(file));
    texture_clips.push_back(std::move(clip));
    return texture_clips.size() - 1;
}

double SceneryMotion::advance(SceneryTime time, std::span<ScenePart> objects) {
    const double elapsed = time.cycles;
    // G 100d7159 iterates every texture animation, not just visible meshes.
    // G 1004cab6 uses the unscaled cycle count even when review is stopped or reversing.
    for (auto& texture : textures) {
        const auto& clip = texture_clips[texture.clip];
        texture.phase = time.replay ? clip.sequence.phase_at(texture.initial, time.ticks)
                                    : clip.sequence.advance(texture.phase, elapsed);
        objects[texture.object].draw.material.baseTexture = clip.frames[clip.sequence.index(texture.phase)];
    }
    return elapsed;
}
} // namespace boarder
