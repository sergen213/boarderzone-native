#include "championship.hpp"
#include "live_ride.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "review_recording.hpp"
#include "ride_script.hpp"
#include "rival_pilot.hpp"
#include "time_attack.hpp"
#include "timed_qualification.hpp"
#include "unlocks.hpp"

#include <bit>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
std::uint32_t number(std::string_view text, int base, const char* error = "Invalid trace argument") {
    std::uint32_t word;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, word, base);
    if (result.ec != std::errc{} || result.ptr != end) throw std::invalid_argument(error);
    return word;
}

void hex_vector(std::ostream& out, glm::vec3 value, char separator) {
    out << std::setw(8) << std::bit_cast<std::uint32_t>(value.x) << separator
        << std::setw(8) << std::bit_cast<std::uint32_t>(value.y) << separator
        << std::setw(8) << std::bit_cast<std::uint32_t>(value.z);
}

void trace_review(const boarder::Installation& game, boarder::LiveRide& ride, std::string_view course,
                  boarder::TimedQualification& timed, std::uint32_t seed,
                  unsigned pending_live_cycles, const char* paint_file) {
    using namespace boarder;
    std::ifstream paints(paint_file);
    if (!paints) throw std::runtime_error("Cannot open replay Paint schedule");
    auto snow = timed.take_snow();
    if (!snow) throw std::runtime_error("Review Paint trace requires snowfall");

    const auto& track = ride.review();
    auto& sampler = ride.sampler();
    sampler.begin_review(track.poses);
    ReviewActor actor(track.path);
    ReviewClock clock;
    LiveCamera camera(game, ride, course_content_directory(course), 1, 1, false, false);
    camera.reset_observer(timed.observer_history());
    camera.start_review(actor.frame(), sampler);
    if (camera.shot != CourseShot::Spectator)
        throw std::runtime_error("Review Paint trace requires spectator shots");

    std::cout << "\nreplay_paint_ordinal\tcompleted_replay_dispatches\tcenter_x_hex\tcenter_y_hex\tcenter_z_hex"
                 "\tpre_paint_crt_hex\tpost_paint_crt_hex\n";
    std::uint64_t ordinal = 0, dispatches = 0;
    std::string line;
    while (std::getline(paints, line)) {
        const auto cycles = number(line, 10, "Invalid replay Paint cycle count");
        if (cycles > 20) throw std::runtime_error("Expected at most 20 cycles per replay Paint");
        if (cycles < pending_live_cycles)
            throw std::runtime_error("First replay Paint does not cover the unpainted live cycles");
        // The first Paint still admits the pending live cycles for snowfall,
        // but only the remaining cycles move the recorded actor.
        const auto replay_cycles = cycles - pending_live_cycles;
        pending_live_cycles = 0;
        for (unsigned i = 0; i < replay_cycles; ++i) {
            const RecoveryView observer{camera.pose.eye, camera.pose.forward, camera.cone_depth};
            const auto step = actor.step(clock.rate(), observer, camera.first_person(), true);
            if (step == ReviewStep::stop) clock.stop();
            if (step == ReviewStep::rewind) {
                actor.reset();
                clock.reset();
                actor.step(0, observer, camera.first_person(), true);
                camera.rewind_review(actor.frame(), sampler);
            } else {
                camera.follow_review(actor.frame(), sampler);
            }
            clock.finish_cycle(&camera.director);
            if (clock.rate() != 1.f) throw std::runtime_error("Review Paint trace requires unit playback rate");
            ++dispatches;
        }
        const auto before = seed;
        snow->paint_race(camera.pose.eye, camera.pose.forward, cycles, seed);
        std::cout << std::dec << ++ordinal << '\t' << dispatches << '\t' << std::hex;
        hex_vector(std::cout, snow->center(), '\t');
        std::cout << '\t' << std::setw(8) << before << '\t' << std::setw(8) << seed << '\n';
    }
    if (!ordinal || paints.bad() || !paints.eof()) throw std::runtime_error("Incomplete replay Paint schedule");
    sampler.end_review();

    std::cerr << std::uppercase << std::hex << std::setfill('0')
              << "review_final_seed=" << std::setw(8) << seed << " center=";
    hex_vector(std::cerr, snow->center(), ',');
    std::cerr << " forward=";
    hex_vector(std::cerr, camera.pose.forward, ',');
    std::cerr << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    using namespace boarder;
    const bool paint_ticks = argc >= 9 && std::string_view(argv[8]) == "--paint-ticks";
    const bool review_paints = argc == 11 && paint_ticks && std::string_view(argv[9]) == "--review-paints";
    if (!(argc == 8 || (argc == 9 && paint_ticks) || review_paints)) throw std::invalid_argument(
        "Usage: test_time_reference GAME PROFILE WEATHER LOAD_SEED_HEX SOUND_PHASE INPUTS LAST_TICK "
        "[--paint-ticks [--review-paints FILE]]");
    std::ios::sync_with_stdio(false);
    const Installation game(argv[1]);
    auto profile = load_championship(argv[2]);
    if (profile.qualifier) throw std::runtime_error("Use the profile before qualifying");
    const auto course = profile.course();
    const auto character = career_character(profile.career.human);
    const auto board = career_board(profile.career.human);
    const auto goofy = read_course_defaults(game).goofy;
    const auto seed = number(argv[4], 16);
    const auto phase = number(argv[5], 10);
    const auto last = number(argv[7], 10);
    if (!last || phase >= RideAudioClock::calls_per_dispatch) throw std::invalid_argument("Invalid phase or duration");
    RideIdentity identity{game_edition(game), course, character, board, argv[3], {}, goofy};
    identity.time_qualifier = true;
    std::optional<QualifierDraw> recorded;
    const auto changes = read_ride_script(argv[6], identity, nullptr, nullptr, &recorded);
    if (recorded && (recorded->load_seed != seed || recorded->sound_phase != phase))
        throw std::runtime_error("Recording and requested qualification start differ");
    if (review_paints && (!recorded || !recorded->runout_ticks))
        throw std::runtime_error("Review Paint trace requires a measured qualification runout");
    RideScriptCursor inputs(changes);
    std::optional<SnowField> origin;
    LiveRide ride(game, course, character, board, identity.weather, false, RaceDistance::FirstCheckpoint,
                  goofy, RideLoad{seed, &origin});
    if (review_paints) ride.enable_review();
    TimedQualification timed(game, ride, course, character, std::move(origin), phase,
                             recorded ? recorded->runout_ticks : 0);
    std::cerr << std::hex << "placement=" << ride.placement_seed() << " playlist=" << ride.seed_after_placement()
              << " ride=" << timed.random_state() << '\n';
    std::cout << "completed_tick\tcrt_hex";
    if (paint_ticks) std::cout << "\tpre_paint_crt_hex";
    std::cout << '\n' << std::uppercase << std::setfill('0');
    unsigned tick = 0;
    const auto advance = [&](unsigned boundary, std::optional<unsigned> cycles) {
        while (tick < boundary && !timed.replay_due()) {
            if (ride.frame().terminal() && !ride.frame().crossed_finish()) break;
            RideActions keys{};
            bool recover = false;
            // Script events are zero-based; Paint boundaries count completed updates.
            inputs.apply(tick, keys, recover);
            ++tick;
            std::optional<std::uint32_t> before_paint;
            if (paint_ticks) {
                timed.step(keys, recover, std::nullopt);
                if (cycles && tick == boundary) {
                    before_paint = timed.random_state();
                    timed.paint_snow(*cycles);
                }
            } else timed.step(keys, recover);
            std::cout << std::dec << tick << '\t' << std::hex << std::setw(8) << timed.random_state();
            if (paint_ticks) {
                std::cout << '\t';
                if (before_paint) std::cout << std::setw(8) << *before_paint;
                else std::cout << "-1";
            }
            std::cout << '\n';
        }
    };
    unsigned last_live_paint = 0;
    if (paint_ticks) {
        std::string line;
        while (std::getline(std::cin, line)) {
            const auto boundary = number(line, 10, "Invalid Paint tick");
            if (boundary <= last_live_paint) throw std::runtime_error("Unordered Paint ticks");
            if (boundary > last) throw std::runtime_error("Paint beyond the end of the qualification trace");
            if (review_paints && boundary == last)
                throw std::runtime_error("The judging dispatch must not be painted as live");
            const auto cycles = boundary - last_live_paint;
            if (cycles > 20) throw std::runtime_error("Expected at most 20 cycles per batch");
            advance(boundary, cycles);
            last_live_paint = boundary;
        }
        if (!last_live_paint || std::cin.bad() || !std::cin.eof() || last - last_live_paint > 20)
            throw std::runtime_error("Incomplete Paint schedule");
    }
    // A capture can end after the last update and before its Paint.
    advance(last, std::nullopt);
    if (review_paints) {
        if (tick != last || !timed.replay_due())
            throw std::runtime_error("LAST_TICK must end at the measured qualification runout");
        const auto& track = ride.review();
        if (track.path.points.size() != tick || track.poses.size() != tick)
            throw std::runtime_error("Incomplete qualification review recording");
    }
    if (timed.replay_due()) {
        const auto elapsed = ride.frame().elapsed;
        const auto split = timed.posted_split();
        profile.seed = timed.random_state();
        profile.qualify_for_race(game, Qualifier::Time,
                                 {.seconds = split, .finished = true, .finish_seconds = time_attack_seconds(elapsed)});
        std::cerr << "raw=" << std::bit_cast<std::uint32_t>(elapsed) << " split=" << std::bit_cast<std::uint32_t>(split)
                  << " before_judge=" << timed.random_state() << " after_judge=" << profile.seed << std::dec
                  << " crossing=" << ride.frame().tick << " runout=" << timed.runout_ticks() << '\n';
        if (review_paints) trace_review(game, ride, course, timed, profile.seed, last - last_live_paint, argv[10]);
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
