#include "ride_script.hpp"
#include "ride_audio.hpp"
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
namespace {
using namespace boarder;
namespace fs = std::filesystem;

const RideIdentity selection{"Boarder Zone", "Village Easy", "Renée", "Blue \"Ice\"", "night"};
constexpr char sound_indices[] = "race_sound_indices";
constexpr SoundIndexPhases recorded_sound_indices{3, 1, 0, 2, 3, 2};

struct Fixture {
    fs::path folder = fs::temp_directory_path() / ("boarderzone-ride-" + std::to_string(std::random_device{}()));
    Fixture() { if (!fs::create_directory(folder)) throw std::runtime_error("Cannot create ride fixture"); }
    ~Fixture() { std::error_code ec; fs::remove_all(folder, ec); }
};

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void rejects(auto action, const char* message) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error(message);
}

void playback(const fs::path& file) {
    RideActions keys{.right=true};
    bool recover = true;
    RideScriptCursor live({});
    live.apply(0, keys, recover);
    require(keys.right && recover, "An empty script swallowed live input");

    std::ofstream(file) << R"({"tick":2,"keys":["left","jump","recover"]})" << "\r\n"
                        << R"({"tick":5,"keys":["forward"]})";
    const auto commands = read_ride_script(file, selection);
    RideScriptCursor cursor(commands);
    for (int run = 0; run < 2; ++run) {
        keys = {.right=true};
        recover = false;
        cursor.apply(0, keys, recover);
        require(!keys.right && !keys.forward && !recover, "Live or stale keys leaked before the first command");
        cursor.apply(2, keys, recover);
        require(keys.left && keys.jump && recover, "Missing return-to-track or held input");
        keys = {};
        recover = false;
        cursor.apply(3, keys, recover);
        require(keys.left && keys.jump && !recover, "Return-to-track incorrectly held with jump");
        recover = true;
        cursor.apply(5, keys, recover);
        require(!keys.left && !keys.jump && keys.forward && recover, "Script lost manual return or retained old keys");
        cursor.reset();
    }
    recover = false;
    cursor.apply(4, keys, recover);
    require(keys.left && keys.jump && !recover, "Skipping to a tick should restore held keys but not old pulses");
}

void recording(const fs::path& folder) {
    const auto file = folder / "run.jsonl";
    RideRecorder recorder(file, selection);
    recorder.record(0, {.stick=StickAxes{1, 2}}, true);
    recorder.reset();
    const RideActions turn{.left=true, .forward=true, .cant=true, .jump=true};
    const RideActions brake{.right=true, .backward=true, .trick=true};
    recorder.record(0, turn, false);
    recorder.record(1, turn, false);
    recorder.record(2, turn, true);
    recorder.record(3, turn, true);
    recorder.record(4, turn, false);
    recorder.record(5, brake, true);
    recorder.record(6, {}, false);
    recorder.record(7, {}, false);
    recorder.finish();
    std::string line;
    std::getline(std::ifstream(file), line);
    const auto metadata = nlohmann::json::parse(line);
    require(metadata.at("version") == 1, "Keyboard-only restart kept joystick input format");
    require(metadata.at("ticks") == 8 && metadata.at("events") == 5,
            "Recording duration lost the last unchanged tick or confused ticks with key changes");
    require(metadata.at("edition") == selection.edition && metadata.at("course") == selection.course &&
            metadata.at("player") == selection.player && metadata.at("board") == selection.board &&
            metadata.at("weather") == selection.weather, "Recording did not preserve the selected names");
    const auto commands = read_ride_script(file, selection);
    require(commands.size() == 5, "Unchanged held keys or releases of one-shot return were recorded");
    RideScriptCursor cursor(commands);
    for (unsigned tick = 0; tick < 8; ++tick) {
        RideActions keys{};
        bool recover = false;
        cursor.apply(tick, keys, recover);
        require(keys.left == (tick < 5) && keys.forward == (tick < 5) && keys.cant == (tick < 5) &&
                keys.jump == (tick < 5) && keys.right == (tick == 5) && keys.backward == (tick == 5) &&
                keys.trick == (tick == 5), "Recorded key set differs from live input");
        require(recover == (tick == 2 || tick == 3 || tick == 5), "Lost or repeated manual return");
    }

    const auto neutral = folder / "neutral.jsonl";
    RideRecorder restart(neutral, selection);
    restart.record(9, turn, true);
    restart.reset();
    restart.record(0, {}, false);
    restart.record(1, {}, false);
    restart.finish();
    const auto idle = read_ride_script(neutral, selection);
    require(idle.size() == 1 && idle[0].tick == 0 && !idle[0].keys.left && !idle[0].recover,
            "Neutral restart missing or contaminated by the previous run");
    std::getline(std::ifstream(neutral), line);
    require(nlohmann::json::parse(line).at("ticks") == 2, "Restart retained the previous run's duration");

    const auto empty = folder / "empty.jsonl";
    RideRecorder(empty, selection).finish();
    const auto zero = read_ride_script(empty, selection);
    RideActions keys{.jump=true};
    bool recover = false;
    RideScriptCursor(zero).apply(0, keys, recover);
    require(!keys.jump, "Recording with zero steps leaked live keyboard input");
    std::getline(std::ifstream(empty), line);
    require(nlohmann::json::parse(line).at("ticks") == 0, "Recording invented an elapsed tick");
}

void joystick(const fs::path& folder) {
    const auto raw = folder / "stick.jsonl";
    std::ofstream(raw) << R"({"tick":1,"keys":[],"stick":[0,0]}
{"tick":3,"keys":[],"stick":[-32768,32767]}
{"tick":4,"keys":[],"stick":[-32768,32766]}
{"tick":5,"keys":["jump","cant","recover"],"stick":[-32768,32766]}
{"tick":7,"keys":[],"stick":[0,0]}
{"tick":8,"keys":[]}
{"tick":9,"keys":["right","trick"]}
{"tick":10,"keys":[],"stick":[32767,-32768]})";
    const auto input = read_ride_script(raw, selection);
    const auto file = folder / "stick-run.jsonl";
    RideRecorder recorder(file, selection);
    const RideActions centered{.stick=StickAxes{0, 0}};
    const RideActions held{.cant=true, .jump=true, .stick=StickAxes{-32768, 32766}};
    const RideActions expected[]{
        {}, centered, centered, {.stick=StickAxes{-32768, 32767}}, {.stick=StickAxes{-32768, 32766}},
        held, held, centered, {}, {.right=true, .trick=true}, {.stick=StickAxes{32767, -32768}}
    };
    const auto play = [&](RideScriptCursor& cursor, bool record) {
        unsigned tick = 0;
        for (const auto& state : expected) {
            RideActions keys{.left=true};
            bool recover = false;
            cursor.apply(tick, keys, recover);
            require(keys == state && recover == (tick == 5), "Wrong stick, button or recovery on playback");
            if (record) recorder.record(tick, keys, recover);
            ++tick;
        }
    };
    RideScriptCursor script(input);
    play(script, true);
    recorder.finish();
    std::string line;
    std::getline(std::ifstream(file), line);
    const auto header = nlohmann::json::parse(line);
    require(header.at("version") == 2 && header.at("events") == 8,
            "Joystick recording lost its version or recorded unchanged inputs");
    const auto commands = read_ride_script(file, selection);
    RideScriptCursor replay(commands);
    play(replay, false);
    replay.reset();
    play(replay, false);
}

