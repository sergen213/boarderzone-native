#include "trick_tracker.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr RideBasis inverted{1, 0, 0, 0, -1, 0, 0, 0, -1};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void ticks(TrickTracker& tracker, int count, float spin = 0) {
    for (int i = 0; i < count; ++i) tracker.air(0, upright, {0, spin, 0});
}

void announcements() {
    TrickTracker tracker;
    TrickJudge judge;
    judge.halfpipe = true;
    judge.pipe_amplitude = {.max_height = 10, .height_offset = 1};
    tracker.begin_tick(judge, 0, true);
    tracker.takeoff(1, true, upright, 0, 1, {});
    tracker.takeoff(1, true, upright, 0, 1, {});
    tracker.landing(-1);
    check(tracker.speech().size() == 1 && tracker.speech()[0].rule == "jumping" &&
          tracker.speech()[0].idle_only && !tracker.speech()[0].clear, "only a new takeoff requests idle speech");
    // Three runs: 20 mute samples (including a release), 21 indy, 20 mute.
    // The two mute segments do not combine.
    for (int i = 0; i < 61; ++i) {
        const int gesture = i == 0 || i == 41 ? 1 : i == 20 ? 8 : 0;
        tracker.begin_tick(judge, gesture, true);
        tracker.air(7.5f, upright, {});
    }
    check(tracker.speech().empty(), "begin_tick discards prior speech");
    tracker.landing(-1);
    tracker.fall();
    tracker.fall();
    tracker.finish(judge, {});
    const auto calls = tracker.speech();
    check(tracker.caption().empty() && tracker.hits().back().fell, "finish clears the fall caption, not the hit");
    check(calls.size() == 3 && calls[0].rule == "END_high" && calls[0].clear &&
          calls[0].trick == std::vector<std::string>{"indy", "to_fakie"} &&
          calls[1].rule == "falling" && calls[1].clear && calls[2].rule == "pipe_failure",
          "land, crash and verdict retain their order; height uses judge offset and stance is relative");
    tracker.begin_tick(judge, 0, false);
    tracker.takeoff(0, true, upright, 0, 1, {});
    tracker.fall();
    ticks(tracker, 51);
    tracker.landing(1);
    check(tracker.speech().size() == 2 && tracker.speech()[1].rule == "falling",
          "airborne wipeout suppresses the landing call");
    tracker.clear();
    check(tracker.speech().empty(), "run reset discards pending calls");
}

void silent_finish() {
    TrickTracker tracker;
    TrickJudge judge;
    judge.bigair_amplitude.max_height = 10;
    judge.bigair.landing = 5;
    tracker.begin_tick(judge, 0, false);
    tracker.takeoff(0, false, upright, 0, 1, {});
    tracker.air(10, upright, {});
    ticks(tracker, 50);
    tracker.landing(1);
    check(!tracker.caption().empty(), "missing caption before the neutral Big Air finish");
    tracker.finish(judge, judge_tricks(judge, tracker.hits()));
    check(tracker.caption().empty() && tracker.speech().back().clear && tracker.speech().back().rule.empty(),
          "a neutral verdict still clears landing text and interrupts speech");
}

void grab_tie() {
    TrickTracker tracker;
    TrickJudge judge;
    tracker.begin_tick(judge, 0, true);
    tracker.takeoff(0, true, upright, 0, 1, {});
    for (int i = 0; i < 170; ++i) {
        tracker.begin_tick(judge, i < 85 ? 6 : 1, true);
        tracker.air(0, upright, {});
    }
    tracker.begin_tick(judge, 0, false);
    tracker.landing(1);
    check(tracker.speech().size() == 1 && tracker.speech()[0].rule == "END_technical" &&
          tracker.speech()[0].trick == std::vector<std::string>{"switch", "END_stalefish"},
          "first longest grab, stance sampled on contact and technical takeoff sample");
}

