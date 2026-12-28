#include "ride_script.hpp"
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>
#include <string>

namespace {
using namespace boarder;
namespace fs = std::filesystem;

const RideIdentity selection{"Boarder Zone", "Village Easy", "Renée", "Blue \"Ice\"", "night"};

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
    const auto reject_old = [&](const fs::path& path, const RideIdentity& id, unsigned version) {
        std::ifstream input(path);
        nlohmann::json header, command;
        input >> header >> command;
        header["simulation_version"] = version;
        std::ofstream(path) << header.dump() << '\n' << command.dump() << '\n';
        rejects([&] { read_ride_script(path, id); }, "Recording from an incompatible simulation accepted");
    };
    rejects([&] { read_ride_script(log, selection); }, "Network input played alone");
    peer.network = {1, 2};
    rejects([&] { read_ride_script(log, peer); }, "Network input used the wrong start marker");
    peer.network = {0, 3};
    rejects([&] { read_ride_script(log, peer); }, "Network input used the wrong field size");
    peer.network = {0, 2};
    for (unsigned version = 9; version <= 17; ++version) reject_old(log, peer, version);
    peer.network = {2, 2};
    rejects([&] { read_ride_script(log, peer); }, "Network input accepted an absent seat");
    auto arcade = selection;
    arcade.arcade_seed = 0u;
    rejects([&] { read_ride_script(file, arcade); }, "Solo recording played against Arcade opponents");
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
    for (unsigned version = 3; version <= 20; ++version) reject_old(race, arcade, version);
    reject_old(career, championship, 19);
    reject_old(career, championship, 20);

    std::string first, event;
    {
        std::ifstream input(file);
        std::getline(input, first);
        std::getline(input, event);
    }
    const auto metadata = nlohmann::json::parse(first);
    require(metadata.at("simulation_version") == 11 && read_ride_script(file, selection).front().keys.left,
            "Network protocol change broke solo recording compatibility");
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
    for (unsigned version = 1; version <= 10; ++version) {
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
    invalid_inputs(fixture.folder);
}
