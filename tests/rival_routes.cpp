#include "arcade.hpp"
#include "installation.hpp"
#include "race_field.hpp"
#include "rival_routes.hpp"

#include <array>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-routes-" + std::to_string(std::random_device{}()));
    fs::path directory = root / "Data/Levels/Village/Tracks/Easy/AI_Paths";
    fs::path summary = directory / "Summary.lst";

    Fixture() {
        if (!fs::create_directories(directory)) throw std::runtime_error("Cannot create rival route fixture");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
    void path(unsigned number) const {
        std::ofstream output(directory / ("AI_Path_" + std::to_string(number) + ".dat"), std::ios::binary);
        constexpr char point[16]{1};
        output.write(point, sizeof point);
    }
};

void handicap() {
    FieldHandicap field(20, 13);
    const glm::vec3 goal{0, 0, 0};
    field.measure({1000, 0, 0}, goal);
    const double tied = field.measure({0, 0, 1000}, goal);
    if (field.speed(tied, 100))
        throw std::runtime_error("A tied field overwrote the previous rival speed");

    // The second rider's extra metre is vertical. Rounding the root before
    // subtracting 1000 would give 7.00010586 instead.
    const double close = field.measure({0, 1, 1000}, goal);
    const double behind = field.measure({0, 0, 1080}, goal);
    if (field.speed(close, 100) != 7.00010872f || field.speed(behind, 100) != 20 ||
        field.speed(tied, 50) != 13.5f || field.speed(tied, 0) != 20)
        throw std::runtime_error("Rival handicap lost the route scale, distance precision or catch-up cap");

    // The manager starts its nearest search at ten million, not infinity.
    // Two equally distant riders beyond that limit still receive a speed.
    // Custom slowdown can exceed the base speed; the result isn't clamped.
    FieldHandicap distant(17, 50);
    distant.measure({10'000'030, 0, 0}, goal);
    const double far = distant.measure({0, 0, 10'000'030}, goal);
    if (distant.speed(far, 100) != -8.16803551f)
        throw std::runtime_error("Distant goal lost the nearest-distance limit or clamped custom slowdown");
}

void missing_summary() {
    Fixture files;
    for (unsigned i = 0; i < 3; ++i) files.path(i);
    std::ofstream(files.summary) << "0 100 0\n1 200 0\n2 300 0\n";
    const Installation indexed(files.root);
    fs::remove(files.summary);

    // A grid does not claim the first unused 600-second slot as solo play
    // does. Target 56 misses: reject 0, draw 2. Target 5 ranks at zero and
    // can select that same path again (19169 % 3).
    constexpr std::array ratings{0.5f, 1.f};
    std::uint32_t seed = 1;
    if (rival_routes(indexed, course, ratings, seed) != std::vector<RivalRoute>{{2, 0}, {2, 0}} ||
        seed != 3403800452u)
        throw std::runtime_error("Vanished race summary lost the default pool or changed the draw source");

    // A dangling link is still an unsafe file, not a missing summary.
    fs::create_symlink("missing.lst", files.summary);
    seed = 1;
    try {
        rival_routes(indexed, course, ratings, seed);
    } catch (const std::runtime_error&) {
        if (seed != 1) throw std::runtime_error("Unsafe summary consumed route draws");
        return;
    }
    throw std::runtime_error("Accepted a symlink in place of the indexed race summary");
}

void missing_path() {
    Fixture files;
    for (unsigned i = 0; i < 3; ++i) files.path(i);
    std::ofstream(files.summary) << "0 100 4\n1 150 5\n2 200 6\n";
    const Installation indexed(files.root);
    constexpr std::array ratings{0.f};
    std::uint32_t seed = 1;
    const auto second = files.directory / "AI_Path_1.dat";
    fs::remove(second);
    // The now single-route pool misses target 100 and draws ordinal zero.
    if (rival_routes(indexed, course, ratings, seed) != std::vector<RivalRoute>{{0, 0, {100, 4}}} ||
        seed != 3357800067u)
        throw std::runtime_error("A vanished path left later indexed files in the race pool");

    fs::create_symlink("AI_Path_2.dat", second);
    seed = 1;
    try {
        rival_routes(indexed, course, ratings, seed);
    } catch (const std::runtime_error&) {
        if (seed != 1) throw std::runtime_error("Unsafe path consumed route draws");
        fs::remove(files.directory / "AI_Path_0.dat");
        if (!rival_routes(indexed, course, ratings, seed).empty() || seed != 1)
            throw std::runtime_error("An empty grid drew routes or probed beyond the gap");
        return;
    }
    throw std::runtime_error("Followed a link in place of a numbered race path");
}