void retained_grab() {
    TrickTracker tracker;
    TrickJudge judge;
    tracker.takeoff(0, false, upright, 0, 1, {});
    // Releasing and pressing Mute again keeps the first 85-tick hold.
    // Indy ties it; neither the score nor the winning name needs a second flag.
    for (int i = 0; i < 170; ++i) {
        const int gesture = i == 0 || i == 40 ? 1 : i == 85 ? 8 : 0;
        tracker.begin_tick(judge, gesture, false);
        tracker.air(0, upright, {});
    }
    tracker.landing(1);
    check(tracker.hits().back().grab_ratio == 170.f / 171 &&
          tracker.caption() == "Mute " && tracker.speech().size() == 1 &&
          tracker.speech().front().rule == "END_technical",
          "same-key hold must count toward both technical merit and the winning caption");

    tracker.clear();
    check(tracker.hits().empty() && tracker.caption() == "Mute ",
          "discarding hit history must not publish an empty HUD line");
    tracker.takeoff(0, false, upright, 0, 1, {});
    check(tracker.caption().empty(), "accepted takeoff must clear the previous landing");
    tracker.fall();
    ticks(tracker, 50);
    tracker.landing(1);
    tracker.takeoff(1, false, upright, 0, 1, {});
    check(tracker.hits().size() == 1 && tracker.caption() == "FALL!",
          "rejected contact and takeoff must not replace the airborne fall");
    ticks(tracker, 1);
    tracker.landing(1);
    check(tracker.hits().back().landing == 1 && tracker.hits().back().grab_ratio == 0 &&
          tracker.caption() == "FALL!" && tracker.speech().size() == 2,
          "failed landing grades the new hit without inheriting a grab or announcing success");
}

void lifecycle() {
    TrickTracker tracker;
    tracker.fall();
    tracker.landing(1);
    ticks(tracker, 2);
    tracker.takeoff(0, false, upright, 0, 1, {});
    ticks(tracker, 49);
    tracker.air(8, upright, {});
    tracker.landing(-.5f); // Fifty float additions still leave the clock below .5.
    tracker.takeoff(1, false, upright, 0, 1, {});
    check(tracker.hits().size() == 1 && tracker.hits()[0].samples == 51 &&
          tracker.hits()[0].landing == 0 && tracker.hits()[0].height == 8,
          "short landing and duplicate takeoff cannot close the current hit");
    tracker.air(2, upright, {});
    tracker.landing(.75f);
    tracker.air(20, inverted, {0, 10, 0});
    tracker.landing(-1);
    const auto& hit = tracker.hits()[0];
    check(hit.samples == 52 && hit.grab_ratio == 0 && hit.height == 8 &&
          hit.landing == .75f && !hit.fakie && !hit.fell,
          "unnamed flight scores no grab and only the first accepted contact closes the hit");
    tracker.takeoff(2, false, upright, 0, 1, {});
    tracker.fall();
    ticks(tracker, 51);
    tracker.landing(-1);
    check(tracker.hits().size() == 2 && !tracker.hits()[0].fell && tracker.hits()[1].fell &&
          tracker.hits()[1].side == 2 && tracker.hits()[1].grab_ratio == 0,
          "an airborne fall belongs only to the new hit");
    tracker.clear();
    tracker.takeoff(0, false, upright, 0, 1, {});
    check(tracker.hits().size() == 1 && !tracker.hits()[0].fell && tracker.hits()[0].height == 0,
          "clearing removes the old run and its fall");
    tracker.air(4, upright, {});
    tracker.clear();
    ticks(tracker, 60);
    tracker.landing(1);
    tracker.takeoff(1, true, upright, 0, 1, {});
    check(tracker.hits().empty(), "discarding an airborne hit must not unlock a new takeoff");
}

int flips(float impulse, bool reversed) {
    TrickTracker tracker;
    tracker.takeoff(0, reversed, inverted, impulse, 1, {});
    tracker.air(1, inverted, {});
    for (int i = 0; i < 2; ++i) {
        tracker.air(1, upright, {});
        tracker.air(1, inverted, {});
        tracker.air(1, inverted, {});
    }
    ticks(tracker, 50);
    tracker.landing(1);
    return tracker.hits()[0].flips;
}

void rotations() {
    check(flips(.15f, false) == 2 && flips(.16f, false) == -2 && flips(-.16f, true) == -2 &&
          flips(.16f, true) == 2, "count only head-down entries and apply the launch flip dead zone");
    TrickTracker tracker;
    const RideBasis sideways{0, 1, 0, -1, 0, 0, 0, 0, 1};
    tracker.takeoff(0, false, upright, 0, 1, {});
    for (int i = 0; i < 60; ++i) tracker.air(1, sideways, {8, 0, 0});
    tracker.landing(1);
    check(tracker.hits()[0].half_turns == -2, "integrate about the moving board down axis");
    tracker.takeoff(0, true, upright, 0, 1, {});
    ticks(tracker, 100, 7);
    tracker.landing(-.8f);
    check(tracker.hits()[1].half_turns == 3 && tracker.hits()[1].fakie && tracker.hits()[1].landing == .8f,
          "a sign change on a ramp requires odd half turns");
    for (int side : {1, 2}) {
        tracker.takeoff(side, false, upright, 0, 1, {});
        ticks(tracker, 51);
        tracker.landing(1);
        const auto& hit = tracker.hits().back();
        check(hit.half_turns == 1 && hit.alley_oop == (side == 1),
              "zero angle on the pipe is signed and alley-oop depends on the wall");
    }
    for (float speed : {1.f, -1.f}) {
        tracker.takeoff(1, false, upright, 0, speed, {1, 0, 0});
        ticks(tracker, 60, 3.5f);
        tracker.landing(-speed);
        const auto& hit = tracker.hits().back();
        check(hit.fakie && hit.half_turns == (speed > 0 ? -2 : 0) && !hit.alley_oop,
              "signed reference angle can cross the even-turn rounding threshold");
    }
}

