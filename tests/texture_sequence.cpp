#include "texture_sequence.hpp"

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
    expect(fixed.files == std::vector<std::string>{"Data/A B.TGA", "Data/c.tga", "Data/A B.TGA"},
           "Changed texture paths, order or duplicates");
    expect(fixed.start(seed) == 2 && fixed.advance(2, 100) == 2, "Zero rate lost random frame");
    const auto single = sequence("\"a,\"", "0");
    expect(single.files == std::vector<std::string>{"a"}, "Trailing comma created a texture");
    const auto next = sequence("\"a,b,c,d\"", "1");
    seed = 1;
    expect(single.start(seed) == 0 && next.start(seed) == 3, "Single texture must consume one draw");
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
    expect(fire.index(1.9999f) == 1 && fire.index(3.0001f) == 3, "Rounded across a frame boundary");
    expect(fire.advance(8, 10) == 0 && fire.advance(8, 20) == 1, "Forward wrap lost overshoot");
    expect(fire.advance(8, 110) == 0, "Live multi-wrap must snap");

    const auto reverse = sequence("\"a,b,c,d\"", "-0.5");
    expect(reverse.advance(0, 1) == 3.5f && reverse.advance(0, 9) == 0, "Reverse wrap or snap");
    expect(reverse.phase_at(0, 9) == 3.5f && reverse.phase_at(1, 18) == 0,
           "Reverse seeks must wrap across multiple cycles");
    const auto slow = sequence("\"a,b,c,d,e,f,g,h,i\"", "-0.0000001");
    const float wrapped = slow.advance(0, 1);
    expect(wrapped == 9 && slow.index(wrapped) == 8, "Reverse wrap rounded past the last fire frame");
    expect(reverse.index(reverse.advance(0, 0.0000001)) == 0, "Even count indexed beyond the last frame");
    const auto forward = sequence("\"a,b,c,d\"", "0.5");
    expect(forward.phase_at(1, 19.5) == 2.75f, "Seek lost initial phase or fractional ticks");
}
} // namespace

int main() {
    try {
        settings();
        playback();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
