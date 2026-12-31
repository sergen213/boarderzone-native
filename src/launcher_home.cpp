#include "launcher_home.hpp"
#include "menu_art.hpp"
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace boarder {
LauncherArt load_launcher_art(const Installation& game, const ArtPack& pack) {
    LauncherArt art;
    // Nonessential artwork can be absent in a modified installation. Keep the
    // other layers usable and report the affected files in Game data.
    auto layer = [&](auto load) {
        try {
            load();
        } catch (const std::runtime_error& error) {
            if (!art.warning.isEmpty()) art.warning += '\n';
            art.warning += QString::fromUtf8(error.what());
        }
    };
    layer([&] { art.ice = loading_backdrop(game, pack); });
    layer([&] { art.buttons = launcher_buttons(game); });
    layer([&] { art.equipment = launcher_rider(game, pack); });
    return art;
}

QRectF launcher_snow(const QImage& ice) {
    // Keep the same crop, clear of the dial, version and credits, at either density.
    const auto scale = ice.devicePixelRatio();
    return QRectF(211 * scale, 0, 502 * scale, 712 * scale).intersected(QRectF(ice.rect()));
}

LauncherHome::LauncherHome() {
    setObjectName("launcherHome");
    auto button = [&](const char* name, const char* label, bool primary = false) {
        auto* action = new LauncherButton(QString::fromLatin1(label), art_.buttons, primary, this);
        action->setObjectName(name);
        return action;
    };
    play = button("playGame", "Play", true);
    courses = button("browseCourses", "Tracks && replays");
    settings = button("openSettings", "3D settings");
    controls = button("openControls", "Controls");
    mods = button("openMods", "Mod profiles");
    data = button("manageData", "Game data");
    setMinimumSize(560, 440);
}

void LauncherHome::set_art(const LauncherArt& art, bool european) {
    art_ = art;
    european_ = european;
    data->setToolTip(art.warning);
    update();
}

void LauncherHome::resizeEvent(QResizeEvent*) {
    const int step = std::min(height() / 12, width() / 12);
    const int left = width() * 6 / 100;
    const int span = width() * 34 / 100;
    int top = height() / 2 - step;
    for (auto* button : {play, courses, settings, controls, mods, data}) {
        button->setGeometry(left, top, span, step * (button == play ? 96 : 81) / 100);
        top += button == play ? step * 6 / 5 : step;
    }
}

namespace {
void wordmark(QPainter& painter, QRectF box, const QString& text, QColor color) {
    QFont type = painter.font();
    type.setPixelSize(90);
    type.setWeight(QFont::Black);
    type.setLetterSpacing(QFont::AbsoluteSpacing, -4);
    QPainterPath letters;
    letters.addText(0, 0, type, text);
    const auto bounds = letters.boundingRect();
    painter.save();
    painter.translate(box.topLeft());
    painter.scale((box.width() - box.height() * .21) / bounds.width(), box.height() / bounds.height());
    painter.shear(-.21, 0);
    painter.translate(-bounds.left(), -bounds.top());
    painter.fillPath(letters.translated(1, 5), QColor(0, 13, 32));
    painter.fillPath(letters, color);
    painter.restore();
}

void cutout(QPainter& painter, const QImage& image, QPointF center, QSizeF area, double angle) {
    if (image.isNull()) return;
    painter.save();
    painter.translate(center);
    painter.rotate(angle);
    const auto size = QSizeF(image.size()).scaled(area, Qt::KeepAspectRatio);
    painter.drawImage(QRectF(-size.width() * .5, -size.height() * .5, size.width(), size.height()), image);
    painter.restore();
}
} // namespace

void LauncherHome::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const double w = width(), h = height();
    const QColor gold(255, 190, 23);
    const QRectF slope(.41 * w, 0, .59 * w, h);
    p.fillRect(rect(), QColor(222, 238, 252));
    if (!art_.ice.isNull()) {
        const auto snow = launcher_snow(art_.ice);
        const auto size = slope.size().scaled(snow.size(), Qt::KeepAspectRatio);
        QRectF source(QPointF(), size);
        source.moveCenter(snow.center());
        p.drawImage(slope, art_.ice, source);
    }
    QLinearGradient frost(0, .6 * h, 0, h);
    frost.setColorAt(0, QColor(42, 128, 200, 0));
    frost.setColorAt(1, QColor(35, 111, 184, 145));
    p.fillRect(slope, frost);

    // The slanted edge follows the red and yellow caps of the menu bars.
    p.setPen(Qt::NoPen);
    auto face = [&](double inset, const QBrush& ink) {
        p.setBrush(ink);
        p.drawPolygon(QPolygonF{{0, 0}, {.535 * w - inset, 0}, {.414 * w - inset, h}, {0, h}});
    };
    face(0, QColor(15, 48, 81));
    face(.008 * w, gold);
    QLinearGradient navy(0, 0, .45 * w, h);
    navy.setColorAt(0, QColor(29, 73, 125));
    navy.setColorAt(.5, QColor(12, 37, 71));
    navy.setColorAt(1, QColor(5, 15, 32));
    face(.015 * w, navy);

    const double left = play->x(), span = play->width();
    const double line = std::min(.101 * h, .084 * w);
    const double lower = european_ ? std::min(line, span * .126) : line;
    const double top = (play->y() - 1.16 * line - lower) * .5;
    wordmark(p, {left + .25 * line, top, span, line}, european_ ? "SUPREME" : "BOARDER", Qt::white);
    wordmark(p, {left + .12 * lower, top + 1.16 * line, span, lower}, european_ ? "SNOWBOARDING" : "ZONE", gold);

    const auto& [rider, board] = art_.equipment;
    if (!rider.isNull()) {
        // Keep the board at the rider's hand even when the available height
        // is constrained by the width of the window.
        const double height = std::min(.76 * h, .36 * w * rider.height() / rider.width());
        const QPointF foot(.719 * w, (h + height) * .5);
        const double radius = height * .42;
        QRadialGradient shade(foot, radius);
        shade.setColorAt(0, QColor(5, 32, 63, 130));
        shade.setColorAt(1, QColor(5, 32, 63, 0));
        p.save();
        p.translate(foot);
        p.scale(1, .15);
        p.translate(-foot);
        p.setBrush(shade);
        p.drawEllipse(foot, radius, radius);
        p.restore();
        cutout(p, rider, {foot.x(), h * .5}, {.36 * w, height}, 0);
        cutout(p, board, foot + QPointF(.295 * height, -.44 * height), {.43 * height, .88 * height}, 13);
    }
    if (!art_.warning.isEmpty()) {
        p.setPen(Qt::white);
        p.drawText(QRectF(left, data->geometry().bottom() + 4, span, .06 * h),
                   Qt::AlignVCenter, "Art unavailable · See Game data");
    }
}

void LauncherHome::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Up: case Qt::Key_Down: {
        const std::array actions{play, courses, settings, controls, mods, data};
        auto current = std::ranges::find(actions, focusWidget());
        const int index = current == actions.end() ? 0 : int(current - actions.begin());
        const int count = int(actions.size());
        actions[(index + (event->key() == Qt::Key_Up ? count - 1 : 1)) % count]->setFocus();
        break;
    }
    case Qt::Key_Return: case Qt::Key_Enter:
        if (auto* action = qobject_cast<QPushButton*>(focusWidget())) action->click();
        break;
    default: QWidget::keyPressEvent(event);
    }
}
} // namespace boarder
