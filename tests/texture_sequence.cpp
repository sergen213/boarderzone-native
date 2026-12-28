#include "texture_sequence.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace boarder;

void expect(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

TextureSequence sequence(std::string list, std::string delta) {
    return TextureSequence({{"texture_animation_file_list", std::move(list), {}},
                            {"texture_animation_frame_delta", std::move(delta), {}}});
}

void settings() {
    std::uint32_t seed = 1;
    for (const auto& off : {TextureSequence({}), sequence("\"\"", "0")}) {
        expect(off.files.empty() && off.start(seed) == 0 && seed == 1, "Disabled animation used RNG");
        expect(off.advance(1, 3) == 0 && off.phase_at(1, 3) == 0, "Disabled animation advanced");
    }
    for (auto list : {"a,b", "\",a\"", "\"a, ,b\"", "\"a,,b\"", "\"a,,\""}) {
        try { sequence(list, "1"); }
        catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Accepted malformed texture list");
    }
    const auto fixed = sequence("\"Data/A B.TGA, Data/c.tga,Data/A B.TGA\"", "0");
    expect(fixed.files == std::vector<std::string>{"Data/A B.TGA", " Data/c.tga", "Data/A B.TGA"},
           "Changed texture paths, order or duplicates");
    expect(fixed.start(seed) == 2 && fixed.advance(2, 100) == 2, "Zero rate lost random frame");
    const auto single = sequence("\"a,\"", "0");
    expect(single.files == std::vector<std::string>{"a"}, "Trailing comma created a texture");
    const auto next = sequence("\"a,b,c,d\"", "1");
    seed = 1;
    expect(single.start(seed) == 0 && next.start(seed) == 3, "Single texture must consume one draw");
}

void assignments() {
    const TextureSequence clip({{"texture_animation_frame_delta", "-1", {}},
                                {"texture_animation_file_list", "\"ignored,,list\"", {}},
                                {"texture_animation_frame_delta", "+2.5e-1", {}},
                                {"texture_animation_file_list", "\"a,b,c\"", {}},
                                {"Texture_animation_file_list", "\"other\"", {}},
                                {"texture_animation_FRAME_delta", "2", {}}});
    expect(clip.files == std::vector<std::string>{"a", "b", "c"} && clip.advance(1, 3) == 1.75f,
           "Texture fields must independently keep the last exact assignment");
    const TextureSequence fixed({{"texture_animation_file_list", "\"a,b,c\"", {}}});
    std::uint32_t seed = 1;
    expect(fixed.start(seed) == 2 && fixed.advance(2, 17) == 2, "Missing delta lost the random phase");
    const TextureSequence cleared({{"texture_animation_file_list", "\"a,b\"", {}},
                                   {"texture_animation_file_list", "\"\"", {}}});
    const TextureSequence no_list({{"texture_animation_frame_delta", "+1", {}}});
    seed = 1;
    expect(cleared.files.empty() && cleared.start(seed) == 0 && no_list.start(seed) == 0 && seed == 1,
           "Cleared or missing texture list consumed a random draw");

    for (const auto* invalid : {"+-1", "++1", "+", "nan", "1x", "\"1\""}) {
        try {
            const TextureSequence bad({{"texture_animation_frame_delta", invalid, {}},
                                       {"texture_animation_frame_delta", "1", {}}});
        } catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Skipped an invalid frame delta before a reassignment");
    }
}

void playback() {
    const auto fire = sequence("\"a,b,c,d,e,f,g,h,i\"", "0.1");
    std::uint32_t seed = 1;
    const float initial = fire.start(seed);
    expect(initial == 5 && fire.start(seed) == 8, "Placement stream differs from MSVCRT");
    expect(fire.index(initial) == 4 && fire.index(fire.advance(initial, 1)) == 5,
           "First elapsed tick must precede the first texture assignment");
    expect(fire.index(0) == 0 && fire.index(1) == 0 && fire.index(2) == 2 && fire.index(3) == 2,
           "Integer phase ties must select the even frame");
    expect(fire.index(std::nextafter(2.f, 0.f)) == 1 && fire.index(std::nextafter(3.f, 4.f)) == 3,
           "Rounded across a frame boundary");
    expect(fire.advance(8, 10) == 0 && fire.advance(8, 20) == 1, "Forward wrap lost overshoot");
    expect(fire.advance(8, 110) == 0, "Live multi-wrap must snap");

    const auto reverse = sequence("\"a,b,c,d\"", "-0.5");
    expect(reverse.advance(0, 1) == 3.5f && reverse.advance(0, 9) == 0, "Reverse wrap or snap");
    expect(reverse.phase_at(0, 9) == 3.5f && reverse.phase_at(1, 18) == 0,
           "Reverse seeks must wrap across multiple cycles");
    const auto slow = sequence("\"a,b,c,d,e,f,g,h,i\"", "-0.0000001");
    const float wrapped = slow.advance(0, 1);
    expect(wrapped == 9 && slow.index(wrapped) == 8, "Reverse wrap rounded past the last fire frame");
    expect(slow.advance(wrapped, 0) == 0, "An empty paint must still correct a rounded reverse endpoint");
    expect(slow.index(slow.phase_at(0, 1)) == 8, "Reverse seek skipped the last fire frame");
    const auto backward = sequence("\"a,b,c,d,e,f,g,h,i\"", "-0.1");
    // Ten times the stored rate is just below -1. Rounding the product
    // before adding the initial phase would give zero and show frame 0.
    expect(backward.index(backward.advance(1, 10)) == 8, "Rounded the frame increment before adding it");
    expect(reverse.index(reverse.advance(0, 0.0000001)) == 0, "Even count indexed beyond the last frame");
    expect(reverse.index(reverse.phase_at(0, 0.0000001)) == 0, "Even count seek exceeded the frame list");
    const auto almost = sequence("\"a,b,c,d,e,f,g,h,i\"", "0.9999999");
    expect(almost.phase_at(8, 1) == 0, "Forward seek failed to wrap a rounded endpoint");
    const auto forward = sequence("\"a,b,c,d\"", "0.5");
    expect(forward.phase_at(1, 19.5) == 2.75f, "Seek lost initial phase or fractional ticks");
}
} // namespace

int main() {
    try {
        settings();
        assignments();
        playback();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
