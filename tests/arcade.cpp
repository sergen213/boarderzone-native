#include "arcade.hpp"
#include "race_draw.hpp"
#include "race_field.hpp"
#include "record_book.hpp"
#include "review_recording.hpp"
#include "rival_routes.hpp"
#include "simulation_clock.hpp"
#include "snow_field.hpp"
#include "workspace.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace boarder;
constexpr auto easy = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto unrated = "data/levels/village/tracks/medium/resource_config.txt";
constexpr auto ratings_file = "data/levels/village/tracks/easy/ai_ratings.txt";
constexpr auto board = "data/boards/board_13/boardcnf.txt";

void expect(const CareerPlayer& rider, std::string_view name, std::string_view character,
            std::string_view deck, float rating) {
    if (rider.name != name || rider.character != character || rider.board != deck || rider.rating != rating)
        throw std::logic_error("Wrong Arcade assignment for " + std::string(character));
}

void arcade_progression(const Installation& game, const ArcadeRace& start, const fs::path& records) {
    RecordBook book(game, start.course, records);
    auto seed = start.seed;
    // B/E 4192a0/b0 publish only eligible local-name times; the finish order
    // is independent of the time table or of the next launch's course ratings.
    constexpr std::array finishes{61.f, 72.f, 59.f, 79.f}; // Win, loss, win, loss.
    for (const auto finish : finishes) {
        std::array<RaceResult, 2> rows{{
            {.times = {18, 40, finish}, .crossed = true, .name = start.human.name},
            {.times = {17, 39, 65}, .crossed = true, .name = start.opponents.front().name}
        }};
        classify_race(rows, 0, seed);
        if (rows.front().lane != (finish < 65 ? 0u : 1u))
            throw std::logic_error("Arcade progression fixture did not alternate winning and losing");
        book.finish_race(rows, 0, "night");

        const auto again = arcade_race(game, start.course, career_character(start.human),
                                       career_board(start.human), start.seed);
        if (again.opponents.size() != start.opponents.size())
            throw std::logic_error("An Arcade result changed the next starting field");
        for (std::size_t i = 0; i < again.opponents.size(); ++i) {
            const auto& before = start.opponents[i];
            expect(again.opponents[i], before.name, before.character, before.board, before.rating);
        }
    }

    const RecordBook reloaded(game, start.course, records);
    constexpr std::array sorted{59.f, 61.f, 72.f, 79.f};
    const auto rows = reloaded.times();
    if (rows.size() != sorted.size())
        throw std::logic_error("Arcade omitted a local finish or recorded a rival's time");
    for (std::size_t i = 0; i < sorted.size(); ++i)
        if (rows[i].rider != start.human.name || rows[i].times[2] != sorted[i] || rows[i].has_replay)
            throw std::logic_error("Arcade wins and losses did not retain the ranked local times");
}

