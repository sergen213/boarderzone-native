#include "qualification.hpp"
#include "installation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-qualification-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create qualification fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }
};

void near(float value, float expected) {
    if (!(std::abs(value - expected) < 0.00001f))
        throw std::runtime_error("Expected " + std::to_string(expected) + ", got " + std::to_string(value));
}

void synthetic() {
    Directory temp;
    constexpr auto course = "data/levels/test/tracks/medium/resource_config.txt";
    const auto mountain = temp.root / "Data/Levels/Test";
    fs::create_directories(mountain / "Tracks/Medium");
    fs::create_directories(mountain / "Ramp/Easy");
    fs::create_directories(mountain / "Halfpipe/Easy");
    std::ofstream(mountain / "Tracks/Medium/AI_Times_Config.txt") << "ai_minimum_time=20; ai_maximum_time=30;";
    std::ofstream(mountain / "Ramp/Easy/AI_Qualification_Club_2_Config.txt")
        << "score_0=12; score_1=19; variance=2; min=14; max=19;";
    std::ofstream(mountain / "Halfpipe/Easy/AI_Qualification_Club_2_Config.txt")
        << "score_0=24; score_1=14; variance=2; min=0; max=40;";
    const Installation game(temp.root);
    Career career;
    career.human.name = "Nora";
    career.human.standings[0].club = 2;
    std::uint32_t seed = 1;
    const auto solo = qualify(game, course, career, Qualifier::Time,
                              {.seconds = 23, .finished = true, .finish_seconds = 23}, seed);
    if (solo.order != std::vector<std::size_t>{0} || solo.results.at(0).seconds != 23 || seed != 1)
        throw std::runtime_error("A solo run must not simulate opponents");
    career.opponents.resize(4);
    career.opponents[0].name = "Nora"; // The namesake in another club isn't in this heat.
    career.opponents[1].name = "nora";
    career.opponents[1].standings[0].club = career.opponents[3].standings[0].club = 2;
    const std::vector<std::size_t> original{1, 3, 4};
    const auto skipped = qualify(game, course, career, Qualifier::Skip, {}, seed);
    if (skipped.order != original || seed != 1 || qualifier_course(course, Qualifier::Skip) != course)
        throw std::runtime_error("Skipping changed the grid, course or random stream");
    const auto dnf = qualify(game, course, career, Qualifier::Time, {.seconds = 1}, seed);
    if (dnf.order != original || seed != 3357800067u || !dnf.results.at(0).finished || dnf.results.at(2).finished)
        throw std::runtime_error("An unfinished time overtook a finisher");
    near(dnf.results[0].seconds, 20.041f);
    near(dnf.results[1].seconds, 28.467f);
    seed = 1;
    const auto tie = qualify(game, course, career, Qualifier::Time, dnf.results[0], seed);
    if (tie.order != std::vector<std::size_t>{1, 4, 3})
        throw std::runtime_error("Time ties must preserve grid priority");

    seed = 1;
    const auto air = qualify(game, course, career, Qualifier::BigAir, {.score = 19}, seed);
    if (air.order != std::vector<std::size_t>{3, 4, 1} || seed != 3884216597u)
        throw std::runtime_error("Big Air tie, finish flag or judge draw mismatch");
    near(air.results.at(0).score, 14);
    near(air.results.at(1).score, 19);
    near(air.results[0].components[0], 6.538f);
    near(air.results[0].components[3], 7.462f);
    near(air.results[1].components[0], 9.5f);

    seed = 1;
    const auto pipe = qualify(game, course, career, Qualifier::Halfpipe, {.score = 25}, seed);
    if (pipe.order != std::vector<std::size_t>{4, 1, 3} || seed != 1030492215u)
        throw std::runtime_error("Halfpipe order or judge draw mismatch");
    near(pipe.results.at(0).score, 24.081978f);
    near(pipe.results.at(1).score, 14.430241f);
    const auto& parts = pipe.results[0].components;
    near(parts[0], 12.040989f * 0.467f);
    near(parts[1], 12.040989f * 0.334f);
    near(parts[0] + parts[2], 12.040989f);
    near(parts[1] + parts[3], 12.040989f);

    career.opponents[1].name = "Nora";
    seed = 1;
    const auto namesake = qualify(game, course, career, Qualifier::Time,
                                  {.seconds = 19, .finished = true, .finish_seconds = 19}, seed);
    if (namesake.order != original || namesake.results[0].seconds != dnf.results[0].seconds ||
        namesake.results.back().finished || namesake.results.back().seconds != 0 || seed != 3357800067u)
        throw std::runtime_error("A namesake's simulated time must replace the posted finish");
}

