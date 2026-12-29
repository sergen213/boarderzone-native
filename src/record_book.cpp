#include "record_book.hpp"
#include "live_ride.hpp"
#include "race_field.hpp"
#include "legacy_text.hpp"
#include "snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;

constexpr auto windows_score_literals = "windows-score-literals";

std::string local_date(bool timed) {
    const auto now = std::time(nullptr);
    std::tm today{};
    if (!localtime_r(&now, &today)) throw std::runtime_error("Cannot determine local score date");
    // B 45eef2 increments the month for times. B 43e0fb does not for scores.
    return std::to_string(1900 + today.tm_year) + '/' + std::to_string(today.tm_mon + int(timed)) + '/' +
           std::to_string(today.tm_mday);
}

std::string replay_key(const std::string& directory, int source) {
    return directory + "replays/replay_" + std::to_string(-source) + ".dat";
}

void normalize_conditions(std::string& conditions) {
    if (conditions.empty()) throw std::runtime_error("Missing record conditions");
    if (conditions[0] >= 'a' && conditions[0] <= 'z') conditions[0] -= 'a' - 'A';
}

std::vector<TimeRow> ranked_times(const fs::path& file, SaveLiteralMode mode = SaveLiteralMode::Windows) {
    auto times = read_times(file, mode);
    std::erase_if(times, [](const TimeRow& row) {
        for (const auto seconds : row.times)
            if (!(std::abs(seconds) < 10000000.f)) throw std::runtime_error("Score outside timer range");
        return !(row.times[0] < row.times[1] && row.times[1] < row.times[2]);
    });
    std::ranges::stable_sort(times, {}, [](const TimeRow& row) { return row.times[2]; });
    if (times.size() > loaded_time_limit) times.resize(loaded_time_limit);
    return times;
}

std::size_t insert_time(std::vector<TimeRow>& times, TimeRow row) {
    const auto place = std::ranges::upper_bound(times, row.times[2], {}, [](const TimeRow& r) { return r.times[2]; });
    const auto inserted = times.insert(place, std::move(row));
    return inserted - times.begin() + 1;
}

std::size_t preceding_ghosts(const std::vector<TimeRow>& times, std::size_t index) {
    return std::count_if(times.begin(), times.begin() + index, [](const TimeRow& row) { return row.has_replay; });
}

void require_file(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path))) throw std::runtime_error("Invalid record file: " + path.string());
}

fs::path saved_table(const fs::path& generation, const std::string& filename) {
    require_directory(generation);
    require_directory(generation / "Saved_Data");
    const auto file = generation / "Saved_Data" / filename;
    require_file(file);
    return file;
}

std::vector<TrickRow> ranked_scores(const fs::path& file, SaveLiteralMode mode = SaveLiteralMode::Windows) {
    auto scores = read_scores(file, mode);
    std::ranges::stable_sort(scores, std::greater{}, &TrickRow::total);
    return scores;
}
} // namespace

std::string score_filename(std::string_view directory) {
    constexpr std::string_view root = "data/levels/";
    if (!directory.starts_with(root) || !directory.ends_with('/') || std::ranges::count(directory, '/') != 5)
        throw std::runtime_error("Expected a mountain, event and difficulty for records");
    auto key = resource_key(directory.substr(root.size(), directory.size() - root.size() - 1));
    const auto event = std::string_view(key).substr(key.find('/') + 1);
    const bool timed = event.starts_with("tracks/");
    std::ranges::replace(key, '/', '_');
    return key + (timed ? "_high_times.txt" : "_high_scores.txt");
}

RecordBook::RecordBook(const Installation& game, std::string_view config, const fs::path& root)
    : directory_(course_content_directory(config)), filename_(score_filename(directory_)),
      timed_(course_mode(config) == CourseMode::Downhill) {
    const auto mode = course_mode(config);
    if (!timed_ && mode != CourseMode::BigAir && mode != CourseMode::Halfpipe)
        throw std::runtime_error("No records for this course type");
    game.require(config);
    fs::path file;
    auto literals = SaveLiteralMode::Windows;
    if (!root.empty()) {
        if (fs::exists(fs::symlink_status(root))) require_directory(root);
        folder_ = root / (game_edition(game) + "-" + filename_.substr(0, filename_.size() - 4));
        if (fs::exists(fs::symlink_status(folder_))) {
            revision_ = latest_revision(folder_);
            const auto current = snapshot_directory(folder_, revision_);
            file = saved_table(current, filename_);
            const auto marker = current / windows_score_literals;
            const auto marker_status = fs::symlink_status(marker);
            if (marker_status.type() == fs::file_type::not_found)
                literals = SaveLiteralMode::LegacyNative;
            else if (!fs::is_regular_file(marker_status))
                throw std::runtime_error("Invalid score literal marker: " + marker.string());
            if (timed_) {
                const auto manifest = current / "slots.json";
                require_file(manifest);
                if (fs::file_size(manifest) > 256) throw std::runtime_error("Oversized replay index");
                const auto slots = json::parse(std::ifstream(manifest));
                if (!slots.is_array() || slots.size() != slots_.size()) throw std::runtime_error("Invalid replay index");
                for (unsigned i = 0; i < slots_.size(); ++i) {
                    const auto& value = slots.at(i);
                    if (!value.is_number_integer() || value < -4 || value > revision_ || value > std::numeric_limits<int>::max())
                        throw std::runtime_error("Invalid replay slot");
                    slots_[i] = value.get<int>();
                }
            }
        }
    }
    if (file.empty()) {
        const auto original = game.files().find("saved_data/" + filename_);
        if (original == game.files().end()) return;
        file = original->second;
    }
    if (timed_) times_ = ranked_times(file, literals);
    else scores_ = ranked_scores(file, literals);
}

