#pragma once

#include "banner_sequence.hpp"
#include "mesh_lighting.hpp"
#include "texture_sequence.hpp"
#include "render/renderer.h"

#include <optional>

namespace boarder {
struct CourseScene;
struct ScenePart;
class TextureLibrary;

struct SceneryTime {
    double ticks;
    bool replay = false; // DAT: sample directly so a seek never depends on previous paints.
};

// One decoded clip and scratch stream per class. Each instance needs its
// own mesh because frustum culling can leave adjacent banners out of phase.
class BannerStream {
    BannerSequence sequence_;
    std::vector<glm::vec3> positions_, normals_;
    std::vector<hr::render::Vertex> vertices_;
    MeshLighting light_;
    float sampled_ = -1;
    void sample(float phase, const CourseScene& scene);
public:
    BannerStream(const Installation& game, const Settings& spec);
    ScenePart place(hr::render::IRenderer& renderer, CourseScene& scene, const glm::mat4& model,
                    hr::render::TextureHandle base, hr::render::TextureHandle reflection);
    void update(hr::render::IRenderer& renderer, const ScenePart& part, CourseScene& scene,
                float& phase, SceneryTime time, double elapsed);
};

struct TextureStream {
    TextureSequence sequence;
    std::vector<hr::render::TextureHandle> frames;
};

struct SceneryMotion {
    struct Banner {
        std::size_t object, clip;
        float phase = -1;
    };
    struct Texture {
        std::size_t object, clip;
        float initial, phase;
    };
    std::vector<BannerStream> banner_clips;
    std::vector<TextureStream> texture_clips;
    std::vector<Banner> banners;
    std::vector<Texture> textures;
    double previous_tick = 0;

    std::optional<std::size_t> load_textures(TextureLibrary& library, const Settings& spec);
    double advance(SceneryTime time, std::span<ScenePart> objects);
};
} // namespace boarder
