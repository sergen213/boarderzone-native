#include "installation.hpp"
#include "trick_judge.hpp"
#include "trick_tracker.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace boarder;

void expect(const TrickScore& score, std::array<float, 4> expected, const std::string& what) {
    float total = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (!(std::abs(score.components[i] - expected[i]) < 1e-5f))
            throw std::runtime_error(what + ": wrong component " + std::to_string(i));
        total += expected[i];
    }
    if (!(std::abs(score.total - total) < 1e-5f)) throw std::runtime_error(what + ": wrong total");
}

void ramp() {
    TrickJudge judge;
    judge.max_height = 8;
    judge.height_offset = -1;
    judge.height_max_points = 12;
    judge.bigair = {.p180 = .5f, .alley_oop = 1, .flip = 2, .grab = 3, .to_fakie = .75f,
                    .offset = .25f, .landing = 2, .clamp = 9};
    judge.fall_factor = .5f;
    expect(judge_tricks(judge, {}), {}, "No takeoff");
    TrickHit jumps[] = {
        {.samples = 20, .side = 1, .flips = 5, .height = 12},
        {.samples = 60, .flips = -1, .half_turns = -3, .height = 4, .grab_ratio = .5f,
         .landing = .5f, .alley_oop = true, .fakie = true},
        {.samples = 60, .flips = 6, .height = 10},
    };
    expect(judge_tricks(judge, jumps), {4.5f, 0, 0, 8}, "First longest jump");
    jumps[2].samples++;
    jumps[2].fell = true;
    expect(judge_tricks(judge, jumps), {6, 0, 0, 4.5f}, "Clamp before penalty");
    jumps[2].height = .5f;
    expect(judge_tricks(judge, jumps), {0, 0, 0, 4.5f}, "Below amplitude threshold");
}

void pipe() {
    TrickJudge judge;
    judge.halfpipe = true;
    judge.max_height = 10;
    judge.non_rotation = {.p180 = 0, .grab = 4};
    judge.rotation = {.p180 = 1.5f, .flip = 4};
    judge.min_rot_hits = 0;
    judge.min_non_rot_hits = 0;
    const TrickHit flat[] = {{.flips = 4, .height = 11}};
    expect(judge_tricks(judge, flat), {}, "Flat takeoff, zero minima");
    judge.min_rot_hits = 1;
    judge.min_non_rot_hits = 3;
    const TrickHit hits[] = {
        flat[0],
        {.side = -1, .half_turns = -1, .height = 4, .grab_ratio = .5f},
        {.side = 1, .half_turns = 1, .height = 5},
        {.side = -1, .half_turns = -2, .height = 6},
        {.side = 1, .flips = -1, .height = 12, .fell = true},
    };
    // The scoreless 180 counts for amplitude only. Two rotations exceed their
    // minimum but do not make up for missing non-rotations in the technical mean.
    expect(judge_tricks(judge, hits), {4.375f, 2, 2, 1.2f}, "Mixed pipe run");
}

void pipe_grade_edges() {
    TrickJudge judge;
    judge.halfpipe = true;
    judge.min_rot_hits = judge.min_non_rot_hits = 0;
    judge.rotation = {.offset = -4, .landing = 4};
    const TrickHit negative[] = {{.side = 1, .flips = 1}, {.side = -1, .flips = 1, .landing = 1}};
    expect(judge_tricks(judge, negative), {0, 0, -2, 1}, "Negative grade in rotation sum only");
    expect(judge_tricks(judge, {negative, 1}), {}, "No positive rotation to normalize");

    // A fallen grade of 2^-160 is still positive before the float store.
    judge.rotation = judge.non_rotation = {.p180 = 0x1p-100f, .flip = 0x1p-100f, .landing = 4};
    judge.fall_factor = 0x1p-60f;
    const TrickHit tiny[] = {
        {.side = 1, .flips = 1, .fell = true}, {.side = -1, .flips = 1, .landing = 1},
        {.side = 1, .half_turns = 1, .fell = true}, {.side = -1, .half_turns = 1, .landing = 1},
    };
    expect(judge_tricks(judge, tiny), {0, 4, 2, 8.f / 3}, "Rotation counted before grade rounding");

    judge.non_rotation.p180 = 0x1p-31f;
    const TrickHit boundary[] = {{.side = -1, .half_turns = std::numeric_limits<int>::min()}};
    expect(judge_tricks(judge, boundary), {0, 1, 0, 1}, "Signed spin test, unsigned grade");
}