void skipped_trick_grid() {
    Directory temp;
    const Installation game(temp.root); // No course or judge files should be needed.
    constexpr auto course = "data/levels/test/tracks/easy/resource_config.txt";
    Career career;
    career.human.name = "Nora";
    career.opponents.resize(3);
    career.opponents[0].name = "Al";
    career.opponents[1].name = "nora";
    career.opponents[2].name = "Pat";

    std::uint32_t seed = 1;
    const auto check = [&](QualifyingResult mark, const std::vector<std::size_t>& order, std::size_t slot) {
        const auto skipped = qualify(game, course, career, Qualifier::Skip, mark, seed);
        if (skipped.order != order || seed != 1)
            throw std::runtime_error("Skipping a posted trick must rank only the posted mark, without draws");
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto expected = i == slot ? mark : QualifyingResult{};
            const auto& row = skipped.results.at(i);
            if (row.score != expected.score || row.components != expected.components || row.finished != expected.finished)
                throw std::runtime_error("Skipping a posted trick must keep the mark in its original name-matched row only");
        }
    };
    constexpr QualifyingResult posted{.score = 7.5f, .finished = true, .components = {4, 0, 0, 3.5f}};
    check(posted, {3, 0, 1, 2}, 3);

    career.opponents[1].name = career.opponents[2].name = "Nora";
    check(posted, {1, 0, 2, 3}, 1);
    check({.finished = true}, {0, 1, 2, 3}, 1);

    const auto unfinished = qualify(game, course, career, Qualifier::Skip, {.score = posted.score}, seed);
    if (unfinished.order != std::vector<std::size_t>{0, 1, 2, 3} || seed != 1)
        throw std::runtime_error("An unfinished trick must not change the skipped grid or random stream");
}

void time_qualifier_grid() {
    Directory temp;
    const auto track = temp.root / "Data/Levels/Test/Tracks/Easy";
    fs::create_directories(track);
    std::ofstream(track / "AI_Times_Config.txt") << "ai_minimum_time=20; ai_maximum_time=20;";
    const Installation game(temp.root);
    Career career;
    career.human.name = "Nora";
    career.opponents.resize(2);
    career.opponents[0].name = "Al";
    career.opponents[1].name = "Pat";
    constexpr auto course = "data/levels/test/tracks/easy/resource_config.txt";

    // No first split was posted, but a finish through the full gate still
    // put the raw clock and the completion flag into the original row.
    std::uint32_t seed = 1, one_judgment = seed;
    career_random(one_judgment);
    career_random(one_judgment);
    std::array<std::size_t, 3> replay_order;
    const auto missed = qualify(game, course, career, Qualifier::Time,
                                 {.finished = true, .finish_seconds = 30}, seed, replay_order);
    if (replay_order != std::array<std::size_t, 3>{2, 0, 1} ||
        missed.order != std::vector<std::size_t>{0, 1, 2} || seed != one_judgment ||
        !missed.results[2].finished || missed.results[2].seconds != 0 || missed.results[2].finish_seconds != 30)
        throw std::runtime_error("A missed split must lead the replay but seed by posted finish, with one set of opponent draws");

    seed = 1;
    const auto tied = qualify(game, course, career, Qualifier::Time,
                               {.finished = true, .finish_seconds = 20}, seed);
    if (tied.order != std::vector<std::size_t>{2, 0, 1})
        throw std::runtime_error("Finish-time ties must inherit the first-split order, not the original roster order");
}

