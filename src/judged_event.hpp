#pragma once
#include "camera_history.hpp"
#include "championship.hpp"
#include <nlohmann/json.hpp>

namespace boarder {
// A completed qualifying or Exhibition ride is judged before replay. Its results are reused for
// the starting grid or season points when the player leaves the ride.
struct JudgedEvent {
    Championship& session;
    Discipline discipline;
    bool qualifying = false;
    Qualification event{};
    nlohmann::json rows{};
    std::optional<std::uint32_t> time_placement{};
    CameraVelocityHistory time_observer{};

    void judge(const Installation& game, QualifyingResult human, bool quit = false);
    void settle(nlohmann::json& report);

    Qualifier qualifier() const {
        if (discipline == Discipline::Downhill) return Qualifier::Time;
        return discipline == Discipline::BigAir ? Qualifier::BigAir : Qualifier::Halfpipe;
    }
};
} // namespace boarder