void landing_penalties() {
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (bool pipe : {false, true}) {
        TrickJudge judge;
        judge.halfpipe = pipe;
        judge.max_height = 10;
        judge.min_rot_hits = 0;
        judge.non_rotation = judge.bigair = {.p180 = 0, .alley_oop = 0, .landing = 4};

        auto score = [&](int side, int after_landing) {
            TrickTracker tracker;
            tracker.begin_tick(judge, 0, false);
            tracker.takeoff(side, false, upright, 0, 1, {});
            for (int i = 0; i < 50; ++i) tracker.air(8, upright, false, {});
            tracker.landing(1); // 50 accumulated float ticks are still below half a second.
            tracker.air(8, upright, false, {});
            tracker.landing(.5f);
            for (int i = 0; i < after_landing; ++i) tracker.air(0, upright, false, {});
            tracker.fall();
            tracker.fall();
            return judge_tricks(judge, tracker.hits());
        };
        // The two-second window follows the takeoff side, even on a ramp.
        const int side = pipe ? 1 : 0;
        const int last = pipe ? 200 : 499;
        expect(score(side, last), {2, pipe ? .5f : 0, 0, .5f}, "Last penalized landing tick");
        expect(score(side, last + 1), {8, pipe ? 2.f : 0, 0, 2}, "First clean landing tick");
        if (!pipe) expect(score(1, 201), {8, 0, 0, 2}, "Wall landing uses the shorter window on a ramp");
    }
}