void exhibition() {
    Directory temp;
    const auto ramp = temp.root / "Data/Levels/Forest/Ramp/Easy";
    const auto pipe = temp.root / "Data/Levels/Village/Halfpipe/Easy";
    fs::create_directories(ramp);
    fs::create_directories(pipe);
    std::ofstream(ramp / "AI_OEE_Club_2_Config.txt")
        << "score_0=8; score_1=15; variance=0; min=0; max=20;";
    std::ofstream(ramp / "AI_Qualification_Club_2_Config.txt")
        << "score_0=18; score_1=12; variance=0; min=0; max=20;";
    std::ofstream(pipe / "AI_OEE_Club_3_Config.txt")
        << "score_0=29; score_1=33; variance=0; min=0; max=40;";
    const Installation game(temp.root);
    Career career;
    career.human.name = "Nora";
    std::uint32_t seed = 1;
    if (event_course(career, Discipline::BigAir) != "data/levels/alpine/ramp/resource_config.txt")
        throw std::runtime_error("The first Big Air club must use Alpine");
    bool rejected = false;
    try { judge_event(game, career, Discipline::Downhill, {}, seed); }
    catch (const std::invalid_argument&) { rejected = true; }
    if (!rejected || seed != 1) throw std::runtime_error("Downhill cannot enter a solo exhibition event");

    career.completed = {1, 7, 2, 0};
    career.human.standings[0].club = career.human.standings[1].club = 2;
    career.human.standings[2].club = 3;
    career.opponents.resize(4);
    for (int i : {1, 3}) career.opponents[i].standings[0].club = career.opponents[i].standings[1].club = 2;
    for (int i : {0, 2}) career.opponents[i].standings[2].club = 3;
    if (event_course(career, Discipline::BigAir) != "data/levels/forest/ramp/resource_config.txt" ||
        event_course(career, Discipline::Halfpipe) != "data/levels/village/halfpipe/resource_config.txt")
        throw std::runtime_error("The event club, not the number of completed events, must select the venue");

    const auto air = judge_event(game, career, Discipline::BigAir, {.score = 15}, seed);
    if (air.order != std::vector<std::size_t>{3, 4, 1} || seed != 3884216597u)
        throw std::runtime_error("Big Air event must use exhibition judges and break ties in grid order");
    near(air.results.at(0).score, 8);
    near(air.results.at(1).score, 15);
    near(air.results[0].components[0] + air.results[0].components[3], 8);
    seed = 1;
    const auto qualifier = qualify(game, "data/levels/forest/tracks/easy/resource_config.txt", career,
                                   Qualifier::BigAir, {.score = 15}, seed);
    if (qualifier.order != std::vector<std::size_t>{1, 4, 3})
        throw std::runtime_error("Downhill qualification uses different judges on the same ramp");

    seed = 1;
    const auto halfpipe = judge_event(game, career, Discipline::Halfpipe, {.score = 34}, seed);
    if (halfpipe.order != std::vector<std::size_t>{4, 2, 0} || seed != 1030492215u)
        throw std::runtime_error("Halfpipe event must use its own field and both judge pairs");
    const auto& parts = halfpipe.results.at(0).components;
    near(parts[0] + parts[2], 14.5f);
    near(parts[1] + parts[3], 14.5f);

    career.opponents[2].name = "Nora";
    seed = 1;
    const auto namesake = judge_event(game, career, Discipline::Halfpipe, {.score = 34, .finished = true}, seed);
    if (namesake.order != std::vector<std::size_t>{2, 0, 4} || namesake.results[1].score != 33 ||
        namesake.results.back().finished || namesake.results.back().score != 0 || seed != 1030492215u)
        throw std::runtime_error("A namesake's simulated marks must replace the posted finish");
}