void synthetic() {
    Workspace fixture(fs::temp_directory_path() / "boarder-arcade");
    const auto file = [&](const fs::path& relative) {
        const auto path = fixture.root / relative;
        fs::create_directories(path.parent_path());
        std::ofstream out(path);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        return out;
    };
    file("boarderzone-edition.txt") << "Boarder Zone\n";
    file(easy);
    file(unrated);
    file(ratings_file)
        << "player_0=.875;player_1=.625;player_3=.5;player_4=.125;player_5=0;";
    for (std::string character : {"akiko", "keith", "vincent", "karl", "ulrika", "mike"})
        file("data/characters/" + character + "/plrcnf.txt");
    {
        auto types = file("data/boards/board_types.txt");
        for (int i : {1, 2, 3, 4, 5, 8, 13}) {
            const auto config = "data/boards/board_" + std::to_string(i) + "/boardcnf.txt";
            file(config);
            types << "board {board_config_file=\"" << config << "\";};\n";
        }
    }
    constexpr auto order = "Saved_Data/Available_Boards.txt";
    constexpr auto player = "Saved_Data/Arcade_Player.txt";
    file(order) << R"({"Board_8",0,"Board_5",1,"Board_4",0,"Board_3",1,"Board_2",0,"Board_1",1})";
    const auto fresh = arcade_race(Installation(fixture.root), easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(fresh.human, "Player", "Karl", "Board_13", 0);

    file(player) << "\"Zo\xeb\"\r\n";
    const Installation game(fixture.root);
    const auto race = arcade_race(game, easy, "Data\\Characters\\Karl\\PlrCnf.txt", board, 73);
    expect(race.human, "Zoë", "Karl", "Board_13", 0);
    const auto session = arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73, "Éric");
    expect(session.human, "Éric", "Karl", "Board_13", 0);
    const auto& cpu = race.opponents;
    if (cpu.size() != 5) throw std::logic_error("Arcade did not exclude exactly the selected rider");
    expect(cpu[0], "Akiko", "Akiko", "Board_8", .875f);
    expect(cpu[1], "Craig", "Keith", "Board_5", .625f);
    expect(cpu[2], "Vincent", "Vincent", "Board_4", 1);
    expect(cpu[3], "Ulrika", "Ulrika", "Board_2", .125f);
    expect(cpu[4], "Mike", "Mike", "Board_1", .875f);
    arcade_progression(game, race, fixture.root / "records");

    file(player) << R"("Craig")";
    const auto alias = arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(alias.human, "Craig", "Karl", "Board_13", 0);
    expect(alias.opponents[1], "Craig", "Keith", "Board_5", .625f);

    file("boarderzone-edition.txt") << "Supreme Snowboarding\n";
    const auto european = arcade_race(Installation(fixture.root), easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(european.opponents[1], "Keith", "Keith", "Board_5", .625f);

    const auto missing_ratings = arcade_race(game, unrated, "data/characters/karl/plrcnf.txt", board, 73);
    if (missing_ratings.opponents.size() != cpu.size())
        throw std::logic_error("A missing ratings file changed the Arcade roster");
    for (const auto& rival : missing_ratings.opponents)
        if (rival.rating != 1.f) throw std::logic_error("Arcade did not default an unrated course to 1.0");

    file(player) << R"("")";
    file(order) << R"({"Board_5",0,"Board_1",0,"Board_8",0})";
    const auto shorter = arcade_race(game, easy, "data/characters/keith/plrcnf.txt", board, 73);
    expect(shorter.human, "Keith", "Keith", "Board_13", 0);
    if (shorter.opponents.size() != 2) throw std::logic_error("Arcade recycled a short board list");
    expect(shorter.opponents[0], "Akiko", "Akiko", "Board_5", .875f);
    expect(shorter.opponents[1], "Vincent", "Vincent", "Board_8", 1);

    file(player);
    if (solo_rider_name(game, CourseMode::Downhill, "Keith") != "Player")
        throw std::logic_error("An unreadable Arcade name is not a valid empty name");
    fs::remove(fixture.root / player);
    if (solo_rider_name(game, CourseMode::Downhill, "Keith") != "Player")
        throw std::logic_error("A missing cached name file must not prevent a Time Attack start");

    fs::remove(fixture.root / ratings_file);
    const auto retry = arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73);
    if (retry.opponents.size() != 3 || std::ranges::any_of(retry.opponents, [](const CareerPlayer& rider) {
            return rider.rating != 1.f;
        }))
        throw std::logic_error("An indexed ratings file that cannot be opened changed Arcade default difficulty");
    file(ratings_file) << "player_1=invalid;";
    try {
        arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73);
        throw std::logic_error("An open but malformed rating was silently defaulted");
    } catch (const std::runtime_error&) {
        // Invalid authored values are still errors.
    }
}

