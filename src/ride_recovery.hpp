#pragma once
#include "downhill.hpp"
#include "ground_spline.hpp"

#include <optional>
#include <span>
#include <vector>

namespace boarder {
// Shared by riders on one course. Safety fences are cubic B-splines, not the
// visible fence panels, AI routes or replay samples.
class RecoveryPath {
public:
    RecoveryPath(std::vector<glm::vec3> points, float scale);

private:
    friend class RideRecovery;
    GroundSpline spline_;
    float left_, right_, near_, far_;
    bool contains(glm::vec3 position) const;
};
std::vector<RecoveryPath> read_recovery_paths(const Installation& game, std::string_view course);

enum class RecoveryCause { fall, manual };

class RideRecovery {
public:
    explicit RideRecovery(RideSpawn start);

    // Once per completed player update, including falls. Use the live player
    // position at t=1, never an interpolated display or camera position. Keep
    // the same course paths in authored order for the lifetime of the rider.
    void observe(std::span<const RecoveryPath> paths, glm::vec3 position);

    // The dispatcher owns the state/animation gates and fall clock; the game
    // owns Return to track. Consume one request before the next physics step.
    // Only physics is restarted here, not controls or animation playback.
    void queue(RecoveryCause cause);
    bool apply(DownhillState& ride, const HeightField& terrain, RideStartTuning tuning, bool reversed);

private:
    RideSpawn marker_;
    bool has_marker_ = false;
    unsigned phase_ = 0;
    std::optional<std::size_t> path_;
    std::optional<RecoveryCause> pending_;
};
} // namespace boarder
