#pragma once

#include <QScrollArea>
#include <QStringList>

class QSettings;

namespace boarder {
struct ViewOptions;

enum class IntroPreference { installed, play, skip };
struct MenuPresentation {
    int size_percent;
    bool reduce_motion, highlight_focus;
    IntroPreference intro = IntroPreference::installed;
    bool operator==(const MenuPresentation&) const = default;
};
MenuPresentation menu_presentation();

class GraphicsEditor final : public QScrollArea {
public:
    enum class Context { Launcher, Menu };
    enum class CourseLaunch { Terrain, Replay, CourseCameras, Ride };
    GraphicsEditor(QSettings& settings, Context context);

    void refresh();
    void save();
    void append_rider_arguments(QStringList& arguments) const;
    void append_course_arguments(QStringList& arguments, CourseLaunch mode) const;
    bool record_ride() const;

private:
    struct Form;
    Form* form_;
};

void show_graphics_menu(QWidget* parent);
QStringList live_graphics_arguments();
void apply_live_graphics(ViewOptions& view);
} // namespace boarder
