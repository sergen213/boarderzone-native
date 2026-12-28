#include "remote_rider.hpp"
#include "pose.hpp"
#include "remote_pose.hpp"
#include "remote_rotation.hpp"
#include "rival_pilot.hpp"

namespace boarder {
void RemoteRider::receive(unsigned tick, glm::vec3 origin, const RideBasis& rotation, const ReplayAnimation& animation,
                          unsigned generation, bool airborne, PoseSampler& sampler) {
    const auto delivery = motion_.receive(tick, origin, generation);
    if (delivery == RemoteMotion::Delivery::ignored) return;
    cold_board_.reset();
    if (delivery == RemoteMotion::Delivery::reset) {
        observers_ = {};
        // G 10082c80 reopens effects and resets the information skin without
        // changing the cone latch or the published board. If a pair arrives
        // before the observer runs, a hidden board uses these neutral feet.
        effects_enabled_ = true;
        published_helpers_ = sampler.helper_animation(std::nullopt);
        presentation_ = {sampler.sample_feet(published_helpers_), 0};
        ++resets_;
    }
    // G 10083070 reads +68 from the last received sample, not a blend.
    airborne_ = airborne;
    older_ = newer_;
    newer_ = remote_rotation_sample(rotation);
    body_.position = origin;
    body_.rotation = newer_;
    // G 10083295 takes the latest clips without temporal interpolation.
    // Evaluate their local helpers once; observers latch them independently.
    latest_animation_ = remote_pose_sample(animation);
    helpers_ = sampler.sample_feet(latest_animation_);
    board_offset_ = sampler.board_offset();
}

void RemoteRider::step() {
    if (!ready()) return;
    motion_.step();
    body_.position = motion_.position();
    body_.rotation = remote_rotation(older_, newer_, motion_.weight());
}

void RemoteRider::observe(unsigned lane, const RecoveryView& view) {
    // G 10082e89..10082eea: an off-camera model keeps its helpers AND its
    // phase. A missing pair always takes the full path.
    if (!ready() || view.in_cone(body_.position, 2.f)) {
        auto& observer = observers_[lane];
        if (observer.phase == 0) observer.helpers = helpers_;
        observer.advance();
    }
}

void RemoteRider::prime_presentation(PoseSampler& sampler) {
    // G 100820a7..10082101 seeds the display record even before a packet.
    // Keep this record out of the position predictor and contact observers.
    RideBody cold_body{};
    cold_body.position = glm::vec3(0);
    cold_body.rotation = {1,0,0, 0,1,0, 0,0,1};
    presentation_.helpers = sampler.sample_feet(ReplayAnimation{});
    cold_board_ = board_frame(cold_body, presentation_.helpers, glm::vec3(sampler.board_offset()), false);
    published_helpers_ = sampler.helper_animation(std::nullopt);
}

void RemoteRider::observe_for_presentation(const RecoveryView& view) {
    if (!cold_board_ && !has_sample() && resets_ == 0) return;
    // G 10087d00 reads both caches before either pose branch republishes.
    board_before_ = published_board_;
    helpers_before_ = published_helpers_;
    effects_before_ = effects_enabled_;
    const bool paired = ready();
    if (paired) {
        const bool visible = view.in_cone(body_.position, 2.f);
        if (visible != presentation_visible_) {
            presentation_visible_ = visible;
            effects_enabled_ = visible;
        }
    }
    const bool full_pose = !paired || presentation_visible_;
    if (full_pose && presentation_.phase == 0) {
        if (!cold_board_) presentation_.helpers = helpers_;
        published_helpers_ = latest_animation_;
    }
    published_board_ = cold_board_ ? *cold_board_ : place_board(presentation_);
    // A paired hidden rider skips this call entirely; a warm reset clears
    // the model's slow cadence even if the unpaired cone latch is still off.
    if (full_pose) presentation_.advance();
}

glm::mat3 RemoteRider::geometry_basis() const {
    const auto& b = body_.rotation;
    return {{b[0], b[3], b[6]}, {b[1], b[4], b[7]}, {b[2], b[5], b[8]}};
}

BoardFrame RemoteRider::place_board(const Observer& observer) const {
    // G 1008d6c0 and 1008d6e0 both place the board with the current basis
    // and flip, even if the cached feet are from an earlier network pose.
    return board_frame(body_, observer.helpers, board_offset_, latest_animation_.flip_output_z);
}

BoardFrame RemoteRider::board(unsigned lane) const { return place_board(observers_[lane]); }
} // namespace boarder
