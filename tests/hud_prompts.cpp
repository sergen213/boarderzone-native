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
    check(glyphs == std::vector<Glyph>{{'A', 478, 361, 42, 42}, {'B', 519, 361, 42, 42}},
          "Ready uses a centered fixed-cell line with individual character offsets");
    draw(0, true, false, 512, 384);
    check(glyphs.front() == Glyph{'A', 239, 180.5f, 21, 21}, "Small canvas did not scale the entire line");
    draw(0, true, false, 1600, 768);
    check(glyphs.front().x == 766, "Wide canvas moved the prompt off center");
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
          glyphs.back() == Glyph{'X', 481, 338, 84, 84}, "Constant-depth or simultaneous prompt placement");
}
} // namespace

int main() {
    try {
        prompts();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
