#include "display_modes.hpp"

#include <QGuiApplication>
#include <QScreen>
#include <SDL3/SDL.h>
#include <qpa/qplatformnativeinterface.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

namespace boarder {
namespace {

class ScopedVideo {
public:
    explicit ScopedVideo(const char* driver) {
        if (SDL_WasInit(SDL_INIT_VIDEO)) return;
        // Select Qt's backend for this probe without changing an explicit
        // driver preference or leaving a hint behind for later SDL users.
        const bool set_hint = !SDL_GetHint(SDL_HINT_VIDEO_DRIVER) &&
                              SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, driver, SDL_HINT_DEFAULT);
        owned_ = SDL_InitSubSystem(SDL_INIT_VIDEO);
        if (set_hint) SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    }

    ~ScopedVideo() {
        if (owned_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }

    ScopedVideo(const ScopedVideo&) = delete;
    ScopedVideo& operator=(const ScopedVideo&) = delete;

private:
    bool owned_ = false;
};

SDL_DisplayID find_display(const QScreen& screen, QRect bounds) {
    int count = 0;
    const std::unique_ptr<SDL_DisplayID, decltype(&SDL_free)> displays(SDL_GetDisplays(&count), SDL_free);
    if (!displays) return 0;

    const auto name = screen.name().toUtf8();
    display_modes_detail::DisplayMatch match(name.constData(), bounds,
                                             count == 1 && QGuiApplication::screens().size() == 1);
    for (int i = 0; i < count; ++i) {
        const auto id = displays.get()[i];
        const auto* display_name = SDL_GetDisplayName(id);
        SDL_Rect rect{};
        const QRect display_bounds = SDL_GetDisplayBounds(id, &rect)
            ? QRect(rect.x, rect.y, rect.w, rect.h) : QRect{};
        match.consider(id, display_name ? display_name : "", display_bounds);
    }
    return match.selected();
}

QSize physical_size(const SDL_DisplayMode& mode) {
    return QSize(mode.w, mode.h) * mode.pixel_density;
}

QSize x11_framebuffer_size(const QScreen& screen) {
#if QT_CONFIG(xcb)
    if (auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
        // Query this screen's root rather than the default X screen's root.
        const auto* native_root = QGuiApplication::platformNativeInterface()
            ->nativeResourceForScreen("rootwindow", const_cast<QScreen*>(&screen));
        const auto root = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(native_root));
        if (root) {
            auto* connection = x11->connection();
            const std::unique_ptr<xcb_get_geometry_reply_t, decltype(&std::free)> geom(
                xcb_get_geometry_reply(connection, xcb_get_geometry(connection, root), nullptr), std::free);
            if (geom) return {geom->width, geom->height};
        }
    }
#else
    (void)screen;
#endif
    return {};
}

bool fits(QSize size, QSize area) {
    return size.width() <= area.width() && size.height() <= area.height();
}

ScreenResolutions query_screen(const QScreen& screen, bool include_presets) {
    QRect bounds = screen.geometry();
    ScreenResolutions result{bounds.size() * screen.devicePixelRatio(), {}};
    const auto platform = QGuiApplication::platformName();
    const bool wayland = platform.startsWith(QStringLiteral("wayland"));
    const char* driver = wayland ? "wayland" : platform == QStringLiteral("xcb") ? "x11" : nullptr;
    if (!driver) return result;

    // Qt leaves screen origins in their platform coordinates on X11 but
    // reports sizes in device-independent pixels. Wayland uses logical bounds.
    const QSize framebuffer = wayland ? QSize{} : x11_framebuffer_size(screen);
    if (!wayland) {
        bounds.setSize(result.current);
        result.current = display_modes_detail::x11_drawable_size(bounds, framebuffer);
    }

    const ScopedVideo video(driver);
    const auto* active_driver = SDL_GetCurrentVideoDriver();
    if (!active_driver || std::string_view(active_driver) != driver) return result;

    const auto display = find_display(screen, bounds);
    if (!display) return result;

    const auto* current_mode = SDL_GetCurrentDisplayMode(display);
    const float density = current_mode ? current_mode->pixel_density : 1.0f;
    const QSize reported = current_mode ? physical_size(*current_mode) : QSize{};
    const QSize output = reported.isEmpty() ? bounds.size() : reported;
    if (!reported.isEmpty()) result.current = output;
    if (!wayland)
        result.current = display_modes_detail::x11_drawable_size({bounds.topLeft(), output}, framebuffer);
    const bool clipped = !wayland && result.current != output;

    // Scaling the logical Wayland dimensions back to pixels can round away
    // part of the real output size. Recover the exact size from its native mode.
    const bool scaled = wayland && density > 1.0f;
    if (!include_presets && !scaled) return result;

    int count = 0;
    const std::unique_ptr<SDL_DisplayMode*, decltype(&SDL_free)> modes(
        SDL_GetFullscreenDisplayModes(display, &count), SDL_free);
    if (!modes) return result;

    if (include_presets) result.presets.reserve(static_cast<std::size_t>(count) + 1);
    const int rounding = static_cast<int>(std::ceil(density));
    QSize native;
    for (int i = 0; i < count; ++i) {
        const auto& mode = *modes.get()[i];
        const QSize pixels = physical_size(mode);
        if (include_presets && (!clipped || fits(pixels, result.current)) &&
            !(scaled && mode.pixel_density == density && pixels == result.current))
            result.presets.push_back(pixels);
        // Only the native mode reaches the output size; Wayland's other 1×
        // modes are emulated at smaller sizes.
        if (scaled && mode.pixel_density == 1.0f &&
            std::abs(pixels.width() - result.current.width()) <= rounding &&
            std::abs(pixels.height() - result.current.height()) <= rounding &&
            pixels.width() >= native.width() && pixels.height() >= native.height())
            native = pixels;
    }
    if (!native.isEmpty()) result.current = native;
    return result;
}

QSize work_area_pixels(const QScreen& screen, QSize current) {
    const QSize whole = screen.size();
    const QSize available = screen.availableGeometry().size().boundedTo(whole);
    if (whole.isEmpty() || available.isEmpty()) return current;
    return {static_cast<int>(std::int64_t(available.width()) * current.width() / whole.width()),
            static_cast<int>(std::int64_t(available.height()) * current.height() / whole.height())};
}

} // namespace

