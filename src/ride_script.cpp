#include "ride_script.hpp"
#include "race_link.hpp"
#include "simulation_clock.hpp"
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace boarder {
namespace fs = std::filesystem;
namespace {
using nlohmann::json;
constexpr unsigned max_tick = 1'000'000;
constexpr std::size_t command_buffer = 512, header_buffer = 4096;
constexpr unsigned tick_hz = std::chrono::seconds{1} / SimulationClock::tick;
// Network recordings follow the protocol's simulation version.
constexpr unsigned solo_simulation = 12, field_simulation = 22;

struct Action {
    std::string_view name;
    bool RideActions::*key;
};
constexpr Action actions[]{
    {"left", &RideActions::left}, {"right", &RideActions::right},
    {"forward", &RideActions::forward}, {"backward", &RideActions::backward},
    {"cant", &RideActions::cant}, {"jump", &RideActions::jump}, {"trick", &RideActions::trick}
};

json parse_row(std::string_view line, std::size_t number) {
    const auto invalid = [number] {
        return std::runtime_error("Invalid ride script object at line " + std::to_string(number));
    };
    if (line.contains('\0')) throw invalid();
    // Both record types are flat. Count keys before the parser merges duplicates.
    unsigned fields = 0;
    auto row = json::parse(line, [&](int, json::parse_event_t event, json&) {
        if (event == json::parse_event_t::key) ++fields;
        return true;
    }, false);
    if (!row.is_object() || fields != row.size()) throw invalid();
    return row;
}

void check_identity(const RideIdentity& id) {
    if (id.championship_race && (id.arcade_seed || id.network))
        throw std::runtime_error("Conflicting race modes for ride recording");
    if (id.network && (id.arcade_seed || id.network->players < 2 || id.network->players > max_race_players ||
                       id.network->lane >= id.network->players))
        throw std::runtime_error("Invalid network seat for ride recording");
    for (const auto* name : {&id.edition, &id.course, &id.player, &id.board, &id.weather}) {
        if (name->empty() || name->contains('\0') || name->starts_with('/') || name->starts_with('\\') ||
            (name->size() > 1 && (*name)[1] == ':'))
            throw std::runtime_error("Ride recording requires names or game-relative identifiers");
    }
}

struct RecordingHeader {
    unsigned version, ticks;
    std::size_t events;
};

unsigned recording_version(std::span<const RideCommand> commands) {
    unsigned version = 1;
    for (const auto& command : commands) {
        if (command.keys.mouse) return 3;
        if (command.keys.stick) version = 2;
    }
    return version;
}

json header(const RideIdentity& id, RecordingHeader recording) {
    const bool opponents = id.arcade_seed || id.championship_race;
    const auto simulation = id.network ? race_protocol : opponents ? field_simulation : solo_simulation;
    json metadata{{"format", "boarderzone-ride"}, {"version", recording.version},
                  {"simulation_version", simulation},
                  {"tick_hz", tick_hz}, {"edition", id.edition}, {"course", id.course}, {"player", id.player},
                  {"board", id.board}, {"weather", id.weather}, {"ticks", recording.ticks}, {"events", recording.events}};
    if (id.arcade_seed) metadata["arcade_seed"] = *id.arcade_seed;
    if (id.championship_race) metadata["championship_race"] = true;
    if (id.network) {
        metadata["network_lane"] = id.network->lane;
        metadata["network_players"] = id.network->players;
    }
    if (id.goofy) metadata["goofy"] = true;
    return metadata;
}

RecordingHeader parse_header(const json& row, const RideIdentity& id) {
    check_identity(id);
    const auto unsigned_field = [&](const char* key, unsigned limit) {
        const auto it = row.find(key);
        if (it == row.end() || !it->is_number_unsigned() || *it > limit)
            throw std::runtime_error(std::string("Invalid ride recording field: ") + key);
        return it->get<unsigned>();
    };
    const auto version = unsigned_field("version", 3);
    if (!version) throw std::runtime_error("Invalid ride recording version");
    const auto ticks = unsigned_field("ticks", max_tick + 1);
    const RecordingHeader recording{version, ticks, unsigned_field("events", ticks)};
    const auto expected = header(id, recording);
    for (const auto& [key, value] : expected.items()) {
        const auto it = row.find(key);
        // JSON numeric equality alone also accepts 1.0 in place of an integer version.
        if (it == row.end() || it->type() != value.type() || *it != value)
            throw std::runtime_error("Missing or incompatible ride recording field: " + key);
    }
    if (row.size() != expected.size()) throw std::runtime_error("Unexpected ride recording fields");
    return recording;
}

RideCommand parse_command(const json& row, unsigned next_tick, unsigned end_tick, std::size_t number) {
    const auto invalid = [number] {
        return std::runtime_error("Invalid input or out-of-order tick at ride event " + std::to_string(number));
    };
    const auto stick = row.find("stick");
    const auto mouse = row.find("mouse");
    const bool has_axes = stick != row.end() || mouse != row.end();
    if (row.size() != (has_axes ? 3u : 2u) || !row.contains("tick") || !row.contains("keys"))
        throw invalid();
    const auto& tick = row.at("tick");
    const auto& keys = row.at("keys");
    if (!tick.is_number_unsigned() || tick < next_tick || tick >= end_tick || !keys.is_array()) throw invalid();

    RideCommand command{tick.get<unsigned>(), {}, false};
    for (const auto& key : keys) {
        if (!key.is_string()) throw invalid();
        const std::string_view name = key.get_ref<const std::string&>();
        if (name == "recover") {
            command.recover = true;
            continue;
        }
        const auto action = std::ranges::find(actions, name, &Action::name);
        if (action == std::end(actions)) throw std::runtime_error("Unknown ride action: " + key.dump());
        command.keys.*(action->key) = true;
    }
    if (stick != row.end()) {
        if (!stick->is_array() || stick->size() != 2) throw invalid();
        const auto axis = [&](const json& value) {
            // Check unsigned samples before narrowing: UINT64_MAX must not become -1.
            if (value.is_number_unsigned()) {
                if (value > 32767u) throw invalid();
            } else if (!value.is_number_integer() || value < -32768 || value > 32767) {
                throw invalid();
            }
            return value.get<std::int16_t>();
        };
        command.keys.stick = StickAxes{axis(stick->at(0)), axis(stick->at(1))};
    } else if (mouse != row.end()) {
        if (!mouse->is_array() || mouse->size() != 2) throw invalid();
        const auto counter = [&](const json& value) {
            if (!value.is_number_unsigned() || value > MouseAxes::maximum) throw invalid();
            return value.get<std::uint16_t>();
        };
        command.keys.mouse = MouseAxes{counter(mouse->at(0)), counter(mouse->at(1))};
    }
    if (!command.keys.valid()) throw invalid();
    return command;
}

void write_command(std::ostream& output, const RideCommand& command) {
    output << R"({"tick":)" << std::to_string(command.tick) << R"(,"keys":[)";
    bool first = true;
    const auto append = [&](std::string_view name) {
        if (!first) output << ',';
        output << '"' << name << '"';
        first = false;
    };
    for (const auto& action : actions)
        if (command.keys.*action.key) append(action.name);
    if (command.recover) append("recover");
    output << ']';
    if (const auto& stick = command.keys.stick)
        output << R"(,"stick":[)" << std::to_string(stick->x) << ',' << std::to_string(stick->y) << ']';
    if (const auto& mouse = command.keys.mouse)
        output << R"(,"mouse":[)" << std::to_string(mouse->x) << ',' << std::to_string(mouse->y) << ']';
    output << "}\n";
}
} // namespace

std::vector<RideCommand> read_ride_script(const fs::path& file, const RideIdentity& identity) {
    if (file.native().contains('\0') || !fs::is_regular_file(fs::symlink_status(file)))
        throw std::runtime_error("Expected a regular ride script: " + file.string());
    std::ifstream stream(file, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open ride script: " + file.string());
    std::vector<RideCommand> changes;
    std::optional<RecordingHeader> recording;
    char line[header_buffer];
    std::size_t number = 0;
    while (stream.getline(line, number ? command_buffer : header_buffer)) {
        // A final line without a newline is valid. Otherwise gcount includes the delimiter.
        const auto length = std::size_t(stream.gcount()) - !stream.eof();
        const auto row = parse_row({line, length}, ++number);
        if (number == 1 && !row.contains("tick")) {
            recording = parse_header(row, identity);
            continue;
        }
        if (length >= command_buffer) throw std::runtime_error("Oversized ride event");
        if (recording && changes.size() >= recording->events)
            throw std::runtime_error("Extra events in ride recording");
        const unsigned next_tick = changes.empty() ? 0 : changes.back().tick + 1;
        const unsigned end_tick = recording ? recording->ticks : max_tick + 1;
        changes.push_back(parse_command(row, next_tick, end_tick, changes.size() + 1));
    }
    if (!stream.eof() || stream.bad() || !number)
        throw std::runtime_error("Empty, unreadable or oversized ride script: " + file.string());
    if (recording && changes.size() != recording->events) throw std::runtime_error("Truncated ride recording");
    if (recording && recording->version != recording_version(changes))
        throw std::runtime_error("Ride recording version does not match the recorded input devices");
    // An empty span means live input, not a recording with no changes.
    if (changes.empty()) changes.push_back({});
    return changes;
}

void RideScriptCursor::apply(unsigned tick, RideActions& keys, bool& recover) {
    if (commands_.empty()) return;
    while (next_ < commands_.size() && commands_[next_].tick <= tick) {
        const auto& command = commands_[next_++];
        held_ = command.keys;
        if (command.tick == tick) recover |= command.recover;
    }
    keys = held_;
}

void RideScriptCursor::reset() {
    next_ = 0;
    held_ = {};
}

RideRecorder::RideRecorder(fs::path file, const RideIdentity& identity)
    : file_(std::move(file)), identity_(identity) {
    check_identity(identity_);
    if (!file_.has_filename() || file_.native().contains('\0') || fs::exists(fs::symlink_status(file_)) ||
        (file_.has_parent_path() && !fs::is_directory(file_.parent_path())))
        throw std::runtime_error("Select a new ride recording filename: " + file_.string());
}

void RideRecorder::record(unsigned tick, RideActions keys, bool recover) {
    if (tick < next_tick_ || tick > max_tick)
        throw std::runtime_error("Ride recording requires increasing ticks from 0 to " + std::to_string(max_tick));
    if (!keys.valid()) throw std::runtime_error("Cannot record mixed input devices or invalid axis values");
    if (recover || (changes_.empty() ? keys != RideActions{} : keys != changes_.back().keys))
        changes_.push_back({tick, keys, recover});
    next_tick_ = tick + 1;
}

void RideRecorder::reset() {
    changes_.clear();
    next_tick_ = 0;
}

void RideRecorder::finish() const {
    const auto metadata = header(identity_, {recording_version(changes_), next_tick_, changes_.size()}).dump();
    if (metadata.size() >= header_buffer) throw std::runtime_error("Ride recording names are too long");
    std::ofstream output(file_, std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create new ride recording: " + file_.string());
    output << metadata << '\n';
    for (const auto& command : changes_) write_command(output, command);
    output.close();
    if (!output) throw std::runtime_error("Failed writing ride recording: " + file_.string());
}
} // namespace boarder
