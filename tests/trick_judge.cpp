#include "installation.hpp"
#include "new_downhill.hpp"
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

struct JudgeDirectory {
    fs::path root;

    JudgeDirectory() {
        auto pattern = (fs::temp_directory_path() / "boarder-judge.XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create judge fixture");
        root = pattern;
    }
    ~JudgeDirectory() { fs::remove_all(root); }
};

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
    judge.bigair_amplitude = {.max_height = 8, .height_offset = -1, .height_max_points = 12};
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

void ramp_rounded_total() {
    constexpr TrickJudge judge{.bigair = {.landing = 0x1p-24f},
                               .bigair_amplitude = {.max_height = 1, .height_max_points = 0x1.000004p+0f},
                               .fall_factor = .25f};
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const auto score = [&](bool longer_fallen_jump) {
        TrickTracker tracker;
        const auto land = [&](int ticks, float height, float alignment) {
            tracker.begin_tick(judge, 0, false);
            tracker.takeoff(0, false, upright, 0, 1, {});
            for (int i = 0; i < ticks; ++i) tracker.air(height, upright, {});
            tracker.landing(alignment);
        };
        land(51, 1, 1);
        land(60, 0x1.fffffep-1f, .5f);
        land(longer_fallen_jump ? 61 : 60, 1, 1);
        if (longer_fallen_jump) tracker.fall();
        if (tracker.hits().size() != 3)
            throw std::runtime_error("Big Air rounding fixture requires three flights");
        return judge_tricks(judge, tracker.hits());
    };

    // US/EU G 100acace keeps the earlier 61-sample hit. G 100acb3d/68
    // stores both floats before G 1008554d..62 sums them. Adding the raw
    // grades instead would round the total up to 0x1.000004p+0f.
    const auto tied = score(false);
    if (tied.components != std::array{0x1.000002p+0f, 0.f, 0.f, 0x1p-25f} ||
        tied.total != 0x1.000002p+0f)
        throw std::runtime_error("Big Air must sum the stored grades of the first longest flight");

    // One more sample selects the fallen hit. Its two discounted components
    // add to a midpoint; the final float store rounds to the even amplitude.
    const auto fallen = score(true);
    if (fallen.components != std::array{0x1.000004p-2f, 0.f, 0.f, 0x1p-26f} ||
        fallen.total != 0x1.000004p-2f)
        throw std::runtime_error("Big Air must round a halfway final score to even");
}

