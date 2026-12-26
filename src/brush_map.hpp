#pragma once

#include <QImage>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace boarder {
// One preview pixel per grid point. The brush owns the stroke and its history;
// the widget only repaints samples within reach of the latest drag segment.
template<class Brush>
class BrushMap : public QWidget {
protected:
    Brush& brush_;
    QImage image_;

    BrushMap(QWidget* parent, Brush& brush, QLabel& readout)
        : QWidget(parent), brush_(brush), image_(brush.columns(), brush.rows(), QImage::Format_RGB32),
          readout_(readout), center_(image_.width() * 0.5, image_.height() * 0.5) {
        if (image_.isNull()) throw std::runtime_error("Cannot allocate the map preview");
        setMinimumSize(180, 180);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
    }

private:
    virtual QString describe(QPoint at) const = 0;
    virtual void shade(QRect patch) = 0;
    virtual void beginStroke(QPoint at) = 0;

    QLabel& readout_;
    double zoom_ = 1;
    QPointF center_, pointer_{-1, -1};
    bool panning_ = false;
    QPoint last_;

    // Drawing, picking and navigation use the same logical-pixel transform.
    double scale() const {
        return zoom_ * std::min(double(width()) / image_.width(), double(height()) / image_.height());
    }
    QPointF middle() const { return {width() * 0.5, height() * 0.5}; }
    QRectF bounds() const {
        const auto s = scale();
        const QSizeF size(image_.width() * s, image_.height() * s);
        auto origin = middle() - center_ * s;
        const auto constrain = [](double value, double spare) {
            return spare > 0 ? spare * 0.5 : std::clamp(value, spare, 0.0);
        };
        origin.setX(constrain(origin.x(), width() - size.width()));
        origin.setY(constrain(origin.y(), height() - size.height()));
        return {origin, size};
    }
    QPoint cell() const {
        if (pointer_.x() < 0 || pointer_.x() >= width() || pointer_.y() < 0 || pointer_.y() >= height())
            return {-1, -1};
        const auto point = (pointer_ - bounds().topLeft()) / scale();
        if (point.x() < 0 || point.x() >= image_.width() || point.y() < 0 || point.y() >= image_.height())
            return {-1, -1};
        return {static_cast<int>(point.x()), static_cast<int>(point.y())};
    }
    void refresh() {
        readout_.setText(describe(cell()));
        update();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(22, 32, 45));
        const auto target = bounds();
        const auto visible = target.intersected(QRectF(rect()));
        const auto s = scale();
        const QRectF source((visible.topLeft() - target.topLeft()) / s, visible.size() / s);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, s < 2);
        painter.drawImage(visible, image_, source);
        const auto at = cell();
        if (at.x() < 0 || panning_) return;
        const auto point = target.topLeft() + (QPointF(at) + QPointF(0.5, 0.5)) * s;
        const auto r = radius * s;
        painter.setClipRect(visible);
        painter.setRenderHint(QPainter::Antialiasing);
        for (const auto& pen : {QPen(Qt::black, 3), QPen(QColor(255, 207, 69), 1)}) {
            painter.setPen(pen);
            painter.drawEllipse(point, r, r);
            painter.drawLine(point - QPointF(3, 0), point + QPointF(3, 0));
            painter.drawLine(point - QPointF(0, 3), point + QPointF(0, 3));
        }
    }
    void paintTo(QPoint at) {
        if (at.x() < 0) {
            finish();
            return;
        }
        if (!brush_.painting()) {
            beginStroke(at);
            last_ = at;
            changed();
        } else {
            if (at == last_) return;
            brush_.drag(at.x(), at.y());
        }
        // Include the perimeter for the terrain gradient stencil.
        const QPoint start(std::min(last_.x(), at.x()), std::min(last_.y(), at.y()));
        const QPoint stop(std::max(last_.x(), at.x()), std::max(last_.y(), at.y()));
        shade(QRect(start, stop).adjusted(-radius, -radius, radius, radius).intersected(image_.rect()));
        last_ = at;
    }
    void mousePressEvent(QMouseEvent* event) override {
        pointer_ = event->position();
        if (event->button() == Qt::LeftButton && !panning_) paintTo(cell());
        if (event->button() == Qt::MiddleButton && !brush_.painting()) {
            panning_ = true;
            setCursor(Qt::ClosedHandCursor);
        }
        refresh();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (panning_)
            center_ = (middle() - bounds().topLeft() - (event->position() - pointer_)) / scale();
        pointer_ = event->position();
        if (brush_.painting()) {
            if (event->buttons() & Qt::LeftButton) paintTo(cell());
            else finish();
        }
        refresh();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        pointer_ = event->position();
        if (event->button() == Qt::LeftButton && brush_.painting()) {
            paintTo(cell());
            finish();
        }
        if (event->button() == Qt::MiddleButton) {
            panning_ = false;
            setCursor(Qt::CrossCursor);
        }
        refresh();
    }
    void leaveEvent(QEvent*) override {
        if (panning_) return;
        pointer_ = {-1, -1};
        refresh();
    }
    void wheelEvent(QWheelEvent* event) override {
        if (brush_.painting() || panning_) return;
        pointer_ = event->position();
        const auto anchor = cell().x() < 0 ? middle() : pointer_;
        const auto grid = (anchor - bounds().topLeft()) / scale();
        zoom_ = std::clamp(zoom_ * std::exp2(event->angleDelta().y() / 360.0), 1.0, 64.0);
        center_ = grid - (anchor - middle()) / scale();
        refresh();
    }
    void resizeEvent(QResizeEvent*) override { refresh(); }
public:
    int radius = 6;
    std::function<void()> changed;

    void finish() {
        if (!brush_.painting()) return;
        brush_.end();
        changed();
    }
    void fit() {
        zoom_ = 1;
        center_ = {image_.width() * 0.5, image_.height() * 0.5};
        refresh();
    }
    void redraw() {
        shade(image_.rect());
        refresh();
    }
};
} // namespace boarder
