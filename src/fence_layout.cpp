#include "fence_layout.hpp"
#include "career.hpp"
#include "ride_surface.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace boarder {
void FenceCatalog::add(const Settings& definition) {
    // G 100e3040: a placeholder does not register or override a model.
    for (const auto key : {"material_file", "trimesh_file"}) {
        const auto* file = find_setting(definition, key);
        if (!file || file->value == "\"Not_Defined\"") return;
    }
    const float index = number(definition, "idx", 0);
    if (index < 0 || index > 255 || std::trunc(index) != index) throw std::runtime_error("Invalid Fence_Mesh index");
    definitions_[int(index)] = &definition;
}

std::optional<int> FenceCatalog::resolve(int requested) {
    if (!definitions_.contains(requested)) return first_loaded_;
    if (!first_loaded_ || requested < *first_loaded_) first_loaded_ = requested;
    return requested;
}

FencePanel fence_panel(const Settings& definition, std::span<const glm::vec3> visual) {
    if (visual.empty()) throw std::runtime_error("Missing fence visual mesh");
    float left = visual.front().x, right = left;
    for (const auto p : visual) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
    }
    return {left, right, number(definition, "spline_length_offset", 0), number(definition, "disable_melt", 0) != 0};
}

FenceLayout::FenceLayout(const Settings& placement, const HeightField& terrain, glm::vec3 object_offset)
    : terrain_(terrain), offset_(vector3(placement, "location_offset", glm::vec3(0))),
      dimensions_(number(placement, "width", 4), number(placement, "height", 1), number(placement, "depth", 1)),
      variation_(number(placement, "width_random_multiplier", 0), number(placement, "height_random_multiplier", 0),
                 number(placement, "depth_random_multiplier", 0)) {
    // G 1001d419 skips placement unless the knot count exceeds one.
    if (!find_setting(placement, "control_points")) return;
    auto points = vector3_array(placement, "control_points");
    if (points.size() < 2) return;

    // US 100e41da / EU 100e413a translate knots before the visible/safety
    // split. Only the panel's own location_offset follows terrain sampling.
    if (object_offset.x != 0 || object_offset.z != 0) {
        for (auto& point : points) {
            point.x += object_offset.x;
            point.z += object_offset.z;
        }
    }
    spline_.emplace(std::move(points));

    // G 100e2895 reads an unsigned number followed by one non-space
    // separator, not necessarily a comma. G 1001d4af uses the low byte.
    const auto list = text(placement, "trimesh_idx_list", "0");
    std::string_view rest(list);
    const auto skip_spaces = [&] {
        const auto first = rest.find_first_not_of(" \t\r\n\f\v");
        rest = first == rest.npos ? std::string_view{} : rest.substr(first);
    };
    skip_spaces();
    while (!rest.empty()) {
        const bool negative = rest.front() == '-';
        if (negative || rest.front() == '+') rest.remove_prefix(1);
        unsigned id;
        const auto end = rest.data() + rest.size();
        const auto parsed = std::from_chars(rest.data(), end, id);
        if (parsed.ec != std::errc{}) throw std::runtime_error("Malformed trimesh_idx_list: " + list);
        sequence_.push_back(int((negative ? -id : id) & 255));
        rest = std::string_view(parsed.ptr, end);
        skip_spaces();
        if (rest.empty()) break;
        rest.remove_prefix(1);
        skip_spaces();
    }
    if (sequence_.empty()) sequence_.push_back(0);
}

bool FenceLayout::place(const FencePanel& panel, std::uint32_t& random) {
    // G 1001f73d: even fixed-size panels consume all three random draws.
    if (++count_ > 65536) throw std::runtime_error("Course exceeds fence panel limit");
    for (int axis = 0; axis < 3; ++axis)
        scale_[axis] = float(dimensions_[axis] + (career_random(random) / 65536. - .5) * variation_[axis]);
    left_ = panel.left * scale_.x;
    right_ = panel.right * scale_.x;
    start_ = next_;
    // G 1001f7ff..f828 walks the mesh and spacing separately. Negative
    // spacing deliberately overlaps panels. Do not stretch the last panel.
    span_ = spline_->advance(start_, right_ - left_);
    const auto gap = spline_->advance(start_ + span_, panel.spacing * scale_.x);
    const double advance = double(span_) + gap;
    cycle_advance_ = float(cycle_advance_ + advance);
    // G 1001d5dc: the final negative gap can walk back over the whole
    // remaining curve. Discard this panel only after a non-advancing cycle.
    if (count_ % sequence_.size() == 0) {
        if (cycle_advance_ <= 0) return false;
        cycle_advance_ = 0;
    }
    next_ = float(start_ + advance);
    shared_height_.reset();
    if (panel.rigid && span_ != 0) {
        const auto center = spline_->sample(float(start_ + .5 * span_));
        // G 1001f9a6 and 1001fac6 both call 100c8e30, like the shadow
        // baker: negative terrain taps select the far edge, not the near one.
        shared_height_ = float(ride_surface_height(terrain_, center.x, center.z));
    }
    return true;
}

glm::vec3 FenceLayout::transform(glm::vec3 point) const {
    // G 1001fb50 skips the whole transform (including offset) on a zero
    // span. A positive spacing or another panel can still advance the fence.
    if (span_ == 0 || right_ == left_) return point;
    // G 1001f940: width maps to spline parameter, depth follows the normal.
    // Rigid panels share one elevation, the others follow snow per vertex.
    const double fraction = (double(point.x) * scale_.x - left_) / (double(right_) - left_);
    const float parameter = float(start_ + fraction * span_);
    if (!(std::abs(parameter) < 2147483648.f)) throw std::runtime_error("Invalid fence parameter");
    const auto position = spline_->sample(parameter);
    const auto normal = spline_->normal(parameter);
    const double across = point.z * scale_.z;
    const float x = float(position.x + normal.x * across), z = float(position.z + normal.z * across);
    const double ground = shared_height_ ? *shared_height_ : ride_surface_height(terrain_, x, z);
    return glm::vec3(x, float(ground + double(point.y) * scale_.y), z) + offset_;
}

bool FenceGroupBounds::full() const {
    // G 1001d8cd tests the previous group before appending a panel.
    if (visual_faces > 256) return true;
    if (collision_.low.x > collision_.high.x) return false;
    // G 1001b250 measures from the rounded midpoint to the high corner.
    const auto half = glm::dvec3(collision_.high) - glm::dvec3(collision_.center());
    const float squared = float(half.z * half.z + half.y * half.y + half.x * half.x);
    return std::sqrt(squared) > 10;
}

glm::vec3 FenceGroupBounds::append(const SceneryBounds& visual, const SceneryBounds& space,
                                   std::size_t triangles) {
    visual_faces += triangles;
    bounds.include(visual.low);
    bounds.include(visual.high);
    if (space.low.x > space.high.x) return visual.center();

    const auto center = (glm::min(visual.low, space.low) + glm::max(visual.high, space.high)) * .5f;
    // G 1001f380 / 1001ae3e: only space vertices make the round trip
    // through panel-local coordinates. It preserves the order on each
    // axis, so applying it to the extrema suffices for both group boxes.
    for (const auto corner : {space.low, space.high}) {
        const auto point = (corner - center) + center;
        collision_.include(point);
        bounds.include(point);
    }
    return center;
}
} // namespace boarder
