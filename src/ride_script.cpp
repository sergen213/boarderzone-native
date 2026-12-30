#include "ride_script.hpp"
#include "camera_history_json.hpp"
#include "race_link.hpp"
#include "ride_audio.hpp"
#include "simulation_clock.hpp"
#include <algorithm>
#include <fstream>
#include <limits>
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
constexpr unsigned solo_simulation = 15, arcade_simulation = 29, championship_simulation = 30;
constexpr unsigned legacy_time_simulation = 31, cold_championship_simulation = 32;
constexpr unsigned indexed_arcade_simulation = 33, indexed_championship_simulation = 34;
constexpr unsigned indexed_cold_championship_simulation = 35;
constexpr unsigned reference_arcade_simulation = 36, reference_championship_simulation = 37;
constexpr unsigned reference_cold_championship_simulation = 38, legacy_trick_simulation = 39;
constexpr unsigned time_simulation = 40, judged_trick_simulation = 41, practice_simulation = 42;
constexpr unsigned assisted_solo_simulation = 43, assisted_trick_simulation = 44;
constexpr unsigned max_qualifier_runout = 321, max_sound_index_phase = 3;
constexpr char qualifier_seed[] = "qualifier_load_seed";
constexpr char qualifier_phase[] = "qualifier_sound_phase", qualifier_runout[] = "qualifier_runout_ticks";
constexpr char draw_seed[] = "race_draw_seed", draw_guard[] = "race_draw_last_unranked";
constexpr char draw_sound_phase[] = "race_draw_sound_phase", draw_load_seed[] = "race_load_seed";
constexpr char draw_sound_indices[] = "race_sound_indices";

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

const char* launch_mode(const RideIdentity& id) {
    if (id.time_qualifier) return "time_qualifier";
    if (id.trick_qualifier) return "trick_qualifier";
    if (id.exhibition) return "exhibition";
    if (id.championship_practice) return "championship_practice";
    return nullptr;
}

void check_pipe_assist(const RideIdentity& id, const std::optional<QualifierDraw>& qualifier) {
    if (id.time_qualifier || id.championship_practice || id.network || id.arcade_seed ||
        id.championship_race || (qualifier && qualifier->legacy_trick))
        throw std::runtime_error("Pipe assistance requires solo or shot-rate Trick or Exhibition");
}

unsigned simulation_version(const RideIdentity& id, const std::optional<RaceDraw>& draw,
                            const std::optional<QualifierDraw>& qualifier, bool assisted) {
    if (assisted) {
        check_pipe_assist(id, qualifier);
        return id.trick_qualifier || id.exhibition ? assisted_trick_simulation : assisted_solo_simulation;
    }
    if (id.time_qualifier) return qualifier->legacy_time ? legacy_time_simulation : time_simulation;
    if (id.trick_qualifier || id.exhibition)
        return qualifier->legacy_trick ? legacy_trick_simulation : judged_trick_simulation;
    if (id.championship_practice) return qualifier ? practice_simulation : solo_simulation;
    if (id.network) return race_protocol;
    const bool reference = draw && draw->speech_clock == SpeechClock::reference;
    const bool indexed = draw && draw->sound_indices != SoundIndexPhases{};
    if (id.championship_race) {
        if (draw && draw->load_seed)
            return reference ? reference_cold_championship_simulation :
                   indexed ? indexed_cold_championship_simulation : cold_championship_simulation;
        return reference ? reference_championship_simulation :
               indexed ? indexed_championship_simulation : championship_simulation;
    }
    if (id.arcade_seed)
        return reference ? reference_arcade_simulation : indexed ? indexed_arcade_simulation : arcade_simulation;
    return solo_simulation;
}