void classification() {
    // A real winner, a fast partial run requiring a fresh finish draw,
    // a human in mid-grid, two unfinished rivals and a second real finisher.
    std::array<RaceResult, 6> rows{{
        {{28, 59, 92}, true}, {{5, 21, 0}}, {{20, 60, 90}, true}, {}, {{8, 0, 0}}, {{5, 15, 61}, true}
    }};
    std::uint32_t seed = 1;
    rows[2].name = "Local";
    classify_race(rows, 2, seed);
    constexpr std::array<std::size_t, 6> lanes{5, 2, 4, 0, 1, 3};
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].lane != lanes[i] || !rows[i].eligible)
            throw std::logic_error("Final order lost a real finisher or reordered a tie");
    if (rows[0].times != std::array{5.f, 15.f, 61.f} || rows[0].synthesized[2] ||
        rows[2].times != std::array{8.f, 52.f, 90.f} || rows[2].crossed ||
        rows[2].synthesized != std::array{false, true, true} ||
        rows[4].times != std::array{5.f, 21.f, 97.f} || rows[4].synthesized != std::array{false, false, true} ||
        rows[5].times != std::array{24.f, 64.f, 103.f} || seed != 0x2cd60a1eu)
        throw std::logic_error("Final clocks did not preserve real sectors or consume one draw per missing clock and correction");

    std::array<RaceResult, 5> invalid{{
        {{0, 11, 30}, true}, {{1, 5, 12}, true}, {{1, 7, 10}, true}, {{1, 6, 15}, true}, {{1, 7, 22}, true}
    }};
    invalid[2].name = "Local";
    classify_race(invalid, 2, seed);
    if (invalid[0].lane != 3 || invalid[1].lane != 4 || invalid[2].lane != 0 || invalid[3].lane != 1 ||
        invalid[4].lane != 2 || invalid[2].eligible || invalid[3].eligible || invalid[4].eligible ||
        invalid[2].times[0] != 0 || seed != 0x2cd60a1eu)
        throw std::logic_error("Ineligible crossings were synthesized or displaced an incumbent");

    std::array<RaceResult, 2> stopped{{{{10, 0, 0}}, {}}};
    seed = 1;
    stopped[0].name = "Local";
    classify_race(stopped, 0, seed);
    if (stopped[0].lane != 1 || stopped[0].times != std::array{81.f, 168.f, 252.f} ||
        stopped[1].eligible || stopped[1].times != std::array{10.f, 99999.f, 99999.f})
        throw std::logic_error("A forced end used partial human splits as sector targets");

    // Both hosts extract the first remaining row unless a flagged challenger
    // is strictly faster. A fast DNF can keep its slot; real ties keep lane order.
    std::array<RaceResult, 5> tied{{
        {.times = {0, 70, 99}, .crossed = true},
        {.times = {30, 79, 100}, .crossed = true},
        {.times = {31, 80, 100}, .crossed = true, .name = "Local"},
        {.times = {29, 76, 99.999f}, .crossed = true},
        {.times = {20, 80, 0}}
    }};
    seed = 1;
    classify_race(tied, 2, seed);
    if (tied[0].lane != 0 || !tied[0].crossed || tied[0].eligible ||
        tied[0].times != std::array{0.f, 70.f, 99.f} || tied[0].synthesized[2] ||
        tied[1].lane != 3 || tied[2].lane != 1 || tied[3].lane != 2 ||
        !tied[1].eligible || !tied[2].eligible || !tied[3].eligible ||
        tied[4].lane != 4 || tied[4].crossed || !tied[4].eligible ||
        tied[4].times != std::array{20.f, 80.f, 101.f} ||
        tied[4].synthesized != std::array{false, false, true} || seed != 0x0029e2c0u)
        throw std::logic_error("Race results lost a crossed DNF, an exact tie, or a stopped rival's posted splits");

    // The last namesake is unfinished. A real human crossing still latches
    // its partial clocks as the reference, rather than falling back to 80s.
    std::array<RaceResult, 3> namesakes{{
        {.times = {10, 20, 30}, .crossed = true, .name = "Craig"},
        {.times = {9, 18, 0}, .name = "Craig"},
        {.name = "craig"}
    }};
    seed = 1;
    classify_race(namesakes, 0, seed);
    if (namesakes[0].lane != 2 || namesakes[2].lane != 1 || namesakes[2].eligible ||
        namesakes[2].times != std::array{9.f, 18.f, 0.f} || namesakes[2].synthesized[2] ||
        namesakes[0].times != std::array{10.f, 26.f, 12.f} || !namesakes[0].eligible)
        throw std::logic_error("Reference selection lost the last exact name or the earlier crossing latch");

    // Craig's callbacks posted the clocks to the first Craig. Scoring
    // still takes its reference from the last exact match, not that row.
    std::array<RaceResult, 3> actors{{
        {.times = {12, 25, 40}, .crossed = true, .name = "Craig"},
        {.name = "Craig"},
        {.name = "craig"}
    }};
    seed = 1;
    classify_race(actors, 0, seed);
    if (actors[0].lane != 2 || actors[0].times != std::array{1.f, 8.f, 12.f} ||
        actors[1].lane != 0 || actors[2].lane != 1 || actors[2].eligible ||
        actors[2].times != std::array<float, 3>{} || actors[2].synthesized[2])
        throw std::logic_error("A namesake crossing lost the blank last reference or used the default sector times");
}

