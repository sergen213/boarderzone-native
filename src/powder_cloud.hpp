#pragma once

#include "powder_flow.hpp"
#include "render/renderer.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace boarder {
struct CourseScene;
struct HeightField;

// View-aligned sections of the field, ordered far to near for straight alpha blending.
struct PowderCloudSlices {
    std::vector<hr::render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    float sort_depth = 0.f;

    // Occupied cell bounds are local to the selected full atlas, with an exclusive end.
    void build(const hr::render::SceneParams& camera, glm::vec3 low, glm::ivec3 begin, glm::ivec3 end,
               bool desktop = false);
};

class PowderCloud {
public:
    PowderCloud();
    ~PowderCloud();

    // The plume must outlive this presenter. Attach before stepping or seeking.
    void load(PowderPlume& plume, float wind, bool desktop);
    // Uses the current camera and lighting. Call before beginFrame for streaming uploads.
    void prepare(CourseScene& scene, hr::render::IRenderer& renderer);
    void draw(hr::render::IRenderer& renderer) const;
    void reset();
    bool active() const { return visible_; }

private:
    struct SliceView {
        glm::vec3 low, eye;
        glm::mat4 view, projection;
        glm::ivec3 begin, end;
        bool operator==(const SliceView&) const = default;
    };

    template<bool Desktop>
    void prepare_flow(PowderFlowGrid<Desktop>& flow, CourseScene& scene, hr::render::IRenderer& renderer);

    using MobileFlow = std::unique_ptr<PowderFlowGrid<false>>;
    using DesktopFlow = std::unique_ptr<PowderFlowGrid<true>>;
    PowderPlume* plume_ = nullptr;
    std::variant<MobileFlow, DesktopFlow> flow_;
    float wind_ = 0.f;
    glm::vec3 lit_toward_sun_{};
    const HeightField* flow_terrain_ = nullptr;
    bool density_dirty_ = false, stretch_dirty_ = false;
    bool mesh_dirty_ = false, visible_ = false;
    bool desktop_textures_ = false;
    PowderRows density_rows_, stretch_rows_;
    std::optional<SliceView> slice_view_;
    PowderCloudSlices slices_;
    hr::render::DrawItem draw_;
};
} // namespace boarder
