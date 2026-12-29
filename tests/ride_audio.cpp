#include "ride_audio.hpp"

#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using namespace boarder;
using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-ride-audio-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create audio fixture"); }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }

    void write(const fs::path& file, const std::string& bytes) const {
        fs::create_directories((root / file).parent_path());
        std::ofstream output(root / file, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output << bytes;
    }

    void populate() const {
        write("Course.txt", R"(materials_file="Layers.txt";)");
        write("Layers.txt", R"(
            Material_Entry { Config_Entry { material_file="First.txt"; }; };
            Material_Entry { Config_Entry { material_file="Second.txt"; }; };
            Material_Entry { Config_Entry { material_file="Uninstalled.txt"; }; };
            Material_Entry { Config_Entry { material_file="Alias.txt"; }; };
        )");
        write("Data/Characters/PlrSndCnf.txt", R"(
            a=0.125; b=0.25; c=0.5; d=3; e=0.125; f=0.25; g=0.75;
            i=0.25; j=0.5; k=0.25; m=0.5; n=2; player_attenuation_floor=0.1;
        )");
        write("First.txt", R"(
            material_name="first"; sound_riding="SHARED.AU"; sound_riding_frequency=2;
            sound_riding_effect=0.1; sound_riding_volume=2;
            sound_canting="turn.au"; sound_canting_volume=3;
            sound_jump="first_jump.au"; sound_landing="first_landing.au";
        )");
        write("Second.txt", R"(
            material_name="second"; sound_riding="SHARED.AU"; sound_riding_volume=4;
            sound_canting="turn_second.au"; sound_jump="second_jump.au"; sound_jump_volume=3;
            sound_landing="second_landing.au"; sound_landing_volume=2;
        )");
        write("Alias.txt", R"(
            material_name="alias"; sound_riding="shared.au"; sound_riding_frequency=0.75;
            sound_canting="turn.au"; sound_jump="first_jump.au"; sound_landing="first_landing.au";
            sound_jump_volume=4; sound_jump_frequency=0.75;
            sound_landing_volume=0.25; sound_landing_frequency=1.5;
        )");
        const auto au = ".snd\0\0\0\x18\0\0\0\x02\0\0\0\x01\0\0\x2b\x11\0\0\0\x01\xff\x80"s;
        for (const auto file : {"shared.au", "turn.au", "turn_second.au", "second_jump.au", "second_landing.au"})
            write(file, au);
        write("first_landing.au", "not an AU");
    }
};

void timing() {
    const auto check_cadence = [](RideAudioClock clock, unsigned phase, unsigned first, unsigned second) {
        check(clock.phase() == phase, "incorrect initial sound phase");
        for (unsigned call = 1; call <= second; ++call) {
            check(!clock.advance(false) && clock.phase() == phase, "disabled observer advanced the sound clock");
            const bool dispatch = call == first || call == second;
            check(clock.advance(true) == dispatch, "observer dispatched on the wrong enabled call");
            phase = dispatch ? 0 : phase + 1;
            check(clock.phase() == phase, "incorrect phase after enabled observer call");
        }
    };
    check_cadence(RideAudioClock{}, 0, 6, 12);
    check_cadence(RideAudioClock{1}, 1, 5, 11);
    check_cadence(RideAudioClock{5}, 5, 1, 7);

    bool rejected = false;
    try {
        (void)RideAudioClock{RideAudioClock::calls_per_dispatch};
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected, "observer accepted a phase outside the cadence");
}

