#pragma once

#include "board_snow_map.hpp"

#include <cstddef>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <vector>

namespace boarder {
struct HeightField;
class LiveRide;
class PoseSampler;
struct SnowCover;
struct Trajectory;

struct BoardCoatingTick {
    float speed = 0;         // m/s, including vertical motion
    float powder_depth = 0;  // metres of effective loose snow at the board centre; can be negative
    float landing_speed = 0; // incoming terrain-normal m/s, used only on contact entry
    float snowfall = 0;      // 0..1; zero when flakes or cover are off
    bool touching = false;
    glm::vec2 slope{};       // downward world Y of the board's local X and Z axes
    float up = 1.f;          // world Y of local down (+1 when upright)
    glm::vec2 half_extent{.14f, .80f};
};

// Presentation state; feed each completed 100 Hz update, not rendered poses.
class BoardCoating {
public:
    void reset();
    float step(BoardCoatingTick tick);
    float step(const LiveRide& ride, const SnowCover& cover, float snowfall,
               glm::vec2 half_extent = {.14f, .80f});
    const BoardSnowMap& map() const { return map_; }
    float amount() const { return map_.amount(); }

private:
    friend class BoardCoatingReplay;
    using ContactSamples = BoardSnowMap::ContactSamples;
    static glm::vec2 sample_contact(BoardCoatingTick& tick, ContactSamples& contact,
                                    const HeightField& grid, const SnowCover& cover,
                                    glm::vec3 origin, const glm::mat3& axes, bool grounded, bool body_origin = false);
    float step(const BoardCoatingTick& tick, const ContactSamples* contact);

    BoardSnowMap map_;
    glm::vec3 live_velocity_{};
    bool touching_ = false, live_airborne_ = false;
    std::optional<unsigned> live_tick_;
    unsigned live_recoveries_ = 0;
};

// Record inputs once, with a snapshot before each 256-tick block. Already
// visited ticks can be restored exactly without storing a map for every pose.
class BoardCoatingReplay {
public:
    // Reset if the recording or cover is rewritten in place, e.g. on retry.
    void reset();
    float sample(const HeightField& grid, const SnowCover& cover, const Trajectory& path,
                 double tick, float snowfall, const PoseSampler* rig = nullptr,
                 glm::vec2 half_extent = {.14f, .80f});
    const BoardSnowMap& map() const { return coating_.map(); }

private:
    struct Source {
        const HeightField* grid;
        const SnowCover* cover;
        const Trajectory* path;
        const PoseSampler* rig;
        float snowfall;
        glm::vec2 half_extent;
        bool operator==(const Source&) const = default;
    };
    struct RecordedTick {
        BoardCoating::ContactSamples contact;
        glm::vec2 slope;
        float speed, landing_speed, up;
        bool touching, cut;
    };
    RecordedTick record_tick(const Source& source, std::size_t index);

    std::optional<Source> source_;
    bool has_powder_ = false;
    BoardCoating coating_;
    std::vector<RecordedTick> inputs_;
    std::vector<BoardCoating> checkpoints_;
    std::size_t cursor_ = 0; // count of ticks currently applied to coating_
};
} // namespace boarder
