#include "championship.hpp"
#include "live_ride.hpp"
#include "club_stage.hpp"
#include "race_field.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "review_recording.hpp"
#include "ride_script.hpp"
#include "rival_pilot.hpp"
#include "time_attack.hpp"
#include "judged_ride.hpp"
#include "unlocks.hpp"

#include <bit>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::uint32_t number(std::string_view text, int base, const char* error = "Invalid trace argument") {
    std::uint32_t word;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, word, base);
    if (result.ec != std::errc{} || result.ptr != end) throw std::invalid_argument(error);
    return word;
}

struct PracticeRun {
    std::string inputs, live_paints;
    unsigned runout;
    std::string review_paints;
};

std::vector<PracticeRun> read_practice_chain(const char* path, std::string_view first_inputs) {
    std::ifstream chain(path);
    if (!chain) throw std::runtime_error("Cannot open Practice chain");
    std::vector<PracticeRun> runs;
    std::string line;
    while (std::getline(chain, line)) {
        std::string_view row(line);
        const auto column = [&] {
            const auto tab = row.find('\t');
            if (!tab || tab == row.npos) throw std::runtime_error("Expected four tab-separated Practice fields");
            const auto field = row.substr(0, tab);
            row.remove_prefix(tab + 1);
            return field;
        };
        const auto inputs = column();
        const auto paints = column();
        const auto runout = number(column(), 10, "Invalid Practice runout");
        if (!runout || row.empty() || row.find('\t') != row.npos)
            throw std::runtime_error("Expected measured Practice runout and review Paint file");
        if (runs.empty() && inputs != first_inputs)
            throw std::runtime_error("First Practice input must match INPUTS");
        runs.push_back({std::string(inputs), std::string(paints), runout, std::string(row)});
    }
    if (runs.empty() || chain.bad() || !chain.eof()) throw std::runtime_error("Incomplete Practice chain");
    return runs;
}

void hex_vector(std::ostream& out, glm::vec3 value, char separator) {
    out << std::setw(8) << std::bit_cast<std::uint32_t>(value.x) << separator
        << std::setw(8) << std::bit_cast<std::uint32_t>(value.y) << separator
        << std::setw(8) << std::bit_cast<std::uint32_t>(value.z);
}

void trace_practice_exit(const boarder::JudgedRide& ride, unsigned tick, std::size_t attempt = 0) {
    const auto& ring = ride.observer_history();
    if (attempt) {
        std::cerr << std::dec << "practice_attempt=" << attempt << std::hex << std::uppercase << std::setfill('0')
                  << " observer_next=" << std::setw(8) << ring.next << " observer_ring=";
    } else {
        std::cerr << std::dec << "practice_ticks=" << tick << " observer_next=" << ring.next
                  << " observer_count=" << ring.samples.size() << std::hex << std::uppercase << std::setfill('0')
                  << " practice_final_seed=" << std::setw(8) << ride.random_state() << " observer_ring=";
    }
    for (std::size_t i = 0; i < ring.samples.size(); ++i) {
        if (i) std::cerr << ';';
        hex_vector(std::cerr, ring.samples[i], ',');
    }
    std::cerr << '\n';
}

void sample_field(const boarder::RaceField& field) {
    // Match test_field_reference --trace-crt, with the moved phase between CRT and lanes.
    std::cout << std::dec << field.random_state() << '\t' << field.sound_phase() << "\t[";
    for (std::size_t lane = 0; lane < field.size(); ++lane) {
        const auto& rider = field.rider(lane);
        std::cout << (lane ? ",[" : "[");
        const auto words = [](glm::vec3 v) {
            std::cout << std::bit_cast<std::uint32_t>(v.x) << ',' << std::bit_cast<std::uint32_t>(v.y)
                      << ',' << std::bit_cast<std::uint32_t>(v.z);
        };
        words(rider.frame().position);
        std::cout << ',';
        words(rider.published_velocity());
        std::cout << ',';
        words(rider.frame().velocity);
        std::cout << ']';
    }
    std::cout << "]\n";
}