void synthetic() {
    Fixture files;
    files.path(0);
    files.path(1);
    files.path(3); // probing stops before this gap
    // Both defaults rank at zero. The ranked draw picks 18467 % 2 = 1;
    // the unranked draw would instead pick (18467 >> 6) % 2 = 0.
    constexpr std::array fastest{1.f};
    std::uint32_t seed = 1;
    if (rival_routes(Installation(files.root), course, fastest, seed) != std::vector<RivalRoute>{{1, 0}})
        throw std::runtime_error("Missing summary lost default path ratings");

    std::ofstream(files.summary) << "0 100 0\n1 200 0\n";
    seed = 13;
    constexpr std::array quarter{0.25f};
    // Target 79 finds the slower bucket at distance 21. At 78 the same
    // course instead takes the unranked draw, including its six-bit shift.
    if (rival_routes(Installation(files.root), course, quarter, seed) != std::vector<RivalRoute>{{1, 100, {200, 0}}})
        throw std::runtime_error("Lost the last nearby bucket");
    seed = 0;
    if (rival_routes(Installation(files.root), course, quarter, seed) != std::vector<RivalRoute>{{0, 0, {100, 0}}} ||
        seed != 505908858u)
        throw std::runtime_error("Unexpected path outside the search radius");

    // The race reader consumes triples, not numbered lines. With a gap at
    // path 2 the manager stops before the third triple, even if it is faster.
    std::ofstream(files.summary) << "1 100\n0 0 200 0\n2 50 0\n";
    seed = 13;
    if (rival_routes(Installation(files.root), course, quarter, seed) != std::vector<RivalRoute>{{1, 100, {200, 0}}} ||
        seed != 3220756207u)
        throw std::runtime_error("Race summary ignored the consecutive path prefix or reordered the rows");

    // Even the discarded ID has to parse, and a partial triple is not a
    // missing row. A rejected summary must not consume any route draws.
    for (const char* malformed : {"bad 100 0", "1 100 0 0 200", "0 nan 0", "0 100 -1"}) {
        std::ofstream(files.summary) << malformed;
        seed = 13;
        try {
            rival_routes(Installation(files.root), course, quarter, seed);
        } catch (const std::runtime_error&) {
            if (seed != 13) throw std::runtime_error("Rejected summary consumed route draws");
            continue;
        }
        throw std::runtime_error("Accepted invalid statistics in the race path prefix");
    }

    files.path(2);
    fs::remove(files.directory / "AI_Path_3.dat");
    // Tied finish times give range zero. The unfinished third route also
    // joins bucket zero: 18467 % 3 selects it without any fallback retries.
    std::ofstream(files.summary) << "0 100 0\n1 100 0\n";
    seed = 1;
    if (rival_routes(Installation(files.root), course, fastest, seed) != std::vector<RivalRoute>{{2, 0}} ||
        seed != 3357800067u)
        throw std::runtime_error("Tied finish times lost the zero bucket or consumed fallback draws");

    // The two finishes differ by 25 float steps at 8. The unfinished
    // route scales to exactly 2^32; the manager compares its low 32 bits.
    std::ofstream(files.summary) << "0 8 0\n1 8.00002384 0\n2 1032 0\n";
    seed = 1;
    if (rival_routes(Installation(files.root), course, fastest, seed) != std::vector<RivalRoute>{{2, 0, {1032, 0}}})
        throw std::runtime_error("Path grouping compared the full-width quotient");

    // The last float below 598 can set the scale. Exactly 598 cannot,
    // even though both times are below the solo selector's 600 seconds.
    constexpr std::array slowest{0.f};
    std::ofstream(files.summary) << "0 100 0\n1 200 0\n2 597.99994 0\n";
    seed = 1;
    if (rival_routes(Installation(files.root), course, slowest, seed) !=
        std::vector<RivalRoute>{{2, 100, {597.99994f, 0}}})
        throw std::runtime_error("Excluded a finish below the race time cutoff");
    std::ofstream(files.summary) << "0 100 0\n1 200 0\n2 598 0\n";
    seed = 1;
    if (rival_routes(Installation(files.root), course, slowest, seed) != std::vector<RivalRoute>{{1, 100, {200, 0}}})
        throw std::runtime_error("A 598-second route set the race time scale");

    // The unrecorded third time (600) scales to 100.60, still in bucket 100.
    std::ofstream(files.summary) << "0 100 0\n1 597 0\n";
    seed = 1;
    if (rival_routes(Installation(files.root), course, slowest, seed) != std::vector<RivalRoute>{{2, 100}})
        throw std::runtime_error("Trailing default time omitted before truncation");
    std::ofstream(files.summary) << "0 100 0\n1 100 0\n2 200 0\n";
    const Installation grid(files.root);
    RivalRouteHistory history;
    seed = 1;
    constexpr std::array pair{0.5f, 0.25f};
    // First fallback draws 0 (rejected), then 2. The second CPU takes a
    // ranked hit on this same path, changing the value seen by both riders.
    if (rival_routes(grid, course, pair, seed, &history) !=
            std::vector<RivalRoute>{{2, 100, {200, 0}}, {2, 100, {200, 0}}} ||
        seed != 3403800452u)
        throw std::runtime_error("Fallback anti-repeat or shared path bucket differs");

    // On the next grid, reject 2 twice before picking 1. The slot reload
    // must not forget the original manager's last fallback ordinal.
    constexpr std::array unranked{0.5f};
    if (rival_routes(grid, course, unranked, seed, &history) != std::vector<RivalRoute>{{1, 0, {100, 0}}} ||
        seed != 1766988168u)
        throw std::runtime_error("Grid reload lost the previous unranked route");

    // In the opposite order, target 98 ranks route 2 first. Target 54
    // misses and draws (7040 >> 6) % 3 = 2. Only unranked draws update
    // the repeat guard, and the second rider must keep the first's bucket.
    constexpr auto original_case = "Data/Levels/Village/Tracks/Easy/Resource_Config.txt";
    constexpr std::array ranked_first{0.f, 0.5f};
    seed = 7;
    if (rival_routes(Installation(files.root), original_case, ranked_first, seed) !=
            std::vector<RivalRoute>{{2, 100, {200, 0}}, {2, 100, {200, 0}}} || seed != 461394683u)
        throw std::runtime_error("Ranked route did not survive a later unranked draw");

    // A new grid reloads path slots. The same unranked route has no
    // handicap until a ranked rider selects it in this grid.
    seed = 7;
    if (rival_routes(grid, course, unranked, seed, &history) != std::vector<RivalRoute>{{2, 0, {200, 0}}} ||
        seed != 3289278137u)
        throw std::runtime_error("Unranked route inherited a previous grid's handicap");

    std::ofstream(files.summary) << "0 100 0\n1 600 9\n2 200 0\n";
    seed = 13;
    if (rival_routes(Installation(files.root), course, quarter, seed) != std::vector<RivalRoute>{{1, 100, {600, 9}}})
        throw std::runtime_error("Shifted bucket did not retain the selected file's statistics");

    // 106.32f scales to just below 79. A float store before truncation
    // would round to 79 and change the path's race handicap.
    std::ofstream(files.summary) << "0 100 0\n1 106.32 0\n2 108 0\n";
    seed = 1;
    constexpr std::array near_boundary{0.28f};
    if (rival_routes(Installation(files.root), course, near_boundary, seed) !=
        std::vector<RivalRoute>{{1, 78, {106.32f, 0}}})
        throw std::runtime_error("Path bucket rounded before truncation");

    files.path(3);
    // 100 * .72f exceeds 72. Rounding that product before subtraction
    // would change the first target from just under 34 to exactly 34.
    std::ofstream(files.summary) << "0 100 0\n1 133 0\n2 134 0\n3 200 0\n";
    seed = 1;
    constexpr std::array close_ratings{0.72f};
    if (rival_routes(Installation(files.root), course, close_ratings, seed) != std::vector<RivalRoute>{{1, 33, {133, 0}}} ||
        seed != 3357800067u)
        throw std::runtime_error("Rival rating rounded early or singleton skipped its draw");

    files.path(4);
    std::ofstream(files.summary) << "0 100 0\n1 154 1\n2 158 0\n3 158 8\n4 200 0\n";
    seed = 1;
    constexpr std::array ratings{0.5f, 0.5f, 0.f, 1.f};
    // Target 56 is equidistant from 54 and 58; draw 18467 selects the
    // second entry in bucket 58. Teleports do not break a tie.
    const auto selected = rival_routes(Installation(files.root), course, ratings, seed);
    if (selected != std::vector<RivalRoute>{{3, 58, {158, 8}}, {1, 54, {154, 1}},
                                            {4, 100, {200, 0}}, {0, 0, {100, 0}}} || seed != 1924036713u)
        throw std::runtime_error("Wrong route tie order or random draw count");
}