void events(const RideAudioBank& bank) {
    const HeightField terrain{4, 4, 1, std::vector<float>(16, 6)};
    RideAudioState state(bank);
    RideAudioInput input{{0, 1, 91, 70}, {1, 4, 1}, {4, 0, 0}, -0.5f, false, glm::vec3(1, 0, 0)};
    auto event = state.update(input, &terrain);
    check(event.edge == RideAudioEdge::unknown_previous_velocity && !event.impact.start && !event.unresolved_full_stop,
          "initial impact has unknown gain but a longitudinal board rules out full stop");
    check(event.riding.start && event.riding.base_volume == 0.625f && event.riding.base_rate == 2 &&
          event.canting.start && event.canting.base_volume == 0.375f,
          "incorrect loop scaling, cant magnitude or cap before smoothing");

    input.airborne = true;
    input.velocity = {0, -4, 0};
    input.tile = {0, 1, 70, 70};
    event = state.update(input, &terrain);
    check(event.material == 1 && event.edge == RideAudioEdge::jump && event.impact.file == "second_jump.au" &&
          event.impact.base_volume == 0.46875f, "jump must use new sample and post-decay gain");
    check(!event.canting.start && event.canting.file == "turn.au" && event.canting.base_volume == 0.28125f,
          "airborne loop changed material or failed to decay");
    event = state.update(input, &terrain);
    check(!event.impact.start && event.edge == RideAudioEdge::none, "jump repeated in air");

    input.airborne = false;
    input.velocity = {4, 0, 0};
    input.board_axis = glm::vec3(0, 0, 1);
    event = state.update(input, &terrain);
    check(event.edge == RideAudioEdge::landing && event.impact.file == "second_landing.au" &&
          event.impact.base_volume == 1 && event.full_stop.start && event.full_stop.base_volume == 0.5f &&
          event.hard_landing_speech,
          "landing used current velocity or applied landing multiplier to full stop");
    check(!event.riding.start && event.riding.base_rate == 2 && event.riding.base_volume == 0.703125f &&
          event.canting.start && event.canting.file == "turn_second.au", "shared sample was rebound or new loop ignored");
    check(state.update(input, &terrain).edge == RideAudioEdge::none, "landing repeated on ground");
    input.tile = {3, 1, 255, 0};
    event = state.update(input, &terrain);
    check(event.riding.start && event.riding.base_rate == 0.75f,
          "different sample key resolving to the same file failed to restart at its own rate");
    input.tile = {0, 1, 70, 70};

    input.airborne = true;
    const HeightField zero{4, 4, 1, std::vector<float>(16, 0)};
    input.position.y = -0.5f;
    input.velocity = {0, -3, 0};
    check(state.update(input, &zero).edge == RideAudioEdge::below_clearance, "jump at exact clearance threshold");
    input.airborne = false;
    input.velocity = {1, 0, 0};
    input.board_axis.reset();
    event = state.update(input, &terrain);
    check(event.edge == RideAudioEdge::crunch && event.impact.file == RideAudioBank::crunch &&
          event.impact.base_volume == 0.375f && event.unresolved_full_stop && !event.full_stop.start,
          "landing threshold equality or unknown board axis");
    input.airborne = true;
    input.velocity = {0, 12, 0};
    check(state.update(input, nullptr).edge == RideAudioEdge::unknown_clearance, "jump guessed without terrain");
    state.deactivate();
    input.airborne = false;
    input.velocity = {0, 0, 0};
    input.cant = 0;
    event = state.update(input, nullptr);
    check(event.edge == RideAudioEdge::landing && event.impact.base_volume == 1.5f &&
          event.riding.file.empty() && event.canting.file.empty() && !event.unresolved_full_stop,
          "observer re-entry must retain saved velocity and cap impact without restarting stopped loops");
}

void shared_material_shots(const RideAudioBank& bank) {
    // Both editions bind shots by sample identity even across a winning
    // material change (G 100a1956/66 and 100c3c30/70). The installed
    // asphalt and ice materials share both shot files at different gains.
    const HeightField terrain{4, 4, 1, std::vector<float>(16, 6)};
    RideAudioState state(bank);
    RideAudioInput input{{0, 3, 91, 70}, {1, 4, 1}, {4, 0, 0}, 0, false, glm::vec3(0, 0, 1)};
    state.update(input, &terrain);

    const auto takeoff = [&] {
        input.airborne = true;
        input.velocity = {0, -4, 0};
        return state.update(input, &terrain);
    };
    const auto land = [&] {
        input.airborne = false;
        input.velocity = {4, 0, 0};
        return state.update(input, &terrain);
    };
    input.tile = {0, 3, 70, 70};
    auto event = takeoff();
    check(event.material == 3 && event.edge == RideAudioEdge::jump && event.impact.start &&
          event.impact.file == "first_jump.au" && event.impact.base_rate == 1 && event.impact.base_volume == .125f,
          "A tied blend selected the alias but must keep the already-bound jump tuning");
    event = land();
    check(event.edge == RideAudioEdge::landing && event.impact.start && event.impact.file == "first_landing.au" &&
          event.impact.base_rate == 1 && event.impact.base_volume == .5f,
          "A material change retuned a still-bound landing sample");

    input.tile = {3, 1, 70, 71};
    state.update(input, &terrain); // A different winning sample clears each alias binding.
    input.tile = {3, 1, 71, 70};
    event = takeoff();
    check(event.edge == RideAudioEdge::jump && event.impact.start && event.impact.file == "first_jump.au" &&
          event.impact.base_rate == .75f && event.impact.base_volume == .8125f,
          "Returning to the alias after a different sample did not bind its jump tuning");
    event = land();
    check(event.impact.start && event.impact.file == "first_landing.au" &&
          event.impact.base_rate == 1.5f && event.impact.base_volume == .125f &&
          event.full_stop.start && event.full_stop.file == RideAudioBank::full_stop &&
          event.full_stop.base_rate == 1 && event.full_stop.base_volume == .5f,
          "Landing did not restore the alias tuning independently of the board stop");
}