void pipe_settings() {
    auto pattern = (fs::temp_directory_path() / "boarder-judge.XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create judge fixture");
    struct Directory {
        fs::path root;
        ~Directory() { fs::remove_all(root); }
    } directory{pattern};
    const auto course = directory.root / "Data/Levels/Village/Halfpipe/Easy";
    fs::create_directories(course);
    std::ofstream(course / "judge.txt") << R"(
        Pipe_Amplitude { max_height = +1e+1; };
        Rotation { flip = +8; };
        Non_Rotation { grab = 6; };
        Misc { pipe_fall_point_factor = +.5; bigair_fall_point_factor = 0.25;
               min_rot_hits = +2147483651; min_non_rot_hits = 2147483648; };
    )";
    const auto ramp = directory.root / "Data/Levels/Village/Ramp/Easy";
    fs::create_directories(ramp);
    std::ofstream(ramp / "judge.txt") << R"(
        Bigair { landing = 2; flip = 3; };
        Bigair { flip = 4; flip = 5; offset = 1; Flip = 9; };
        bigair { landing = 9; };
    )";
    const auto practice = directory.root / "Data/Levels/Practice/Tracks/Easy";
    fs::create_directories(practice);
    std::ofstream(practice / "judge.txt") << "Pipe_Amplitude { max_height=21; height_offset=1.5; height_max_points=9; };";
    for (const auto* path : {"Data/Levels/Village/Tracks/Easy", "Data/Levels/Special/Halfpipe/Easy"}) {
        fs::create_directories(directory.root / path);
        fs::copy_file(course / "judge.txt", directory.root / path / "judge.txt");
    }
    const Installation game(directory.root);
    const auto sparse = read_trick_judge(game, "Data/Levels/Village/Ramp/resource_config.txt");
    const TrickHit jump[] = {{.flips = 1, .height = 7.5f, .landing = .5f, .fell = true}};
    expect(judge_tricks(sparse, jump), {1.25f, 0, 0, 1.75f}, "Sparse judge and ordered Big Air overrides");
    const TrickHit spin[] = {{.half_turns = -3, .grab_ratio = .5f, .landing = 1, .fakie = true}};
    expect(judge_tricks(sparse, spin), {0, 0, 0, 6.5f}, "Overriding flip leaves spin, grab and fakie weights intact");
    const auto wall = read_trick_judge(game, "Data/Levels/Practice/Tracks/Easy/Resource_Config.txt");
    if (wall.max_height != 21 || wall.height_offset != 1.5f || wall.height_max_points != 9)
        throw std::runtime_error("Practice did not load its wall amplitude");
    for (const auto* config : {"Data/Levels/Village/Tracks/Easy/resource_config.txt",
                               "Data/Levels/Special/Halfpipe/resource_config.txt"}) {
        try { read_trick_judge(game, config); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Accepted a downhill or preview judge");
    }

    const auto judge = read_trick_judge(game, "Data/Levels/Village/Halfpipe/resource_config.txt");
    const TrickHit fallen[] = {{.side = 1, .flips = 1, .height = 6, .fell = true}};
    // The signed addition of the second minimum leaves a technical divisor of three.
    expect(judge_tricks(judge, fallen), {3, 0, 4, 4.f / 3}, "Full-width hit minima and pipe fall factor");

    std::ofstream(ramp / "judge.txt") << R"(
        // Only a top-level comment is skipped.
        Bigair { p180 = 1; _unknown42 = whatever; landing = 6; 3bad = 1; landing = 1; };
        Bigair { flip = 2; // This ends extraction from this block.
                 landing = 9; };
        Bigair { offset = 1; };
        Bigair_Amplitude { max_height = 0; height_offset = -1; };
        Pipe_Amplitude { max_height = 4; };
        Misc { bigair_fall_point_factor = .5; pipe_fall_point_factor = .125; fall_point_factor = 0; };
    )";
    const auto custom = read_trick_judge(game, "Data/Levels/Village/Ramp/resource_config.txt");
    TrickHit landing[] = {{.flips = 1, .half_turns = 1, .height = 1, .landing = .5f, .fell = true}};
    expect(judge_tricks(custom, landing), {0, 0, 0, 3.5f}, "End only the invalid judge segment, zero over zero");
    landing[0].height = 2;
    expect(judge_tricks(custom, landing), {5, 0, 0, 3.5f}, "Zero divisor saturates before Big Air discount");

    std::ofstream(course / "judge.txt") << R"(
        Pipe_Amplitude { max_height = -4; height_offset = -3; };
        Misc { pipe_fall_point_factor = .5; bigair_fall_point_factor = .125; };
    )";
    const auto inverted = read_trick_judge(game, "Data/Levels/Village/Halfpipe/resource_config.txt");
    const TrickHit low[] = {{.side = 1, .height = 1, .fell = true}};
    expect(judge_tricks(inverted, low), {2.5f, 0, 0, 0}, "Negative wall divisor before Pipe discount");

    for (const auto* bad : {"Rotation { flip = +-8; };", "Misc { min_rot_hits = +2.5; };",
                            "Rotation { bad-name = 3; };", "Bigair { landing = invalid; };"}) {
        std::ofstream(course / "judge.txt") << bad;
        try { read_trick_judge(game, "Data/Levels/Village/Halfpipe/resource_config.txt"); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Accepted malformed judge value");
    }
}

