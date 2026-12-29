#pragma once

#include <QColor>
#include <QImage>
#include <QPushButton>
#include <QRectF>

class QPainter;

namespace boarder {

class Installation;

struct LauncherButtons {
    struct Face {
        QImage left;
        QImage body;
        QImage right;
    };

    Face black;
    Face gold;
    Face gold_pressed;
    Face red;
    Face red_focus;
};

// Load on the inspection worker. Missing or unreadable textures throw.
LauncherButtons launcher_buttons(const Installation& game);

struct LauncherFaceGeometry {
    QRectF face;
    qreal slant;
};

// Keep the art's end caps in proportion and stretch only its middle slice.
LauncherFaceGeometry paint_launcher_face(QPainter& painter, const LauncherButtons::Face& art,
                                         const QRectF& bounds, QColor fallback, bool pressed);

class LauncherButton final : public QPushButton {
public:
    // Keep art at a stable address for the life of the button. Empty art uses
    // the vector face, including before an installation has been selected.
    LauncherButton(const QString& label, const LauncherButtons& art, bool primary, QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    const LauncherButtons& art_;
    bool primary_;
};

} // namespace boarder