void installed(const fs::path& root) {
    const Installation stock(root);
    constexpr std::array ratings{1.f, 0.5f, 0.f, 0.5f};
    std::uint32_t seed = 1;
    const auto selected = rival_routes(stock, course, ratings, seed);
    if (selected != std::vector<RivalRoute>{{23, 0, {112.746f, 3}}, {22, 51, {126.099f, 1}},
                                            {26, 94, {137.084f, 6}}, {0, 55, {127.019f, 35}}} || seed != 1924036713u)
        throw std::runtime_error("Unexpected Village Easy rival paths");

    if (game_edition(stock) == "Boarder Zone") {
        // Original US Arcade Race, Village Easy: CRT state immediately
        // before the first target draw. The first target (50) selects nearby
        // bucket 51; the next three use the same path from bucket 100.
        seed = 0xbe1d65fcu;
        constexpr std::array arcade_ratings{0.5f, 0.f, 0.f, 0.f, 1.f};
        const RivalRoute slow{28, 100, {138.563f, 14}};
        if (rival_routes(stock, course, arcade_ratings, seed) !=
                std::vector<RivalRoute>{{22, 51, {126.099f, 1}}, slow, slow, slow, {23, 0, {112.746f, 3}}} ||
            seed != 0xafe11edeu)
            throw std::runtime_error("Village Easy Arcade grid differs from original US route draws");
    }

    // Remove only the private overlay's first path after indexing.
    Fixture overlay;
    overlay.path(0);
    const Installation game(root, {overlay.root});
    fs::remove(overlay.directory / "AI_Path_0.dat");
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    auto race = arcade_race(game, course, character, board, 17);
    race.opponents.resize(1);
    race.seed = 1;
    LiveRide human(game, course, character, board, "night");
    RaceField field(game, race, human);
    field.step({}, false);
    if (field.size() != 2 || !field.active(0) || field.active(1) || field.rank() != 1 ||
        human.frame().tick != 1 || field.report().at("riders").at(1).at("active") != false)
        throw std::runtime_error("Missing route spawned a rider or removed its result lane");

    // Undo the movement and weather draws from the spawn check above.
    // With no routes to choose, both scoring paths now start at the recorded seed.
    field.restart(field.draw());
    field.end_round(RaceField::End::quit);
    const auto raw = field.results();
    if (raw.size() != 2 || raw[1].name != race.opponents.front().name || raw[1].crossed ||
        raw[1].times != std::array<float, 3>{} || raw[1].eligible)
        throw std::runtime_error("Quit invented clocks for an unspawned rival");
    field.restart();
    if (field.draw().seed != 1)
        throw std::runtime_error("Quit consumed a scoring draw before the retry");
    field.end_round(RaceField::End::scored);
    const auto scored = field.results();
    if (scored.size() != 2 || scored[0].lane != 1 || scored[0].crossed || !scored[0].eligible ||
        scored[0].times != std::array{81.f, 168.f, 252.f} || scored[1].lane != 0)
        throw std::runtime_error("Scoring lost the unspawned rival or consumed route draws");
    field.restart();
    if (field.draw().seed != 0x18be873au)
        throw std::runtime_error("Retry did not start after the three retirement scoring draws");
}
} // namespace

int main(int argc, char** argv) try {
    handicap();
    missing_summary();
    missing_path();
    synthetic();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