void observed_us_grid(const Installation& game) {
    if (game_edition(game) != "Boarder Zone") return;

    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto deck = "data/boards/board_1/boardcnf.txt";
    // US Village Easy at night, Akiko/Board_1, Player, neutral inputs.
    // G 1007a0c0: CRT state just before the first CPU route draw.
    constexpr RaceDraw initial{0xbe1d65fcu, 0};
    constexpr RaceDraw observed_retry{.seed = 0x0a44975cu, .last_unranked = 0,
                                      .sound_indices = {3, 2, 0, 1, 2, 0}};
    const auto race = arcade_race(game, easy, character, deck, initial.seed, "Player");
    LiveRide human(game, race.course, character, deck, "night");
    RaceField field(game, race, human);
    const auto initial_grid = field.report();
    if (field.size() != 6 || field.draw() != initial)
        throw std::logic_error("Observed US Arcade grid did not start with six riders and the recorded draw");
    const auto check_routes = [](const nlohmann::json& rows, const std::array<int, 5>& routes) {
        for (std::size_t i = 0; i < routes.size(); ++i)
            if (rows.at(i + 1).at("route") != routes[i])
                throw std::logic_error("Arcade grid assigned a different CPU route");
    };
    check_routes(initial_grid.at("riders"), {22, 28, 28, 28, 23});
    constexpr std::array buckets{51, 100, 100, 100, 0};
    for (std::size_t i = 0; i < buckets.size(); ++i)
        if (initial_grid.at("riders").at(i + 1).at("bucket") != buckets[i])
            throw std::logic_error("Observed US Arcade grid assigned a different CPU speed bucket");

    const auto advance = [](RaceField& grid, unsigned updates) {
        for (unsigned i = 0; i < updates; ++i) grid.step_live({}, false);
    };
    const auto clocks = [&](unsigned tick, RacePhase phase, float local, float rival) {
        for (std::size_t lane = 0; lane < field.size(); ++lane) {
            const auto& frame = field.rider(lane).frame();
            if (frame.tick != tick || frame.phase != phase || frame.elapsed != (lane == 0 ? local : rival))
                throw std::logic_error("Arcade start clock differs at update " + std::to_string(tick) +
                                       ", lane " + std::to_string(lane));
        }
    };
    // G 1007a090 dispatches CPUs 5..1 before the human. At update 405
    // only the human has crossed (gate tick 404); the others are running
    // but didn't see the shared start until after their own clock updates.
    const auto released_to_camera = [](RaceField& grid) {
        unsigned seen = 0;
        grid.step_live({}, false, [&](std::size_t lane, const LiveRide&, bool visible) {
            if (visible) seen |= 1u << lane;
        });
        return seen;
    };
    // G 100115e0 resets the observer before the race's first actor pass.
    // Its first authored eye only reaches the AI on the following update.
    if (released_to_camera(field) != 0 || released_to_camera(field) != 0x3e)
        throw std::logic_error("Cold observer skipped the transition from the origin to the countdown rail");
    advance(field, 402);
    clocks(404, RacePhase::awaiting_start, 0, 0);
    advance(field, 1);
    clocks(405, RacePhase::running, .01f, 0);
    if (field.rank() != 1 || human.report().at("gate_ticks").at(0) != 404)
        throw std::logic_error("Observed US Arcade start lost the human crossing or live first place");
    advance(field, 1);
    clocks(406, RacePhase::running, .02f, .01f);

    // A normal retry must not rewind to activation or just resume the state
    // after drawing the original five routes, before the riders consumed it.
    field.restart();
    const auto retry = field.draw();
    if (retry.observer.samples.empty())
        throw std::logic_error("Arcade restart lost the active chase camera history");
    if (retry.sound_phase != 4)
        throw std::logic_error("Arcade restart lost the speaker phase after 406 updates");
    if (retry.seed == initial.seed || retry.seed == 0xafe11edeu)
        throw std::logic_error("Arcade retry did not draw from the running field's stream");
    const auto retry_grid = field.report();

    LiveRide replay_human(game, race.course, character, deck, "night");
    RaceField replay(game, race, replay_human, field.draw());
    if (replay.report() != retry_grid)
        throw std::logic_error("A recorded Arcade draw did not reconstruct the retry grid");
    const auto same_run = [&] {
        if (field.report() != replay.report())
            throw std::logic_error("Replaying a retry changed the field after launch");
        for (std::size_t lane = 1; lane < field.size(); ++lane)
            if (field.rider(lane).report() != replay.rider(lane).report())
                throw std::logic_error("Replaying a retry changed the AI ride state after launch");
    };
    if (released_to_camera(field) != 0 || released_to_camera(replay) != 0)
        throw std::logic_error("A restarted observer reused the old eye for the first actor update");
    advance(field, 404);
    advance(replay, 404);
    same_run();

    field.restart(retry);
    if (field.report() != retry_grid || field.sound_phase() != retry.sound_phase)
        throw std::logic_error("Explicit restart did not restore the retry grid and speaker phase");
    advance(field, 405);
    same_run();

    // Original F5 re-entered the same manager with a new route draw. Replay
    // that route seed with a nondefault spatial phase layout to test both.
    field.restart(observed_retry);
    if (field.draw() != observed_retry)
        throw std::logic_error("Explicit Arcade restart discarded the recorded spatial phases");
    check_routes(field.report().at("riders"), {22, 28, 28, 26, 23});
    field.restart(initial);
    if (field.draw() != initial || field.report() != initial_grid || field.sound_phase() != initial.sound_phase)
        throw std::logic_error("Explicit restart did not restore the initial Arcade grid and sound clocks");
}