void judge_settings() {
    Directory temp;
    constexpr auto course = "data/levels/alpine/tracks/easy/resource_config.txt";
    const auto mountain = temp.root / "Data/Levels/Alpine";
    fs::create_directories(mountain / "Tracks/Easy");
    fs::create_directories(mountain / "Tracks/Medium");
    fs::create_directories(mountain / "Ramp/Easy");
    fs::create_directories(mountain / "Halfpipe/Easy");
    std::ofstream(mountain / "Tracks/Easy/Resource_Config.txt") << "course=1;";
    std::ofstream(mountain / "Tracks/Medium/AI_Times_Config.txt")
        << "ai_minimum_time=16; ai_maximum_time=59.14417266845703;";
    std::ofstream(mountain / "Ramp/Resource_Config.txt") << "course=1;";
    std::ofstream(mountain / "Ramp/Easy/AI_Qualification_Club_1_Config.txt") << "score_0=12;";
    std::ofstream(mountain / "Halfpipe/Easy/AI_OEE_Club_1_Config.txt")
        << "score_0=20; score_1=44; max=44; variance=0;";
    std::ofstream(mountain / "Halfpipe/Easy/AI_Qualification_Club_1_Config.txt")
        << "score_0=20; score_1=bad;";
    const Installation game(temp.root);
    Career career;
    career.human.name = "Nora";
    career.opponents.resize(2);

    std::uint32_t seed = 1;
    const auto times = qualify(game, course, career, Qualifier::Time, {}, seed);
    if (times.defaulted_file != "data/levels/alpine/tracks/easy/ai_times_config.txt" ||
        times.results[0].seconds != 40.082f || times.results[1].seconds != 56.934f || seed != 3357800067u)
        throw std::runtime_error("Missing time table must report its path and use the 40-60 second window");

    // Draw 525 lands on a binary32 midpoint after 53-bit arithmetic. Keeping
    // excess precision puts the first rival one ULP behind the human instead.
    seed = 149;
    constexpr float tied = 18.26506805419922f;
    const auto precise = qualify(game, "data/levels/alpine/tracks/medium/resource_config.txt", career,
                                 Qualifier::Time, {.seconds = tied, .finished = true, .finish_seconds = tied}, seed);
    if (!precise.defaulted_file.empty() || precise.results[0].seconds != tied ||
        precise.order != std::vector<std::size_t>{0, 2, 1})
        throw std::runtime_error("An exact time tie lost grid priority");

    seed = 1;
    const auto partial = qualify(game, course, career, Qualifier::BigAir, {}, seed);
    if (!partial.defaulted_file.empty() || partial.results[0].score != 10 ||
        partial.results[1].score != 0.050793126f || seed != 3884216597u)
        throw std::runtime_error("A partial judge table must retain defaults for omitted fields");
    seed = 1;
    const auto missing = judge_event(game, career, Discipline::BigAir, {}, seed);
    if (missing.defaulted_file != "data/levels/alpine/ramp/easy/ai_oee_club_1_config.txt" ||
        missing.results[0].score != 0.040988516f || missing.results[1].score != partial.results[1].score)
        throw std::runtime_error("Missing exhibition judges must not borrow qualification marks");

    seed = 4;
    const auto pipe = judge_event(game, career, Discipline::Halfpipe, {}, seed);
    // The first pair uses a stored 945 * .001f; the second retains 159 * .001f.
    if (pipe.results[0].components != std::array{9.450001f, 1.59f, 0.5499995f, 8.41f} ||
        pipe.results[1].components != std::array{12.f, 12.f, 10.f, 10.f} || seed != 1802518722u)
        throw std::runtime_error("Halfpipe fraction stores or paired excess transfers differ");

    seed = 1;
    bool rejected = false;
    try { qualify(game, course, career, Qualifier::Halfpipe, {}, seed); }
    catch (const std::runtime_error&) { rejected = true; }
    if (!rejected || seed != 1) throw std::runtime_error("Malformed judge table used defaults or consumed draws");
    rejected = false;
    try { qualify(game, "data/levels/alpine/tracks/hard/resource_config.txt", career, Qualifier::Time, {}, seed); }
    catch (const std::runtime_error&) { rejected = true; }
    if (!rejected || seed != 1) throw std::runtime_error("Missing course accepted built-in times");
}