void spin_boundaries() {
    TrickTracker tracker;
    // G 100aa805 keeps spin * dt unrounded until the angle store.
    tracker.takeoff(0, false, upright, 0, 1, {});
    ticks(tracker, 55, 5.711991f);
    tracker.landing(1);
    check(tracker.hits().back().half_turns == -2, "round the accumulated angle, not the increment");

    // G 100ab56d: float(2*pi) times the float reciprocal is just below
    // one turn in double precision. Rounding to float here awards a 540.
    tracker.takeoff(0, false, upright, 0, 1, {});
    ticks(tracker, 56, 11.219967f);
    tracker.landing(0);
    check(tracker.hits().back().half_turns == -1 && tracker.hits().back().fakie,
          "zero alignment is not forward and odd half turns truncate before scaling");
}

void ramp_score() {
    TrickJudge judge;
    judge.bigair_amplitude = {.max_height = 8, .height_max_points = 8};
    judge.bigair = {.p180 = 1, .flip = 2, .grab = 2, .landing = 2};
    judge.fall_factor = .25f;
    for (bool crash : {false, true}) {
        TrickTracker tracker;
        tracker.takeoff(0, false, upright, 0, 1, {});
        tracker.air(4, inverted, {});
        ticks(tracker, 30, 8);
        tracker.begin_tick(judge, 8, false);
        for (int i = 0; i < 19; ++i) tracker.air(2, upright, {0, 8, 0});
        tracker.begin_tick(judge, 0, false); // Break input leaves the held name retained.
        tracker.landing(-1);
        const auto early = judge_tricks(judge, tracker.hits());
        check(early.components[3] == 0 && early.total == 4,
              "rejected contact keeps amplitude but cannot cash in a flip, spin or grab");
        ticks(tracker, 13, 8);
        if (crash) tracker.fall();
        const auto open = judge_tricks(judge, tracker.hits());
        check(open.components[3] == 0 && open.total == (crash ? 1 : 4),
              "passing the time threshold alone cannot complete the trick");

        // G 100aab00 skips the announcement on a fall, not the grade.
        // One flip, a 360, 32/64 grab samples and half alignment give six points.
        tracker.landing(.5f);
        const auto score = judge_tricks(judge, tracker.hits());
        check(score.components[3] == (crash ? 1.5f : 6.f) && score.total == (crash ? 2.5f : 10.f),
              "a fall before contact discounts both amplitude and technique exactly once");
    }
}

void pipe_score() {
    TrickJudge judge;
    judge.halfpipe = true;
    judge.rotation = {.p180 = 1, .alley_oop = 2};
    for (bool reversed : {false, true}) {
        for (int side : {1, 2}) {
            for (float spin : {-12.f, 12.f}) {
                TrickTracker tracker;
                tracker.takeoff(side, reversed, upright, 0, 1, {});
                ticks(tracker, 60, spin);
                tracker.landing(1);
                const auto score = judge_tricks(judge, tracker.hits());
                const bool alley = side == 1 ? spin < 0 : spin > 0;
                check(tracker.hits()[0].half_turns == ((spin > 0) == reversed ? 3 : -3) &&
                      score.components[2] == (alley ? 5 : 3),
                      "stance reverses the signed 540 but only wall and spin decide the alley-oop bonus");
            }
        }
    }
}