void RecordBook::reload_times_for_merge() {
    // US 45d97d / 45da6f and EU 45d84d / 45d93f re-open the named book.
    // The just-finished row retains live splits until the next merge, so
    // delayed ghost consent can still identify its recording exactly.
    if (has_live_result_)
        times_ = ranked_times(saved_table(snapshot_directory(folder_, revision_), filename_));
}

bool RecordBook::has_ghost(const Installation& game, unsigned slot) const {
    // A numbered entry need not have a readable DAT (419f15 / 41a2da).
    // Don't launch a comparison solely on the strength of a saved index.
    std::error_code error;
    const auto readable = [&](const fs::path& file) {
        return fs::is_regular_file(fs::symlink_status(file, error)) && std::ifstream(file, std::ios::binary).good();
    };
    const auto source = slots_.at(slot);
    if (source <= 0) {
        const auto original = game.files().find(replay_key(directory_, source));
        return original != game.files().end() && readable(original->second);
    }
    const auto generation = snapshot_directory(folder_, source);
    return fs::is_directory(fs::symlink_status(generation, error)) && readable(generation / "Player.dat");
}

fs::path RecordBook::ghost(const Installation& game, unsigned slot) const {
    const auto source = slots_.at(slot);
    if (source <= 0) return game.require(replay_key(directory_, source));
    const auto generation = snapshot_directory(folder_, source);
    require_directory(generation);
    const auto path = generation / "Player.dat";
    require_file(path);
    return path;
}

std::vector<TimeAttackRecord> RecordBook::clocks() const {
    std::vector<TimeAttackRecord> rows;
    rows.reserve(times_.size());
    for (const auto& row : times_) rows.push_back({row.times, row.has_replay});
    return rows;
}

json RecordBook::summary() const {
    json report{{"revision", revision_}, {"table", filename_}};
    auto& rows = report["records"] = json::array();
    unsigned slot = 0;
    for (const auto& row : times_) {
        auto& result = rows.emplace_back(json{{"rider", row.rider}, {"light", row.light}, {"date", row.date},
                                             {"times", row.times}});
        if (row.has_replay && slot < slots_.size()) result["slot"] = slot++;
    }
    for (const auto& row : scores_)
        rows.push_back({{"rider", row.rider}, {"light", row.light}, {"date", row.date},
                        {"components", row.components}, {"total", row.total()}});
    return report;
}

json RecordBook::finish_race(std::span<const RaceResult> results, std::size_t human_lane, std::string conditions) {
    const auto human = std::ranges::find(results, human_lane, &RaceResult::lane);
    if (!timed_ || folder_.empty() || human == results.end())
        throw std::runtime_error("Expected a classified race and a private time table");
    normalize_conditions(conditions);
    json result{{"table", filename_}, {"revision", revision_}};
    if (!human->eligible) result["eligible"] = false;

    // B 41939f / 42272f -> 45ef41: all eligible exact-name matches,
    // including synthesized rows. Eligible finishers are in ascending
    // order, so later insertions cannot displace the human, even on ties.
    bool submitted = false;
    const auto date = local_date(true);
    for (const auto& row : results) {
        if (!row.eligible || row.name != human->name) continue;
        if (!submitted) reload_times_for_merge();
        submitted = true;
        const auto place = insert_time(times_, {std::string(row.name), conditions, date, row.times});
        if (row.lane == human_lane) result["place"] = place;
    }
    if (submitted) publish(result);
    return result;
}