void observed_cold_field(const Installation& game) {
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto deck = "data/boards/board_1/boardcnf.txt";
    // Original US Arcade: first CRT state before the route draw at G+7A289.
    // Use the same cold race and reference words on either installed edition.
    constexpr std::uint32_t seed = 0x4428b7bbu;
    const auto race = arcade_race(game, easy, character, deck, seed, "Player");
    LiveRide human(game, race.course, career_character(race.human), career_board(race.human),
                   "night", false, RaceDistance::Full, false);
    RaceField field(game, race, human);
    const auto& lane_five = field.rider(5);

    const auto word = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    const auto words = [&](glm::vec3 value) {
        return std::array{word(value.x), word(value.y), word(value.z)};
    };
    unsigned completed = 0;
    const auto advance_to = [&](unsigned tick) {
        for (; completed < tick; ++completed) field.step_live({}, false);
    };
    const auto check = [&](bool matches, const char* detail) {
        if (!matches)
            throw std::logic_error("Cold Village Easy Arcade (" + std::string(game_edition(game)) +
                                   "), tick " + std::to_string(completed) + ": " + detail);
    };

    // G+99F7F: only the human's negative-Z board tip corrected on the first
    // landing. G+94450 samples the resulting field at completed tick N,
    // before the next actor pass; compare after step_live, not mid-update.
    advance_to(325);
    check(human.frame().airborne &&
          words(human.frame().position) == std::array{0x443729fcu, 0xc3e6e6fdu, 0x43625fb8u},
          "lane 0 no longer matches the last airborne tick");
    advance_to(326);
    check(!human.frame().airborne &&
          words(human.frame().position) == std::array{0x443729fcu, 0xc3e6e376u, 0x436269bfu} &&
          words(human.published_velocity()) == std::array{0u, 0x40305e00u, 0x407aaf00u},
          "lane 0 first terrain contact changed");

    // The pair hit changes working velocity (+208) without republishing
    // velocity (+37C) or moving the body (+3B4) during that pass.
    advance_to(374);
    check(words(lane_five.frame().position) == std::array{0x44354ae0u, 0xc3e67126u, 0x43643297u} &&
          words(lane_five.frame().velocity) == std::array{0xbeef91ebu, 0x404eb798u, 0x40b3229du} &&
          words(lane_five.published_velocity()) == std::array{0x3fe80800u, 0x401d3a00u, 0x40abec80u},
          "lane 5 pair hit lost the working/published velocity split");

    advance_to(405);
    check(human.frame().phase == RacePhase::running && lane_five.frame().phase == RacePhase::running &&
          word(human.frame().elapsed) == 0x3c23d70au && word(lane_five.frame().elapsed) == 0u,
          "shared start advanced the earlier rider's elapsed clock");

    // G+52789 runs during the actor pass: its first CP1 sample at countdown
    // 2592 is observed after update 2593. The posted hundredths refresh on
    // the next crossing; the raw first split does not.
    advance_to(2592);
    constexpr std::uint32_t first_split = 0x41aef697u;
    check(word(lane_five.frame().elapsed) == first_split && word(lane_five.frame().results[0]) == 0u &&
          word(lane_five.scored_times()[0]) == 0u, "lane 5 checkpoint one latched before crossing");
    advance_to(2593);
    check(lane_five.frame().tick == completed && word(lane_five.frame().elapsed) == 0x41af0b12u &&
          word(lane_five.frame().results[0]) == first_split && word(lane_five.scored_times()[0]) == 0x41aef5c3u,
          "lane 5 checkpoint one did not latch its first elapsed time and post 21.87");
    advance_to(2594);
    check(lane_five.frame().tick == completed && word(lane_five.frame().results[0]) == first_split &&
          word(lane_five.scored_times()[0]) == 0x41af0a3du,
          "lane 5 repeated checkpoint one did not keep its latch while posting 21.88");
}