void mouse(const fs::path& folder) {
    const auto file = folder / "mouse.jsonl";
    const RideActions center{.mouse=MouseAxes{512, 512}};
    const RideActions jump{.jump=true, .mouse=MouseAxes{511, 513}};
    const RideActions edge{.mouse=MouseAxes{0, MouseAxes::maximum}};
    const RideActions expected[]{
        {.stick=StickAxes{-1, 0}}, center, jump, jump, edge, {}, {.left=true}, center, {.stick=StickAxes{}}
    };
    RideRecorder recorder(file, selection);
    unsigned tick = 0;
    for (const auto& keys : expected) {
        recorder.record(tick, keys, tick == 2);
        ++tick;
    }
    recorder.finish();
    std::ifstream stream(file);
    std::string line;
    std::getline(stream, line);
    const auto header = nlohmann::json::parse(line);
    require(header.at("version") == 3 && header.at("events") == 8, "Wrong mouse version or held event count");
    const auto commands = read_ride_script(file, selection);
    RideScriptCursor cursor(commands);
    tick = 0;
    for (const auto& state : expected) {
        RideActions keys;
        bool recover = false;
        cursor.apply(tick, keys, recover);
        require(keys == state && recover == (tick == 2), "Mouse counters, recovery or device switch lost");
        ++tick;
    }
    const auto raw = folder / "raw-mouse.jsonl";
    std::ofstream(raw) << R"({"tick":0,"keys":["jump","recover"],"mouse":[511,513]})";
    const auto input = read_ride_script(raw, selection);
    require(input.front().keys == jump && input.front().recover, "Plain script changed absolute mouse samples");
}

void compatibility(const fs::path& folder) {
    const auto file = folder / "compatibility.jsonl";
    RideRecorder recorder(file, selection);
    recorder.record(1, {.left=true}, false);
    recorder.finish();

    for (auto field : {&RideIdentity::edition, &RideIdentity::course, &RideIdentity::player,
                       &RideIdentity::board, &RideIdentity::weather}) {
        auto other = selection;
        other.*field += " (different)";
        rejects([&] { read_ride_script(file, other); }, "Recording played with a different selection");
    }

    auto goofy = selection;
    goofy.goofy = true;
    rejects([&] { read_ride_script(file, goofy); }, "Recorded ride started with the wrong foot forward");
    auto championship = selection;
    championship.championship_race = true;
    rejects([&] { read_ride_script(file, championship); }, "Solo recording played in a Championship race");
    const auto career = folder / "championship.jsonl";
    rejects([&] { RideRecorder missing_draw(career, championship); },
            "Championship recorder accepted a missing pre-route draw");
    championship.race_draw = RaceDraw{17, 2};
    RideRecorder career_recorder(career, championship);
    career_recorder.record(0, {.left=true}, false);
    career_recorder.finish();
    require(read_ride_script(career, championship).front().keys.left, "Lost Championship steering");
    rejects([&] { read_ride_script(career, selection); }, "Championship race recording played alone");
    auto peer = selection;
    peer.network = {0, 2};
    rejects([&] { read_ride_script(file, peer); }, "Solo recording played as network input");
    const auto log = folder / "network.jsonl";
    RideRecorder peer_recorder(log, peer);
    peer_recorder.record(0, {.jump = true}, false);
    peer_recorder.finish();
    require(read_ride_script(log, peer).front().keys.jump, "Lost network input");
    const auto reject_old = [&](const fs::path& path, const RideIdentity& id, unsigned first, unsigned current) {
        std::ifstream input(path);
        nlohmann::json header, command;
        input >> header >> command;
        input.close();
        require(header.at("simulation_version") == current, "Wrong simulation version for recorded ride mode");
        for (unsigned version = first; version < current; ++version) {
            header["simulation_version"] = version;
            std::ofstream(path) << header.dump() << '\n' << command.dump() << '\n';
            rejects([&] { read_ride_script(path, id); }, "Recording from an incompatible simulation accepted");
        }
    };
    rejects([&] { read_ride_script(log, selection); }, "Network input played alone");
    peer.network = {1, 2};
    rejects([&] { read_ride_script(log, peer); }, "Network input used the wrong start marker");
    peer.network = {0, 3};
    rejects([&] { read_ride_script(log, peer); }, "Network input used the wrong field size");
    peer.network = {0, 2};
    reject_old(log, peer, 9, 21);
    peer.network = {2, 2};
    rejects([&] { read_ride_script(log, peer); }, "Network input accepted an absent seat");
    auto arcade = selection;
    arcade.arcade_seed = 0u;
    rejects([&] { read_ride_script(file, arcade); }, "Solo recording played against Arcade opponents");
    arcade.race_draw = RaceDraw{11, 5};
    const auto race = folder / "arcade.jsonl";
    RideRecorder race_recorder(race, arcade);
    race_recorder.record(0, {.right = true}, false);
    race_recorder.finish();
    require(read_ride_script(race, arcade).front().keys.right, "Arcade steering lost at seed zero");
    rejects([&] { read_ride_script(race, selection); }, "Arcade recording played without opponents");
    arcade.arcade_seed = 1u;
    rejects([&] { read_ride_script(race, arcade); }, "Arcade recording played with different opponent routes");
    arcade.arcade_seed = 0u;
    rejects([&] { read_ride_script(career, arcade); }, "Championship recording played against Arcade opponents");
    reject_old(race, arcade, 3, 36);
    reject_old(career, championship, 19, 37);
    for (const auto* course : {"data/levels/practice/tracks/easy/resource_config.txt",
                               "data/levels/village/halfpipe/resource_config.txt"}) {
        auto pipe = selection;
        pipe.course = course;
        const auto tape = folder / (fs::path(course).parent_path().filename().string() + ".jsonl");
        RideRecorder original(tape, pipe);
        original.record(0, {.jump = true}, false);
        original.finish();
        pipe.pipe_assist = true;
        auto playback = PipePlayback::current;
        require(read_ride_script(tape, pipe, nullptr, nullptr, nullptr, &playback).front().keys.jump &&
                playback == PipePlayback::legacy, "Solo tape inherited assistance from the current course");
        reject_old(tape, pipe, 12, 15);
        const auto assisted_tape = fs::path(tape).replace_extension("assisted.jsonl");
        RideRecorder assisted(assisted_tape, pipe);
        assisted.record(0, {.jump = true}, false);
        assisted.finish();
        pipe.pipe_assist = false;
        require(read_ride_script(assisted_tape, pipe, nullptr, nullptr, nullptr, &playback).front().keys.jump &&
                playback == PipePlayback::assisted, "Wall-assisted ride lost takeoff or assist mode");
        nlohmann::json header, command;
        std::ifstream(assisted_tape) >> header >> command;
        require(header.at("simulation_version") == 43, "Wrong assisted solo version");
        header["simulation_version"] = 44u;
        std::ofstream(assisted_tape) << header.dump() << '\n' << command.dump() << '\n';
        rejects([&] { read_ride_script(assisted_tape, pipe); }, "Solo accepted assisted trick controls");
    }

    std::string first, event;
    {
        std::ifstream input(file);
        std::getline(input, first);
        std::getline(input, event);
    }
    const auto metadata = nlohmann::json::parse(first);
    require(read_ride_script(file, selection).front().keys.left, "Lost solo steering");
    const auto reject = [&](const std::string& header, const std::string& events) {
        std::ofstream(file) << header << '\n' << events;
        rejects([&] { read_ride_script(file, selection); }, "Incompatible or incomplete recording accepted");
    };
    for (const auto* key : {"format", "version", "simulation_version", "tick_hz", "ticks", "events", "course"}) {
        auto wrong = metadata;
        wrong.erase(key);
        reject(wrong.dump(), event);
        wrong[key] = 1'000'002u;
        reject(wrong.dump(), event);
    }
    reject(first, R"({"tick":1,"keys":[],"stick":[0,0]})");
    auto wrong = metadata;
    wrong["version"] = 2u;
    reject(wrong.dump(), event);
    const auto mouse_event = R"({"tick":1,"keys":[],"mouse":[512,512]})";
    reject(first, mouse_event);
    reject(wrong.dump(), mouse_event);
    wrong["version"] = 3u;
    reject(wrong.dump(), event);
    reject(wrong.dump(), R"({"tick":1,"keys":[],"stick":[0,0]})");
    wrong["version"] = 2.0;
    reject(wrong.dump(), R"({"tick":1,"keys":[],"stick":[0,0]})");
    wrong = metadata;
    for (unsigned version = 1; version < metadata.at("simulation_version").get<unsigned>(); ++version) {
        wrong["simulation_version"] = version;
        reject(wrong.dump(), event);
    }
    wrong["simulation_version"] = double(metadata.at("simulation_version").get<unsigned>());
    reject(wrong.dump(), event);
    wrong = metadata;
    wrong["ticks"] = 1;
    reject(wrong.dump(), event);
    wrong = metadata;
    wrong["events"] = 0;
    reject(wrong.dump(), event);
    reject("{\"ticks\":2," + first.substr(1), event);
    reject(first, "");
    reject(event, first);
    reject(first, first + '\n' + event);
}