void selection(const RideAudioBank& bank) {
    const HeightField terrain{4, 4, 1, std::vector<float>(16, 6)};
    RideAudioInput input{{0, 1, 255, 0}, {1, 4, 1}, {0, -4, 0}, -0.5f, true, glm::vec3(1, 0, 0)};
    RideAudioState rider(bank), neighbor(bank);
    auto event = rider.update(input, &terrain);
    check(event.edge == RideAudioEdge::none && event.riding.file.empty() && event.canting.file.empty(),
          "first airborne observation invented a takeoff or bound ground loops");
    input.airborne = false;
    input.velocity = {4, 0, 0};
    event = rider.update(input, &terrain);
    check(event.edge == RideAudioEdge::landing && event.impact.base_volume == 0.5f &&
          event.riding.start && event.canting.start, "first ground contact lost the observed air velocity");
    neighbor.update(input, &terrain);
    rider.deactivate();

    event = neighbor.update(input, &terrain);
    check(!event.riding.start && event.riding.base_volume == 0.9375f &&
          !event.canting.start && event.canting.base_volume == 0.65625f,
          "deselecting a rider interrupted another rider sharing the same samples");
    event = rider.update(input, &terrain);
    check(event.edge == RideAudioEdge::none && event.riding.file.empty() && event.canting.file.empty(),
          "same-ground re-entry replayed the landing or restarted stopped loops");
    input.tile = {0, 1, 0, 255};
    event = rider.update(input, &terrain);
    check(event.riding.file.empty() && event.canting.start && event.canting.file == "turn_second.au" &&
          event.canting.base_volume == 0.21875f, "only the changed key should restart with a fresh envelope");

    input.airborne = true;
    input.velocity = {0, -4, 0};
    event = rider.update(input, &terrain);
    check(event.edge == RideAudioEdge::jump && event.impact.base_volume == 0.703125f &&
          event.riding.file.empty(), "stopped riding loop lost the independently advancing jump gain");
    rider.deactivate();
    input.airborne = false;
    input.velocity = {4, 0, 0};
    input.tile = {3, 1, 255, 0};
    event = rider.update(input, &terrain);
    check(event.edge == RideAudioEdge::landing && event.riding.start && event.riding.base_rate == 0.75f &&
          event.riding.base_volume == 0.3125f && event.canting.start && event.canting.base_volume == 0.125f,
          "changed keys on re-entry did not restart both loops from zero");
}

