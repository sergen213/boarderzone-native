#include "club_stage.hpp"
#include "championship.hpp"
#include "judged_ride.hpp"
#include "live_ride.hpp"
#include <utility>

namespace boarder {
ClubStage::ClubStage(const LiveRide& ride, JudgedRide& ride_clock) {
    capture(ride, ride_clock);
}

void ClubStage::capture(const LiveRide& ride, JudgedRide& ride_clock) {
    snow.reset(); // Release the old terrain borrower before replacing its track.
    track = ride.retain_track();
    if (auto weather = ride_clock.take_snow()) snow.emplace(std::move(*weather));
    forward = ride_clock.observer_pose().forward;
    observer = ride_clock.observer_history();
    shuffle_seed = ride_clock.random_state();
    phase = ride_clock.sound_phase();
}

RaceDraw ClubStage::draw(std::uint32_t route_seed) {
    return {route_seed, 0, std::move(observer), phase};
}

void ClubHandoff::published(const Installation& game, const fs::path& directory, const Championship& session,
                                std::unique_ptr<ClubStage> stage) {
    installation_ = game.base_root();
    directory_ = directory;
    revision_ = session.revision;
    seed_ = session.seed;
    course_ = session.course();
    lighting_ = session.lighting;
    qualifier_ = session.qualifier;
    cold_ = session.cold_race;
    stage_ = std::move(stage);
}

bool ClubHandoff::follows(const Championship& previous) const noexcept {
    return stage_ && !qualifier_ && !previous.qualifier && previous.revision == revision_ && previous.seed == seed_;
}

void ClubHandoff::saved(unsigned previous_revision, const Championship& saved) noexcept {
    // B 41dca2 -> 425b02: neither Save nor changing boards unloads the course.
    if (stage_ && !qualifier_ && !saved.qualifier && previous_revision == revision_ && saved.seed == seed_)
        revision_ = saved.revision;
    else clear();
}

void ClubHandoff::skipped(const Championship& previous, const Championship& grid) noexcept {
    if (!follows(previous) || grid.qualifier != Qualifier::Skip || !grid.cold_race) {
        clear();
        return;
    }
    // The grid is already on disk as a cold retry point. Only this particular
    // transition, not a later reload of that generation, carries the scene.
    revision_ = grid.revision;
    seed_ = grid.seed;
    qualifier_ = grid.qualifier;
    cold_ = true;
}

std::unique_ptr<ClubStage> ClubHandoff::consume(const Installation& game, const fs::path& directory,
                                                const Championship& session) {
    return consume_matching(game, directory, session, true);
}

std::unique_ptr<ClubStage> ClubHandoff::consume_practice(const Installation& game, const fs::path& directory,
                                                         const Championship& session) {
    return consume_matching(game, directory, session, false);
}

std::unique_ptr<ClubStage> ClubHandoff::consume_matching(const Installation& game, const fs::path& directory,
                                                         const Championship& session, bool qualified) {
    auto stage = std::move(stage_);
    if (!stage || qualifier_.has_value() != qualified || session.qualifier != qualifier_ ||
        session.cold_race != cold_ ||
        session.revision != revision_ || session.seed != seed_ || session.lighting != lighting_ ||
        directory != directory_ || game.base_root() != installation_ || session.course() != course_)
        return {};
    return stage;
}
} // namespace boarder
