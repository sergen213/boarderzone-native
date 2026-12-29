#include "race_voice.hpp"
#include "live_ride.hpp"
#include "race_field.hpp"
#include "ride_objects.hpp"

namespace boarder {
namespace {
std::optional<RideAudioTuning> material_tuning(const Installation& game) {
    const auto config = game.files().find(RideAudioTuning::config_file);
    if (config == game.files().end()) return std::nullopt;
    return RideAudioTuning::read(config->second);
}

void observe_material(LiveRide& rider, RideAudioContact& contact, const RideAudioTuning& tuning) {
    const auto edge = contact.observe(rider.frame().airborne);
    if (edge == RideAudioContact::Transition::steady) return;

    const auto position = rider.geometry_position();
    const auto velocity = rider.published_velocity();
    const auto* terrain = &rider.terrain();
    RideAudioUpdate request{};
    if (edge == RideAudioContact::Transition::takeoff) {
        request.edge = RideAudioContact::takeoff(terrain, position, velocity, tuning.jump_clearance);
    } else {
        const auto& axes = rider.physics_board().rotation;
        const glm::vec3 axis{axes[2], axes[5], axes[8]};
        request.hard_landing_speech = RideAudioContact::hard_landing(terrain, position, velocity,
            &axis, tuning.full_stop_threshold).value_or(false);
    }
    if (request.edge == RideAudioEdge::jump || request.hard_landing_speech)
        rider.field_material_voice(request);
}
} // namespace

RaceVoiceObserver::RaceVoiceObserver(const Installation& game, const RaceField& field)
    : tuning_(material_tuning(game)), clock_(field.draw().sound_phase),
      contacts_(field.size()), residents_(field.size()), index_phases_(field.draw().sound_indices) {
    if (!tuning_) return;
    // G 100a0f0f registers at the origin in actual roster order.
    for (std::size_t lane = 0; lane < field.size(); ++lane)
        if (field.active(lane)) residents_.refresh(lane, {});
}

void RaceVoiceObserver::observe(const RaceField& field, glm::vec3 eye) {
    if (!clock_.advance(true) || !tuning_) return;
    // Query the previous index in encounter order, not sorted by lane.
    for (const auto lane : residents_.select(eye))
        observe_material(field.rider(lane), contacts_[lane], *tuning_);
}

void RaceVoiceObserver::moved(const RaceField& field) {
    if (!tuning_) return;

    // Rivals reindex in reverse grid order before the human. Even
    // unchanged cells must be removed and reinserted.
    const auto refresh = [&](std::size_t lane) {
        if (refresh_due(index_phases_[lane]))
            residents_.refresh(lane, field.rider(lane).frame().position);
    };
    const auto home = field.human_lane();
    for (auto lane = field.size(); lane-- > 0;)
        if (lane != home && field.active(lane)) refresh(lane);
    refresh(home);
}

SoloVoiceObserver::SoloVoiceObserver(const Installation& game, unsigned sound_phase)
    : tuning_(material_tuning(game)), clock_(sound_phase) {
    if (tuning_) cells_ = rider_sound_cells({});
}

void SoloVoiceObserver::observe(LiveRide& rider, glm::vec3 eye) {
    if (!tuning_ || !clock_.advance(true)) return;
    // A single rider needs neither leaf ordering nor a deduplicated roster.
    for (unsigned i = 0; i < cells_.count; ++i) {
        if (!sound_cell_order(cells_.ids[i], eye)) continue;
        observe_material(rider, contact_, *tuning_);
        return;
    }
}

void SoloVoiceObserver::moved(const LiveRide& rider) {
    if (tuning_ && refresh_due(index_phase_))
        cells_ = rider_sound_cells(rider.frame().position);
}
} // namespace boarder
