#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <span>

namespace boarder {
struct HeightField;
struct SnowCover;

// The rider's body as the snow meets it: capsules around the displayed
// skeleton, in world metres with +Y down. Visual only. The race never reads
// this, and it is posed on 100 Hz ticks, never on rendered frames.
enum class BodyPart : unsigned {
    head, torso,
    left_upper_arm, left_forearm, right_upper_arm, right_forearm,
    left_thigh, left_shin, right_thigh, right_shin,
    count
};
inline constexpr unsigned body_parts = unsigned(BodyPart::count);

struct BodyCapsule {
    glm::vec3 from{}, to{};
    float radius = 0;
};
using BodyCapsules = std::array<BodyCapsule, body_parts>;

// The deck the boots are strapped to, at the current tick: its centre and the
// half width and half length as vectors, in world metres. All zero when unknown.
struct DeckOutline {
    glm::vec3 center{}, across{}, along{};
};

struct RiderBodyTick {
    BodyCapsules now, before;
    // False after a reset, a respawn or an edit cut: nothing may be swept
    // from before to now.
    bool continuous = false;
    DeckOutline deck{};
};

// One part lying or dragging in the snow during a tick.
struct BodyImprint {
    BodyPart part;
    // The stretch of the capsule's axis that is in the snow, on the snow
    // surface, at the start and at the end of the tick.
    glm::vec3 from_a, from_b, to_a, to_b;
    glm::vec3 velocity; // m/s, at the middle of that stretch
    glm::vec3 up;       // snow normal, pointing out of the snow (-Y)
    float half_width;   // metres, where the capsule crosses the surface
    float depth;        // metres below the surface at the deepest point
    float impact;       // m/s into the snow on the tick it first touches, else 0
};

// Up to one imprint per part, in part order.
class BodyImprints {
public:
    void add(const BodyImprint& imprint) { items_[count_++] = imprint; }
    std::span<const BodyImprint> all() const { return std::span(items_).first(count_); }
private:
    std::array<BodyImprint, body_parts> items_;
    unsigned count_ = 0;
};

BodyImprints body_imprints(const RiderBodyTick& body, const HeightField& grid, const SnowCover& cover);
} // namespace boarder