void projections(const RideAudioBank& bank) {
    const HeightField terrain{4, 4, 1, std::vector<float>(16, 6)};
    RideAudioState state(bank);
    RideAudioInput input{{0, 1, 255, 0}, {1, 5.5f, 1}, {1, 0, 0}, 0, false, glm::vec3(0, 0, 1)};
    const auto first_contact = state.update(input, &terrain);
    check(first_contact.edge == RideAudioEdge::unknown_previous_velocity && first_contact.unresolved_full_stop &&
          !first_contact.full_stop.start && first_contact.hard_landing_speech,
          "unknown first impact gain must not suppress a transverse landing reaction");
    check(!state.update(input, &terrain).hard_landing_speech, "continued contact repeated the hard landing");
    input.board_axis = glm::vec3(0, 1, 0);
    input.airborne = true;
    input.velocity = {0, -3, 0};
    // Predicted Y is 4. At this knot the collision spline's stored
    // coefficients give a height just above 6, enough to clear threshold 2.
    check(state.update(input, &terrain).edge == RideAudioEdge::jump, "jump ignored collision spline rounding");

    input.airborne = false;
    input.velocity = {1, 0, 0};
    auto event = state.update(input, &terrain);
    check(event.edge == RideAudioEdge::crunch && event.impact.start && event.impact.file == RideAudioBank::crunch &&
          event.full_stop.start && event.full_stop.file == RideAudioBank::full_stop &&
          event.impact.base_volume == .375f && event.full_stop.base_volume == .375f &&
          event.hard_landing_speech && !event.unresolved_full_stop,
          "A transverse threshold-speed crunch must also request full stop and hard-landing speech");

    input.airborne = true;
    state.update(input, &terrain);
    input.airborne = false;
    // The projected squared length rounds up to 1, so the transverse
    // cosine is exactly the threshold, not slightly above it.
    input.board_axis = glm::vec3(0.8660254f, 0, 0.5f);
    event = state.update(input, &terrain);
    check(!event.full_stop.start && !event.unresolved_full_stop, "full stop at the rounded cosine threshold");

    // The exact sum is just below FLT_EPSILON. Rounding the smaller
    // component's square to float brings it up to the inclusive speed cutoff.
    constexpr float larger = 0x1.05p-12f, smaller = 0x1.f5ccfep-13f;
    const auto land = [&](glm::vec3 velocity, glm::vec3 board_axis) {
        input.airborne = true;
        state.update(input, &terrain);
        input.airborne = false;
        input.velocity = velocity;
        input.board_axis = board_axis;
        return state.update(input, &terrain).full_stop.start;
    };
    check(land({0, larger, smaller}, {1, 0, 0}), "full stop missed the rounded Z speed cutoff");
    check(land({0, smaller, larger}, {1, 0, 0}), "full stop missed the rounded Y speed cutoff");
    check(!land({smaller, larger, 0}, {0, 0, 1}), "full stop rounded the unspilled X square");
}

void material_settings() {
    Fixture fixture;
    fixture.populate();
    fixture.write("First.txt", R"(
        sound_canting_effect=0;
        sound_jump_frequency=0.5;
        sound_jump_frequency=1.5;
        Sound_Landing_Volume=8;
        sound_landing_volume=0.25;
    )");
    const Installation game(fixture.root);
    const auto report = inspect_ride_audio(game, "course.txt");
    const auto& layer = report.at("materials").at(0);
    check(layer.at("name") == "default" && report.at("samples").at("<not set>").at("error") == "missing",
          "omitted material fields lost the default name or missing sample diagnostic");
    for (const auto cue : {"riding", "canting", "jump", "landing"})
        check(layer.at(cue).at("file") == "<not set>" && !layer.at(cue).at("available"),
              "omitted sample replaced or marked available");
    check(layer.at("riding").at("effect") == 1 && layer.at("canting").at("effect") == 0,
          "omitted and explicit zero effects were conflated");

    const RideAudioBank bank(game, "course.txt");
    RideAudioState state(bank);
    const HeightField terrain{4, 4, 1, std::vector<float>(16, 6)};
    RideAudioInput input{{0, 1, 255, 0}, {1, 4, 1}, {4, 0, 0}, 0.5f, false, std::nullopt};
    auto event = state.update(input, &terrain);
    check(event.riding.start && event.riding.file == "<not set>" && event.riding.base_volume == 0.3125f &&
          event.riding.base_rate == 1 && event.canting.start && event.canting.base_volume == 0.125f,
          "missing loop request suppressed or effect used as gain");
    input.airborne = true;
    input.velocity = {0, -4, 0};
    event = state.update(input, &terrain);
    check(event.impact.start && event.impact.file == "<not set>" && event.impact.base_rate == 1.5f,
          "missing jump request lost its frequency");
    input.airborne = false;
    event = state.update(input, &terrain);
    check(event.impact.start && event.impact.file == "<not set>" && event.impact.base_volume == 0.125f &&
          event.impact.base_rate == 1, "missing landing request inherited jump tuning");

    fixture.write("Layers.txt", R"(Material_Entry { Config_Entry {
        material_file="Uninstalled.txt"; material_file="First.txt";
    }; };)");
    fixture.write("First.txt", R"(
        material_name="old"; material_name="new"; Material_Name="wrong";
        sound_riding="old.au"; sound_riding="new.au"; Sound_Riding="wrong.au";
    )");
    const RideAudioBank replacement(game, "course.txt");
    const auto& selected = replacement.materials.at(0).cues;
    check(selected && selected->name == "new" && selected->riding.file == "new.au",
          "audio did not follow the active palette entry and cue assignments");

    for (const auto key : {"material_name", "sound_riding", "sound_canting_volume",
                           "sound_jump_frequency", "sound_landing_effect"}) {
        fixture.write("First.txt", std::string(key) + "=invalid;");
        try {
            RideAudioBank invalid(game, "course.txt");
        } catch (const std::runtime_error& error) {
            check(std::string_view(error.what()).contains(key), "malformed field diagnostic lost its key");
            continue;
        }
        throw std::runtime_error("Malformed ride setting accepted: "s + key);
    }
}