void repeated_wall_grab() {
    TrickJudge judge;
    judge.halfpipe = true;
    judge.non_rotation.grab = 8;
    judge.min_rot_hits = 0;
    judge.fall_factor = .25f;
    TrickTracker tracker;
    for (int pass = 0; pass < 2; ++pass) {
        tracker.begin_tick(judge, 0, false);
        tracker.takeoff(1, false, upright, 0, 1, {});
        ticks(tracker, 31);
        tracker.begin_tick(judge, 8, false);
        ticks(tracker, 32);
        tracker.landing(-1);
        if (!pass) {
            tracker.fall();
            tracker.fall();
        }
    }

    // G 100aa260 starts a fresh grab list even when the wall and name
    // repeat. Only the first hit receives the fall discount: (1 + 4) / 2.
    const auto hits = tracker.hits();
    check(hits.size() == 2 && hits[0].fell && !hits[1].fell &&
          hits[0].grab_ratio == .5f && hits[1].grab_ratio == .5f &&
          hits[0].half_turns == 0 && hits[1].half_turns == 0,
          "a repeated wall grab must neither inherit a hold nor cancel the previous fall");
    const auto score = judge_tricks(judge, hits);
    check(score.components[1] == 2.5f && score.components[3] == 2.5f,
          "both identical wall grabs contribute, with one fall penalty on the first");
}

void finish_during_flight() {
    TrickJudge judge;
    judge.bigair_amplitude = {.max_height = 8, .height_max_points = 8};
    judge.bigair.landing = 4;
    TrickTracker tracker;
    tracker.begin_tick(judge, 0, false);
    tracker.takeoff(0, false, upright, 0, 1, {});
    tracker.air(6, upright, {});
    ticks(tracker, 49);
    tracker.landing(1);
    const auto result = judge_tricks(judge, tracker.hits());
    tracker.finish(judge, result);

    // G 10085527 clears the HUD, not the flight lock. A rejected contact
    // before the verdict can still be followed by a real runout landing.
    tracker.begin_tick(judge, 0, false);
    tracker.takeoff(1, true, upright, 0, 1, {});
    tracker.air(1, upright, {});
    tracker.landing(.5f);
    tracker.landing(-1);
    check(result.total == 6 && tracker.hits().size() == 1 &&
          tracker.hits().front().samples == 52 && tracker.hits().front().landing == .5f &&
          !tracker.hits().front().fakie && tracker.speech().size() == 1,
          "finish must not force, discard or duplicate a pending landing");
    tracker.fall();
    tracker.fall();
    check(tracker.caption() == "FALL!" && tracker.speech().size() == 2 &&
          tracker.speech().back().rule == "falling" && tracker.hits().front().fell,
          "a runout fall still interrupts the landing exactly once");
}

void caption_lifetime() {
    TrickTracker tracker;
    TrickJudge judge;
    tracker.begin_tick(judge, 8, false);
    tracker.takeoff(0, false, upright, 0, 1, {});
    for (int i = 0; i < 60; ++i) tracker.air(1, upright, {});
    tracker.landing(1);
    tracker.begin_tick(judge, 0, false);
    check(tracker.caption() == "Indy " && tracker.speech().empty(), "caption disappeared with speech");
    ticks(tracker, 499);
    check(tracker.caption() == "Indy ", "trick name vanished before five seconds");
    tracker.fall();
    check(tracker.caption() == "FALL!", "late fall did not replace the trick name");
    ticks(tracker, 1);
    check(tracker.caption().empty(), "fall restarted the caption clock");
    tracker.takeoff(1, false, upright, 0, 1, {});
    tracker.fall();
    ticks(tracker, 60);
    tracker.landing(1);
    check(tracker.caption() == "FALL!", "landing replaced airborne fall");
    ticks(tracker, 201);
    check(tracker.caption() == "FALL!", "shorter pipe penalty window cleared the readout");
    tracker.takeoff(0, false, upright, 0, 1, {});
    check(tracker.caption().empty(), "new jump retained stale caption");
}

bool fell_after(int side, int age) {
    TrickTracker tracker;
    tracker.takeoff(side, false, upright, 0, 1, {});
    ticks(tracker, 51);
    tracker.landing(1);
    ticks(tracker, age);
    tracker.fall();
    return tracker.hits()[0].fell;
}
} // namespace

int main() try {
    lifecycle();
    caption_lifetime();
    announcements();
    silent_finish();
    grab_tie();
    retained_grab();
    rotations();
    spin_boundaries();
    ramp_score();
    pipe_score();
    repeated_wall_grab();
    finish_during_flight();
    check(fell_after(0, 499) && !fell_after(0, 500), "ramp fall window is five float seconds");
    check(fell_after(1, 200) && !fell_after(2, 201), "pipe fall window is two float seconds");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