namespace display_modes_detail {

void DisplayMatch::consider(std::uint32_t id, std::string_view name, QRect bounds) {
    const bool same_name = !name_.empty() && name_ == name;
    const bool same_position = !bounds.isEmpty() && bounds.topLeft() == bounds_.topLeft();
    const bool same_size = !bounds.isEmpty() && std::abs(bounds.width() - bounds_.width()) <= 1 &&
                           std::abs(bounds.height() - bounds_.height()) <= 1;
    // Names can be connectors or descriptions. Use geometry when names differ,
    // and do not pick one of two indistinguishable mirrored outputs arbitrarily.
    const int quality = same_name || (same_position && same_size)
        ? 4 * same_name + 2 * same_position + same_size : only_display_ ? 1 : 0;
    if (quality > best_quality_) {
        best_quality_ = quality;
        selected_ = id;
    } else if (quality == best_quality_) {
        selected_ = 0;
    }
}

QSize x11_drawable_size(QRect output, QSize framebuffer) {
    if (framebuffer.isEmpty()) return output.size();
    // RandR can report an output mode larger than the root framebuffer.
    // Keep the monitor's position: the full root can span several outputs.
    const QRect drawable = output.intersected(QRect(QPoint{}, framebuffer));
    return drawable.isEmpty() ? output.size() : drawable.size();
}

std::vector<QSize> resolution_presets(QSize current, QSize work_area, std::vector<QSize> modes,
                                      bool fullscreen) {
    std::erase_if(modes, [&](QSize size) {
        return size.isEmpty() || size == current || (!fullscreen && !fits(size, work_area));
    });
    if (!fullscreen) {
        // Window sizes are not constrained by the monitor's fullscreen mode list.
        constexpr std::array common{
            QSize(5120, 2160), QSize(5120, 1440), QSize(3840, 2160), QSize(3840, 1600),
            QSize(3840, 1080), QSize(3440, 1440), QSize(3200, 1800), QSize(2880, 1800),
            QSize(2560, 1600), QSize(2560, 1440), QSize(2560, 1080), QSize(1920, 1440),
            QSize(1920, 1200), QSize(1920, 1080), QSize(1600, 1200), QSize(1600, 900),
            QSize(1440, 1080), QSize(1440, 900), QSize(1280, 960), QSize(1280, 800),
            QSize(1280, 720), QSize(1024, 768), QSize(960, 540), QSize(800, 600), QSize(640, 480),
        };
        for (auto size : common) {
            if (current.height() > current.width()) size.transpose();
            if (size != current && fits(size, work_area)) modes.push_back(size);
        }
    }
    if (!current.isEmpty()) modes.push_back(current);
    std::ranges::sort(modes, [](QSize a, QSize b) {
        const auto a_area = std::int64_t(a.width()) * a.height();
        const auto b_area = std::int64_t(b.width()) * b.height();
        return a_area == b_area ? a.width() > b.width() : a_area > b_area;
    });
    modes.erase(std::unique(modes.begin(), modes.end()), modes.end());
    return modes;
}

} // namespace display_modes_detail

ScreenResolutions screen_resolutions(const QScreen& screen, bool fullscreen) {
    auto result = query_screen(screen, true);
    const QSize work_area = fullscreen ? QSize{} : work_area_pixels(screen, result.current);
    result.presets = display_modes_detail::resolution_presets(
        result.current, work_area, std::move(result.presets), fullscreen);
    return result;
}

QSize current_screen_resolution(const QScreen& screen) {
    return query_screen(screen, false).current;
}

} // namespace boarder