void halfpipe_excess() {
    Directory temp;
    const auto pipe = temp.root / "Data/Levels/Alpine/Halfpipe/Easy";
    fs::create_directories(pipe);
    for (const auto* file : {"AI_Qualification_Club_1_Config.txt", "AI_OEE_Club_1_Config.txt"})
        std::ofstream(pipe / file) << "score_0=36; max=40; variance=0;";
    Career career;
    career.opponents.resize(1);
    for (std::string_view edition : {"Boarder Zone", "Supreme Snowboarding"}) {
        std::ofstream(temp.root / "boarderzone-edition.txt") << edition << '\n';
        const Installation game(temp.root);
        // Draws 216 and 198 put both complementary marks over ten. Only
        // the US judges transfer the second excess back to non-rotation.
        const auto expected = edition == "Boarder Zone" ? std::array{8.f, 8.f, 10.f, 10.f}
                                                       : std::array{8.f, 3.5640001f, 10.f, 14.436f};
        std::uint32_t seed = 2;
        const auto round = qualify(game, "data/levels/alpine/tracks/easy/resource_config.txt", career,
                                   Qualifier::Halfpipe, {}, seed);
        seed = 2;
        const auto event = judge_event(game, career, Discipline::Halfpipe, {}, seed);
        if (round.results.at(0).components != expected || event.results.at(0).components != expected ||
            round.results[0].score != 36 || event.results[0].score != 36)
            throw std::runtime_error("Halfpipe excess transfer changed across editions or events");
    }
}