void venues(const Installation& game) {
    const auto practice = read_trick_judge(game, "Data/Levels/Practice/Tracks/Easy/Resource_Config.txt");
    if (practice.max_height != 11.45f || practice.height_offset != .5f)
        throw std::runtime_error("Wrong Practice wall height settings");
    struct Venue {
        std::string name;
        float ramp_height, pipe_height;
        unsigned spins, straights;
        float straight_points;
    };
    const Venue courses[] = {{"Alpine", 23, 9, 2, 1, 5.75f}, {"Forest", 114.5f, 11.45f, 3, 2, 6},
                             {"Village", 26.5f, 12.5f, 3, 2, 6}};
    for (const auto& v : courses) {
        const auto base = "Data/Levels/" + v.name;
        const auto ramp = read_trick_judge(game, base + "/Ramp/resource_config.txt");
        const TrickHit jump[] = {{.flips = 1, .half_turns = 2, .height = v.ramp_height / 2,
                                  .grab_ratio = 1, .landing = 1, .fell = true}};
        expect(judge_tricks(ramp, jump), {1.25f, 0, 0, 1.65f}, v.name + " Big Air");
        if (v.name == "Village") {
            // US G 100855cf, measured after a 94-sample jump and clean landing.
            const TrickHit observed[] = {{.samples = 94, .height = 2.72512722f, .landing = .912906587f}};
            const auto score = judge_tricks(ramp, observed);
            if (score.components != std::array{1.02834988f, 0.f, 0.f, 2.4648478f} || score.total != 3.49319768f)
                throw std::runtime_error("Village score differs from the original result record");
        }
        const auto pipe = read_trick_judge(game, base + "/Halfpipe/resource_config.txt");
        if (v.name == "Village") {
            // Isolated US G 100ac5b0 with these inputs, not a recorded ride.
            // Skip the flat jump, penalize the fallen rotation, cap the final
            // straight and leave one required rotation missing.
            const TrickHit mixed[] = {
                {.flips = 3, .half_turns = 2, .height = 12, .grab_ratio = .5f,
                 .landing = 1, .alley_oop = true, .fakie = true},
                {.side = 1, .half_turns = -1, .height = 4.365f, .grab_ratio = .827f,
                 .landing = .6123f, .fakie = true},
                {.side = -1, .flips = -1, .half_turns = -4, .height = 12.23f, .grab_ratio = .327f,
                 .landing = .917f, .alley_oop = true, .fell = true},
                {.side = 1, .flips = 1, .half_turns = 5, .height = 1.56f, .grab_ratio = .743f,
                 .landing = .436f},
                {.side = -1, .height = 7.211f, .grab_ratio = .958f, .landing = .906f,
                 .alley_oop = true, .fakie = true},
            };
            const auto score = judge_tricks(pipe, mixed);
            // G 10085597..100855c3 sums the stored component floats for the result.
            if (score.components != std::array{3.55220008f, 8.98347473f, 5.23362494f, 5.68684006f} ||
                score.total != 23.45614052f)
                throw std::runtime_error("Village mixed score differs from the original Halfpipe result");
        }
        const TrickHit run[] = {
            {.side = 1, .half_turns = 1, .height = v.pipe_height / 2 - .5f,
             .grab_ratio = .5f, .landing = .5f, .fakie = true},
            {.side = -1, .flips = 1, .half_turns = 2, .height = v.pipe_height - .5f,
             .grab_ratio = .5f, .landing = .5f, .alley_oop = true, .fell = true},
        };
        const float rotation = 6.65f / 4;
        const float technical = (v.straight_points + rotation) / static_cast<float>(v.spins + v.straights);
        expect(judge_tricks(pipe, run), {3.75f, v.straight_points, rotation, technical}, v.name + " Halfpipe");
        const TrickHit straight[] = {run[0], run[0], run[0]};
        expect(judge_tricks(pipe, straight),
               {5, v.straight_points, 0, 3 * v.straight_points / static_cast<float>(3 + v.spins)},
               v.name + " Halfpipe missing rotations");
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        ramp();
        pipe();
        pipe_grade_edges();
        landing_penalties();
        pipe_settings();
        for (int i = 1; i < argc; ++i) venues(Installation(argv[i]));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
