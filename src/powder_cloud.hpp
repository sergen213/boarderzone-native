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

// Live play bounds what one frame solves and catches up over the next ones;
// recordings, seeks, captures and exports are exact in the frame they draw.
enum class PowderPlay { live, recorded };

class PowderCloud {
public:
    PowderCloud();
    ~PowderCloud();

    // Create the volume, its GPU buffers, kernels, textures and mesh, so the first
    // landing costs no more than any other. The plume and the renderer must
    // outlive this presenter. Attach before stepping or seeking.
    void load(PowderPlume& plume, float wind, bool desktop, hr::render::IRenderer& renderer);
    // Records the volume's GPU steps and, for the current camera and lighting,
    // what it shows. Call before beginFrame, every frame: the air moves on unseen.
    void prepare(CourseScene& scene, hr::render::IRenderer& renderer, PowderPlay play);
    void draw(hr::render::IRenderer& renderer) const;
    void reset();
    bool active() const { return visible_; }
    std::uint64_t steps() const; // Solver steps run so far.

private:
    struct SliceView {
        glm::vec3 low, eye;
        glm::mat4 view, projection;
        glm::ivec3 begin, end;
        bool operator==(const SliceView&) const = default;
    };

    template<bool Desktop>
    void prepare_flow(PowderFlowGrid<Desktop>& flow, CourseScene& scene, hr::render::IRenderer& renderer,
                      PowderPlay play);

    using MobileFlow = std::unique_ptr<PowderFlowGrid<false>>;
    using DesktopFlow = std::unique_ptr<PowderFlowGrid<true>>;
    PowderPlume* plume_ = nullptr;
    std::variant<MobileFlow, DesktopFlow> flow_;
    float wind_ = 0.f;
    bool density_dirty_ = false, stretch_dirty_ = false;
    bool mesh_dirty_ = false, visible_ = false;
    PowderRows density_rows_, stretch_rows_;
    std::optional<SliceView> slice_view_;
    PowderCloudSlices slices_;
    hr::render::DrawItem draw_;
};
} // namespace boarder
