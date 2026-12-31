#pragma once

#include <QScrollArea>
#include <QSize>
#include <QStringList>
#include <functional>

class QScreen;
class QSettings;

namespace boarder {
struct ViewOptions;
struct GraphicsQuality;

enum class IntroPreference { installed, play, skip };
struct MenuPresentation {
    int size_percent;
    bool reduce_motion, highlight_focus;
    IntroPreference intro = IntroPreference::installed;
    bool operator==(const MenuPresentation&) const = default;
};
MenuPresentation menu_presentation();
// A fixed size in physical pixels; empty follows the current monitor.
QSize selected_display_resolution();

class GraphicsEditor final : public QScrollArea {
public:
    enum class Context { Launcher, Menu };
    enum class CourseLaunch { Terrain, Replay, CourseCameras, Ride };
    GraphicsEditor(QSettings& settings, Context context);

    void refresh();
    void save();
    GraphicsQuality quality() const;
    void on_quality_changed(std::function<void()> callback);
    void append_rider_arguments(QStringList& arguments) const;
    void append_course_arguments(QStringList& arguments, CourseLaunch mode) const;
    bool record_ride() const;

private:
    void showEvent(QShowEvent* event) override;
    struct Form;
    Form* form_;
};

void show_graphics_menu(QWidget* parent);
QStringList live_graphics_arguments(const QScreen* screen = nullptr);
void apply_live_graphics(ViewOptions& view, const QScreen* screen = nullptr);
} // namespace boarder