void trace_club_race(const boarder::Installation& game, const boarder::Championship& profile,
                     boarder::RideIdentity& identity, const boarder::LiveRide& ride,
                     boarder::JudgedRide& timed, unsigned last, const char* input_file, const char* paint_file) {
    using namespace boarder;
    ClubStage stage(ride, timed);
    // G 10140920 / 10140880 reshuffles both existing playlists on a
    // same-course launch, even when music playback is disabled.
    auto music = timed.take_music();
    music.shuffle_seed = stage.shuffle_seed;
    RaceDraw draw = stage.draw(music.route_seed());
    std::vector<RideCommand> commands;
    if (input_file) {
        identity.championship_practice = false;
        identity.time_qualifier = false;
        identity.championship_race = true;
        identity.race_draw = draw;
        commands = read_ride_script(input_file, identity);
    }
    RideScriptCursor inputs(commands);
    LiveRide human(game, identity.course, identity.player, identity.board, identity.weather, false,
                   RaceDistance::Full, identity.goofy, RideLoad{.retained = stage.track});
    RaceField field(game, profile, human, std::move(draw), &stage.snow);
    if (profile.qualifier == Qualifier::Time)
        std::cerr << std::dec << "human_lane=" << field.human_lane() << std::hex
                  << " shuffle_seed=" << std::setw(8) << stage.shuffle_seed
                  << " route_seed=" << std::setw(8) << field.draw().seed << '\n';
    std::cerr << std::hex << "post_route_crt=" << std::setw(8) << field.random_state();
    field.paint_launch_snow(stage.forward);
    std::cerr << " launch_crt=" << std::setw(8) << field.random_state()
              << std::dec << " launch_phase=" << field.sound_phase() << '\n';

    unsigned tick = 0;
    const auto advance = [&](unsigned boundary, bool paint) {
        if (boundary <= tick || boundary > last || boundary - tick > 20)
            throw std::runtime_error("Invalid Race Paint boundary or batch size");
        const auto cycles = boundary - tick;
        while (tick < boundary) {
            RideActions keys{};
            bool recover = false;
            inputs.apply(tick, keys, recover);
            ++tick;
            field.step_live(keys, recover, {}, paint && tick == boundary ? std::optional{cycles} : std::nullopt);
            sample_field(field);
        }
    };
    if (paint_file) {
        std::ifstream paints(paint_file);
        if (!paints) throw std::runtime_error("Cannot open Race Paint schedule");
        std::string line;
        while (std::getline(paints, line)) advance(number(line, 10, "Invalid Race Paint tick"), true);
        if (paints.bad() || !paints.eof()) throw std::runtime_error("Incomplete Race Paint schedule");
    }
    if (tick < last) advance(last, false);
}