void full_judged_heat() {
    Directory temp;
    const auto mountain = temp.root / "Data/Levels/Alpine";
    fs::create_directories(mountain / "Ramp/Easy");
    fs::create_directories(mountain / "Halfpipe/Easy");
    for (const auto* file : {"AI_Qualification_Club_1_Config.txt", "AI_OEE_Club_1_Config.txt"}) {
        std::ofstream(mountain / "Ramp/Easy" / file)
            << "score_0=12; score_1=24; score_2=12; score_3=24; score_4=20; max=24; variance=0;";
        std::ofstream(mountain / "Halfpipe/Easy" / file)
            << "score_0=16; score_1=48; score_2=16; score_3=48; score_4=40; max=48; variance=0;";
    }
    Career career;
    career.human.name = "Nora";
    career.opponents.resize(5);
    constexpr auto course = "data/levels/alpine/tracks/easy/resource_config.txt";
    // B/E 424e82 takes the first strictly higher total and shifts the rest
    // down. The human ties two winners; the two lowest rows must stay in order.
    constexpr std::array<std::size_t, 6> places{1, 3, 5, 4, 0, 2};
    for (std::string_view edition : {"Boarder Zone", "Supreme Snowboarding"}) {
        std::ofstream(temp.root / "boarderzone-edition.txt") << edition << '\n';
        const Installation game(temp.root);
        for (const auto discipline : {Discipline::BigAir, Discipline::Halfpipe}) {
            const bool air = discipline == Discipline::BigAir;
            const QualifyingResult human{.score = air ? 24.f : 48.f, .finished = true};
            std::array<std::size_t, 6> replay{};
            std::uint32_t grid_seed = 1, event_seed = 1;
            const auto grid = qualify(game, course, career, air ? Qualifier::BigAir : Qualifier::Halfpipe,
                                      human, grid_seed, replay);
            const auto event = judge_event(game, career, discipline, human, event_seed);
            if (grid_seed != (air ? 3750785579u : 2800339366u) || event_seed != grid_seed ||
                replay != places || grid.order != event.order ||
                !std::equal(places.begin(), places.end(), grid.order.begin(), grid.order.end()))
                throw std::runtime_error("Judging consumed extra draws or displaced a tied rider");
            for (const auto* heat : {&grid, &event}) {
                const auto& rows = heat->results;
                if (air) {
                    // Fractions 500 and 358: Big Air exits after one transfer,
                    // even when this leaves the other mark above ten.
                    if (rows[1].components != std::array{10.f, 0.f, 0.f, 14.f} ||
                        rows[3].components != std::array{14.f, 0.f, 0.f, 10.f})
                        throw std::runtime_error("Big Air transferred excess twice or changed the draw order");
                } else {
                    // Fractions 358/962: only 358 spills before the next draw.
                    // At 705/145 the second pair checks a different mark in EU.
                    const auto fourth = edition == "Boarder Zone" ? std::array{14.f, 14.f, 10.f, 10.f}
                        : std::array{14.f, 3.48000026f, 10.f, 20.5200005f};
                    if (rows[2].components != std::array{2.86400008f, 7.69600058f, 5.13599968f, 0.303999633f} ||
                        rows[3].components != fourth)
                        throw std::runtime_error("Halfpipe draw precision or second excess transfer changed");
                }
            }
        }
    }
}
void installed(const fs::path& root) {
    const Installation game(root);
    constexpr auto course = "data/levels/alpine/tracks/hard/resource_config.txt";
    Career career;
    career.human.name = "Nora";
    career.human.standings[0].club = 3;
    career.opponents.resize(5);
    for (std::size_t i = 0; i < career.opponents.size(); ++i) {
        auto& opponent = career.opponents[i];
        opponent.name = "Rival " + std::to_string(i + 1);
        opponent.standings[0].club = 3;
    }
    std::uint32_t seed = 1;
    const auto times = qualify(game, course, career, Qualifier::Time,
                               {.seconds = 30, .finished = true, .finish_seconds = 30}, seed);
    if (times.order != std::vector<std::size_t>{0, 2, 3, 5, 1, 4} || seed != 3403800452u)
        throw std::runtime_error("Wrong downhill grid for Alpine Hard");
    near(times.results.at(0).seconds, 22.0492f);
    seed = 1;
    const auto air = qualify(game, course, career, Qualifier::BigAir, {}, seed);
    near(air.results.at(0).score, 11.081977f);
    near(air.results.at(4).score, 19.255743f);
    if (seed != 3750785579u) throw std::runtime_error("Wrong Big Air random stream");
    seed = 1;
    const auto pipe = qualify(game, course, career, Qualifier::Halfpipe, {}, seed);
    near(pipe.results.at(0).score, 16.122965f);
    near(pipe.results.at(4).score, 34.58313f);
    near(pipe.results[4].components[0], 10);
    near(pipe.results[4].components[1], 10);
    if (seed != 2800339366u) throw std::runtime_error("Wrong Halfpipe random stream");

    // Original US Club One Alpine Exhibition, before the first 439c7f draw.
    // Ranked amplitude, non-rotation, rotation, technical and total words.
    // The EU club file has the same inputs; none of these marks need a transfer.
    constexpr std::array<std::uint32_t, 5> marks[]{
        {0x4087b48f, 0x3fe6f4db, 0x40e80f4b, 0x411b0352, 0x41b7e1ed},
        {0x4108f10e, 0x402f61a1, 0x3f536b22, 0x40d49eaf, 0x419627c0},
        {0x40a2ef49, 0x40373841, 0x3ca78356, 0x400ff557, 0x412396cc},
        {0x405903b2, 0x4030afc2, 0x3f0c23ab, 0x3f96b9b7, 0x40fc0c9d},
        {0x3e3ba5cb, 0x3efa17e1, 0x3ed8d9de, 0x3df2538c, 0x3f9b5662},
        {}
    };
    seed = 0xc71e49d4;
    const auto event = judge_event(game, career, Discipline::Halfpipe, {.finished = true}, seed);
    if (seed != 0x086d8c75 || event.order != std::vector<std::size_t>{4, 3, 2, 1, 0, 5})
        throw std::runtime_error("Alpine Exhibition draw count or placings differ from the original");
    for (std::size_t place = 0; place < event.order.size(); ++place) {
        const auto& row = event.results[event.order[place]];
        const auto& [amp, nonrot, rot, tech] = row.components;
        const auto values = std::array{amp, nonrot, rot, tech, row.score};
        if (!row.finished || std::bit_cast<std::array<std::uint32_t, 5>>(values) != marks[place])
            throw std::runtime_error("Alpine Exhibition score mismatch at place " + std::to_string(place + 1));
    }
}
} // namespace

int main(int argc, char** argv) try {
    synthetic();
    skipped_trick_grid();
    time_qualifier_grid();
    exhibition();
    judge_settings();
    halfpipe_excess();
    full_judged_heat();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
