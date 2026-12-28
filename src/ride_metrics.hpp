#pragma once
#include <array>
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// One update per simulated movement tick, never per displayed frame.
class RideMetrics {
public:
    void resume(glm::vec3 position);
    void observe(unsigned tick, glm::vec3 position, float speed, bool grounded, bool steering,
                 bool braking, bool transfer);
    nlohmann::json report() const;

private:
    static constexpr std::array thresholds{5, 10, 20, 30, 40, 50};
    std::array<unsigned, thresholds.size()> reached_{};
    unsigned first_ = 0, peak_tick_ = 0;
    double distance_ = 0;
    float peak_ = 0;
    glm::vec3 previous_{};
    bool grounded_ = false, transferred_ = false;
    struct Point { glm::vec3 position; float speed; };
    static constexpr unsigned span = 50;
    std::array<Point, span> history_{};
    unsigned turning_ = 0, turn_end_ = 0;
    double radius_ = 0;
    float entry_speed_ = 0, exit_speed_ = 0;
    struct Flight {
        unsigned start = 0, end = 0;
        double distance = 0;
        float landing_speed = 0;
        bool charged = false;
    } airborne_, longest_, jump_;
    glm::vec3 launch_{};
    unsigned flights_ = 0, brake_start_ = 0, quiet_ = 0, stop_confirmed_ = 0;
    float previous_speed_ = 0;
    double brake_origin_ = 0, stop_distance_ = 0;
};
} // namespace boarder