void check_draw(const RideIdentity& id, const std::optional<RaceDraw>& draw) {
    if (id.championship_race && !draw)
        throw std::runtime_error("Championship recordings require the pre-route race launch draw");
    if (draw && !id.arcade_seed && !id.championship_race)
        throw std::runtime_error("A launch draw requires an Arcade or Championship race");
    if (draw && draw->load_seed && !id.championship_race)
        throw std::runtime_error("A race load seed requires a Championship race");
    if (draw && draw->sound_phase >= RideAudioClock::calls_per_dispatch)
        throw std::runtime_error(std::string("Invalid ride recording field: ") + draw_sound_phase);
    if (draw && std::ranges::any_of(draw->sound_indices, [](auto phase) { return phase > max_sound_index_phase; }))
        throw std::runtime_error(std::string("Invalid ride recording field: ") + draw_sound_indices);
}

void check_identity(const RideIdentity& id) {
    const auto modes = int(id.time_qualifier) + int(id.trick_qualifier) + int(id.exhibition) +
                       int(id.championship_practice);
    if (modes > 1 || (modes && (id.arcade_seed || id.network || id.championship_race || id.race_draw)))
        throw std::runtime_error("Conflicting launch modes for ride recording");
    if (id.qualifier_draw && !modes)
        throw std::runtime_error("A qualifier launch draw requires a judged event or Championship Practice");
    if (id.qualifier_draw && id.qualifier_draw->legacy_time && !id.time_qualifier)
        throw std::runtime_error("Legacy Time recordings require a Time qualifier");
    if (id.qualifier_draw && id.qualifier_draw->legacy_trick && !id.trick_qualifier && !id.exhibition)
        throw std::runtime_error("Legacy trick recordings require a Trick qualifier or Exhibition");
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
    std::optional<RaceDraw> draw;
    std::optional<QualifierDraw> qualifier;
    PipePlayback pipe;
};

unsigned recording_version(std::span<const RideCommand> commands) {
    unsigned version = 1;
    for (const auto& command : commands) {
        if (command.keys.mouse) return 3;
        if (command.keys.stick) version = 2;
    }
    return version;
}

// The launch mode marker is serialized separately as the first field.
json header_fields(const RideIdentity& id, const RecordingHeader& recording) {
    const auto simulation = simulation_version(id, recording.draw, recording.qualifier,
                                               recording.pipe == PipePlayback::assisted);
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
    if (recording.qualifier) {
        // Every nonempty runout needs a preceding crossing. Only v31
        // excludes the subsequent dispatches from the recorded tick count.
        const auto runout = recording.qualifier->runout_ticks;
        const auto recorded_runout = recording.qualifier->legacy_time ? 0u : runout;
        if (runout && recorded_runout >= recording.ticks)
            throw std::runtime_error("Ride recording has no crossing tick before its runout");
        metadata[qualifier_seed] = recording.qualifier->load_seed;
        metadata[qualifier_phase] = recording.qualifier->sound_phase;
        metadata[qualifier_runout] = runout;
    }
    if (recording.draw) {
        metadata[draw_seed] = recording.draw->seed;
        metadata[draw_guard] = recording.draw->last_unranked;
        if (recording.draw->sound_phase) metadata[draw_sound_phase] = recording.draw->sound_phase;
        if (recording.draw->load_seed) metadata[draw_load_seed] = *recording.draw->load_seed;
        if (recording.draw->speech_clock == SpeechClock::reference ||
            recording.draw->sound_indices != SoundIndexPhases{})
            metadata[draw_sound_indices] = recording.draw->sound_indices;
        write_camera_history(metadata, recording.draw->observer);
    }
    return metadata;
}

