#include "launcher_button.hpp"
#include "menu_art.hpp"

#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QStyleOptionButton>

#include <algorithm>
#include <array>
#include <string>

namespace boarder {
namespace {

LauncherButtons::Face load_face(const Installation& game, const char* family, const char* variant) {
    const auto root = std::string("data/main_menu/") + family;
    const auto load = [&](const char* part) {
        return menu_texture(game, root + part + variant + ".tga", 64)
            .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    };
    return {load("_left"), load("_body"), load("_right")};
}

void draw_art(QPainter& painter, const LauncherButtons::Face& art, const QRectF& bounds, qreal cap) {
    painter.drawImage(QRectF(bounds.left(), bounds.top(), cap, bounds.height()), art.left);
    painter.drawImage(bounds.adjusted(cap, 0, -cap, 0), art.body);
    painter.drawImage(QRectF(bounds.right() - cap, bounds.top(), cap, bounds.height()), art.right);
}

std::array<QPointF, 4> face_outline(const QRectF& face, qreal slant) {
    return {face.topLeft(), face.topRight() - QPointF(slant, 0),
            face.bottomRight(), face.bottomLeft() + QPointF(slant, 0)};
}

void draw_vector_face(QPainter& painter, const QRectF& face, qreal slant, QColor color, bool pressed) {
    painter.setPen(Qt::NoPen);
    if (!pressed) {
        const auto shadow = face_outline(face.translated(slant * 0.25, face.height() * 0.13), slant);
        painter.setBrush(QColor(0, 0, 0, 90));
        painter.drawPolygon(shadow.data(), shadow.size());
    }

    QLinearGradient bevel(face.topLeft(), face.bottomLeft());
    bevel.setColorAt(0.0, pressed ? color.darker(175) : color.lighter(175));
    bevel.setColorAt(0.14, color.lighter(115));
    bevel.setColorAt(0.82, color.darker(125));
    bevel.setColorAt(0.85, color.darker(175));
    bevel.setColorAt(1.0, color.darker(210));
    painter.setPen(QPen(color.darker(220), 1));
    painter.setBrush(bevel);
    const auto outline = face_outline(face, slant);
    painter.drawPolygon(outline.data(), outline.size());
}

void draw_chevrons(QPainter& painter, const QRectF& face, qreal trailing, qreal offset, QColor ink) {
    const auto size = std::min(face.height() * 0.27, face.width() * 0.1);
    const auto y = face.center().y() + offset;
    const auto start = face.right() - trailing * 0.6 - size * 0.5 + offset;
    painter.setPen(QPen(ink, std::max(qreal(1), face.height() * 0.055), Qt::SolidLine,
                       Qt::RoundCap, Qt::RoundJoin));
    for (int arrow = 0; arrow != 2; ++arrow) {
        const auto x = start + arrow * size * 0.51;
        const QPointF points[] = {{x, y - size / 2}, {x + size * 0.45, y}, {x, y + size / 2}};
        painter.drawPolyline(points, 3);
    }
}

} // namespace

LauncherButtons launcher_buttons(const Installation& game) {
    // The *_full black bar is used by the original track and next-race buttons.
    // Its alpha stays solid across the label instead of fading to the right.
    return {load_face(game, "blackbar", "_full"), load_face(game, "yellowbar", ""),
            load_face(game, "yellowbar", "_invert"), load_face(game, "redbar", ""),
            load_face(game, "redbar", "_focus")};
}

LauncherFaceGeometry paint_launcher_face(QPainter& painter, const LauncherButtons::Face& art,
                                         const QRectF& bounds, QColor fallback, bool pressed) {
    const auto cap = std::min(bounds.height(), bounds.width() / 3);
    const auto slant = cap * (7.0 / 64);
    // The native 64px slices end at row 50; the remaining rows are shadow.
    const QRectF face(bounds.topLeft(), QSizeF(bounds.width(), bounds.height() * (51.0 / 64)));
    if (art.body.isNull()) draw_vector_face(painter, face, slant, fallback, pressed);
    else draw_art(painter, art, bounds, cap);
    return {face, slant};
}

LauncherButton::LauncherButton(const QString& label, const LauncherButtons& art, bool primary, QWidget* parent)
    : QPushButton(label, parent), art_(art), primary_(primary) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
}

void LauncherButton::paintEvent(QPaintEvent*) {
    QStyleOptionButton option;
    initStyleOption(&option);
    const bool enabled = isEnabled();
    const bool focused = enabled && hasFocus();
    const bool active = enabled && (focused || option.state.testFlag(QStyle::State_MouseOver)
                                    || option.state.testFlag(QStyle::State_On));
    const bool pressed = enabled && isDown();
    const bool gold = primary_ && enabled;
    const auto& art = gold ? (pressed ? art_.gold_pressed : art_.gold)
                          : pressed ? art_.red : active ? art_.red_focus : art_.black;

    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!enabled) painter.setOpacity(0.55);

    const auto bounds = QRectF(rect()).adjusted(2, 2, -2, 0);
    const auto color = gold ? (pressed ? 0xe6a628 : 0xfbb733)
                            : pressed ? 0xa32835 : active ? 0xe1324c : 0x25374a;
    const auto [face, slant] = paint_launcher_face(painter, art, bounds, QColor::fromRgb(color), pressed);

    if (focused || (gold && active)) {
        const auto ring = face_outline(face.adjusted(3, 3, -4, -3), slant);
        painter.setPen(QPen(focused && gold ? QColor(89, 47, 5) : QColor(255, 242, 168),
                            focused ? 2.0 : 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(ring.data(), ring.size());
    }

    const QColor ink = gold ? QColor(33, 22, 10) : QColor(248, 250, 255);
    const auto offset = pressed ? 1.0 : 0.0;
    const auto trailing = std::min(face.width() / 3, face.height() * (primary_ ? 1.1 : 0.47));
    const auto leading = std::min(face.width() / 5, face.height() * 0.46);
    const auto label = face.adjusted(leading, 0, -trailing, 0).translated(offset, offset);

    auto type = font();
    type.setWeight(QFont::Black);
    type.setItalic(true);
    type.setStretch(QFont::SemiCondensed);
    type.setCapitalization(QFont::AllUppercase);
    type.setPixelSize(std::max(1, int(face.height() * (primary_ ? 0.54 : 0.49))));
    const auto mnemonic = style()->styleHint(QStyle::SH_UnderlineShortcut, &option, this)
                              ? Qt::TextShowMnemonic : Qt::TextHideMnemonic;
    const int flags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine | mnemonic;
    const auto text_width = QFontMetrics(type, this).size(flags, option.text).width();
    if (text_width > label.width())
        type.setPixelSize(std::max(1, int(type.pixelSize() * label.width() / text_width)));
    painter.setFont(type);
    painter.setPen(ink);
    painter.drawText(label, flags, option.text);
    if (primary_) draw_chevrons(painter, face, trailing, offset, ink);
}

} // namespace boarder
