#pragma once

#include "rider_body.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <glm/gtc/type_precision.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace hr::render {
struct DeckOccluder;
}

namespace boarder {
namespace media {
struct Skin;
}
// Each capsule carries snow on six sides of its own frame, so that the side
// that lay in the snow keeps it however the limb turns afterwards.
inline constexpr unsigned coat_sides = 6; // +axis, -axis, +across, -across, +front, -front
struct PartFrame {
    glm::vec3 axis, across, front;
};
using BodyFrames = std::array<PartFrame, body_parts>;
// Capsules run from the joint nearer the torso to the far one. The same rule
// frames the rest pose, where the skin learns which side each vertex faces.
BodyFrames body_frames(const BodyCapsules& capsules);

// Snow amount 0..1 per part and side.
using RiderCoat = std::array<std::array<float, coat_sides>, body_parts>;

// What one 100 Hz tick does to the snow on a rider; replays keep one per tick.
struct RiderCoatingTick {
    struct Part {
        glm::i8vec3 axis{}, across{};
        std::uint8_t press = 0, slam = 0; // lying in loose snow, and striking it
    };
    std::array<Part, body_parts> parts{};
    glm::i8vec3 snow_up{}, travel{};
    float speed = 0, spray = 0, shake = 0;
    float splash = 0; // powder a fall throws over the whole body
    bool cut = false; // nothing carries over from the tick before
};

// Turns posed capsules into the tick above. It remembers the last tick to
// notice take-offs and landings, so feed it every tick in order.
class RiderSnowSense {
public:
    RiderCoatingTick observe(const RiderBodyTick& body, std::span<const BodyImprint> imprints,
                             const HeightField& grid, const SnowCover& cover);

private:
    glm::vec3 velocity_{};
    bool grounded_ = false;
};

// Presentation state of live, rival and network riders: feed each completed
// 100 Hz update, not rendered poses. A body without continuity starts clean.
class RiderCoating {
public:
    void reset() { *this = {}; }
    // snowfall 0..1; zero when flakes or cover are off.
    void step(const RiderBodyTick& body, std::span<const BodyImprint> imprints, const HeightField& grid,
              const SnowCover& cover, float snowfall) {
        apply(sense_.observe(body, imprints, grid, cover), snowfall);
    }
    const RiderCoat& coat() const { return coat_; }

private:
    friend class RiderCoatingReplay;
    void apply(const RiderCoatingTick& tick, float snowfall);

    RiderCoat coat_{};
    RiderSnowSense sense_;
};

// Recordings and reviews: record each tick once, with a snapshot before every
// 256-tick block, so a seek equals continuous play.
class RiderCoatingReplay {
public:
    // Call when the recording changes or is rewritten in place.
    void reset();
    // count is the number of applied ticks. pose(tick) returns the
    // std::pair<RiderBodyTick, BodyImprints> of any recorded tick and is asked
    // once per tick.
    template<class Pose>
    const RiderCoating& sample(std::size_t count, const HeightField& grid, const SnowCover& cover,
                               float snowfall, Pose&& pose) {
        seek(count, grid, cover, snowfall);
        while (cursor_ < count) {
            if (cursor_ == inputs_.size()) {
                const std::pair<RiderBodyTick, BodyImprints> body = pose(cursor_);
                inputs_.push_back(sense_.observe(body.first, body.second.all(), grid, cover));
            }
            advance();
        }
        return coating_;
    }

private:
    void seek(std::size_t count, const HeightField& grid, const SnowCover& cover, float snowfall);
    void advance();

    const HeightField* grid_ = nullptr;
    const SnowCover* cover_ = nullptr;
    float snowfall_ = 0;
    RiderSnowSense sense_;
    RiderCoating coating_;
    std::vector<RiderCoatingTick> inputs_;
    std::vector<RiderCoat> checkpoints_;
    std::size_t cursor_ = 0; // count of ticks currently applied to coating_
};

// How the snow lies on one skin. Each vertex's capsule sides are fixed from the
// rest pose at load, so the snow stays put while the body moves.
class CoatSkin {
public:
    // rest and normals: the skin's bind pose in SKN vertex order, in metres.
    CoatSkin(std::span<const glm::dvec3> rest, std::span<const glm::dvec3> normals, const media::Skin& skin,
             std::string_view part);
    // RGBA8 per vertex: the rest position, in which the shader grows the ragged
    // patches, at rest_texel_metres per whole channel; alpha marks creases.
    std::vector<std::uint8_t> rest_texels() const;
    static constexpr float rest_texel_metres = 2.55f; // one centimetre a step
    // Amount 0..1 on a vertex; mirrored for a skin drawn reflected.
    float amount(const RiderCoat& coat, std::size_t vertex, bool mirrored) const;

private:
    // Up to two capsules, the three sides of each that the vertex faces.
    struct Vertex {
        std::array<std::uint8_t, 6> side{};
        std::array<float, 6> weight{};
        glm::vec3 rest{};
        float crease = 0;
    };
    std::vector<Vertex> vertices_;
};

// Contact light: the snow under a body close to the ground loses sky light,
// as it does under the board. Empty unless the hips, back or head are low.
std::optional<hr::render::DeckOccluder> body_occluder(const RiderBodyTick& body, const HeightField& grid);
} // namespace boarder
