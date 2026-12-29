#include "display_modes.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::display_modes_detail::DisplayMatch;
using boarder::display_modes_detail::resolution_presets;
using boarder::display_modes_detail::x11_drawable_size;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void fullscreen_presets() {
    const QSize current(1920, 1080);
    const auto modes = resolution_presets(current, {1800, 980},
        {{1280, 720}, {3840, 2160}, {1280, 800}, {1280, 720}, {0, 600}, {3840, 2160}}, true);
    check(modes == std::vector<QSize>{{3840, 2160}, current, {1280, 800}, {1280, 720}},
          "Fullscreen presets should keep real sizes, deduplicate refresh variants and include the current size");
    check(resolution_presets(current, current, {current, current}, true) == std::vector<QSize>{current},
          "A one-mode monitor must not advertise artificial fullscreen modes");
}

void windowed_presets() {
    const QSize current(1920, 1080);
    const QSize work_area(1500, 780);
    const auto modes = resolution_presets(current, work_area, {current, current, current}, false);
    check(modes == std::vector<QSize>{current, {1280, 720}, {1024, 768}, {960, 540}, {800, 600}, {640, 480}},
          "Windowed fallback presets must fit the work area on both axes and keep the physical desktop size");
    const auto widescreen = resolution_presets({3440, 1440}, {3440, 1400},
        {{3440, 1440}, {1920, 1080}, {1920, 1080}}, false);
    const auto has_size = [&](QSize size) { return std::ranges::find(widescreen, size) != widescreen.end(); };
    check(has_size({3440, 1440}) && has_size({2560, 1080}) && has_size({1920, 1080}) &&
          has_size({1920, 1200}) && has_size({1600, 1200}) && !has_size({3840, 1600}) &&
          std::ranges::count(widescreen, QSize(1920, 1080)) == 1,
          "Windowed choices should offer fitting 21:9, 16:9, 16:10 and 4:3 sizes alongside real modes");

    const auto portrait = resolution_presets({1080, 1920}, {1000, 1800}, {}, false);
    check(std::ranges::find(portrait, QSize(720, 1280)) != portrait.end() &&
          std::ranges::find(portrait, QSize(1280, 720)) == portrait.end(),
          "A portrait monitor needs portrait windowed presets rather than landscape sizes that do not fit");
}

void x11_framebuffer() {
    check(x11_drawable_size({0, 0, 1280, 1024}, {1280, 800}) == QSize(1280, 800),
          "Automatic resolution must not exceed the backing framebuffer");
    check(x11_drawable_size({1920, 160, 2560, 1440}, {4480, 1600}) == QSize(2560, 1440),
          "Each monitor must retain its own dimensions when the root spans multiple displays");
    check(x11_drawable_size({1920, 160, 2560, 1440}, {4000, 1400}) == QSize(2080, 1240),
          "Output clipping must account for its position on both axes");
    check(x11_drawable_size({1920, 160, 2560, 1440}, {}) == QSize(2560, 1440),
          "Without framebuffer geometry, preserve the measured display mode");
}

void monitor_selection() {
    const QRect left(-3840, 100, 3840, 2160);
    DisplayMatch by_bounds("DP-2", left, false);
    by_bounds.consider(9, "Same monitor model", {0, 100, 3840, 2160});
    by_bounds.consider(6, "Same monitor model", {-3840, 100, 3839, 2160});
    check(by_bounds.selected() == 6, "Match the actual screen, not SDL's first output, despite HiDPI rounding");

    DisplayMatch mirrored("DP-2", left, false);
    mirrored.consider(9, "Same monitor model", left);
    mirrored.consider(6, "Same monitor model", left);
    check(mirrored.selected() == 0, "Ambiguous mirrored outputs must fall back instead of borrowing another mode list");
    mirrored.consider(4, "DP-2", left);
    check(mirrored.selected() == 4, "A known connector should disambiguate identical monitor bounds");

    DisplayMatch different_output("DP-2", left, false);
    different_output.consider(7, "DP-1", {-3840, 100, 1280, 720});
    check(different_output.selected() == 0, "A matching origin alone does not identify a monitor");

    DisplayMatch only_output("DP-2", left, true);
    only_output.consider(7, "Screen", {0, 0, 1920, 1080});
    check(only_output.selected() == 7, "One screen on both backends still matches when coordinates disagree");
}
} // namespace

int main() try {
    fullscreen_presets();
    windowed_presets();
    x11_framebuffer();
    monitor_selection();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
