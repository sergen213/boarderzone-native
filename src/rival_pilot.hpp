#pragma once
#include "path_summary.hpp"
#include "rival.hpp"
#include "trajectory.hpp"

namespace boarder {
struct RecoveryView {
    glm::vec3 eye{}, forward{0, 0, 1};
    float depth = 200;
    bool protects(glm::vec3 rider) const;
    bool shows_rival(glm::vec3 rider) const;
    bool in_cone(glm::vec3 rider, float radius = 2.5f) const;
};

// One numbered path per grid, not per rider. Keep the file parameters
// intact so restarting the field does not need to reopen the route.
struct RivalPath {
    unsigned number;
    Trajectory track;
    std::vector<float> parameters;
    PathStatistics statistics;
    // A pilot still on course can overwrite the shared clock but not this result.
    std::optional<PathStatistics> published;

    RivalPath(const Installation& game, std::string_view config, unsigned route, PathStatistics initial = {});
    void restart();

private:
    PathStatistics initial_;
};

class RivalPilot {
public:
    RivalPilot(const Installation& game, RivalPath& path);
    void restart(RivalPath& path);
    // G 1012a330: checked after drive, even on a visible blink frame.
    bool can_collide() const { return !crowded_ && cooldown_ == 0; }
    RivalCommand drive(const HeightField& terrain, const RivalFrame& rider,
                       std::span<const RivalFrame> others, const RecoveryView& view, std::uint32_t& seed,
                       float elapsed);

private:
    RivalPath* path_;
    EvasionTuning evasion_;
    float speed_fudge_, max_bend_, small_deviation_, large_deviation_, slant_, jump_init_;
    RivalCommand command_;
    std::size_t cursor_, jump_;
    unsigned stalls_, cooldown_, blink_phase_;
    bool trick_chosen_, simplify_next_, crowded_;

    std::size_t next_jump(std::size_t from) const;
    void recover(const HeightField& terrain, glm::vec3 position);
    float steer(const HeightField& terrain, const RivalFrame& rider, glm::vec3 aim, glm::vec3 offset);
};
} // namespace boarder
