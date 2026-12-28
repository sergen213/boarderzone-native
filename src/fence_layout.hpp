#pragma once
#include "ground_spline.hpp"
#include "scenery_detail.hpp"
#include "world_config.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <span>

namespace boarder {
struct HeightField;

class FenceCatalog {
public:
    void add(const Settings& definition);
    // G 1001d4cd searches only already-loaded models if the requested one is unavailable.
    std::optional<int> resolve(int requested);
    const Settings& model(int id) const { return *definitions_.at(id).settings; }

private:
    struct Definition {
        const Settings* settings;
        bool has_material;
    };
    std::map<int, Definition> definitions_;
    std::optional<int> first_loaded_;
};

// The visual model defines the longitudinal extent, even for its space mesh.
struct FencePanel {
    float left, right, spacing;
    bool rigid;
};
FencePanel fence_panel(const Settings& definition, std::span<const glm::vec3> visual);

class FenceLayout {
public:
    class PanelPose {
        friend class FenceLayout;
        glm::vec3 scale_;
        float start_, span_, left_, right_;
        std::optional<float> shared_height_;
    };

    FenceLayout(const Settings& placement, const HeightField& terrain, glm::vec3 object_offset);
    bool more() const { return spline_ && next_ < spline_->end(); }
    int index() const { return sequence_[count_ % sequence_.size()]; }
    bool place(const FencePanel& panel, std::uint32_t& random);
    const PanelPose& pose() const { return pose_; }
    glm::vec3 transform(glm::vec3 point) const;
    glm::vec3 transform(glm::vec3 point, const PanelPose& pose) const;
    std::optional<glm::vec3> attachment_position(glm::vec3 point) const;

private:
    glm::vec3 fit(glm::vec3 point, const PanelPose& pose, bool shared_height) const;

    const HeightField& terrain_;
    std::optional<GroundSpline> spline_;
    std::vector<int> sequence_;
    glm::vec3 offset_, dimensions_, variation_;
    unsigned count_ = 0;
    float next_ = 0, cycle_advance_ = 0;
    PanelPose pose_;
};

// Both rendering and contact queries consume whole groups of panels.
struct FenceGroupBounds {
    SceneryBounds bounds;
    std::size_t visual_faces = 0;

    bool full() const;
    // Returns the panel origin used to store its space mesh locally.
    glm::vec3 append(const SceneryBounds& visual, const SceneryBounds& space, std::size_t triangles);

private:
    SceneryBounds collision_;
};
} // namespace boarder