void trace_score(float total, const std::array<float, 4>& components) {
    std::cerr << std::hex << std::uppercase << std::setfill('0')
              << " total=" << std::setw(8) << std::bit_cast<std::uint32_t>(total) << " components=";
    for (std::size_t i = 0; i < components.size(); ++i) {
        if (i) std::cerr << ',';
        std::cerr << std::setw(8) << std::bit_cast<std::uint32_t>(components[i]);
    }
    std::cerr << '\n';
}
void trace_review(boarder::LiveRide& ride, boarder::JudgedRide& timed,
                  unsigned pending_live_cycles, const char* paint_file, bool practice, bool print) {
    using namespace boarder;
    std::ifstream paints(paint_file);
    if (!paints) throw std::runtime_error("Cannot open replay Paint schedule");
    const auto* snow = timed.snow();
    if (!practice && print && !snow) throw std::runtime_error("Review Paint trace requires snowfall");

    const auto& track = ride.review();
    auto& sampler = ride.sampler();
    sampler.begin_review(track.poses);
    ReviewActor actor(track.path);
    ReviewClock clock;
    timed.begin_club_review();
    const auto& camera = timed.observer();
    if (!practice && print && camera.shot != CourseShot::Spectator)
        throw std::runtime_error("Review Paint trace requires spectator shots");

    if (print) {
        std::cout << "\nreplay_paint_ordinal\tcompleted_replay_dispatches\tcenter_x_hex\tcenter_y_hex\tcenter_z_hex"
                     "\tpre_paint_crt_hex\tpost_paint_crt_hex";
        if (practice)
            std::cout << "\teye_x_hex\teye_y_hex\teye_z_hex\tforward_x_hex\tforward_y_hex\tforward_z_hex\tsound_phase";
        std::cout << '\n';
    }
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
            }
            timed.follow_club_review(actor.frame(), sampler, {.rewind = step == ReviewStep::rewind});
            clock.finish_cycle(&camera.director);
            if (!practice && print && clock.rate() != 1.f)
                throw std::runtime_error("Review Paint trace requires unit playback rate");
            ++dispatches;
        }
        const auto before = timed.random_state();
        timed.paint_club_review(cycles, clock.rate());
        ++ordinal;
        if (!print) continue;
        std::cout << std::dec << ordinal << '\t' << dispatches << '\t' << std::hex;
        if (snow) hex_vector(std::cout, snow->center(), '\t');
        else std::cout << "-1\t-1\t-1";
        std::cout << '\t' << std::setw(8) << before << '\t' << std::setw(8) << timed.random_state();
        if (practice) {
            std::cout << '\t';
            hex_vector(std::cout, camera.pose.eye, '\t');
            std::cout << '\t';
            hex_vector(std::cout, camera.pose.forward, '\t');
            std::cout << std::dec << '\t' << timed.sound_phase();
        }
        std::cout << '\n';
    }
    if (!ordinal || paints.bad() || !paints.eof()) throw std::runtime_error("Incomplete replay Paint schedule");
    sampler.end_review();

    std::cerr << std::uppercase << std::hex << std::setfill('0')
              << "review_final_seed=" << std::setw(8) << timed.random_state() << " center=";
    if (snow) hex_vector(std::cerr, snow->center(), ',');
    else std::cerr << "none";
    if (practice) {
        std::cerr << " eye=";
        hex_vector(std::cerr, camera.pose.eye, ',');
        std::cerr << " review_phase=" << std::dec << timed.sound_phase() << std::hex;
    }
    std::cerr << " forward=";
    hex_vector(std::cerr, camera.pose.forward, ',');
    std::cerr << '\n';
}
void trace_heat(const boarder::Installation& game, const boarder::Championship& profile,
                boarder::Qualifier type, boarder::Discipline field, const boarder::LiveRide& ride,
                const boarder::JudgedRide& timed) {
    using namespace boarder;
    const auto& score = ride.frame().score.value();
    const QualifyingResult human{.score = score.total, .finished = true, .components = score.components};
    auto seed = timed.random_state();
    const auto heat = field == Discipline::Downhill
        ? qualify(game, profile.course(), profile.career, type, human, seed)
        : judge_event(game, profile.career, field, human, seed);
    std::cerr << std::hex << std::uppercase << std::setfill('0')
              << "before_judge=" << std::setw(8) << timed.random_state() << " after_judge=" << std::setw(8) << seed
              << std::dec << " crossing=" << ride.frame().tick << " runout=" << timed.runout_ticks() << '\n';
    // Results retain the original heat slots; heat.order has already been ranked.
    const auto entrants = race_grid(profile.career, field);
    for (std::size_t slot = 0; slot < entrants.size(); ++slot) {
        const auto& row = heat.results.at(slot);
        std::cerr << std::dec << "slot=" << slot << " rider=" << entrants[slot]
                  << " human=" << (entrants[slot] == profile.career.opponents.size());
        trace_score(row.score, row.components);
    }
}
} // namespace

