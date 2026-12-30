#pragma once
#include "movement.hpp"
#include "race_draw.hpp"
#include <cstdint>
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
struct QualifierDraw {
    std::uint32_t load_seed;
    unsigned sound_phase;
    unsigned runout_ticks;
    // v31 Time tapes stop at the crossing; later judged tapes include runout input.
    bool legacy_time = false;
    // v39 Trick and Exhibition advanced snow at unit rate, ignoring shot speed.
    bool legacy_trick = false;
    bool operator==(const QualifierDraw&) const = default;
};
struct RideIdentity {
    std::string edition, course, player, board, weather;
    std::optional<std::uint32_t> arcade_seed{};
    bool goofy = false;
    struct NetworkSeat { unsigned lane, players; };
    std::optional<NetworkSeat> network{};
    bool championship_race = false;
    std::optional<RaceDraw> race_draw{};
    bool time_qualifier = false;
    std::optional<QualifierDraw> qualifier_draw{};
    bool trick_qualifier = false;
    bool exhibition = false;
    bool championship_practice = false;
    // Recording only. Playback selects the wall behavior from the tape.
    bool pipe_assist = false;
};
enum class PipePlayback { current, legacy, assisted };

// Recordings must match the selection. Plain scripts are unversioned. Each event
// replaces the held input: stick and mouse are exclusive, neither means keyboard.
// Mouse pairs are sampled absolute counters, not motion deltas.
// A recorded launch draw must match the identity if supplied, or be accepted
// through draw or qualifier_draw, which receive the file's optional draws on success.
// On success, recorded distinguishes versioned recordings from plain scripts.
// Championship Practice also accepts unmarked v15 solo recordings (recorded, no qualifier_draw).
std::vector<RideCommand> read_ride_script(const std::filesystem::path& file, const RideIdentity& identity,
                                          std::optional<RaceDraw>* draw = nullptr, bool* recorded = nullptr,
                                          std::optional<QualifierDraw>* qualifier_draw = nullptr,
                                          PipePlayback* pipe = nullptr);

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
    RideRecorder(std::filesystem::path file, const RideIdentity& identity);
    // Record the effective input, including each individual return-to-track request.
    // Except for legacy Time, launches with a qualifier draw require every tick through runout.
    void record(unsigned tick, RideActions keys, bool recover);
    void reset(std::optional<RaceDraw> draw = {});
    // Judged events and Championship Practice start with zero runout; supply it on completion.
    void finish(unsigned runout_ticks = 0) const;

private:
    std::filesystem::path file_;
    RideIdentity identity_;
    std::vector<RideCommand> changes_;
    unsigned next_tick_ = 0;
};
} // namespace boarder
