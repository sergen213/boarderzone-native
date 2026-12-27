#include "trick_speech.hpp"

#include <cstdlib>

namespace boarder {
namespace {
// G 100ab040 and 100ab2e0 consume the same words. Only speech normalizes
// case and spaces, and only a final starred word (a grab or Air) gets END_.
struct Tokens {
    std::vector<std::string>& speech;
    std::string* caption;

    void add(std::string_view name, bool final_grab = false) {
        if (caption) {
            // G 100aaf34..100aaf5f appends word + " " even for the last
            // word. SR_UIT 1000ed75..1000f31c lays out the full string.
            caption->append(name);
            *caption += ' ';
        }
        auto& word = speech.emplace_back();
        if (final_grab) word = "END_";
        for (char c : name) {
            if (c == ' ') c = '_';
            else if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
            word += c;
        }
    }
};

// G 1009bafa calls 10095d90 with the state-6 gesture. Record zero at
// 1016aac0 is empty; the other records are all starred grab names.
std::string_view grab_name(int gesture) {
    static constexpr std::string_view names[] = {
        "", "Mute", "Slob", "Nosegrab", "Method", "Melanchollie", "Stalefish", "Tailgrab", "Indy",
        "Japan Air", "Backside Shifty", "Nosebone", "Frontside Shifty", "Lien", "Roast Beef", "Stiffy", "Candle"
    };
    return names[gesture];
}

// G 100abfa0 caps the spoken multiplier at triple.
void flip(Tokens& words, int flips) {
    if (std::abs(flips) > 2) words.add("Triple");
    else if (std::abs(flips) == 2) words.add("Double");
    words.add(flips < 0 ? "Backflip" : "Frontflip");
}

// G 100ab590 and 100ac240. A straight pipe hit can still have a side.
void direction(Tokens& words, const TrickHit& hit) {
    words.add(hit.half_turns < 0 ? "Bs" : "Fs");
    if (hit.alley_oop) words.add("Alley Oop");
}

// G 100ab6e0: named combinations take precedence over a generic spin/flip.
void combination(Tokens& words, const TrickHit& hit, bool switched) {
    const int spin = hit.half_turns;
    if (hit.flips == -1 && spin == -1 && !hit.side) {
        words.add("Ninety Roll");
    } else if (hit.flips < 0 && spin == 4 && hit.side) {
        if (!switched) words.add("Fs");
        words.add("Haakon Flip");
    } else if (spin < -2 && hit.flips > 0) {
        if (hit.alley_oop) words.add("Alley Oop");
        if (spin == -5 && hit.side) {
            words.add("Wetcat");
        } else {
            if (spin != -3) words.add(std::to_string(-spin * 180));
            words.add(hit.side ? "Mctwist" : "Misty Flip");
        }
    } else {
        direction(words, hit);
        words.add(std::to_string(std::abs(spin) * 180));
        if (hit.flips < 0) words.add("Rodeo");
        else flip(words, hit.flips);
    }
}

void trick_name(Tokens words, const TrickHit& hit, TrickDescription description) {
    if (description.switched) words.add("Switch");
    const int spin = std::abs(hit.half_turns);
    // G 100aabaa: a half-turn off the wall isn't announced as a spin.
    const bool straight_wall = hit.side && spin < 2;
    // G 100abd50 substitutes Air only when the caller requests a name.
    auto grab = grab_name(description.gesture);
    if (grab.empty() && !hit.flips && (!spin || straight_wall)) grab = "Air";
    if (hit.flips) {
        if (!spin || straight_wall) {
            if (spin) words.add(hit.half_turns < 0 ? "Bs" : "Fs");
            flip(words, hit.flips);
        } else {
            combination(words, hit, description.switched);
        }
    } else if (straight_wall && hit.fakie) {
        words.add(grab);
        words.add("To Fakie");
        return;
    } else if (straight_wall) {
        direction(words, hit);
    } else if (spin) {
        direction(words, hit);
        words.add(std::to_string(spin * 180));
        if (description.flip_started) words.add("Corkscrew");
    }
    if (!grab.empty()) words.add(grab, true);
}
} // namespace

TrickSpeech landing_speech(const TrickHit& hit, TrickDescription description, double amplitude,
                           std::string* caption) {
    // G 100aad7e..100aaee5: wall height takes priority over technical merit.
    const bool technical = hit.samples > 170 && hit.landing > .7f && hit.grab_ratio > .7f;
    const auto rule = hit.side && amplitude > 8 ? "END_high" : technical ? "END_technical" : "END_normal";
    TrickSpeech speech{rule, {}, true};
    if (caption) caption->clear();
    trick_name({speech.trick, caption}, hit, description);
    return speech;
}

TrickSpeech score_speech(const TrickJudge& judge, const TrickScore& score) {
    // G 100ac863 and 100acb86 compare before rounding to the displayed total.
    const auto& [height, straight, rotation, technical] = score.components;
    if (judge.halfpipe) {
        const auto sum = double(straight) + rotation + height + technical;
        if (sum > 31) return {"pipe_success", {}, true};
        if (sum < 20) return {"pipe_failure", {}, true};
        return {};
    }
    const auto sum = double(technical) + height;
    if (sum > 18) return {"big_air_success", {}, true};
    if (sum < 12) return {"big_air_failure", {}, true};
    return {{}, {}, true}; // G 100acb81 clears even without a verdict.
}
} // namespace boarder
