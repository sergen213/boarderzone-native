#pragma once
#include "launcher_button.hpp"
#include "launcher_rider.hpp"
#include <QWidget>

namespace boarder {
class Installation;

struct LauncherArt {
    QImage ice;
    LauncherButtons buttons;
    LauncherRider equipment;
    QString warning;
};

LauncherArt load_launcher_art(const Installation& game, const ArtPack& pack);
QRectF launcher_snow(const QImage& ice);

class LauncherHome final : public QWidget {
    LauncherArt art_;
    bool european_ = false;

public:
    LauncherHome();
    void set_art(const LauncherArt& art, bool european);

    LauncherButton* play;
    LauncherButton* courses;
    LauncherButton* settings;
    LauncherButton* controls;
    LauncherButton* mods;
    LauncherButton* data;

private:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent* event) override;
};
} // namespace boarder