json RecordBook::finish(const LiveRide& ride, const std::string& name, std::string conditions, bool keep_ghost,
                        const RaceField* field) {
    const auto& frame = ride.frame();
    if (field) {
        if (keep_ghost || !frame.terminal() || &field->rider(field->human_lane()) != &ride)
            throw std::runtime_error("Expected a completed race with the local rider and no ghost");
        return finish_race(field->results(), field->human_lane(), std::move(conditions));
    }
    const auto times = timed_ ? ride.posted_times() : std::array<float, 3>{};
    const bool eligible = timed_ && eligible_race_time(times);
    // US 43e000 / EU 43dff0 admit the selected rider's score regardless of split validity.
    if (folder_.empty() || timed_ == frame.score.has_value() ||
        (timed_ && frame.phase != RacePhase::finished && !(frame.crossed_finish() && eligible)))
        throw std::runtime_error("Expected a completed event and a private record folder");
    normalize_conditions(conditions);
    json result{{"table", filename_}, {"revision", revision_}};
    std::size_t pending_replay_place = 0;
    if (timed_) {
        // B 426da0 -> 424a10 -> 4197a0 stages the host's latest posts, not
        // the crossing snapshot. Admission does not check split order.
        if (!eligible) {
            result["eligible"] = false;
            return result;
        }
        reload_times_for_merge();
        const auto place = insert_time(times_, {name, std::move(conditions), local_date(true), times});
        const auto slot = preceding_ghosts(times_, place - 1);
        result["place"] = place;
        result["replay_slot"] = slot;
        if (slot >= slots_.size()) keep_ghost = false; // Both hosts: 419a35–419a4f.
        else if (!keep_ghost) pending_replay_place = place;
    } else {
        // US 43ccde / EU 43ccce reload the named book before merging. A
        // restart in this view still holds the last result at live precision.
        if (has_live_result_)
            scores_ = ranked_scores(saved_table(snapshot_directory(folder_, revision_), filename_));
        TrickRow row{name, std::move(conditions), local_date(false), frame.score->components};
        const auto place = trick_score_place(scores_, row.total());
        scores_.insert(scores_.begin() + (place - 1), std::move(row));
        result["place"] = place;
    }
    publish(result, timed_ && keep_ghost ? &ride : nullptr);
    pending_replay_place_ = pending_replay_place;
    return result;
}

void RecordBook::keep_replay(const LiveRide& ride, json& entry) {
    if (!pending_replay_place_ || !ride.frame().crossed_finish() ||
        entry.at("revision") != revision_ || entry.at("table") != filename_ ||
        entry.at("place") != pending_replay_place_ || !entry.contains("replay_slot") || entry.contains("slot"))
        throw std::runtime_error("No current time-trial result to promote");
    publish(entry, &ride);
}

void RecordBook::publish(json& result, const LiveRide* recording) {
    TimeRow* score = nullptr;
    std::size_t slot = 0;
    if (recording) {
        const auto index = result.at("place").get<std::size_t>() - 1;
        score = &times_.at(index);
        if (score->has_replay || score->times != recording->posted_times())
            throw std::runtime_error("Time trial does not match this recording");
        slot = preceding_ghosts(times_, index);
        if (slot >= slots_.size() || result.at("replay_slot") != slot)
            throw std::runtime_error("Time trial did not qualify for this ghost slot");
        if (revision_ >= unsigned(std::numeric_limits<int>::max())) throw std::runtime_error("Too many ghosts");
    }

    fs::create_directories(folder_.parent_path());
    require_directory(folder_.parent_path());
    Snapshot next(folder_, revision_);
    write_new(next.directory() / windows_score_literals, "");
    if (score) {
        std::string bytes;
        std::string_view remaining(score->rider);
        while (!remaining.empty()) bytes += static_cast<char>(take_latin1_byte(remaining));
        recording->save_ghost(next.directory() / "Player.dat", bytes);
        auto slots = slots_;
        std::move_backward(slots.begin() + slot, slots.end() - 1, slots.end());
        slots[slot] = int(revision_ + 1);
        write_new(next.directory() / "slots.json", json(slots).dump());
        score->has_replay = true;
        try {
            write_new(next.saves() / filename_, encode_times(times_));
            revision_ = next.publish();
        } catch (...) {
            score->has_replay = false;
            throw;
        }
        slots_ = slots;
        result["slot"] = slot;
    } else {
        if (timed_) {
            write_new(next.directory() / "slots.json", json(slots_).dump());
            write_new(next.saves() / filename_, encode_times(times_));
        } else write_new(next.saves() / filename_, encode_scores(scores_));
        revision_ = next.publish();
    }
    has_live_result_ = true;
    pending_replay_place_ = 0;
    result["revision"] = revision_;
}
} // namespace boarder
