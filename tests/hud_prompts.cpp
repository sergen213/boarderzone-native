#include "hud_prompts.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;

void check(bool valid, const char* reason) {
    if (!valid) throw std::logic_error(reason);
}

struct Glyph {
    unsigned char code;
    float x, y, width, height;
    bool operator==(const Glyph&) const = default;
};

void prompts() {
    const auto player = parse_settings("Object_Classes.txt", R"(
        get_ready_text = "AB"; get_ready_start_time = 0; get_ready_end_time = 1;
        get_ready_start_z = 1; get_ready_end_z = 2;
        go_text = "X"; go_start_time = 2; go_end_time = 3; go_start_z = 0.3; go_end_z = 0.01;
    )");
    const auto font = parse_settings("Frnk.dat", R"(
        default_width = 42; default_height = 42; default_base_x = 0; default_base_y = 46;
    )");
    auto hud = read_hud_prompts(player, font);
    std::vector<Glyph> glyphs;
    const auto draw = [&](float time, bool ready, bool go, float w = 1024, float h = 768) {
        glyphs.clear();
        hud.draw(time, ready, go, w, h, [](unsigned char c) { return c == 'B' ? 10.f : 20.f; },
                 [&](unsigned char c, float x, float y, float width, float height) {
                     glyphs.push_back({c, x, y, width, height});
                 });
    };
    draw(0, true, false);
    check(glyphs == std::vector<Glyph>{{'A', 481, 361, 42, 42}, {'B', 522, 361, 42, 42}},
          "Ready uses a centered fixed-cell line with individual character offsets");
    draw(0, true, false, 512, 384);
    check(glyphs.front() == Glyph{'A', 240.5f, 180.5f, 21, 21}, "Small canvas did not scale the entire line");
    draw(0, true, false, 1600, 768);
    check(glyphs.front().x == 769, "Wide canvas moved the prompt off center");
    draw(2.999997615814209f, false, true); // float clock after 300 ticks
    check(glyphs.size() == 1 && std::abs(glyphs.front().width - 4199.71f) < .002f,
          "Go must use the accumulated float clock and zoom past the screen edges");
    draw(2.5000081062316895f, false, true); // tick 450 after a two-second stagger
    check(std::abs(glyphs.front().height - 270.97186f) < .0001f, "Interpolate depth before taking its reciprocal");
    draw(3, false, false);
    check(glyphs.empty(), "Prompt persisted after countdown");

    // Modified player settings can overlap the two intervals. Constant depths
    // use the initialization scale and Get Ready retains its left anchor.
    hud.go = {"X", 0, 1, 2, 2};
    hud.ready.end_z = 1;
    draw(.5f, true, true);
    check(glyphs.size() == 3 && glyphs.front() == Glyph{'A', 517, 338, 42, 42} &&
          glyphs.back() == Glyph{'X', 486.5f, 338, 84, 84}, "Constant-depth or simultaneous prompt placement");

    // G 100a559c bypasses the reciprocal for equal depths. A small creation
    // scale must stay subpixel, not turn into a screen-filling final zoom.
    hud.go.start_z = hud.go.end_z = .01f;
    draw(0, false, true);
    check(glyphs.size() == 1 && std::abs(glyphs[0].x - 501.11f) < .0001f &&
          std::abs(glyphs[0].y - 383.77f) < .0001f && std::abs(glyphs[0].width - .42f) < .00001f,
          "A Go cell narrower than the gap must retain its scale but contribute zero line width");
}

void authored_prompts() {
    // Both editions' Player, Frnk.dat and frnk.chs. Visibility is decided by
    // RaceTiming against the staggered clock, before local time is rounded.
    const HudPrompts hud{{"GET READY", .1f, 1, .01f, 1}, {"GO!!!", 2, 3, .3f, .01f}, 42, 42, 0, 46};
    const auto advance = [](unsigned char code) {
        switch (code) {
        case '!': return 9.f;
        case 'E': case 'T': return 17.f;
        case ' ': return 18.f;
        case 'G': case 'Y': return 19.f;
        case 'O': case 'R': return 20.f;
        case 'A': case 'D': return 21.f;
        default: throw std::logic_error("Unexpected prompt glyph");
        }
    };
    std::vector<Glyph> glyphs;
    const auto sprite = [&](unsigned char code, float x, float y, float width, float height) {
        glyphs.push_back({code, x, y, width, height});
    };
    hud.draw(.1f, true, false, 1024, 768, advance, sprite);
    check(glyphs.size() == 9 && glyphs[3] == Glyph{' ', -4585, -1916, 4200, 4200} &&
          glyphs[4] == Glyph{'R', -491, -1916, 4200, 4200},
          "Ready at its inclusive start must retain the space and the full offscreen zoom");

    glyphs.clear();
    hud.draw(.2f, true, false, 1280, 600, advance, sprite);
    // Height limits the fit to 600/768. The R's logical center is half a
    // fitted gap left of center; neither it nor the next E snaps in layout.
    check(glyphs.size() == 9 && std::abs(glyphs[4].x - 572.55208f) < .001f &&
          std::abs(glyphs[5].x - 851.06771f) < .001f,
          "Ready must include the first gap in its centered width before viewport rounding");

    glyphs.clear();
    hud.draw(2, false, true, 1024, 768, advance, sprite);
    check(glyphs.size() == 5 && glyphs[2].code == '!' && std::abs(glyphs[2].x - 491.5f) < .001f &&
          std::abs(glyphs[4].x - 749.5f) < .001f && std::abs(glyphs[2].y - 307.33333f) < .001f,
          "Go punctuation must be centered in full cells with an unscaled gap");

    glyphs.clear();
    hud.draw(2.999997615814209f, false, true, 1280, 360, advance, sprite);
    // The middle ! is centered by its CHS width, not by the 42-unit image.
    const float zoom = 99.99309f * (360.f / 768);
    check(glyphs.size() == 5 && std::abs(glyphs[2].x - (640 - 5.5f * (360.f / 768) - 4.5f * zoom)) < .002f &&
          std::abs(glyphs[2].y - (180 - 23 * zoom)) < .002f &&
          std::abs(glyphs[2].height - 42 * zoom) < .002f,
          "The last visible Go zoom must fit the canvas without clipping the glyph geometry");
}
} // namespace

int main() {
    try {
        prompts();
        authored_prompts();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
