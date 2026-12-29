#include "arcade.hpp"
#include "championship.hpp"
#include "installation.hpp"
#include "race_field.hpp"
#include "ride_audio.hpp"
#include "ride_script.hpp"
#include "ride_music.hpp"
#include "snow_field.hpp"
#include "unlocks.hpp"

#include <bit>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
std::uint32_t number(std::string_view text, int base, std::string_view label) {
    std::uint32_t value;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value, base);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("Invalid " + std::string(label) + ": " + std::string(text));
    return value;
}

void vector_words(glm::vec3 value) {
    std::cout << std::bit_cast<std::uint32_t>(value.x) << ',' << std::bit_cast<std::uint32_t>(value.y)
              << ',' << std::bit_cast<std::uint32_t>(value.z);
}

void sample(const boarder::RaceField& field, bool trace_crt) {
    if (trace_crt) std::cout << field.random_state() << '\t';
    std::cout << '[';
    for (std::size_t lane = 0; lane < field.size(); ++lane) {
        const auto& rider = field.rider(lane);
        std::cout << (lane ? ",[" : "[");
        vector_words(rider.frame().position);
        std::cout << ',';
        vector_words(rider.published_velocity());
        std::cout << ',';
        vector_words(rider.frame().velocity);
        std::cout << ']';
    }
    std::cout << "]\n";
}

// Keep the original trajectories in the comparison process, not the simulation.
enum class ClockSample { none, completed, before_next_movement };