void field_draws(const fs::path& folder) {
    using nlohmann::json;
    constexpr char sound_phase[] = "race_draw_sound_phase";
    constexpr RaceDraw original{5, 3};
    const RaceDraw restarted{std::numeric_limits<std::uint32_t>::max(), 7,
                             {{{.125f, -2.5f, 0.f}, {-1.f, 1.f, 17.3f}}, 1},
                             RideAudioClock::calls_per_dispatch - 1, {}, recorded_sound_indices};
    auto arcade = selection;
    arcade.arcade_seed = 0u;
    auto championship = selection;
    championship.championship_race = true;
    const auto bad = folder / "bad-draw.jsonl";
    for (auto field : {arcade, championship}) {
        const auto file = folder / (field.championship_race ? "career-draw.jsonl" : "arcade-draw.jsonl");
        auto first = field;
        first.race_draw = RaceDraw{original.seed, original.last_unranked, {}, RideAudioClock::calls_per_dispatch};
        rejects([&] { RideRecorder invalid(file, first); }, "Recorder accepted an out-of-range sound phase");
        first.race_draw = original;
        first.race_draw->sound_indices.back() = 4;
        rejects([&] { RideRecorder invalid(file, first); }, "Recorder accepted an out-of-range sound index phase");
        first.race_draw = original;
        RideRecorder recorder(file, first);
        recorder.record(0, {.left = true}, true);
        recorder.reset(restarted);
        recorder.record(0, {.right = true}, false);
        auto invalid_draw = restarted;
        invalid_draw.sound_phase = RideAudioClock::calls_per_dispatch;
        rejects([&] { recorder.reset(invalid_draw); }, "Retry accepted an out-of-range sound phase");
        invalid_draw = restarted;
        invalid_draw.sound_indices.back() = 4;
        rejects([&] { recorder.reset(invalid_draw); }, "Retry accepted an out-of-range sound index phase");
        if (field.championship_race)
            rejects([&] { recorder.reset(); }, "Championship restart discarded the required launch draw");
        recorder.finish();

        std::optional<RaceDraw> draw;
        const auto commands = read_ride_script(file, field, &draw);
        require(draw == restarted && commands.size() == 1 && commands.front().keys.right &&
                !commands.front().keys.left && !commands.front().recover,
                "Restart playback kept the previous launch draw or input history");
        rejects([&] { read_ride_script(file, field); }, "Playback silently ignored the recorded draw");
        rejects([&] { read_ride_script(file, first, &draw); }, "Different seed and guard accepted");
        first.race_draw = restarted;
        first.race_draw->last_unranked = original.last_unranked;
        rejects([&] { read_ride_script(file, first); }, "Different unranked guard accepted");
        first.race_draw = restarted;
        first.race_draw->observer = {};
        rejects([&] { read_ride_script(file, first); }, "Cold start accepted a warm race observer");
        first.race_draw = restarted;
        first.race_draw->sound_phase = 0;
        rejects([&] { read_ride_script(file, first); }, "Otherwise identical launch draw accepted the wrong sound phase");
        first.race_draw = restarted;
        first.race_draw->sound_indices[1] = 0;
        rejects([&] { read_ride_script(file, first); }, "Otherwise identical launch draw accepted the wrong sound indices");
        first.race_draw = restarted;
        first.race_draw->speech_clock = SpeechClock::steady;
        rejects([&] { read_ride_script(file, first, &draw); }, "Reference launch accepted a steady speech clock");
        first.race_draw = restarted;
        require(read_ride_script(file, first).front().keys.right, "Matching launch draw did not allow playback");

        json metadata, command;
        std::ifstream(file) >> metadata >> command;
        require(metadata.at(sound_phase).is_number_unsigned() && metadata.at(sound_phase) == restarted.sound_phase,
                "Warm launch did not write an unsigned sound phase");
        require(metadata.at("simulation_version") == (field.championship_race ? 37 : 36) &&
                !metadata.contains("race_load_seed") && metadata.at(sound_indices) == json(recorded_sound_indices),
                "Reference warm race did not write its exact lane phases and simulation version");
        const auto reject_header = [&](const json& header, const RideIdentity& id) {
            std::ofstream(bad) << header.dump() << '\n' << command.dump() << '\n';
            rejects([&] { read_ride_script(bad, id, &draw); }, "Invalid race draw header accepted");
        };
        auto wrong = metadata;
        wrong[field.championship_race ? "arcade_seed" : "championship_race"] = true;
        reject_header(wrong, field);
        for (const auto* value : {"-36", "true", "null", R"("36")", "36.0", "37.0",
                                  "38", "39", "4294967332", "18446744073709551616"}) {
            wrong = metadata;
            wrong["simulation_version"] = json::parse(value);
            reject_header(wrong, field);
        }
        wrong = metadata;
        wrong["simulation_version"] = field.championship_race ? 36u : 37u;
        reject_header(wrong, field);
        wrong = metadata;
        wrong["race_speech_clock"] = "reference";
        reject_header(wrong, field);
        for (const auto* key : {"race_draw_seed", "race_draw_last_unranked"}) {
            wrong = metadata;
            wrong.erase(key);
            reject_header(wrong, field);
            for (const auto* value : {"-1", "true", "null", R"("7")", "7.0", "4294967296", "18446744073709551616"}) {
                wrong[key] = json::parse(value);
                reject_header(wrong, field);
            }
        }
        for (const auto* value : {"0", "-1", "true", "null", R"("1")", "1.0", "4294967296", "18446744073709551616"}) {
            wrong = metadata;
            wrong[sound_phase] = json::parse(value);
            reject_header(wrong, field);
        }
        wrong = metadata;
        wrong[sound_phase] = RideAudioClock::calls_per_dispatch;
        reject_header(wrong, field);
        wrong = metadata;
        wrong.erase(sound_indices);
        reject_header(wrong, field);
        for (const auto* values : {"null", "3", "[1,0,0,0,0]", "[1,0,0,0,0,0,0]", "[[1],0,0,0,0,0]",
                                   "[4,0,0,0,0,0]", "[256,0,0,0,0,0]",
                                   "[-1,0,0,0,0,0]", "[1.0,0,0,0,0,0]", "[true,0,0,0,0,0]",
                                   R"(["1",0,0,0,0,0])", "[18446744073709551615,0,0,0,0,0]"}) {
            wrong[sound_indices] = json::parse(values);
            reject_header(wrong, field);
        }
        // Keep the sign in the source: dumping a parsed -0 would write unsigned-looking 0.
        auto signed_zero = metadata.dump();
        constexpr std::string_view indices_prefix = R"("race_sound_indices":[)";
        signed_zero.replace(signed_zero.find(indices_prefix) + indices_prefix.size(), 1, "-0");
        std::ofstream(bad) << signed_zero << '\n' << command.dump() << '\n';
        rejects([&] { read_ride_script(bad, field, &draw); }, "Signed zero in the lane phases was accepted");
        for (const auto* key : {"race_camera_next", "race_camera_velocity"}) {
            wrong = metadata;
            wrong.erase(key);
            reject_header(wrong, field);
        }
        wrong = metadata;
        wrong["race_camera_next"] = 3;
        reject_header(wrong, field);
        for (const auto* value : {"[]", "[[0,1]]", "[1,2,3]", "[[0,null,1]]", "[[0,1,1e70]]"}) {
            wrong = metadata;
            wrong["race_camera_velocity"] = json::parse(value);
            reject_header(wrong, field);
        }
        wrong = metadata;
        wrong.erase("race_draw_seed");
        wrong.erase("race_draw_last_unranked");
        wrong.erase("race_camera_velocity");
        wrong.erase("race_camera_next");
        reject_header(wrong, field);
        wrong.erase(sound_phase);
        wrong.erase(sound_indices);
        reject_header(wrong, field);
        reject_header(wrong, first);
        std::ofstream(bad) << metadata.dump() << '\n';
        draw = original;
        bool recorded = false;
        rejects([&] { read_ride_script(bad, field, &draw, &recorded); }, "Truncated recording with draw accepted");
        require(draw == original && !recorded, "Failed playback published recording metadata");
    }

    for (auto field : {arcade, championship}) {
        const std::string prefix = field.championship_race ? "career" : "arcade";
        for (const auto phase : {0u, 1u}) {
            auto mode = field;
            const SoundIndexPhases indices = phase ? staggered_sound_indices : SoundIndexPhases{};
            mode.race_draw = RaceDraw{original.seed, original.last_unranked, {}, phase, {}, indices};
            const auto file = folder / (prefix + (phase ? "-sound-phase.jsonl" : "-zero-phase.jsonl"));
            RideRecorder recorder(file, mode);
            recorder.record(0, {.jump = true}, false);
            recorder.finish();
            json metadata;
            std::ifstream(file) >> metadata;
            require(metadata.at("simulation_version") == (field.championship_race ? 37 : 36) &&
                    metadata.at(sound_indices) == json(indices) &&
                    metadata.contains(sound_phase) == (phase != 0) && !metadata.contains("race_camera_velocity"),
                    "Reference warm race omitted explicit phases or changed its version");
            std::optional<RaceDraw> draw = restarted;
            require(read_ride_script(file, field, &draw).front().keys.jump && draw == mode.race_draw,
                    "Warm playback did not restore explicit phases with no camera history");
        }
    }

    auto network = selection;
    network.network = {0, 2};
    for (auto mode : {selection, network}) {
        const auto file = folder / (mode.network ? "network-no-draw.jsonl" : "solo-no-draw.jsonl");
        RideRecorder recorder(file, mode);
        recorder.record(0, {.jump = true}, false);
        rejects([&] { recorder.reset(restarted); }, "Non-field restart accepted a launch draw");
        recorder.finish();
        require(read_ride_script(file, mode).front().keys.jump, "Rejected restart discarded the recorded input");
        json metadata, command;
        std::ifstream(file) >> metadata >> command;
        std::optional<RaceDraw> draw;
        metadata[sound_indices] = recorded_sound_indices;
        std::ofstream(bad) << metadata.dump() << '\n' << command.dump() << '\n';
        rejects([&] { read_ride_script(bad, mode, &draw); }, "Non-field playback accepted stray sound indices");
        metadata["race_draw_seed"] = restarted.seed;
        metadata["race_draw_last_unranked"] = restarted.last_unranked;
        metadata[sound_phase] = restarted.sound_phase;
        std::ofstream(bad) << metadata.dump() << '\n' << command.dump() << '\n';
        rejects([&] { read_ride_script(bad, mode, &draw); }, "Non-field playback accepted an indexed launch draw");
        mode.race_draw = restarted;
        rejects([&] { RideRecorder invalid(folder / "invalid-draw.jsonl", mode); },
                "Non-field recorder accepted a launch draw");
    }

    std::optional<RaceDraw> draw;
    bool recorded = false;
    std::ofstream(bad) << R"({"tick":0,"keys":["forward"]})";
    for (const auto& field : {arcade, championship}) {
        draw = original;
        recorded = true;
        require(read_ride_script(bad, field, &draw, &recorded).front().keys.forward && !draw && !recorded,
                "Plain script retained stale recording metadata");
    }
}

