#pragma once
#include "live_ride.hpp"
#include "race_messages.hpp"
#include "remote_rider.hpp"
#include "replay_director.hpp"

namespace boarder {
// The lobby and local ride outlive the field. Lane assignments stay fixed for
// the whole match, including rematches and disconnected players.
class NetworkField {
public:
    NetworkField(const Installation& game, const LobbyState& lobby, LiveRide& local);
    void step(const FieldTick& input);
    void restart();
    unsigned tick() const { return tick_; } // next input, starting at zero
    unsigned rank() const;
    bool finished() const { return active_ == 0; }
    bool disconnected(unsigned lane) const;
    std::uint32_t checksum() const;
    std::size_t size() const { return lobby_.seats.size(); }
    const LobbyState& lobby() const { return lobby_; }
    LiveRide& rider(std::size_t lane) const;
    const RemoteRider& snapshot(std::size_t lane) const { return snapshots_.at(lane); }
    // Advance only the view's pose/effect caches. A disconnected lane retains its last publication.
    const RemoteRider& observe_presentation(std::size_t lane, const RecoveryView& view);
    nlohmann::json report() const;
private:
    const LobbyState& lobby_;
    LiveRide& local_;
    std::array<std::unique_ptr<LiveRide>, max_race_players> remote_;
    std::vector<RemoteRider> snapshots_;
    std::vector<LiveCamera> observers_;
    glm::vec3 goal_;
    float reference_speed_, max_slowdown_;
    void apply_handicaps();
    unsigned tick_ = 0, disconnected_ = 0, active_;
    unsigned lane_mask() const { return (1u << size()) - 1; }
    bool ahead(unsigned lane, unsigned other) const;
};
} // namespace boarder
