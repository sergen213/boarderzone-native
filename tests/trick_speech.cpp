#include "trick_speech.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void names() {
    using Words = std::vector<std::string>;
    TrickHit hit;
    const auto name = [&](TrickDescription description = {}) {
        return landing_speech(hit, description, 0).trick;
    };
    check(name() == Words{"END_air"}, "plain air uses the terminal variant");
    check(name({9, true}) == Words{"switch", "END_japan_air"}, "switch and starred final grab");
    hit.side = 1;
    hit.fakie = true;
    check(name({14}) == Words{"roast_beef", "to_fakie"}, "non-final grab loses END prefix");
    check(name() == Words{"air", "to_fakie"}, "air to fakie");
    hit.fakie = false;
    hit.half_turns = -1;
    hit.alley_oop = true;
    check(name() == Words{"bs", "alley_oop", "END_air"}, "wall half-turn is not a spin");
    hit.flips = -2;
    check(name() == Words{"bs", "double", "backflip"}, "flipping wall half-turn drops alley and air");
    hit.half_turns = -3;
    hit.flips = 1;
    check(name({8}) == Words{"alley_oop", "mctwist", "END_indy"}, "named pipe 540");
    hit.half_turns = -5;
    check(name() == Words{"alley_oop", "wetcat"}, "named pipe 900");
    hit.half_turns = -6;
    hit.flips = -2;
    check(name() == Words{"bs", "alley_oop", "1080", "rodeo"},
          "a multiple backflip keeps the full spin but not a flip multiplier");
    hit.alley_oop = false;
    hit.half_turns = 4;
    hit.flips = -1;
    check(name() == Words{"fs", "haakon_flip"} && name({0, true}) == Words{"switch", "haakon_flip"},
          "switch replaces fs for a Haakon flip");
    hit.side = 0;
    hit.half_turns = -1;
    check(name() == Words{"ninety_roll"}, "negative ramp 180 with one backflip");
    hit.half_turns = 2;
    check(name() == Words{"fs", "360", "rodeo"}, "frontside rodeo");
    hit.flips = 4;
    check(name() == Words{"fs", "360", "triple", "frontflip"}, "spoken multiplier caps at triple");
    hit.half_turns = -3;
    check(name() == Words{"misty_flip"}, "ramp 540 omits degrees");
    hit.half_turns = -5;
    check(name() == Words{"900", "misty_flip"}, "a ramp 900 does not become a Wetcat");
    hit.half_turns = -4;
    check(name() == Words{"720", "misty_flip"}, "larger Misty includes degrees");
    hit.flips = 0;
    check(name({0, false, true}) == Words{"bs", "720", "corkscrew"}, "spin with incomplete flip");
}

void captions() {
    using Words = std::vector<std::string>;
    TrickHit hit;
    std::string caption;
    auto name = [&](TrickDescription description = {}) {
        return landing_speech(hit, description, 0, &caption).trick;
    };
    check(name({5}) == Words{"END_melanchollie"} && caption == "Melanchollie ",
          "only the displayed grab has a trailing space, only speech has the terminal prefix");
    hit.side = 2;
    hit.half_turns = -3;
    hit.flips = 1;
    hit.alley_oop = true;
    check(name({12, true}) == Words{"switch", "alley_oop", "mctwist", "END_frontside_shifty"} &&
              caption == "Switch Alley Oop Mctwist Frontside Shifty ",
          "multiword grab after a switched combination");
    hit = {};
    hit.side = 1;
    hit.fakie = true;
    check(name({9}) == Words{"japan_air", "to_fakie"} && caption == "Japan Air To Fakie ",
          "nonterminal grab keeps spaces in the caption only");
    check(name() == Words{"air", "to_fakie"} && caption == "Air To Fakie ",
          "no grab uses the display fallback before To Fakie");
    hit = {};
    hit.half_turns = 2;
    check(name({16}) == Words{"fs", "360", "END_candle"} && caption == "Fs 360 Candle ",
          "degree token precedes the last gesture in the table");
    check(name() == Words{"fs", "360"} && caption == "Fs 360 ", "spin has no Air suffix");
    hit = {};
    hit.flips = -1;
    check(name() == Words{"backflip"} && caption == "Backflip ",
          "an empty gesture is not an Air suffix on a standalone flip");
    check(name({1}) == Words{"backflip", "END_mute"} && caption == "Backflip Mute ",
          "a nonempty gesture still names the grab after a standalone flip");
}

void grades() {
    TrickHit hit;
    hit.samples = 170;
    hit.landing = hit.grab_ratio = 1;
    const auto rule = [&](double amplitude) { return landing_speech(hit, {}, amplitude).rule; };
    check(rule(10) == "END_normal", "sample cutoff is strict and ramp amplitude cannot trigger high");
    ++hit.samples;
    hit.landing = .7f;
    check(rule(10) == "END_normal", "technical alignment is strict");
    hit.landing = 1;
    hit.grab_ratio = .7f;
    check(rule(10) == "END_normal", "technical grab ratio is strict");
    hit.grab_ratio = .71f;
    check(rule(10) == "END_technical", "technical ramp");
    hit.side = 2;
    check(rule(8) == "END_technical" && rule(8.00000001) == "END_high",
          "high takes priority before amplitude rounds to float");
}

void verdicts() {
    TrickJudge judge;
    auto verdict = [&](float first, float last) {
        return score_speech(judge, {{first, 0, 0, last}, first + last});
    };
    check(verdict(5, 6).rule == "big_air_failure" && verdict(9, 10).rule == "big_air_success",
          "big air verdicts");
    for (float height : {2.f, 8.f}) {
        const auto speech = verdict(height, 10);
        check(speech.clear && speech.rule.empty(), "neutral big air still interrupts");
    }
    check(verdict(1.9999999f, 10).rule == "big_air_failure",
          "big air compares before the sum rounds up to twelve");
    judge.halfpipe = true;
    check(verdict(9, 10).rule == "pipe_failure", "low pipe score");
    check(!verdict(10, 10).clear, "neutral pipe leaves the queue intact");
    const auto neutral = score_speech(judge, {{10, 10, 10, 1}, 31});
    check(neutral.rule.empty() && !neutral.clear, "31 is not a pipe success");
    const auto success = score_speech(judge, {{10, 10, 10, 1.0000001f}, 31});
    check(success.clear && success.rule == "pipe_success", "comparison precedes float total rounding");
}
} // namespace

int main() try {
    names();
    captions();
    grades();
    verdicts();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