void cold_field_draws(const fs::path& folder) {
    using nlohmann::json;
    constexpr char load_seed[] = "race_load_seed";
    constexpr char simulation[] = "simulation_version";
    auto championship = selection;
    championship.championship_race = true;
    auto arcade = selection;
    arcade.arcade_seed = 0u;
    const auto bad = folder / "bad-cold-draw.jsonl";

    for (const auto seed : {std::uint32_t{0}, std::numeric_limits<std::uint32_t>::max()}) {
        const auto name = seed ? "cold-full-word" : "cold-zero-word";
        const auto file = folder / (std::string(name) + ".jsonl");
        auto launch = championship;
        launch.race_draw = RaceDraw{5, 3, {}, 0, seed};
        RideRecorder recorder(file, launch);
        recorder.record(0, {.left = true}, true);
        const SoundIndexPhases indices = seed ? SoundIndexPhases{} : recorded_sound_indices;
        const RaceDraw reroll{17, 2, {}, 1, {}, indices};
        recorder.reset(reroll);
        recorder.record(0, {.right = true}, false);
        recorder.finish();

        json metadata, event;
        std::ifstream(file) >> metadata >> event;
        require(metadata.at(simulation) == 38 && metadata.at(load_seed).is_number_unsigned() &&
                metadata.at(load_seed) == seed && metadata.at(sound_indices) == json(indices),
                "Reference cold launch did not write its exact load word, lane phases, and simulation version");

        auto expected = reroll;
        expected.load_seed = seed;
        std::optional<RaceDraw> draw;
        bool recorded = false;
        const auto commands = read_ride_script(file, championship, &draw, &recorded);
        require(draw == expected && recorded && commands.size() == 1 && commands.front().keys.right &&
                !commands.front().keys.left && !commands.front().recover,
                "Cold launch replay lost its load word or retained the previous grid or inputs");
        rejects([&] { read_ride_script(file, championship); }, "Playback silently ignored the cold launch draw");
        launch.race_draw = reroll;
        rejects([&] { read_ride_script(file, launch, &draw); }, "A warm launch draw accepted a cold tape");
        launch.race_draw->load_seed = seed ^ 1u;
        rejects([&] { read_ride_script(file, launch, &draw); }, "A different load seed accepted a cold tape");
        launch.race_draw = draw;
        require(read_ride_script(file, launch).front().keys.right, "Matching cold launch draw did not allow playback");

        const auto copy = folder / (std::string(name) + "-copy.jsonl");
        RideRecorder rerecorder(copy, launch);
        for (const auto& command : commands) rerecorder.record(command.tick, command.keys, command.recover);
        rerecorder.finish();
        json copied_header;
        std::ifstream(copy) >> copied_header;
        require(copied_header == metadata, "Re-recording changed the cold launch header");

        if (seed) continue;
        const auto reject_header = [&](const json& header, const RideIdentity& id) {
            std::ofstream(bad) << header.dump() << '\n' << event.dump() << '\n';
            rejects([&] { read_ride_script(bad, id, &draw); }, "Invalid cold launch header accepted");
        };
        auto wrong = metadata;
        wrong.erase(load_seed);
        reject_header(wrong, championship);
        for (const auto* value : {"-1", "true", "null", R"("0")", "0.0", "4294967296", "18446744073709551616"}) {
            wrong[load_seed] = json::parse(value);
            reject_header(wrong, championship);
        }
        for (const auto version : {30u, 31u, 32u, 33u, 34u, 36u, 37u}) {
            wrong = metadata;
            wrong[simulation] = version;
            reject_header(wrong, championship);
        }
        wrong = metadata;
        wrong.erase(sound_indices);
        reject_header(wrong, championship);
        wrong = metadata;
        wrong.erase("race_draw_seed");
        wrong.erase("race_draw_last_unranked");
        wrong.erase("race_draw_sound_phase");
        reject_header(wrong, championship);

        wrong = metadata;
        wrong.erase("championship_race");
        wrong["arcade_seed"] = *arcade.arcade_seed;
        wrong[simulation] = 36u;
        reject_header(wrong, arcade);
        auto invalid = arcade;
        invalid.race_draw = expected;
        rejects([&] { RideRecorder cold_arcade(folder / "cold-arcade.jsonl", invalid); },
                "Arcade accepted a Championship load seed");
    }
}

