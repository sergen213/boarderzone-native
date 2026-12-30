#pragma once
#include "qualification.hpp"
#include "race_draw.hpp"
#include "snow_field.hpp"
#include <memory>

namespace boarder {
struct Championship;
struct RideTrack;
class LiveRide;
class JudgedRide;

// Only simulation data crosses the Club menu. Snow borrows the terrain in
// track, so destroy it first. The new race constructs its own riders and audio.
struct ClubStage {
    std::shared_ptr<const RideTrack> track;
    std::optional<SnowField> snow;
    glm::vec3 forward{};
    CameraVelocityHistory observer;
    // Replay weather can spend draws after the qualifying grid was decided.
    std::uint32_t shuffle_seed = 0;
    unsigned phase = 0;

    ClubStage() = default;
    ClubStage(const LiveRide& ride, JudgedRide& ride_clock);
    void capture(const LiveRide& ride, JudgedRide& ride_clock);
    RaceDraw draw(std::uint32_t route_seed);
};

// One per open Club. A retained launch is never inferred from a saved grid.
class ClubHandoff {
public:
    void clear() { stage_.reset(); }
    void published(const Installation& game, const fs::path& directory, const Championship& session,
                   std::unique_ptr<ClubStage> stage);
    void saved(unsigned previous_revision, const Championship& saved) noexcept;
    void skipped(const Championship& previous, const Championship& grid) noexcept;
    std::unique_ptr<ClubStage> consume(const Installation& game, const fs::path& directory,
                                       const Championship& session);
    // Take the unqualified candidate before Practice or Time draws new lighting.
    std::unique_ptr<ClubStage> consume_practice(const Installation& game, const fs::path& directory,
                                                const Championship& session);
private:
    std::unique_ptr<ClubStage> stage_;
    fs::path installation_, directory_;
    unsigned revision_ = 0;
    std::uint32_t seed_ = 0;
    std::string course_, lighting_;
    std::optional<Qualifier> qualifier_;
    bool cold_ = false;
    bool follows(const Championship& previous) const noexcept;
    std::unique_ptr<ClubStage> consume_matching(const Installation& game, const fs::path& directory,
                                                const Championship& session, bool qualified);
};
} // namespace boarder