void trace_field(boarder::RaceField& field, unsigned last, ClockSample clock,
                 std::span<const boarder::RideCommand> commands = {}) {
    if (field.size() != 6) throw std::runtime_error("Field trace requires six grid lanes");
    for (std::size_t lane = 0; lane < field.size(); ++lane)
        if (!field.active(lane)) throw std::runtime_error("Field trace requires six active riders");

    std::string line;
    std::getline(std::cin, line);
    std::istringstream samples(std::move(line));
    unsigned tick = 0;
    const auto read_sample = [&]() -> unsigned {
        samples >> std::ws;
        if (samples.eof()) return 0;
        unsigned next;
        if (!(samples >> next) || !next) throw std::runtime_error("Invalid sample tick");
        if (next <= tick) throw std::runtime_error("Unordered sample ticks");
        if (next > last) throw std::runtime_error("Sample beyond the end of the field trace");
        if (clock == ClockSample::before_next_movement && next == last)
            throw std::runtime_error("Pre-movement sample requires a following update");
        return next;
    };
    auto next_sample = read_sample();
    if (!next_sample) throw std::runtime_error("Missing field samples");

    boarder::RideScriptCursor script(commands);
    const auto advance = [&](unsigned boundary, bool painted) {
        if (boundary <= tick) throw std::runtime_error("Unordered Paint ticks");
        if (boundary > last) throw std::runtime_error("Paint beyond the end of the field trace");
        const auto cycles = boundary - tick;
        if (cycles > 20) throw std::runtime_error("Expected at most 20 cycles per batch");
        while (tick < boundary) {
            boarder::RideActions keys{};
            bool recover = false;
            // Script events are zero-based; Paint and samples count completed updates.
            script.apply(tick, keys, recover);
            boarder::RaceField::BeforeMovement before = nullptr;
            if (clock == ClockSample::before_next_movement && next_sample && tick == next_sample) {
                before = [](const boarder::RaceField& live) { sample(live, true); };
                next_sample = read_sample();
            }
            ++tick;
            field.step_live(keys, recover, {}, painted && tick == boundary ? std::optional{cycles} : std::nullopt,
                            before);
            if (clock != ClockSample::before_next_movement && tick == next_sample) {
                sample(field, clock == ClockSample::completed);
                next_sample = read_sample();
            }
        }
    };
    while (std::getline(std::cin, line)) advance(number(line, 10, "Paint tick"), true);
    if (!tick || std::cin.bad() || !std::cin.eof()) throw std::runtime_error("Incomplete Paint schedule");
    // A debugger can stop between the last actor dispatch and Paint.
    if (tick < last) advance(last, false);
    std::cerr << field.report().dump() << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    using namespace boarder;
    auto clock = ClockSample::none;
    if (argc > 4) {
        const std::string_view option = argv[argc - 1];
        if (option == "--trace-crt") clock = ClockSample::completed;
        if (option == "--trace-before-movement") clock = ClockSample::before_next_movement;
        if (clock != ClockSample::none) --argc;
    }
    std::optional<unsigned> sound_phase;
    if (argc >= 6 && std::string_view(argv[argc - 2]) == "--sound-phase") {
        const auto phase = number(argv[argc - 1], 10, "--sound-phase");
        if (phase >= RideAudioClock::calls_per_dispatch)
            throw std::invalid_argument("--sound-phase must be an integer from 0 to 5");
        sound_phase = phase;
        argc -= 2;
    }
    std::optional<SoundIndexPhases> sound_indices;
    if (argc >= 6 && std::string_view(argv[argc - 2]) == "--sound-indices") {
        const std::string_view digits = argv[argc - 1];
        auto& phases = sound_indices.emplace();
        constexpr auto error = "--sound-indices must be six digits from 0 to 3";
        if (digits.size() != phases.size()) throw std::invalid_argument(error);
        for (std::size_t lane = 0; lane < phases.size(); ++lane) {
            const auto digit = digits[lane];
            if (digit < '0' || digit > '3') throw std::invalid_argument(error);
            phases[lane] = static_cast<unsigned char>(digit - '0');
        }
        argc -= 2;
    }
    const bool championship = (argc == 6 || argc == 8) && std::string_view(argv[4]) == "--championship";
    if (argc != 4 && (!championship || (argc == 8 && std::string_view(argv[6]) != "--ride-script")))
        throw std::invalid_argument(
            "Usage: test_field_reference GAME SEED_HEX LAST_TICK [--championship PROFILE [--ride-script FILE]] "
            "[--sound-indices DIGITS] [--sound-phase N] [--trace-crt | --trace-before-movement] < paint_ticks");
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    const auto seed = number(argv[2], 16, "SEED_HEX");
    const auto last = number(argv[3], 10, "LAST_TICK");
    const Installation game(argv[1]);
    RaceDraw draw{.seed = seed, .last_unranked = 0, .sound_phase = sound_phase.value_or(0)};
    if (sound_indices) draw.sound_indices = *sound_indices;
    if (championship) {
        const auto profile = load_championship(argv[5]);
        if (!profile.qualifier) throw std::runtime_error("Field trace requires a qualified Championship profile");
        const auto course = profile.course();
        const auto character = career_character(profile.career.human);
        const auto board = career_board(profile.career.human);
        // The profile does not store stance; the original menu default supplies it.
        const auto goofy = read_course_defaults(game).goofy;
        std::vector<RideCommand> commands;
        std::optional<RaceDraw> recorded;
        if (argc == 8) {
            const RideIdentity identity{game_edition(game), course, character, board, profile.lighting,
                                        std::nullopt, goofy, std::nullopt, true};
            commands = read_ride_script(argv[7], identity, &recorded);
            if (recorded) {
                if (recorded->seed != seed)
                    throw std::runtime_error("Ride recording race draw seed does not match SEED_HEX");
                if (sound_phase && recorded->sound_phase != *sound_phase)
                    throw std::runtime_error("Ride recording sound phase does not match --sound-phase");
                if (sound_indices && recorded->sound_indices != *sound_indices)
                    throw std::runtime_error("Ride recording sound indices do not match --sound-indices");
            }
        }
        if (!recorded && profile.cold_race && !profile.fixed_clock)
            throw std::runtime_error("Cold field trace requires a recorded start or --career-seed at import");
        const auto load_seed = championship_load_seed(profile, recorded);
        if (recorded) {
            draw = std::move(*recorded);
        } else {
            draw.observer = profile.qualifying_observer;
            draw.load_seed = load_seed;
        }
        std::optional<SnowField> origin;
        RideLoad load{load_seed.value_or(profile.qualifying_placement.value_or(1)),
                      load_seed ? &origin : nullptr};
        LiveRide human(game, course, character, board, profile.lighting, false, RaceDistance::Full, goofy, load);
        if (load_seed) {
            const ChampionshipMusic music{music_playlist(game, PlaylistUse::race), human.seed_after_placement()};
            if (music.route_seed() != seed)
                throw std::runtime_error("Cold start does not produce the specified pre-route SEED_HEX");
        }
        RaceField field(game, profile, human, std::move(draw), load.origin);
        trace_field(field, last, clock, commands);
    } else {
        constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
        constexpr auto character = "data/characters/akiko/plrcnf.txt";
        constexpr auto board = "data/boards/board_1/boardcnf.txt";
        const auto race = arcade_race(game, course, character, board, seed, "Player");
        LiveRide human(game, race.course, character, board, "night");
        RaceField field(game, race, human, draw);
        if (field.human_lane() != 0) throw std::runtime_error("Unexpected Arcade grid");
        trace_field(field, last, clock);
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