void legacy_field_draws(const fs::path& folder) {
    using nlohmann::json;
    const RaceDraw warm{5, 3, {{{0.f, 1.f, 2.f}}, 1}, 2, {}, {}, SpeechClock::steady};
    auto cold = warm;
    cold.load_seed = 0;
    auto indexed_warm = warm;
    indexed_warm.sound_indices = recorded_sound_indices;
    auto indexed_cold = indexed_warm;
    indexed_cold.load_seed = 0;
    const struct {
        const char* name;
        unsigned version;
        bool arcade;
        std::optional<RaceDraw> draw;
    } cases[]{
        {"legacy-arcade-drawless", 29, true, std::nullopt},
        {"legacy-arcade-draw", 29, true, warm},
        {"legacy-championship-warm", 30, false, warm},
        {"legacy-championship-cold", 32, false, cold},
        {"indexed-arcade-draw", 33, true, indexed_warm},
        {"indexed-championship-warm", 34, false, indexed_warm},
        {"indexed-championship-cold", 35, false, indexed_cold},
    };
    for (const auto& fixture : cases) {
        auto mode = selection;
        json metadata{{"format", "boarderzone-ride"}, {"version", 1u}, {"simulation_version", fixture.version},
                      {"tick_hz", 100u}, {"edition", mode.edition}, {"course", mode.course}, {"player", mode.player},
                      {"board", mode.board}, {"weather", mode.weather}, {"ticks", 1u}, {"events", 1u}};
        if (fixture.arcade) {
            mode.arcade_seed = 0u;
            metadata["arcade_seed"] = 0u;
        } else {
            mode.championship_race = true;
            metadata["championship_race"] = true;
        }
        if (const auto& draw = fixture.draw) {
            metadata["race_draw_seed"] = draw->seed;
            metadata["race_draw_last_unranked"] = draw->last_unranked;
            metadata["race_draw_sound_phase"] = draw->sound_phase;
            metadata["race_camera_velocity"] = {{0.f, 1.f, 2.f}};
            metadata["race_camera_next"] = 1u;
            if (draw->load_seed) metadata["race_load_seed"] = *draw->load_seed;
            if (draw->sound_indices != SoundIndexPhases{}) metadata[sound_indices] = draw->sound_indices;
        }
        const auto file = folder / (std::string(fixture.name) + ".jsonl");
        const auto header = metadata.dump();
        constexpr auto event = R"({"tick":0,"keys":["forward"]})";
        std::ofstream(file) << header << '\n' << event << '\n';
        std::optional<RaceDraw> draw = RaceDraw{17, 2};
        bool recorded = false;
        const auto changes = read_ride_script(file, mode, &draw, &recorded);
        require(recorded && draw == fixture.draw && changes.size() == 1 && changes.front().keys.forward,
                "Legacy playback lost launch state, phases, or the steady speech clock");

        const auto malformed = folder / "bad-legacy-draw.jsonl";
        const auto reject_header = [&](const json& wrong) {
            std::ofstream(malformed) << wrong.dump() << '\n' << event << '\n';
            rejects([&] { read_ride_script(malformed, mode, &draw); }, "Malformed legacy phase or clock header accepted");
        };
        auto wrong = metadata;
        wrong[sound_indices] = SoundIndexPhases{};
        reject_header(wrong);
        if (metadata.contains(sound_indices)) {
            wrong.erase(sound_indices);
            reject_header(wrong);
        } else {
            wrong[sound_indices] = recorded_sound_indices;
            reject_header(wrong);
            wrong = metadata;
            wrong["simulation_version"] = fixture.arcade ? 36u : fixture.draw->load_seed ? 38u : 37u;
            reject_header(wrong);
        }
        if (draw) {
            auto matching = mode;
            matching.race_draw = draw;
            require(read_ride_script(file, matching).front().keys.forward, "Matching steady launch did not allow playback");
            matching.race_draw->speech_clock = SpeechClock::reference;
            rejects([&] { read_ride_script(file, matching); }, "Legacy launch accepted a reference speech clock");
        }

        const auto copy = folder / (std::string(fixture.name) + "-copy.jsonl");
        mode.race_draw = RaceDraw{17, 2};
        RideRecorder recorder(copy, mode);
        recorder.record(0, {.jump = true}, true);
        recorder.reset(draw);
        for (const auto& command : changes) recorder.record(command.tick, command.keys, command.recover);
        recorder.finish();
        std::ifstream input(copy);
        std::string copied_header, copied_event, extra;
        require(std::getline(input, copied_header) && std::getline(input, copied_event) &&
                !std::getline(input, extra) && copied_header == header && copied_event == event,
                "Reset and re-recording changed the legacy header or retained the discarded input");
    }
}

struct JudgedMode {
    const char* key;
    bool RideIdentity::*flag;
    unsigned simulation;
};

constexpr JudgedMode judged_modes[] {
    {"time_qualifier", &RideIdentity::time_qualifier, 40},
    {"trick_qualifier", &RideIdentity::trick_qualifier, 41},
    {"exhibition", &RideIdentity::exhibition, 41},
    {"championship_practice", &RideIdentity::championship_practice, 42},
};

