#pragma once
#include "installation.hpp"
#include "score_table.hpp"
#include "time_attack.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class LiveRide;
class RaceField;
struct RaceResult;
std::string score_filename(std::string_view directory);

// A course's record table and its five replay slots are published together.
// Positive slots reference a private generation, non-positive ones an original
// numbered DAT. No paths from metadata are followed.
class RecordBook {
public:
    RecordBook(const Installation& game, std::string_view config, const fs::path& root);
    bool has_ghost(const Installation& game, unsigned slot) const;
    std::span<const TimeRow> times() const { return times_; }
    std::span<const TrickRow> scores() const { return scores_; }
    fs::path ghost(const Installation& game, unsigned slot) const;
    std::vector<TimeAttackRecord> clocks() const;
    nlohmann::json summary() const;
    nlohmann::json finish(const LiveRide& ride, const std::string& name, std::string conditions, bool keep_ghost,
                          const RaceField* field = nullptr);
    // One publication for the classified field. Place refers only to the human lane.
    nlohmann::json finish_race(std::span<const RaceResult> results, std::size_t human_lane, std::string conditions);
    // Consent after the time has already been published. No second score.
    void keep_replay(const LiveRide& ride, nlohmann::json& entry);
private:
    fs::path folder_;
    std::string directory_, filename_;
    unsigned revision_ = 0;
    std::size_t pending_replay_place_ = 0;
    bool timed_;
    bool has_live_result_ = false;
    std::vector<TimeRow> times_;
    std::vector<TrickRow> scores_;
    std::array<int, 5> slots_{0, -1, -2, -3, -4};
    void reload_times_for_merge();
    void publish(nlohmann::json& entry, const LiveRide* recording = nullptr);
};
} // namespace boarder