RecordingHeader parse_header(const json& row, const RideIdentity& id, bool read_draw, bool read_qualifier) {
    check_identity(id);
    const auto unsigned_field = [&](const char* key, auto limit) {
        const auto it = row.find(key);
        if (it == row.end() || !it->is_number_unsigned() || *it > limit)
            throw std::runtime_error(std::string("Invalid ride recording field: ") + key);
        return it->get<decltype(limit)>();
    };
    const auto version = unsigned_field("version", 3u);
    if (!version) throw std::runtime_error("Invalid ride recording version");
    const auto simulation = unsigned_field("simulation_version", std::numeric_limits<unsigned>::max());
    // Practice used to record ordinary solo tapes. Exact header comparison below
    // still excludes any mode marker or draw fields on that legacy path.
    const bool legacy_practice = id.championship_practice && simulation == solo_simulation;
    const auto* mode = legacy_practice ? nullptr : launch_mode(id);
    if (mode) {
        const auto marker = row.find(mode);
        if (marker == row.end() || !marker->is_boolean() || !marker->get<bool>())
            throw std::runtime_error(std::string("Incompatible ride recording mode: expected ") + mode);
    }
    const auto ticks = unsigned_field("ticks", max_tick + 1);
    std::optional<RaceDraw> draw;
    if (row.contains(draw_seed) || row.contains(draw_guard) || row.contains(draw_sound_phase) ||
        row.contains(draw_load_seed) || row.contains(draw_sound_indices)) {
        draw = RaceDraw{unsigned_field(draw_seed, std::numeric_limits<std::uint32_t>::max()),
                        unsigned_field(draw_guard, std::numeric_limits<unsigned>::max())};
        // Exact header equality below checks the inferred clock against the mode,
        // load seed and required phase encoding. Omitted legacy phases are zero.
        const bool reference = id.arcade_seed ? simulation == reference_arcade_simulation :
            id.championship_race && (simulation == reference_championship_simulation ||
                                     simulation == reference_cold_championship_simulation);
        draw->speech_clock = reference ? SpeechClock::reference : SpeechClock::steady;
        auto& indices = draw->sound_indices;
        indices = {};
        if (const auto phases = row.find(draw_sound_indices); phases != row.end()) {
            const auto invalid = [] {
                return std::runtime_error(std::string("Invalid ride recording field: ") + draw_sound_indices);
            };
            if (!phases->is_array() || phases->size() != indices.size()) throw invalid();
            for (std::size_t lane = 0; lane < indices.size(); ++lane) {
                const auto& phase = (*phases)[lane];
                if (!phase.is_number_unsigned() || phase > max_sound_index_phase) throw invalid();
                indices[lane] = phase.get<unsigned char>();
            }
        }
        if (row.contains(draw_load_seed))
            draw->load_seed = unsigned_field(draw_load_seed, std::numeric_limits<std::uint32_t>::max());
        if (row.contains(draw_sound_phase))
            draw->sound_phase = unsigned_field(draw_sound_phase, std::numeric_limits<unsigned>::max());
        draw->observer = read_camera_history(row);
    }
    check_draw(id, draw);
    if (draw && !read_draw && !id.race_draw)
        throw std::runtime_error("Playback must use the recorded race launch draw");
    if (id.race_draw && id.race_draw != draw)
        throw std::runtime_error("Incompatible race launch draw for ride recording");
    std::optional<QualifierDraw> qualifier;
    if (mode) {
        qualifier = QualifierDraw{unsigned_field(qualifier_seed, std::numeric_limits<std::uint32_t>::max()),
                                 unsigned_field(qualifier_phase, RideAudioClock::calls_per_dispatch - 1),
                                 unsigned_field(qualifier_runout, max_qualifier_runout),
                                 id.time_qualifier && simulation == legacy_time_simulation,
                                 (id.trick_qualifier || id.exhibition) && simulation == legacy_trick_simulation};
        if (!read_qualifier && !id.qualifier_draw)
            throw std::runtime_error("Playback must use the recorded qualifier launch draw");
    }
    if (id.qualifier_draw && id.qualifier_draw != qualifier)
        throw std::runtime_error("Incompatible qualifier launch draw for ride recording");
    PipePlayback pipe = PipePlayback::current;
    if (simulation == assisted_solo_simulation || simulation == assisted_trick_simulation)
        pipe = PipePlayback::assisted;
    else if (simulation == solo_simulation || simulation == legacy_trick_simulation ||
             simulation == judged_trick_simulation)
        pipe = PipePlayback::legacy;
    RecordingHeader recording{version, ticks, unsigned_field("events", ticks), std::move(draw), qualifier, pipe};
    const auto expected = header_fields(id, recording);
    for (const auto& [key, value] : expected.items()) {
        const auto it = row.find(key);
        // JSON numeric equality alone also accepts 1.0 in place of an integer version.
        if (it == row.end() || it->type() != value.type() || *it != value)
            throw std::runtime_error("Missing or incompatible ride recording field: " + key);
    }
    if (row.size() != expected.size() + (mode != nullptr))
        throw std::runtime_error("Unexpected ride recording fields");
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

std::vector<RideCommand> read_ride_script(const fs::path& file, const RideIdentity& identity,
                                          std::optional<RaceDraw>* draw, bool* recorded,
                                          std::optional<QualifierDraw>* qualifier_draw, PipePlayback* pipe) {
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
            recording = parse_header(row, identity, draw != nullptr, qualifier_draw != nullptr);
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
    if (draw) *draw = recording ? std::move(recording->draw) : std::nullopt;
    if (recorded) *recorded = recording.has_value();
    if (qualifier_draw) *qualifier_draw = recording ? recording->qualifier : std::nullopt;
    if (pipe) *pipe = recording ? recording->pipe : PipePlayback::current;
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
    check_draw(identity_, identity_.race_draw);
    if (identity_.pipe_assist) check_pipe_assist(identity_, identity_.qualifier_draw);
    if (launch_mode(identity_) &&
        (!identity_.qualifier_draw || identity_.qualifier_draw->runout_ticks != 0 ||
         identity_.qualifier_draw->sound_phase >= RideAudioClock::calls_per_dispatch))
        throw std::runtime_error("Ride recording requires a valid launch draw and zero initial runout");
    if (!file_.has_filename() || file_.native().contains('\0') || fs::exists(fs::symlink_status(file_)) ||
        (file_.has_parent_path() && !fs::is_directory(file_.parent_path())))
        throw std::runtime_error("Select a new ride recording filename: " + file_.string());
}

void RideRecorder::record(unsigned tick, RideActions keys, bool recover) {
    if (tick < next_tick_ || tick > max_tick)
        throw std::runtime_error("Ride recording requires increasing ticks from 0 to " + std::to_string(max_tick));
    if (identity_.qualifier_draw && !identity_.qualifier_draw->legacy_time && tick != next_tick_)
        throw std::runtime_error("Runout recording requires consecutive scene ticks from zero");
    if (!keys.valid()) throw std::runtime_error("Cannot record mixed input devices or invalid axis values");
    if (recover || (changes_.empty() ? keys != RideActions{} : keys != changes_.back().keys))
        changes_.push_back({tick, keys, recover});
    next_tick_ = tick + 1;
}

void RideRecorder::reset(std::optional<RaceDraw> draw) {
    // Rerolling the grid does not reload the course.
    if (draw && !draw->load_seed && identity_.race_draw) draw->load_seed = identity_.race_draw->load_seed;
    check_draw(identity_, draw);
    identity_.race_draw = std::move(draw);
    changes_.clear();
    next_tick_ = 0;
}

void RideRecorder::finish(unsigned runout_ticks) const {
    const auto* key = launch_mode(identity_);
    if (runout_ticks > max_qualifier_runout || (runout_ticks && !key))
        throw std::runtime_error("Invalid runout for ride recording");
    auto qualifier = identity_.qualifier_draw;
    if (qualifier) qualifier->runout_ticks = runout_ticks;
    const auto metadata = header_fields(identity_, {recording_version(changes_), next_tick_, changes_.size(),
                                                    identity_.race_draw, qualifier,
                                                    identity_.pipe_assist ? PipePlayback::assisted :
                                                                            PipePlayback::current}).dump();
    const std::string_view mode = key ? key : "";
    constexpr std::string_view suffix = R"(":true,)";
    const auto mode_size = key ? 1 + mode.size() + suffix.size() : 0;
    if (metadata.size() + mode_size >= header_buffer)
        throw std::runtime_error("Ride recording header is too long");
    std::ofstream output(file_, std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create new ride recording: " + file_.string());
    output << '{';
    if (key) output << '"' << mode << suffix;
    output << std::string_view(metadata).substr(1) << '\n';
    for (const auto& command : changes_) write_command(output, command);
    output.close();
    if (!output) throw std::runtime_error("Failed writing ride recording: " + file_.string());
}
} // namespace boarder