int main(int argc, char** argv) try {
    using namespace boarder;
    constexpr auto usage = "Usage: test_time_reference GAME PROFILE WEATHER LOAD_SEED_HEX SOUND_PHASE INPUTS LAST_TICK "
                           "[--event practice|air|pipe|air-event|pipe-event] [--trace-observer] "
                           "[--practice-race N | --time-race N] [--race-inputs FILE] [--race-paints FILE] "
                           "[--practice-chain FILE | --time-runout N] [--paint-ticks [--review-paints FILE (Time only)]]";
    int arg = 8;
    auto type = Qualifier::Time;
    auto field = Discipline::Downhill;
    bool practice = false;
    if (argc > arg + 1 && std::string_view(argv[arg]) == "--event") {
        const std::string_view event(argv[arg + 1]);
        if (event == "practice") practice = true;
        else if (event == "air" || event == "air-event") type = Qualifier::BigAir;
        else if (event == "pipe" || event == "pipe-event") type = Qualifier::Halfpipe;
        else throw std::invalid_argument(usage);
        if (event.ends_with("-event")) field = type == Qualifier::BigAir ? Discipline::BigAir : Discipline::Halfpipe;
        arg += 2;
    }
    unsigned race_ticks = 0;
    const char* race_inputs = nullptr;
    const char* race_paints = nullptr;
    const bool tricks = type != Qualifier::Time;
    const bool time_qualifier = !tricks && !practice;
    if (!tricks && argc > arg + 1 && std::string_view(argv[arg]) == (practice ? "--practice-race" : "--time-race")) {
        race_ticks = number(argv[arg + 1], 10, "Invalid Race duration");
        if (!race_ticks) throw std::invalid_argument(usage);
        arg += 2;
        if (argc > arg + 1 && std::string_view(argv[arg]) == "--race-inputs") {
            race_inputs = argv[arg + 1];
            arg += 2;
        }
        if (argc > arg + 1 && std::string_view(argv[arg]) == "--race-paints") {
            race_paints = argv[arg + 1];
            arg += 2;
        }
    }
    unsigned measured_runout = 0;
    if (time_qualifier && argc > arg + 1 && std::string_view(argv[arg]) == "--time-runout") {
        measured_runout = number(argv[arg + 1], 10, "Invalid Time runout");
        if (!measured_runout) throw std::invalid_argument(usage);
        arg += 2;
    }
    std::vector<PracticeRun> chain;
    if (practice && argc > arg + 1 && std::string_view(argv[arg]) == "--practice-chain") {
        chain = read_practice_chain(argv[arg + 1], argv[6]);
        arg += 2;
    }
    const bool exhibition = field != Discipline::Downhill;
    const bool trace_observer = tricks && argc > arg && std::string_view(argv[arg]) == "--trace-observer";
    if (trace_observer) ++arg;
    const bool paint_ticks = argc > arg && std::string_view(argv[arg]) == "--paint-ticks";
    if (paint_ticks) ++arg;
    if ((race_ticks || !chain.empty()) && !paint_ticks) throw std::invalid_argument(usage);
    const bool review_paints = time_qualifier && paint_ticks && argc == arg + 2 &&
                               std::string_view(argv[arg]) == "--review-paints";
    if (!review_paints && (argc != arg || measured_runout || (time_qualifier && race_ticks)))
        throw std::invalid_argument(usage);
    std::ios::sync_with_stdio(false);
    const Installation game(argv[1]);
    auto profile = load_championship(argv[2]);
    if (profile.qualifier) throw std::runtime_error("Use the profile before qualifying");
    const auto course = exhibition ? event_course(profile.career, field) : qualifier_course(profile.course(), type);
    const auto character = career_character(profile.career.human);
    const auto board = career_board(profile.career.human);
    const auto goofy = read_course_defaults(game).goofy;
    const auto seed = number(argv[4], 16);
    const auto phase = number(argv[5], 10);
    const auto last = number(argv[7], 10);
    if (!last || phase >= RideAudioClock::calls_per_dispatch) throw std::invalid_argument("Invalid phase or duration");
    RideIdentity identity{game_edition(game), course, character, board, argv[3], {}, goofy};
    identity.time_qualifier = time_qualifier;
    identity.trick_qualifier = tricks && !exhibition;
    identity.exhibition = exhibition;
    identity.championship_practice = practice;
    std::optional<QualifierDraw> recorded;
    bool tape = false;
    PipePlayback pipe_playback;
    auto changes = read_ride_script(argv[6], identity, nullptr, &tape, &recorded, &pipe_playback);
    if (!chain.empty() && tape) throw std::runtime_error("Practice chain requires plain button scripts");
    if (practice && tape && !recorded) throw std::runtime_error("Solo recordings lack a Practice launch");
    if (recorded && (recorded->load_seed != seed || recorded->sound_phase != phase))
        throw std::runtime_error("Recording and requested qualification start differ");
    if (measured_runout && tape)
        throw std::runtime_error("A recorded ride supplies its own runout");
    if (review_paints && !measured_runout && (!recorded || !recorded->runout_ticks))
        throw std::runtime_error("Review Paint trace requires a measured qualification runout");
    RideScriptCursor inputs(changes);
    std::optional<SnowField> origin;
    LiveRide ride(game, course, character, board, identity.weather, false,
                  time_qualifier ? RaceDistance::FirstCheckpoint : RaceDistance::Full, goofy, RideLoad{seed, &origin, practice});
    ride.configure_pipe_playback(pipe_playback);
    if (review_paints || !chain.empty()) ride.enable_review();
    JudgedRide timed(game, ride, course, character, std::move(origin), phase,
                     recorded ? recorded->runout_ticks : measured_runout, exhibition, recorded && recorded->legacy_trick);
    std::cerr << std::hex << "placement=" << ride.placement_seed() << " playlist=" << ride.seed_after_placement()
              << " ride=" << timed.random_state() << '\n';
    const auto print_live_header = [&] {
        std::cout << "completed_tick\tcrt_hex";
        if (paint_ticks) std::cout << "\tpre_paint_crt_hex";
        if (tricks || practice) std::cout << "\tx_hex\ty_hex\tz_hex";
        if (practice) std::cout << "\tcontrol_state\tanimation_state\tsound_phase";
        if (practice || trace_observer)
            std::cout << "\tpre_move_crt_hex\teye_x_hex\teye_y_hex\teye_z_hex\tforward_x_hex\tforward_y_hex\tforward_z_hex";
        std::cout << '\n' << std::uppercase << std::setfill('0');
    };
    unsigned tick = 0;
    const auto advance = [&](unsigned boundary, std::optional<unsigned> cycles) {
        while (tick < boundary && !timed.replay_due()) {
            if (ride.frame().terminal() && !ride.frame().crossed_finish()) break;
            RideActions keys{};
            bool recover = false;
            // Script events are zero-based; Paint boundaries count completed updates.
            if (!recorded || !recorded->legacy_time || !ride.frame().crossed_finish())
                inputs.apply(tick, keys, recover);
            ++tick;
            std::optional<std::uint32_t> before_paint;
            const auto poll = timed.step(keys, recover, paint_ticks ? std::nullopt : std::optional{1u});
            if (paint_ticks && cycles && tick == boundary) {
                if ((tricks || !chain.empty()) && timed.replay_due())
                    throw std::runtime_error("The judging dispatch must not be painted as live");
                before_paint = timed.random_state();
                timed.paint_snow(*cycles);
            }
            if (race_ticks) continue;
            if (tricks && ride.frame().crossed_finish() && !timed.runout_ticks()) {
                const auto& score = ride.frame().score.value();
                std::cerr << std::dec << "human_tick=" << tick;
                trace_score(score.total, score.components);
            }
            std::cout << std::dec << tick << '\t' << std::hex << std::setw(8) << timed.random_state();
            if (paint_ticks) {
                std::cout << '\t';
                if (before_paint) std::cout << std::setw(8) << *before_paint;
                else std::cout << "-1";
            }
            if (tricks || practice) {
                std::cout << '\t';
                hex_vector(std::cout, ride.frame().position, '\t');
            }
            if (practice)
                std::cout << std::dec << '\t' << ride.frame().control_state << '\t' << ride.frame().animation_state
                          << '\t' << timed.sound_phase();
            if (practice || trace_observer) {
                const auto& pose = timed.observer_pose();
                std::cout << std::hex << '\t' << std::setw(8) << poll << '\t';
                hex_vector(std::cout, pose.eye, '\t');
                std::cout << '\t';
                hex_vector(std::cout, pose.forward, '\t');
            }
            std::cout << '\n';
        }
    };
    const auto play_live = [&](std::istream& paints, unsigned duration) {
        tick = 0;
        if (!race_ticks) print_live_header();
        unsigned painted = 0;
        if (paint_ticks) {
            std::string line;
            while (std::getline(paints, line)) {
                const auto boundary = number(line, 10, "Invalid Paint tick");
                if (boundary <= painted) throw std::runtime_error("Unordered Paint ticks");
                if (duration && boundary > duration) throw std::runtime_error("Paint beyond the end of the qualification trace");
                if (review_paints && boundary == duration)
                    throw std::runtime_error("The judging dispatch must not be painted as live");
                const auto cycles = boundary - painted;
                if (cycles > 20) throw std::runtime_error("Expected at most 20 cycles per batch");
                advance(boundary, cycles);
                if (!chain.empty() && tick != boundary) throw std::runtime_error("Paint after Practice ended");
                painted = boundary;
            }
            if (!painted || paints.bad() || !paints.eof() || (duration && duration - painted > 20))
                throw std::runtime_error("Incomplete Paint schedule");
        }
        // Later attempts have no supplied duration. Stop at the actual crossing
        // plus measured runout, within the first review Paint's batch.
        if (!duration) {
            if (painted > std::numeric_limits<unsigned>::max() - 20)
                throw std::runtime_error("Practice Paint tick overflow");
            duration = painted + 20;
        }
        advance(duration, std::nullopt);
        if (review_paints || !chain.empty()) {
            if (!timed.replay_due() || (review_paints && tick != last))
                throw std::runtime_error("LAST_TICK must end at the measured qualification runout");
            const auto& track = ride.review();
            if (track.path.points.size() != tick || track.poses.size() != tick)
                throw std::runtime_error("Incomplete qualification review recording");
        }
        return painted;
    };
    unsigned last_live_paint = 0;
    if (chain.empty()) {
        last_live_paint = play_live(std::cin, last);
        if (practice && tick != last) throw std::runtime_error("Practice ended before LAST_TICK");
        if (practice) trace_practice_exit(timed, tick);
    } else {
        for (std::size_t i = 0; i < chain.size(); ++i) {
            const auto& run = chain[i];
            if (i) {
                changes = read_ride_script(run.inputs, identity, nullptr, &tape);
                if (tape) throw std::runtime_error("Practice chain requires plain button scripts");
                inputs = RideScriptCursor(changes);
                timed.restart_practice(game, character, timed.sound_phase());
                if (!race_ticks) std::cout << '\n';
            }
            timed.set_practice_runout(run.runout);
            std::ifstream paints(run.live_paints);
            if (!paints) throw std::runtime_error("Cannot open Practice Paint schedule");
            std::cerr << std::dec << "practice_attempt=" << i + 1 << " start_phase=" << timed.sound_phase() << '\n';
            const auto painted = play_live(paints, i ? 0 : last);
            if (!i && tick != last) throw std::runtime_error("First Practice ended before LAST_TICK");
            std::cerr << std::dec << "practice_ticks=" << tick << std::hex << std::uppercase << std::setfill('0')
                      << " practice_final_seed=" << std::setw(8) << timed.random_state() << '\n';
            trace_review(ride, timed, tick - painted, run.review_paints.c_str(), true, !race_ticks);
            trace_practice_exit(timed, tick, i + 1);
        }
    }
    if (practice) {
        if (!race_ticks) return 0;
        profile.seed = timed.random_state();
        profile.lighting = identity.weather;
        profile.skip_qualification(game);
    } else if (timed.replay_due() && tricks) {
        trace_heat(game, profile, type, field, ride, timed);
    } else if (timed.replay_due()) {
        const auto elapsed = ride.frame().elapsed;
        const auto split = timed.posted_split();
        profile.seed = timed.random_state();
        profile.qualify_for_race(game, Qualifier::Time,
                                 {.seconds = split, .finished = true, .finish_seconds = time_attack_seconds(elapsed)});
        std::cerr << "raw=" << std::bit_cast<std::uint32_t>(elapsed) << " split=" << std::bit_cast<std::uint32_t>(split)
                  << " before_judge=" << timed.random_state() << " after_judge=" << profile.seed << std::dec
                  << " crossing=" << ride.frame().tick << " runout=" << timed.runout_ticks() << '\n';
        if (review_paints) {
            // The saved grid stops at judgment. The open Club keeps running
            // the same stream and observer through every subsequent Paint.
            profile.lighting = identity.weather;
            profile.qualifying_placement = ride.placement_seed();
            profile.qualifying_observer = timed.observer_history();
            timed.finish_judging(profile.seed);
            trace_review(ride, timed, last - last_live_paint, argv[arg + 1], false, !race_ticks);
        }
    }
    if (race_ticks)
        trace_club_race(game, profile, identity, ride, timed, race_ticks, race_inputs, race_paints);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