void tuning_settings() {
    Fixture fixture;
    fixture.populate();
    fixture.write("Data/Characters/PlrSndCnf.txt", R"(
        a=8; a=0.125; A=1; c=0.5; B=1; K=1; Player_Attenuation_Floor=0.75;
    )");
    const Installation game(fixture.root);
    const RideAudioBank bank(game, "course.txt");
    RideAudioState state(bank);
    RideAudioInput input{{0, 1, 255, 0}, {}, {4, 0, 0}, 1, false, std::nullopt};
    const auto event = state.update(input, nullptr);
    check(event.riding.base_volume == 0.5f && event.canting.base_volume == 0 &&
          bank.tuning.canting_response == 0 && bank.tuning.attenuation_floor == 0.04f,
          "player sound assignments must use exact names, file order and constructor defaults");
    fixture.write("Data/Characters/PlrSndCnf.txt", "player_attenuation_floor=0.75; player_attenuation_floor=0;");
    check(RideAudioBank(game, "course.txt").tuning.attenuation_floor == 0,
          "explicit zero attenuation floor was replaced by an earlier assignment or the default");
}

void synthetic() {
    Fixture fixture;
    fixture.populate();
    const Installation game(fixture.root);
    const RideAudioBank bank(game, "course.txt");
    events(bank);
    shared_material_shots(bank);
    selection(bank);
    projections(bank);
    const auto report = inspect_ride_audio(game, "course.txt");
    check(report.at("materials").at(2).at("error") == "missing material", "missing layer disappeared from course");
    const auto& riding = report.at("materials").at(0).at("riding");
    check(riding.at("available") && riding.at("loop") && riding.at("frequency") == 2 &&
          report.at("samples").at("shared.au").at("frames") == 2, "loop availability and rate override");
    check(report.at("samples").at("first_jump.au").at("error") == "missing" &&
          !report.at("samples").at("first_landing.au").at("available") &&
          report.at("samples").at("first_landing.au").at("error") != "missing",
          "missing and malformed clips must be distinguishable");
}

void installed(const fs::path& root) {
    const Installation game(root);
    unsigned courses = 0, missing_layers = 0, loaded_layers = 0;
    for (const auto& [key, file] : game.files()) {
        if (!key.starts_with("data/levels/") || !key.ends_with("/resource_config.txt")) continue;
        const auto report = inspect_ride_audio(game, key);
        for (const auto& material : report.at("materials")) {
            if (material.contains("error")) {
                check(material.at("error") == "missing material" &&
                      !game.files().contains(material.at("file").get<std::string>()), "misreported material");
                ++missing_layers;
            } else {
                check(material.at("jump").at("available") && material.at("landing").at("available") &&
                      material.at("riding").at("available") && material.at("canting").at("available"),
                      "incomplete installed material");
                ++loaded_layers;
            }
        }
        for (const auto& sample : report.at("samples"))
            check(sample.at("available") && sample.at("frames") > 0, "unavailable installed ride cue");
        ++courses;
    }
    check(loaded_layers > 0, "No course sound materials found");
    std::cout << courses << " courses, " << loaded_layers << " material entries loaded, "
              << missing_layers << " material files missing\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        timing();
        tuning_settings();
        material_settings();
        synthetic();
        for (int i = 1; i < argc; ++i) installed(argv[i]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
