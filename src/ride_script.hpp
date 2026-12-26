#pragma once
#include "movement.hpp"
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace boarder {
struct RideCommand {
    unsigned tick;
    RideActions keys;
    bool recover;
};
struct RideIdentity {
    std::string edition, course, player, board, weather;
    std::optional<std::uint32_t> arcade_seed{};
    bool goofy = false;
    struct NetworkSeat { unsigned lane, players; };
    std::optional<NetworkSeat> network{};
    bool championship_race = false;
};

// Recordings must match the selection. Plain scripts are unversioned. Each event
// replaces the held input: stick and mouse are exclusive, neither means keyboard.
// Mouse pairs are sampled absolute counters, not motion deltas.
std::vector<RideCommand> read_ride_script(const std::filesystem::path& file, const RideIdentity& identity);

// The script must outlive the cursor. Apply before each simulation step.
class RideScriptCursor {
public:
    explicit RideScriptCursor(std::span<const RideCommand> commands) : commands_(commands) {}
    void apply(unsigned tick, RideActions& keys, bool& recover);
    void reset();

private:
    std::span<const RideCommand> commands_;
    std::size_t next_ = 0;
    RideActions held_{};
};

class RideRecorder {
public:
    RideRecorder() = default; // In-memory result playback, without an output file.
    std::span<const RideCommand> commands() const { return changes_; }
    RideRecorder(std::filesystem::path file, const RideIdentity& identity);
    // Record the effective input, including each individual return-to-track request.
    void record(unsigned tick, RideActions keys, bool recover);
    void reset();
    void finish() const;

private:
    std::filesystem::path file_;
    RideIdentity identity_;
    std::vector<RideCommand> changes_;
    unsigned next_tick_ = 0;
};
} // namespace boarder
