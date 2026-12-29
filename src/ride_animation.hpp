#pragma once
#include "replay_animation.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>

namespace boarder {
struct RiderConfig;
struct DownhillState;
struct DownhillResult;

// G 100d2f00: both coefficients spill to float, but the intercept uses
// the unrounded slope. Either axis can descend.
class AnimationRamp {
public:
    constexpr AnimationRamp(float x0, float y0, float x1, float y1)
        : low_(std::min(y0, y1)), high_(std::max(y0, y1)) {
        if (x0 == x1) throw std::runtime_error("Animation ramp needs distinct input endpoints");
        const double slope = (double(y1) - y0) / (double(x1) - x0);
        slope_ = float(slope);
        intercept_ = float(y0 - slope * x0);
    }
    double operator()(float x) const { return std::clamp<double>(double(slope_) * x + intercept_, low_, high_); }
private:
    float low_, high_, slope_, intercept_;
};

// Control values at the end of the physics step. Steering is the input ramp
// (or override), before squat scaling. State is the active, not queued, label.
struct RidePoseInput {
    int state;
    float steering;
    bool squatting, reversed;
    float spin, flip;
    int tumble, trick;
    bool falling;
    int previous_state;
};

struct RidePoseTuning {
    float mass, cant_damp_speed, landing_height, landing_scale;
    float down, turn, tilt, down_turn, stance;
    float start_push, push, push_spin, ollie, trick, air, landing, landing_turn, landing_direction;
    float tumble, tumble_start, fall_switch, roll, ground, falling, air_start, air_end;
    // Destination label, 1..11; slot zero is unused.
    std::array<double, 12> transition;
    std::array<std::optional<float>, 16> break_points;
};

class RideAnimator {
public:
    explicit RideAnimator(const RiderConfig& config);
    explicit RideAnimator(const RidePoseTuning& tuning);
    void reset(bool reversed = false);
    void reset(bool reversed, const DownhillState& ride, float steering);
    int state() const { return active_; }
    bool allows_foot_probes() const { return foot_probes_; }
    const ReplayAnimation& current() const { return frame_; }
    // Once per 100 Hz tick, after step_downhill. The returned frame is owned
    // by the animator; read state() before the next control dispatch.
    const ReplayAnimation& step(RidePoseInput input, const DownhillState& ride, const DownhillResult& result);

private:
    using Pair = ReplayBlend<ReplayClip>;
    struct Normal {
        float turn = 0, down = .5f, tilt = 0, load = 0;
    } normal_;
    struct Trick {
        enum Stage { hold, release, change } stage = hold;
        int current = 0, previous = 0;
        float end = 0;
    } trick_;
    struct Fall {
        enum Mode { roll, ground, falling } mode = falling, target = falling;
        float blend = 0, roll_phase = 0, ground_phase = 0, falling_phase = 0;
        float air = 0, back = 0, face = 0, face_target = 0;
        Pair pair(Mode which) const;
    } fall_;
    struct Landing {
        float turn = 0, target = 0;
        bool touched = false, falling = false;
    } landing_;

    RidePoseTuning rates_;
    AnimationRamp fall_air_;
    ReplayAnimation frame_{};
    int active_ = 1, destination_ = 0;
    bool leaving_ = false, foot_probes_ = true;
    float blend_ = 0, phase_ = 0;
    unsigned clip_ = 0;
    Pair outgoing_{};

    void prime_normal(bool reversed, float steering, float speed, float support_force);
    void enter(int label, const RidePoseInput& input, const DownhillState& ride);
    Pair pair(int label) const;
    bool normal(const RidePoseInput& input, float speed, float support_force);
    void trick(int requested);
    void fall(const DownhillState& ride, const DownhillResult& result);
    bool advance(const RidePoseInput& input, const DownhillState& ride, const DownhillResult& result);
};
} // namespace boarder
