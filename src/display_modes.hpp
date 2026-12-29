#pragma once

#include <QRect>
#include <QSize>

#include <cstdint>
#include <string_view>
#include <vector>

class QScreen;

namespace boarder {

struct ScreenResolutions {
    QSize current;
    std::vector<QSize> presets;
};

// Call on the GUI thread. All sizes are physical pixels; presets include the
// current size and are ordered from largest to smallest.
ScreenResolutions screen_resolutions(const QScreen& screen, bool fullscreen);
QSize current_screen_resolution(const QScreen& screen);

namespace display_modes_detail {

class DisplayMatch {
public:
    DisplayMatch(std::string_view name, QRect bounds, bool only_display)
        : name_(name), bounds_(bounds), only_display_(only_display) {}

    void consider(std::uint32_t id, std::string_view name, QRect bounds);
    std::uint32_t selected() const { return selected_; }

private:
    std::string_view name_;
    QRect bounds_;
    bool only_display_;
    int best_quality_ = 0;
    std::uint32_t selected_ = 0;
};

QSize x11_drawable_size(QRect output, QSize framebuffer);
std::vector<QSize> resolution_presets(QSize current, QSize work_area, std::vector<QSize> modes,
                                      bool fullscreen);

} // namespace display_modes_detail
} // namespace boarder