void installed_snow_retry(const Installation& game, const ArcadeRace& race, RaceField& field) {
    // Keep the actual Village chase pose from the grab, not the reset eye.
    const auto pose = field.review_camera().pose;
    const auto& human = field.rider(field.human_lane());
    const auto draw = field.draw();
    const auto check = [&](auto restart, bool keep_snow) {
        field.restart(draw);
        auto retained = SnowField::race_weather(game, race.course, human.weather(), human.terrain());
        if (!retained) throw std::logic_error("Village Night retry needs installed snowfall");
        auto fresh = SnowField::race_weather(game, race.course, human.weather(), human.terrain());

        // Move from the origin to the recorded observer during reverse playback.
        constexpr unsigned cycles = 8;
        auto review = field.random_state();
        retained->paint_race(pose.eye, pose.forward, cycles, review, -2.f);
        field.paint_review_snow(pose.eye, pose.forward, cycles, -2.f);
        if (field.random_state() != review)
            throw std::logic_error("Arcade review snow did not follow the chase observer");

        restart(cycles);
        // Both predictions start *after* the new routes. Returning the eye to
        // zero at launch redraws the distant box but only shifts a fresh one.
        auto live = field.random_state(), scripted = live;
        retained->paint_race(glm::vec3(0), pose.forward, 0, live);
        fresh->paint_race(glm::vec3(0), pose.forward, 0, scripted);
        if (live == scripted)
            throw std::logic_error("Village launch did not distinguish retained and fresh snow");
        field.paint_launch_snow(pose.forward);
        if (field.random_state() != (keep_snow ? live : scripted))
            throw std::logic_error(keep_snow ? "Live Arcade retry discarded review snow"
                                             : "Scripted Arcade restart inherited review snow");
    };
    check([&](unsigned cycles) { field.restart_after_review(cycles); }, true);
    check([&](unsigned) { field.restart(); }, false);
    check([&](unsigned) { field.restart(draw); }, false);
}
void installed_grab_retry(const Installation& game) {
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto deck = "data/boards/board_1/boardcnf.txt";
    // Use the real F9 cold Village draw. Its archived neutral rival grab
    // is outside the camera; use a local charged jump to witness visible skinning.
    const auto race = arcade_race(game, easy, character, deck, 0xf9fd817au, "Player");
    const auto first_feedback = [](RaceField& field) {
        const auto& rider = field.rider(field.human_lane());
        for (unsigned tick = 1; tick <= 405; ++tick) {
            field.step_live({}, false);
            if (const auto feedback = rider.vibration(); feedback.frequency > 0)
                return std::pair{rider.frame().tick, feedback};
        }
        throw std::logic_error("Village launch did not produce grounded rider feedback");
    };
    const auto clear = [&] {
        LiveRide human(game, race.course, character, deck, "day");
        RaceField field(game, race, human);
        return first_feedback(field);
    }();
    LiveRide human(game, race.course, character, deck, "night");
    RaceField field(game, race, human);
    const auto snow = first_feedback(field);
    // Stock Village Day has no snow; Night has snow even without a renderer.
    // Equal onset and frequency isolate the CRT-dependent part of the feedback.
    if (clear.first != snow.first || clear.second.frequency != snow.second.frequency ||
        clear.second.amplitude == snow.second.amplitude)
        throw std::logic_error("Installed snowfall did not shift the race's first grounded feedback draw");

    struct Grab {
        unsigned tick;
        RacePhase phase;
        float elapsed;
        glm::vec3 position, velocity;
        int control, animation;
        nlohmann::json feet;
        glm::dmat4 board;
        std::vector<glm::dvec3> skin;
        bool flip_z;
        bool operator==(const Grab&) const = default;
    };
    const auto grab_clip = [](const ReplayBlend<ReplayClip>& clips) {
        return (clips.second_weight < 1 && clips.first.handle().starts_with("trick")) ||
               (clips.second_weight > 0 && clips.second.handle().starts_with("trick"));
    };
    const auto ride_grab = [&](bool paint) {
        std::array<Grab, 2> samples{};
        unsigned count = 0;
        constexpr unsigned charge = 440, release = 550, end = 680;
        for (unsigned tick = human.frame().tick; tick < end; ++tick) {
            const auto previous = human.frame().position;
            const bool grab = tick >= release;
            field.step_live({.forward = grab, .trick = grab, .jump = tick >= charge && !grab}, false);
            const auto& frame = human.frame();
            if (paint && frame.released && tick % 11 == 0) human.pose();
            if (!grab || frame.tick != tick + 1 || frame.phase != RacePhase::running ||
                frame.control_state != 6 || !frame.airborne || frame.falling || frame.position == previous)
                continue;
            const auto& feet = human.foot_animation();
            if (!((feet.pose.second_weight < 1 && grab_clip(feet.pose.first)) ||
                  (feet.pose.second_weight > 0 && grab_clip(feet.pose.second))))
                continue;
            const auto pose = human.pose();
            if (pose.positions.empty()) throw std::logic_error("Visible Village grab produced no skin");
            samples[count++] = {frame.tick, frame.phase, frame.elapsed, frame.position, frame.velocity,
                                frame.control_state, frame.animation_state, describe_replay_animation(feet),
                                pose.board, {pose.positions.begin(), pose.positions.end()}, pose.flip_z};
            if (count == samples.size()) return samples;
        }
        throw std::logic_error("Open-loop Village race did not show two moved airborne grab poses");
    };
    const auto painted = ride_grab(true);
    field.restart(field.draw());
    if (ride_grab(false) != painted)
        throw std::logic_error("Replaying the Village draw changed grab control, clock, or visible pose");
    installed_snow_retry(game, race, field);
}
void installed(const fs::path& root) {
    const Installation game(root);
    const auto race = arcade_race(game, easy, "data/characters/akiko/plrcnf.txt", board, 17);
    expect(race.human, "Player", "Akiko", "Board_13", 0);
    const auto& cpu = race.opponents;
    if (cpu.size() != 5) throw std::logic_error("Incomplete Village Easy field");
    expect(cpu[0], game_edition(game) == "Boarder Zone" ? "Craig" : "Keith", "Keith", "Board_2", .5f);
    expect(cpu[1], "Vincent", "Vincent", "Board_3", 0);
    expect(cpu[2], "Karl", "Karl", "Board_4", 0);
    expect(cpu[3], "Ulrika", "Ulrika", "Board_5", 0);
    expect(cpu[4], "Mike", "Mike", "Board_8", 1);

    LiveRide human(game, race.course, career_character(race.human), career_board(race.human), "night");
    RaceField field(game, race, human);
    const auto report = field.report();
    const auto& rows = report.at("riders");
    if (rows.size() != 6 || rows[0].at("human") != true || rows[0].at("name") != "Player" ||
        rows[0].at("board") != "Board_13" || rows[0].at("board_config") != board || &field.rider(0) != &human)
        throw std::logic_error("Arcade human was not placed first");
    std::uint32_t seed = 17;
    constexpr std::array ratings{.5f, 0.f, 0.f, 0.f, 1.f};
    const auto routes = rival_routes(game, easy, ratings, seed);
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        const auto& row = rows.at(i + 1);
        if (row.at("board_config") != "data/boards/board_1/boardcnf.txt")
            throw std::logic_error("CPU used the roster entry instead of board index zero");
        if (row.at("lane") != i + 1 || row.at("name") != cpu[i].name || row.at("character") != cpu[i].character ||
            row.at("rating") != ratings[i] || row.at("board") != cpu[i].board || row.at("route") != routes[i].number ||
            row.at("bucket") != routes[i].bucket)
            throw std::logic_error("Arcade routes or lane reports did not follow the selected field");
    }

    for (int heat = 0; heat < 2; ++heat) {
        if (heat) field.restart();
        for (int tick = 0; tick <= 301; ++tick) {
            if (tick) field.step({}, false);
            const auto& local = human.frame();
            if (local.released != (tick == 301))
                throw std::logic_error("Arcade player released outside the Village countdown boundary");
            for (std::size_t lane = 1; lane < field.size(); ++lane) {
                const auto& rival = field.rider(lane).frame();
                if (rival.released != local.released || rival.seconds_to_release != local.seconds_to_release ||
                    rival.ready != local.ready || rival.go != local.go)
                    throw std::logic_error("Arcade rivals inherited the Championship start stagger");
            }
        }
    }

    constexpr std::array difficulties{"easy", "medium", "hard"};
    // With Vincent selected, omit player_2 and wrap Mike to player_0.
    constexpr std::array profiles{
        std::array{1.f, .5f, 0.f, 0.f, 1.f},
        std::array{1.f, 1.f, .5f, .25f, 1.f},
        std::array{1.f, 1.f, .75f, .5f, 1.f}
    };
    for (const std::string_view mountain : {"alpine", "forest", "village"}) {
        for (std::size_t i = 0; i < difficulties.size(); ++i) {
            const auto course = "data/levels/" + std::string(mountain) + "/tracks/" +
                                difficulties[i] + "/resource_config.txt";
            const auto start = arcade_race(game, course, "data/characters/vincent/plrcnf.txt", board, 1);
            if (!std::ranges::equal(start.opponents, profiles[i], {}, &CareerPlayer::rating))
                throw std::logic_error("Wrong Arcade difficulty profile for " + course);
        }
    }
     observed_us_grid(game);
     observed_cold_field(game);
    installed_grab_retry(game);
}