void pipe() {
    TrickJudge judge;
    judge.halfpipe = true;
    judge.pipe_amplitude.max_height = 10;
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

void pipe_rounded_totals() {
    constexpr float scale = 0x1.000004p+0f;
    constexpr float below_half = 0x1.fffffep-2f;
    constexpr TrickWeights weights{.flip = 0, .landing = scale};
    for (const bool rotating : {false, true}) {
        const TrickJudge judge{.halfpipe = true, .non_rotation = weights, .rotation = weights,
                               .pipe_amplitude = {.max_height = 1, .height_max_points = scale},
                               .min_rot_hits = 1, .min_non_rot_hits = 1};
        const TrickHit hits[] = {
            {.side = 1, .flips = rotating, .height = 1, .landing = 1},
            {.side = -1, .flips = rotating, .height = below_half, .landing = below_half},
        };
        // At U = 2^-23 the two products are 1 + 2U and .5 + .75U - 2^-47.
        // US/EU G 100ac75b adds amplitude before storing (1.5 + 3U).
        // G 100ac68a/c6cb stores the grade first, so its sum rounds to
        // 1.5 + 2U. Technical divides that sum by three, not two.
        constexpr float category = 0x1.800004p-1f;
        const auto score = judge_tricks(judge, hits);
        const std::array expected{0x1.800006p-1f, rotating ? 0.f : category,
                                  rotating ? category : 0.f, 0x1.000002p-1f};
        if (score.components != expected)
            throw std::runtime_error("Halfpipe must round each grade but accumulate unrounded amplitude");
        // G 10085597..c3 stores only the final sum, 2 + 3U, halfway to
        // the even 2 + 4U. Adding floats in display order gives 2 + 2U.
        if (score.total != 0x1.000004p+1f)
            throw std::runtime_error("Halfpipe must round the combined means only once");
    }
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
        (pipe ? judge.pipe_amplitude : judge.bigair_amplitude).max_height = 10;
        judge.min_rot_hits = 0;
        judge.non_rotation = judge.bigair = {.p180 = 0, .alley_oop = 0, .landing = 4};

        auto score = [&](int side, int after_landing) {
            TrickTracker tracker;
            tracker.begin_tick(judge, 0, false);
            tracker.takeoff(side, false, upright, 0, 1, {});
            for (int i = 0; i < 50; ++i) tracker.air(8, upright, {});
            tracker.landing(1); // 50 accumulated float ticks are still below half a second.
            tracker.air(8, upright, {});
            tracker.landing(.5f);
            for (int i = 0; i < after_landing; ++i) tracker.air(0, upright, {});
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
    const JudgeDirectory directory;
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
    const auto wall = read_trick_judge(game, "Data/Levels/Practice/Tracks/Easy/Resource_Config.txt").pipe_amplitude;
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

void wall_landing_in_big_air() {
    const JudgeDirectory directory;
    const auto ramp = directory.root / "Data/Levels/Village/Ramp/Easy";
    fs::create_directories(ramp);
    std::ofstream(ramp / "judge.txt") << R"(
        Bigair_Amplitude { max_height = 20; height_offset = 1; };
        Pipe_Amplitude { max_height = 5; height_offset = .5; };
        Bigair { landing = 4; offset = 1; };
        Misc { bigair_fall_point_factor = .5; pipe_fall_point_factor = .125; };
    )";
    const Installation game(directory.root);
    const auto judge = read_trick_judge(game, "Data/Levels/Village/Ramp/resource_config.txt");
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (bool upper_contact : {false, true}) {
        TrickTracker tracker;
        tracker.begin_tick(judge, 0, false);
        tracker.takeoff(1, false, upright, 0, 1, {});
        for (int i = 0; i < 51; ++i) tracker.air(4, upright, {});
        tracker.begin_tick(judge, 0, false);

        // On the finish tick G 1009a0d2 can mark a fall before landing
        // (1009aca9), then 1009bb37 runs before the finish is judged.
        if (upper_contact) tracker.fall();
        tracker.landing(-.5f);
        tracker.air(5, upright, {});
        const auto speech = tracker.speech();
        if (speech.size() != 1 || speech.front().rule != (upper_contact ? "falling" : "END_high"))
            throw std::runtime_error("A clean wall landing uses Pipe_Amplitude even in Big Air");
        const auto posted = judge_tricks(judge, tracker.hits());
        expect(posted, {upper_contact ? 1.25f : 2.5f, 0, 0, upper_contact ? 1.5f : 3.f},
               "Big Air scores the incoming landing and discount, not the wall amplitude");
    }
}

void consecutive_wall_awards() {
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (bool pipe : {false, true}) {
        TrickJudge judge;
        judge.halfpipe = pipe;
        judge.bigair_amplitude.max_height = judge.pipe_amplitude.max_height = 10;
        judge.min_rot_hits = judge.min_non_rot_hits = 1;
        judge.rotation = judge.non_rotation = judge.bigair = {.p180 = 3, .alley_oop = 0, .landing = 4};

        for (bool fall : {false, true}) {
            TrickTracker tracker;
            tracker.begin_tick(judge, 0, false);
            tracker.takeoff(1, false, upright, 0, 1, {});
            for (int i = 0; i < 55; ++i) tracker.air(4, upright, {});
            tracker.landing(-1);
            tracker.takeoff(2, false, upright, 0, 1, {});
            for (int i = 0; i < 60; ++i) tracker.air(8, upright, {0, 6, 0});

            // The gate judges even the still-airborne second hit. Its
            // clearance and samples count, but its rotation is not graded yet.
            expect(judge_tricks(judge, tracker.hits()),
                   pipe ? std::array{6.f, 4.f, 0.f, 2.f} : std::array{8.f, 0.f, 0.f, 0.f},
                   "Finish just before the second wall landing");

            // In both editions G 10084ab9 runs the fall, contact and sample
            // callbacks before the gate dispatch at G 10084b36. Neither
            // judge combines stunts: only the second hit receives this fall.
            tracker.begin_tick(judge, 0, false);
            if (fall) tracker.fall();
            tracker.landing(-.5f);
            tracker.air(12, upright, {});
            const auto expected = pipe ? std::array{fall ? 3.f : 6.f, 4.f, fall ? 2.f : 8.f, fall ? 3.f : 6.f}
                                       : std::array{fall ? 2.f : 8.f, 0.f, 0.f, fall ? 2.f : 8.f};
            expect(judge_tricks(judge, tracker.hits()), expected,
                   fall ? "Finish on the second wall wipeout" : "Finish on the second wall landing");
        }
    }
}

void authored_settings() {
    const JudgeDirectory directory;
    auto write_rules = [&](std::string_view venue, CourseMode mode) {
        const auto course = "Data/Levels/Authored/" + std::string(venue);
        const auto easy = directory.root / course / "Easy";
        fs::create_directories(easy);
        DownhillFiles files;
        add_downhill_judge(files, {.length = DownhillDesign::trick_length, .grade = DownhillDesign::trick_grade,
                                   .mode = mode});
        for (const auto& file : files) std::ofstream(easy / file.leaf) << file.contents;
        return course + "/resource_config.txt";
    };
    const auto ramp = write_rules("Ramp", CourseMode::BigAir);
    const auto pipe = write_rules("Halfpipe", CourseMode::Halfpipe);
    const Installation game(directory.root);
    const auto air = read_trick_judge(game, ramp);
    TrickHit jumps[] = {
        {.samples = 25, .flips = 4, .height = 12},
        {.samples = 90, .half_turns = -2, .height = 4.5f, .grab_ratio = .75f, .landing = .75f, .fakie = true},
        {.samples = 90, .flips = 5, .height = 12, .fell = true},
    };
    expect(judge_tricks(air, {}), {}, "Authored ramp without a jump");
    expect(judge_tricks(air, jumps), {6, 0, 0, 11}, "Authored ramp rewards the first longest flight");
    jumps[1].height = .25f;
    expect(judge_tricks(air, jumps), {0, 0, 0, 11}, "Authored ramp does not reward shallow clearance");
    ++jumps[2].samples;
    expect(judge_tricks(air, jumps), {2.25f, 0, 0, 3.5f}, "Authored ramp caps both grades before the fall");

    // Feed actual gesture and angular samples through the original tracker
    // rules: a clean 360 with a named Mute grab fits the ramp's score scale.
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    constexpr int mute = 1;
    TrickTracker tracker;
    tracker.begin_tick(air, 0, false);
    tracker.takeoff(0, false, upright, 0, 1, {});
    for (int i = 0; i < 100; ++i) {
        tracker.begin_tick(air, i >= 25 ? mute : 0, false);
        tracker.air(6.5f, upright, {0, 6, 0});
    }
    tracker.landing(1);
    const auto clean = judge_tricks(air, tracker.hits());
    expect(clean, {9, 0, 0, 7 + 5 * (75.f / 101)}, "Authored ramp scores a landed Mute 360");
    if (score_speech(air, clean).rule != "big_air_success")
        throw std::runtime_error("A clean Mute 360 at full height should earn Big Air praise");

    const auto walls = read_trick_judge(game, pipe);
    TrickHit hits[] = {
        {.flips = 3, .height = 12, .grab_ratio = 1, .landing = 1},
        {.side = -1, .half_turns = -1, .height = 2.5f, .grab_ratio = .75f, .landing = 1},
        {.side = 1, .half_turns = -2, .height = 5, .grab_ratio = .5f, .landing = 1,
         .alley_oop = true, .fakie = true},
    };
    expect(judge_tricks(walls, {hits, 1}), {}, "Authored pipe ignores flat jumps");
    expect(judge_tricks(walls, {hits, 2}), {4, 6.5f, 0, 6.5f / 3}, "Authored pipe wants rotations as well as grabs");
    expect(judge_tricks(walls, hits), {6.5f, 6.5f, 10.5f, 17.f / 3}, "Authored pipe separates a 180 from a spin");
    hits[2].fell = true;
    expect(judge_tricks(walls, hits), {3.6875f, 6.5f, 3.9375f, 10.4375f / 3}, "Authored pipe discounts the fallen hit");
}

void venues(const Installation& game) {
    const auto practice = read_trick_judge(game, "Data/Levels/Practice/Tracks/Easy/Resource_Config.txt").pipe_amplitude;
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
        ramp_rounded_total();
        pipe();
        pipe_rounded_totals();
        pipe_grade_edges();
        landing_penalties();
        pipe_settings();
        wall_landing_in_big_air();
        consecutive_wall_awards();
        authored_settings();
        for (int i = 1; i < argc; ++i) venues(Installation(argv[i]));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