void qualifier_draws(const fs::path& root, JudgedMode selected) {
    using nlohmann::json;
    constexpr char seed[] = "qualifier_load_seed";
    const auto* mode = selected.key;
    const auto folder = root / mode;
    fs::create_directory(folder);
    constexpr char phase[] = "qualifier_sound_phase", runout[] = "qualifier_runout_ticks";
    constexpr QualifierDraw aborted{0, 0, 0};
    constexpr QualifierDraw completed{std::numeric_limits<std::uint32_t>::max(),
                                      RideAudioClock::calls_per_dispatch - 1, 321};
    auto qualifier = selection;
    qualifier.*selected.flag = true;
    const auto bad = folder / "bad-qualifier.jsonl";
    rejects([&] { RideRecorder missing(bad, qualifier); }, "Qualifier recorded without a launch draw");
    auto invalid = qualifier;
    invalid.qualifier_draw = completed;
    rejects([&] { RideRecorder nonzero(bad, invalid); }, "Qualifier started with a nonzero runout");
    invalid.qualifier_draw = QualifierDraw{0, RideAudioClock::calls_per_dispatch, 0};
    rejects([&] { RideRecorder invalid_phase(bad, invalid); }, "Qualifier accepted an out-of-range phase");
    if (!qualifier.time_qualifier) {
        invalid.qualifier_draw = QualifierDraw{0, 0, 0, true};
        rejects([&] { RideRecorder legacy(bad, invalid); }, "Non-Time recorder accepted legacy Time controls");
    }
    const bool trick = qualifier.trick_qualifier || qualifier.exhibition;
    if (!trick) {
        invalid.qualifier_draw = QualifierDraw{0, 0, 0, false, true};
        rejects([&] { RideRecorder legacy(bad, invalid); }, "Non-trick recorder accepted legacy trick controls");
    }
    invalid.qualifier_draw = QualifierDraw{0, 0, 0, true, true};
    rejects([&] { RideRecorder legacy(bad, invalid); }, "Recorder mixed legacy simulations");

    auto arcade = selection, network = selection, championship = selection, stray_race_draw = selection;
    arcade.arcade_seed = 0u;
    network.network = {0, 2};
    championship.championship_race = true;
    stray_race_draw.race_draw = RaceDraw{17, 2};
    for (const auto& other : {selection, arcade, network, championship, stray_race_draw}) {
        auto mixed = other;
        mixed.qualifier_draw = aborted;
        rejects([&] { RideRecorder stray_draw(bad, mixed); }, "Unjudged recorder accepted a qualifier launch draw");
        if (other.arcade_seed || other.network || other.championship_race || other.race_draw) {
            mixed.*selected.flag = true;
            rejects([&] { RideRecorder mixed_modes(bad, mixed); }, "Qualifier recorder mixed race modes");
        }
    }
    for (const auto& other : judged_modes) {
        if (other.flag == selected.flag) continue;
        auto mixed = qualifier;
        mixed.*other.flag = true;
        mixed.qualifier_draw = aborted;
        rejects([&] { RideRecorder mixed_modes(bad, mixed); }, "Recorder mixed judged ride modes");
    }

    json metadata;
    std::string event;
    for (const auto expected : {aborted, completed}) {
        const auto file = folder / (expected.runout_ticks ? "qualifier-completed.jsonl" : "qualifier-aborted.jsonl");
        auto launch = qualifier;
        launch.qualifier_draw = QualifierDraw{expected.load_seed, expected.sound_phase, 0};
        RideRecorder recorder(file, launch);
        for (unsigned tick = 0; tick <= 400 + expected.runout_ticks; ++tick)
            recorder.record(tick, {.left = true}, false);
        rejects([&] { recorder.finish(322); }, "Qualifier wrote an out-of-range runout");
        if (expected.runout_ticks) recorder.finish(expected.runout_ticks);
        else recorder.finish();

        std::string first;
        std::ifstream input(file);
        std::getline(input, first);
        std::getline(input, event);
        metadata = json::parse(first);
        require(first.starts_with(std::string(R"({")") + mode + R"(":true,)") &&
                metadata.at("simulation_version") == selected.simulation &&
                metadata.at(seed).is_number_unsigned() && metadata.at(seed) == expected.load_seed &&
                metadata.at(phase).is_number_unsigned() && metadata.at(phase) == expected.sound_phase &&
                metadata.at(runout).is_number_unsigned() && metadata.at(runout) == expected.runout_ticks,
                "Qualifier header lost its version, mode, seed, phase, or runout");

        std::optional<RaceDraw> race_draw = RaceDraw{17, 2};
        std::optional<QualifierDraw> draw;
        bool recorded = false;
        auto playback = PipePlayback::assisted;
        const auto commands = read_ride_script(file, qualifier, &race_draw, &recorded, &draw, &playback);
        require(playback == (trick ? PipePlayback::legacy : PipePlayback::current),
                "Judged recording selected the wrong wall behavior");
        require(commands.size() == 1 && commands.front().keys.left && draw == expected && recorded && !race_draw,
                "Qualifier playback lost its inputs, launch draw, or mode");
        rejects([&] { read_ride_script(file, qualifier, &race_draw); },
                "Qualifier replay ignored the launch draw");
        auto matching = qualifier;
        matching.qualifier_draw = expected;
        require(read_ride_script(file, matching).front().keys.left,
                "Matching qualifier draw did not allow playback");
        for (const auto wrong : {QualifierDraw{expected.load_seed ^ 1u, expected.sound_phase, expected.runout_ticks},
                                 QualifierDraw{expected.load_seed, expected.sound_phase ^ 1u, expected.runout_ticks},
                                 QualifierDraw{expected.load_seed, expected.sound_phase, expected.runout_ticks ^ 1u}}) {
            matching.qualifier_draw = wrong;
            rejects([&] { read_ride_script(file, matching, nullptr, nullptr, &draw); },
                    "Qualifier playback accepted mismatched launch metadata");
        }
        for (const auto& other : {selection, arcade, network, championship})
            rejects([&] { read_ride_script(file, other, &race_draw, &recorded, &draw); },
                    "Qualifier recording played in another mode");
        for (const auto& other : judged_modes) {
            if (other.flag == selected.flag) continue;
            auto wrong = selection;
            wrong.*other.flag = true;
            rejects([&] { read_ride_script(file, wrong, nullptr, &recorded, &draw); },
                    "Recording played in the wrong judged mode");
            wrong.*selected.flag = true;
            rejects([&] { read_ride_script(file, wrong, nullptr, &recorded, &draw); },
                    "Playback accepted conflicting judged modes");
        }
    }

    std::optional<QualifierDraw> draw = aborted;
    bool recorded = false;
    const auto reject_header = [&](const json& header) {
        std::ofstream(bad) << header.dump() << '\n' << event << '\n';
        rejects([&] { read_ride_script(bad, qualifier, nullptr, &recorded, &draw); },
                "Invalid qualifier header accepted");
    };
    for (const auto* key : {mode, seed, phase, runout}) {
        auto wrong = metadata;
        wrong.erase(key);
        reject_header(wrong);
        for (const auto* value : {"-1", "null", R"("1")", "1.0", "4294967296"}) {
            wrong[key] = json::parse(value);
            reject_header(wrong);
        }
        wrong[key] = key != mode;
        reject_header(wrong);
    }
    for (const auto& other : judged_modes) {
        if (other.flag == selected.flag) continue;
        auto wrong = metadata;
        wrong[other.key] = true;
        reject_header(wrong);
        wrong[other.key] = false;
        reject_header(wrong);
    }
    for (const auto* key : {"arcade_seed", "network_lane", "championship_race", "race_draw_seed", "race_load_seed"}) {
        auto wrong = metadata;
        wrong[key] = 0u;
        reject_header(wrong);
    }
    auto wrong = metadata;
    wrong[sound_indices] = recorded_sound_indices;
    reject_header(wrong);
    wrong = metadata;
    wrong[phase] = RideAudioClock::calls_per_dispatch;
    reject_header(wrong);
    wrong = metadata;
    wrong[runout] = 322u;
    reject_header(wrong);
    wrong = metadata;
    wrong["simulation_version"] = 15u;
    reject_header(wrong);
    for (const auto version : {31u, 39u, 40u, 41u, 42u, 43u, 44u}) {
        if (version == selected.simulation || (version == 31 && qualifier.time_qualifier) ||
            ((version == 39 || version == 44) && trick)) continue;
        wrong["simulation_version"] = version;
        reject_header(wrong);
    }

    auto playback = PipePlayback::assisted;
    std::ofstream(bad) << metadata.dump() << '\n';
    rejects([&] { read_ride_script(bad, qualifier, nullptr, &recorded, &draw, &playback); },
            "Truncated qualifier recording accepted");
    require(draw == aborted && !recorded && playback == PipePlayback::assisted,
            "Failed playback published qualifier metadata");

    auto assisted = qualifier;
    assisted.pipe_assist = true;
    assisted.qualifier_draw = aborted;
    const auto wall = folder / "assisted.jsonl";
    if (trick) {
        assisted.qualifier_draw->legacy_trick = true;
        rejects([&] { RideRecorder legacy(wall, assisted); }, "Unit-rate trick tape accepted assistance");
        assisted.qualifier_draw->legacy_trick = false;
        RideRecorder recorder(wall, assisted);
        recorder.record(0, {.jump = true}, false);
        recorder.record(1, {}, false);
        recorder.finish(1);
        json header;
        std::ifstream(wall) >> header;
        require(header.at("simulation_version") == 44, "Wrong assisted trick version");
        playback = PipePlayback::current;
        require(read_ride_script(wall, qualifier, nullptr, &recorded, &draw, &playback).front().keys.jump &&
                recorded && draw == QualifierDraw{0, 0, 1} && playback == PipePlayback::assisted,
                "Assisted trick playback lost its launch, runout or wall behavior");
    } else {
        rejects([&] { RideRecorder recorder(wall, assisted); }, "Time or Practice recorded assisted controls");
    }

    const auto solo = folder / "qualifier-old-solo.jsonl";
    RideRecorder solo_recorder(solo, selection);
    solo_recorder.record(0, {.left = true}, false);
    rejects([&] { solo_recorder.finish(1); }, "Regular solo accepted a qualifier runout");
    solo_recorder.finish();
    json solo_event;
    std::ifstream(solo) >> metadata >> solo_event;
    require(metadata.at("simulation_version") == 15 && !metadata.contains(mode) && !metadata.contains(seed) &&
            !metadata.contains(phase) && !metadata.contains(runout), "Qualifier fields leaked into a regular solo header");
    if (qualifier.championship_practice) {
        require(read_ride_script(solo, qualifier, nullptr, &recorded, &draw).front().keys.left && recorded && !draw,
                "Legacy Practice did not retain solo input and clear the launch draw");
        auto pinned = qualifier;
        pinned.qualifier_draw = aborted;
        rejects([&] { read_ride_script(solo, pinned, nullptr, &recorded, &draw); },
                "Legacy Practice matched an explicit launch draw");
        auto unmarked = metadata;
        unmarked["simulation_version"] = selected.simulation;
        reject_header(unmarked);
    } else {
        rejects([&] { read_ride_script(solo, qualifier, nullptr, &recorded, &draw); },
                "Old solo recording played as a judged event");
    }
    for (const auto* key : {mode, seed, phase, runout}) {
        auto extra = metadata;
        if (key == mode) extra[key] = true;
        else extra[key] = 0u;
        if (qualifier.championship_practice) reject_header(extra);
        std::ofstream(bad) << extra.dump() << '\n' << solo_event.dump() << '\n';
        rejects([&] { read_ride_script(bad, selection, nullptr, &recorded, &draw); },
                "Regular solo accepted stray qualifier metadata");
    }
    require(read_ride_script(solo, selection, nullptr, &recorded, &draw, &playback).front().keys.left &&
            recorded && !draw && playback == PipePlayback::legacy, "Solo playback lost its legacy behavior");
    draw = completed;
    std::ofstream(bad) << R"({"tick":0,"keys":["forward"]})";
    require(read_ride_script(bad, qualifier, nullptr, &recorded, &draw, &playback).front().keys.forward &&
            !recorded && !draw && playback == PipePlayback::current,
            "Plain judged-event controls retained stale recording metadata");
}

void legacy_time_runout(const fs::path& folder) {
    using nlohmann::json;
    auto identity = selection;
    identity.time_qualifier = true;
    identity.qualifier_draw = QualifierDraw{17, 3, 0, true};
    const auto file = folder / "time-runout.jsonl";
    RideRecorder recorder(file, identity);
    rejects([&] { recorder.finish(301); }, "Empty legacy Time ride accepted a projected runout");
    recorder.record(0, {.forward = true}, false);
    recorder.record(2, {}, false);
    recorder.finish(301);
    json header, first, last;
    std::ifstream(file) >> header >> first >> last;
    require(header.at("simulation_version") == 31 && header.at("ticks") == 3,
            "Legacy Time recording changed its version or counted projected dispatches");
    identity.qualifier_draw.reset();
    std::optional<QualifierDraw> draw;
    const auto commands = read_ride_script(file, identity, nullptr, nullptr, &draw);
    require(draw == QualifierDraw{17, 3, 301, true} && commands.size() == 2 &&
            commands.back().tick == 2 && commands.back().keys == RideActions{},
            "Legacy Time tape lost its crossing or projected runout");
    identity.qualifier_draw = QualifierDraw{17, 3, 301};
    rejects([&] { read_ride_script(file, identity); }, "Legacy Time tape matched a full-input launch");
    identity.qualifier_draw.reset();
    const auto bad = folder / "bad-time.jsonl";
    header["simulation_version"] = 40u;
    std::ofstream(bad) << header << '\n' << first << '\n' << last << '\n';
    rejects([&] { read_ride_script(bad, identity, nullptr, nullptr, &draw); },
            "Full-input Time accepted a projected runout longer than the ride");
    header["simulation_version"] = 31u;
    header["events"] = header["ticks"] = 0u;
    std::ofstream(bad) << header << '\n';
    rejects([&] { read_ride_script(bad, identity, nullptr, nullptr, &draw); },
            "Legacy Time accepted projected runout without a crossing tick");
}

void judged_runout(const fs::path& folder, JudgedMode selected) {
    using nlohmann::json;
    auto identity = selection;
    identity.*selected.flag = true;
    identity.qualifier_draw = QualifierDraw{17, 3, 0};
    const auto file = folder / selected.key / "runout.jsonl";
    RideRecorder recorder(file, identity);
    rejects([&] { recorder.record(1, {}, false); }, "Judged ride omitted its first control tick");
    recorder.record(0, {.forward = true}, false); // crossing
    rejects([&] { recorder.record(2, {}, false); }, "Judged ride skipped a runout control tick");
    recorder.record(1, {}, false);
    recorder.record(2, {.stick = StickAxes{-512, 4096}}, true);
    rejects([&] { recorder.finish(3); }, "Judged runout included the crossing");
    rejects([&] { recorder.finish(4); }, "Judged runout exceeded the ride");
    recorder.finish(2);

    identity.qualifier_draw.reset();
    std::optional<QualifierDraw> draw;
    const auto commands = read_ride_script(file, identity, nullptr, nullptr, &draw);
    require(draw == QualifierDraw{17, 3, 2}, "Judged tape lost its runout timing");
    if (identity.time_qualifier) {
        identity.qualifier_draw = QualifierDraw{17, 3, 2, true};
        rejects([&] { read_ride_script(file, identity); }, "Full-input Time matched a legacy launch");
        identity.qualifier_draw.reset();
    }
    if (identity.trick_qualifier || identity.exhibition) {
        identity.qualifier_draw = QualifierDraw{17, 3, 2, false, true};
        rejects([&] { read_ride_script(file, identity); }, "Shot-rate tape matched a unit-rate launch");
        identity.qualifier_draw.reset();

        std::string tape, line;
        std::ifstream source(file);
        while (std::getline(source, line)) tape += line + '\n';
        const auto version = tape.find(R"("simulation_version":41)");
        require(version != std::string::npos, "Missing trick simulation version");
        tape.replace(version, sizeof(R"("simulation_version":41)") - 1, R"("simulation_version":39)");
        const auto legacy = file.parent_path() / "unit-rate.jsonl";
        std::ofstream(legacy) << tape;
        auto playback = PipePlayback::current;
        const auto previous = read_ride_script(legacy, identity, nullptr, nullptr, &draw, &playback);
        require(playback == PipePlayback::legacy, "Unit-rate trick tape enabled wall assistance");
        require(draw == QualifierDraw{17, 3, 2, false, true}, "Lost unit-rate snow or legacy trick runout");
        identity.qualifier_draw = QualifierDraw{17, 3, 2};
        rejects([&] { read_ride_script(legacy, identity); }, "Unit-rate tape matched a shot-rate launch");
        identity.qualifier_draw = draw;
        identity.qualifier_draw->runout_ticks = 0;
        const auto copy = file.parent_path() / "unit-rate-copy.jsonl";
        RideRecorder rerecord(copy, identity);
        for (const auto& command : previous) rerecord.record(command.tick, command.keys, command.recover);
        rerecord.finish(draw->runout_ticks);
        std::ifstream replay(copy);
        std::string output;
        while (std::getline(replay, line)) output += line + '\n';
        require(output == tape, "Rerecording a v39 trick tape changed its simulation or inputs");
        identity.qualifier_draw.reset();
    }
    RideScriptCursor cursor(commands);
    RideActions keys;
    bool recover = false;
    cursor.apply(0, keys, recover);
    require(keys.forward && !recover, "Missing crossing command");
    cursor.apply(1, keys, recover);
    require(keys == RideActions{} && !recover, "Runout retained the crossing input after release");
    cursor.apply(2, keys, recover);
    require(keys.stick == StickAxes{-512, 4096} && recover, "Last runout tick lost its recovery or raw axes");
    recover = false;
    cursor.apply(3, keys, recover);
    require(!recover, "Final recovery repeated after the runout");

    json header, crossing, release, last;
    std::ifstream(file) >> header >> crossing >> release >> last;
    require(header.at("ticks") == 3 && last.at("tick") == 2, "Judged tape ended before the last dispatch");
    const auto bad = folder / selected.key / "bad-runout.jsonl";
    const auto reject = [&] {
        std::ofstream(bad) << header << '\n' << crossing << '\n' << release << '\n' << last << '\n';
        rejects([&] { read_ride_script(bad, identity, nullptr, nullptr, &draw); }, "Invalid judged runout accepted");
    };
    for (const auto count : {3u, 4u}) {
        header["qualifier_runout_ticks"] = count;
        reject();
    }
    header["qualifier_runout_ticks"] = 2u;
    for (const auto tick : {1u, 3u, 4u}) {
        last["tick"] = tick;
        reject();
    }
}

void invalid_inputs(const fs::path& folder) {
    const auto file = folder / "bad.jsonl";
    for (const auto* text : {"", "{", "null", R"({"tick":0})", R"({"tick":0,"keys":null})",
                            R"({"tick":0,"keys":[true]})", R"({"tick":-1,"keys":[]})", R"({"tick":0.5,"keys":[]})",
                            R"({"tick":0,"keys":[],"tick":1})", R"({"tick":1000001,"keys":[]})"}) {
        std::ofstream(file) << text;
        rejects([&] { read_ride_script(file, selection); }, "Malformed event was accepted");
    }
    for (const auto* stick : {"null", "{}", "[]", "[0]", "[0,0,0]", "[0.0,1]", "[0,1e0]", "[true,0]",
                              R"([0,"1"])", "[[0],0]", "[-32769,0]", "[0,32768]", "[18446744073709551615,0]",
                              "[0,-9223372036854775808]", R"([0,0],"stick":[1,2])", R"([0,0],"extra":0)"}) {
        std::ofstream(file) << R"({"tick":0,"keys":[],"stick":)" << stick << '}';
        rejects([&] { read_ride_script(file, selection); }, "Malformed stick accepted");
    }
    for (const auto* key : {"left", "right", "forward", "backward", "trick"}) {
        std::ofstream(file) << R"({"tick":0,"keys":[")" << key << R"("],"stick":[0,0]})";
        rejects([&] { read_ride_script(file, selection); }, "Keyboard action accepted with a joystick");
    }
    for (const auto* pair : {"null", "{}", "[]", "[0]", "[0,1,2]", "[0.0,0]", "[0,true]", R"(["1",0])",
                             "[-1,0]", "[0,65536]", "[18446744073709551615,0]", R"([0,0],"mouse":[1,2])",
                             R"([0,0],"stick":[0,0])", R"([0,0],"extra":0)"}) {
        std::ofstream(file) << R"({"tick":0,"keys":[],"mouse":)" << pair << '}';
        rejects([&] { read_ride_script(file, selection); }, "Malformed or mixed mouse event accepted");
    }
    std::ofstream(file) << R"({"tick":0,"keys":[],"mouse":[0,)" << MouseAxes::maximum + 1 << "]}";
    rejects([&] { read_ride_script(file, selection); }, "Out-of-range mouse counter accepted");
    for (const auto* key : {"left", "right", "forward", "backward", "cant", "trick"}) {
        std::ofstream(file) << R"({"tick":0,"keys":[")" << key << R"("],"mouse":[512,512]})";
        rejects([&] { read_ride_script(file, selection); }, "Incompatible action accepted with a mouse");
    }
    for (const auto& tail : {std::string(512, ' '), std::string("\0garbage", 8)}) {
        std::ofstream(file) << R"({"tick":0,"keys":[]})" << tail;
        rejects([&] { read_ride_script(file, selection); }, "Overlong or NUL-truncated event was accepted");
    }
    rejects([&] { RideRecorder existing(file, selection); }, "Existing recording accepted");
    rejects([&] { RideRecorder missing(folder / "missing" / "ride", selection); }, "Missing output directory accepted");
    const auto link = folder / "link";
    fs::create_symlink(folder / "missing", link);
    rejects([&] { RideRecorder dangling(link, selection); }, "Dangling recording symlink accepted");

    const auto other = folder / "other.jsonl";
    auto bad = selection;
    bad.edition.clear();
    rejects([&] { RideRecorder incomplete(other, bad); }, "Recording without an edition accepted");
    bad = selection;
    bad.player = other.string();
    rejects([&] { RideRecorder private_path(other, bad); }, "Absolute player path accepted");
    RideRecorder recorder(other, selection);
    rejects([&] { recorder.record(0, {.trick=true, .stick=StickAxes{}}, true); }, "Invalid joystick state recorded");
    rejects([&] { recorder.record(0, {.stick=StickAxes{}, .mouse=MouseAxes{}}, false); }, "Mixed axes recorded");
    rejects([&] { recorder.record(0, {.cant=true, .mouse=MouseAxes{}}, false); }, "Mouse cant recorded");
    rejects([&] { recorder.record(0, {.mouse=MouseAxes{MouseAxes::maximum + 1, 0}}, false); },
            "Out-of-range mouse counter recorded");
    recorder.record(0, {}, false);
    rejects([&] { recorder.record(0, {.left=true}, false); }, "Repeated tick accepted after unchanged input");
    rejects([&] { recorder.record(1'000'001, {}, false); }, "Out-of-range tick accepted");
    std::ofstream(other) << R"({"tick":42,"keys":["jump"]})";
    recorder.reset();
    rejects([&] { recorder.finish(); }, "Recording replaced a file created during play");
    require(read_ride_script(other, selection).front().keys.jump, "Restart or finish damaged another recording");
}
} // namespace

int main() {
    Fixture fixture;
    playback(fixture.folder / "input.jsonl");
    recording(fixture.folder);
    joystick(fixture.folder);
    mouse(fixture.folder);
    compatibility(fixture.folder);
    field_draws(fixture.folder);
    cold_field_draws(fixture.folder);
    legacy_field_draws(fixture.folder);
    legacy_time_runout(fixture.folder);
    for (const auto& mode : judged_modes) {
        qualifier_draws(fixture.folder, mode);
        judged_runout(fixture.folder, mode);
    }
    invalid_inputs(fixture.folder);
}