void finish_wait_place(const fs::path& root) {
    Workspace overlay(fs::temp_directory_path() / "boarder-finish-wait-place");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    fs::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={735,0,224}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };";
    const Installation game(root, {overlay.root});
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto deck = "data/boards/board_1/boardcnf.txt";
    auto race = arcade_race(game, easy, character, deck, 17, "Local");
    race.opponents.resize(1);
    LiveRide human(game, race.course, character, deck, "night");
    RaceField field(game, race, human);
    auto& rival = field.rider(1);
    for (int tick = 0; tick < 500 && !field.finish_pending(); ++tick) field.step_live({}, false);
    if (!field.finish_pending() || !human.frame().crossed_finish() || rival.frame().crossed_finish())
        throw std::logic_error("The player-only crossing did not open the live finish wait");

    if (field.rank() != 1 || rival.frame().ahead_of(human.frame().position.z))
        throw std::logic_error("The player did not lead at the crossing");

    // A later finisher counts as ahead in the ordinary running-place
    // calculation, even when physically behind the player during runout.
    for (int tick = 0; tick < 300 && !rival.frame().crossed_finish(); ++tick)
        field.step_live({}, false);
    if (!rival.frame().crossed_finish() || !field.finish_pending() || field.rank() != 1)
        throw std::logic_error("The second finisher did not leave the player's held place intact");

    field.resolve_live();
    if (field.rank() != 0 || field.results().empty())
        throw std::logic_error("Final classification did not replace the latched live place for a DNF");
}

