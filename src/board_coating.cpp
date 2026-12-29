#include "board_coating.hpp"
#include "live_ride.hpp"
#include "pose.hpp"
#include "recorded_rig.hpp"
#include "replay_clock.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"
#include "snow_contact.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/geometric.hpp>

namespace boarder {
namespace {
constexpr float resting_depth = .165f;
constexpr float board_probe_reach = .1f; // G 10098483: support below the deck's origin
constexpr std::size_t checkpoint_stride = 256;

glm::mat3 board_axes(const BoardFrame& board) {
    // G 1008e423 stores X, Y and Z as columns of the row-major RideBasis.
    const auto& m = board.rotation;
    return {{m[0], m[3], m[6]}, {m[1], m[4], m[7]}, {m[2], m[5], m[8]}};
}

float landing_speed(const HeightField& grid, glm::vec2 probe, glm::vec3 previous, glm::vec3 incoming) {
    const auto normal = ride_surface_normal(grid, probe.x, probe.y);
    // World Y points down, but falling along a steep slope adds no impact.
    return std::max({0.f, -glm::dot(previous, normal), -glm::dot(incoming, normal)});
}
} // namespace

glm::vec2 BoardCoating::sample_contact(BoardCoatingTick& tick, ContactSamples& contact,
                                       const HeightField& grid, const SnowCover& cover,
                                       glm::vec3 origin, const glm::mat3& axes, bool grounded, bool body_origin) {
    tick.slope = {axes[0].y, axes[2].y};
    tick.up = axes[1].y;
    if (!grounded) return {};

    // Retain the footprint in board coordinates. The diagonal probes stay
    // inside the rounded ends instead of sampling the corners of the bounds.
    constexpr std::array<glm::vec2, 9> probes{{
        {-.7f, -.7f}, {0, -1}, {.7f, -.7f},
        {-1, 0}, {0, 0}, {1, 0},
        {-.7f, .7f}, {0, 1}, {.7f, .7f},
    }};
    const float reach = board_probe_reach * std::abs(tick.up);
    const float maximum_gap = body_origin ? .9f : reach + resting_depth;
    glm::vec2 wet_probe{};
    float deepest = 0.f;
    for (const unsigned i : {4u, 5u, 3u, 7u, 1u, 8u, 6u, 2u, 0u}) {
        const auto local = probes[i] * tick.half_extent;
        const auto p = origin + axes[0] * local.x + axes[2] * local.y;
        if (p.x < 0 || p.z < 0 || p.x > grid.columns * grid.spacing || p.z > grid.rows * grid.spacing)
            continue;
        const float loose = resting_depth * cover.at(p.x, p.z);
        if (loose <= 0.f) continue;
        const float gap = float(ride_surface_height(grid, p.x, p.z) - p.y);
        if (gap < -.2f || gap > maximum_gap) continue;
        // Without a rig the DAT point is a body origin, not the deck. Use
        // the recorded-body reach as a gate, not as fabricated penetration.
        const float depth = body_origin ? loose : loose + reach - gap;
        if (depth <= 0.f) continue;
        contact[i] = std::min(depth / resting_depth, 1.f);
        if (depth > deepest) {
            deepest = depth;
            wet_probe = {p.x, p.z};
        }
    }
    tick.touching = deepest > 0.f;
    return wet_probe;
}

void BoardCoating::reset() { *this = BoardCoating{}; }

float BoardCoating::step(BoardCoatingTick tick) {
    return step(tick, nullptr);
}

float BoardCoating::step(const BoardCoatingTick& tick, const ContactSamples* contact) {
    map_.step(tick, !touching_ && tick.touching, contact);
    touching_ = tick.touching;
    return amount();
}

float BoardCoating::step(const LiveRide& ride, const SnowCover& cover, float snowfall, glm::vec2 half_extent) {
    const auto tick = ride.scene_tick();
    const auto recoveries = ride.recovery_count();
    if (live_tick_ && (tick < *live_tick_ || recoveries != live_recoveries_)) reset();
    if (live_tick_ == tick) return amount();

    const auto velocity = ride.published_velocity();
    const bool airborne = ride.frame().airborne;
    const auto& board = ride.physics_board();
    BoardCoatingTick input{.speed = glm::length(velocity), .snowfall = snowfall, .half_extent = half_extent};
    ContactSamples contact{};
    const auto probe = sample_contact(input, contact, ride.terrain(), cover, board.position, board_axes(board), !airborne);
    if (input.touching && live_airborne_)
        input.landing_speed = landing_speed(ride.terrain(), probe, live_velocity_, velocity);

    live_tick_ = tick;
    live_recoveries_ = recoveries;
    live_velocity_ = velocity;
    live_airborne_ = airborne;
    return step(input, &contact);
}

void BoardCoatingReplay::reset() {
    source_.reset();
    coating_.reset();
    inputs_.clear();
    checkpoints_.clear();
    cursor_ = 0;
}

BoardCoatingReplay::RecordedTick BoardCoatingReplay::record_tick(const Source& source, std::size_t index) {
    const auto& path = *source.path;
    const auto interval = index ? index - 1 : 0;
    // Classify the body recording, not the deck's held helpers or rotation.
    const bool discontinuity = recording_cut(path.points, interval);
    const bool cut = index && discontinuity;
    const auto velocity = discontinuity ? glm::vec3(0) : replay_velocity(path.points, interval);
    BoardCoatingTick input{.speed = glm::length(velocity), .half_extent = source.half_extent};
    BoardCoating::ContactSamples contact{};
    const bool grounded = has_powder_ && !path.no_contact[index];
    if (grounded || (source.snowfall > 0.f && input.speed < .3f)) {
        glm::vec2 probe;
        if (source.rig) {
            auto state = RecordedRig::after(path.points.size(), index);
            // Keep the held helpers, but the snow belongs to the raw
            // contact tick, not the destination of visual interpolation.
            state.placement = index;
            const auto board = source.rig->published_board(path, state);
            probe = BoardCoating::sample_contact(input, contact, *source.grid, *source.cover,
                                                 board.position, board_axes(board), grounded);
        } else {
            const auto& p = path.points[index];
            probe = BoardCoating::sample_contact(input, contact, *source.grid, *source.cover,
                                                 {p.x, p.y, p.z}, path.orientations[index], grounded, true);
        }
        if (!cut && input.touching && index && path.no_contact[index - 1]) {
            const auto previous = index > 1 && !inputs_.back().cut
                ? replay_velocity(path.points, index - 2) : glm::vec3(0);
            input.landing_speed = landing_speed(*source.grid, probe, previous, velocity);
        }
    }
    return {contact, input.slope, input.speed, input.landing_speed, input.up, input.touching, cut};
}

float BoardCoatingReplay::sample(const HeightField& grid, const SnowCover& cover, const Trajectory& path,
                                 double tick, float snowfall, const PoseSampler* rig, glm::vec2 half_extent) {
    const Source source{&grid, &cover, &path, rig, std::clamp(snowfall, 0.f, 1.f), half_extent};
    if (source_ != source) {
        reset();
        source_ = source;
        has_powder_ = cover.map
            ? std::ranges::any_of(cover.softness, [](float softness) { return softness > 0.f; })
            : cover.softness.front() > 0.f;
    }
    const auto count = std::size_t(replay_detail::bounded_tick(path.points.size(), replay_display_tick(tick))) + 1;
    if (!has_powder_ && source.snowfall == 0.f) return 0.f;
    const auto block = std::min(count / checkpoint_stride, checkpoints_.size());
    const auto start = block * checkpoint_stride;
    if (cursor_ > count || cursor_ < start) {
        if (block) coating_ = checkpoints_[block - 1];
        else coating_.reset();
        cursor_ = start;
    }
    while (cursor_ < count) {
        const bool extending = cursor_ == inputs_.size();
        if (extending) inputs_.push_back(record_tick(source, cursor_));
        const auto& input = inputs_[cursor_];
        if (input.cut) coating_.reset();
        coating_.step({.speed = input.speed, .landing_speed = input.landing_speed, .snowfall = source.snowfall,
                       .touching = input.touching, .slope = input.slope, .up = input.up, .half_extent = source.half_extent},
                      &input.contact);
        ++cursor_;
        if (extending && cursor_ % checkpoint_stride == 0) checkpoints_.push_back(coating_);
    }
    return coating_.amount();
}
} // namespace boarder