void six_rider_runout(const fs::path& root) {
    Workspace overlay(fs::temp_directory_path() / "boarder-six-rider-runout");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    fs::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={724,0,225}; };"
        "Player_Start_Location { loc={731,0,224}; };"
        "Player_Start_Location { loc={726,0,225}; };"
        "Player_Start_Location { loc={728,0,225}; };"
        "Player_Start_Location { loc={733,0,225}; };"
        "Player_Start_Location { loc={735,0,225}; };"
        "Player_Start_Location { loc={737,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };";
    const Installation game(root, {overlay.root});
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto deck = "data/boards/board_1/boardcnf.txt";
    const auto arcade = arcade_race(game, easy, character, deck, 17, "Local");

    const auto finish = [](RaceField& field, LiveRide& human, bool staggered) {
        using namespace std::chrono_literals;
        constexpr unsigned grace_dispatches = 301; // One dispatch per 10 ms paint.
        for (std::size_t lane = 0; lane < 6; ++lane) field.rider(lane).enable_review();
        for (int tick = 0; tick < 500 && !field.finish_pending(); ++tick) field.step_live({}, false);
        const auto crossing = human.frame();
        if (!field.finish_pending() || !crossing.crossed_finish())
            throw std::logic_error("The six-rider race did not reach the local crossing");

        SimulationClock clock;
        FinishRunout runout;
        runout.painted(clock.advance(10ms)); // The crossing paint also counts.
        for (unsigned tick = 1; tick <= grace_dispatches; ++tick) {
            field.step_live({}, false);
            if (!field.finish_pending() || !field.results().empty() || runout.replay_due() != (tick == grace_dispatches))
                throw std::logic_error("Six-rider results did not wait for the first cycle after the deadline");
            if (tick < grace_dispatches) runout.painted(clock.advance(10ms));
        }
        unsigned crossed = 0;
        for (std::size_t lane = 0; lane < 6; ++lane) {
            const auto& actor = field.rider(lane);
            crossed += actor.frame().crossed_finish();
            float clock = 0;
            if (actor.frame().crossed_finish()) {
                for (auto tick = actor.frame().tick; tick <= crossing.tick + grace_dispatches; ++tick)
                    clock += .01f;
            }
            if (actor.report().at("after_finish_seconds") != clock)
                throw std::logic_error("Actor runout clock lost the crossing tick or started before the finish");
            if (actor.review().path.points.size() != crossing.tick + grace_dispatches)
                throw std::logic_error("Six-rider review stopped capturing an actor before the cutoff");
        }
        if ((!staggered && crossed != 6) || (staggered && field.rider(5).frame().crossed_finish()))
            throw std::logic_error("Short grid did not exercise all-crossed Arcade and unfinished Championship");
        field.resolve_live();
        if (field.finish_pending() || field.results().size() != 6 ||
            human.frame().tick != crossing.tick || human.frame().elapsed != crossing.elapsed ||
            human.frame().position == crossing.position)
            throw std::logic_error("Six-rider cutoff did not resolve the field while preserving the crossing clock");

        field.restart(field.draw());
        std::array<unsigned, 6> updates{};
        const auto observe = [&](std::size_t lane, const LiveRide&, bool) { ++updates.at(lane); };
        for (int tick = 0; tick < 500 && field.results().empty(); ++tick) field.step({}, false, observe);
        if (field.results().size() != 6 || human.frame().tick != crossing.tick)
            throw std::logic_error("Accelerated six-rider finish lost the same race boundary");
        if (human.report().at("after_finish_seconds") != .01f)
            throw std::logic_error("Projecting the remaining field spent the local rider's visible runout");
        human.ride_out({});
        if (human.report().at("after_finish_seconds") != .02f)
            throw std::logic_error("Local timer did not resume from the crossing after projection");
        for (std::size_t lane = 1; lane < 6; ++lane)
            if (updates[lane] != crossing.tick + grace_dispatches)
                throw std::logic_error("Accelerated finish stopped dispatching a rival before the host cutoff");
    };

    LiveRide human(game, easy, character, deck, "night");
    {
        RaceField field(game, arcade, human);
        finish(field, human, false);
    }

    Championship championship;
    championship.seed = arcade.seed;
    championship.career.completed[0] = 2; // Village Easy
    championship.career.human = arcade.human;
    championship.career.opponents = arcade.opponents;
    championship.qualifier = Qualifier::Time;
    championship.grid.order = {5, 0, 1, 2, 3, 4}; // The human is last in the roster, first off the line.
    human.restart();
    RaceField field(game, championship, human);
    finish(field, human, true);
}

void championship_grid(const fs::path& root) {
    Workspace overlay(fs::temp_directory_path() / "boarder-championship-ratings");
    const auto path = overlay.root / ratings_file;
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "player_0=.25;player_2=.625;";
    const Installation game(root, {overlay.root});

    Championship race;
    race.seed = 17;
    race.career.completed[0] = 2; // Village Easy
    race.career.human = {"Akiko", "Akiko", "Board_13"};
    race.career.opponents = {{"Keith", "Keith", "Board_2"}, {"Vincent", "Vincent", "Board_3"}};
    race.qualifier = Qualifier::Time;
    race.grid.order = {0, 2, 1};
    race.qualifying_observer = {{{1.f, 2.f, 3.f}, {-4.f, 5.f, -6.f}}, 2};
    const auto& player = race.career.human;
    LiveRide human(game, race.course(), career_character(player), career_board(player), "night");
    RaceDraw recorded{};
    {
        RaceField field(game, race, human);
        const auto report = field.report();
        const auto& rows = report.at("riders");
        if (rows.at(0).at("rating") != .25f || rows.at(1).at("human") != true || rows.at(2).at("rating") != 1.f)
            throw std::logic_error("Championship did not consume the defaulted ratings in CPU order");
        recorded = field.draw();
        // Retry before the first camera update: this records the actual
        // installed observer's state, without adding or aging any samples.
        field.restart();
        if (field.draw().observer != race.qualifying_observer)
            throw std::logic_error("Championship retry did not retain the qualifier camera samples");
    }

    recorded.observer = {};
    RaceField replay(game, race, human, recorded);
    replay.restart();
    if (replay.draw().observer != CameraVelocityHistory{})
        throw std::logic_error("An explicitly empty recorded camera history inherited the qualifier samples");
}
} // namespace

int main(int argc, char** argv) try {
    synthetic();
    classification();
    for (int i = 1; i < argc; ++i) {
        installed(argv[i]);
        finish_wait_place(argv[i]);
        six_rider_runout(argv[i]);
        championship_grid(argv[i]);
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
