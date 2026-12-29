#include "launcher_controls.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QFontInfo>
#include <QFontMetrics>
#include <QPaintEvent>
#include <QPainter>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionTab>
#include <QTabBar>
#include <QTabWidget>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace boarder {
namespace {

constexpr auto primary_property = "launcherPrimary";

QFont control_font(QFont font) {
    font.setWeight(QFont::Bold);
    font.setItalic(true);
    font.setStretch(QFont::SemiCondensed);
    return font;
}

QColor button_color(bool gold, bool active, bool pressed) {
    return QColor::fromRgb(gold ? (pressed ? 0xdba121 : 0xfbb733)
                               : pressed ? 0xa32835 : active ? 0xda304b : 0x283547);
}

void paint_label(QPainter& painter, const QWidget& widget, const QRect& rect, const QString& text,
                 QColor ink, bool shadow) {
    const int mnemonic = widget.style()->styleHint(QStyle::SH_UnderlineShortcut, nullptr, &widget)
                             ? Qt::TextShowMnemonic : Qt::TextHideMnemonic;
    const int flags = Qt::AlignCenter | Qt::TextSingleLine | mnemonic;
    auto font = control_font(widget.font());
    auto size = QFontMetrics(font, &widget).size(flags, text);
    // Preserve the full label, including italic overhangs, in compact layouts.
    if (size.width() > rect.width() || size.height() > rect.height()) {
        const auto scale = std::min(qreal(rect.width()) / size.width(), qreal(rect.height()) / size.height());
        int pixels = std::max(1, int(std::floor(QFontInfo(font).pixelSize() * scale)));
        do {
            font.setPixelSize(pixels);
            size = QFontMetrics(font, &widget).size(flags, text);
        } while ((size.width() > rect.width() || size.height() > rect.height()) && --pixels > 0);
    }
    painter.setFont(font);
    if (shadow) {
        painter.setPen(QColor(0, 0, 0, 190));
        painter.drawText(rect.translated(0, 1), flags, text);
    }
    painter.setPen(ink);
    painter.drawText(rect, flags, text);
}

void paint_control(QPainter& painter, const QWidget& widget, const QRect& rect, QStyle::State state,
                   const QString& text, const QIcon& icon, QSize icon_size, bool primary, bool menu,
                   bool tab, const LauncherButtons& art) {
    const bool enabled = state.testFlag(QStyle::State_Enabled);
    const bool focused = enabled && state.testFlag(QStyle::State_HasFocus);
    const bool pressed = enabled && state.testFlag(QStyle::State_Sunken);
    const bool active = enabled && (focused || state.testFlag(QStyle::State_MouseOver)
                                    || state.testFlag(QStyle::State_On));
    const bool gold = enabled && primary;
    const auto& slices = gold ? (pressed ? art.gold_pressed : art.gold)
                              : pressed ? art.red : active ? art.red_focus : art.black;
    const auto bounds = QRectF(rect).adjusted(1, 1, -1, -1);
    if (bounds.isEmpty()) return;

    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto [face, slant] = paint_launcher_face(painter, slices, bounds, button_color(gold, active, pressed), pressed);
    if (focused || (gold && active)) {
        const auto ring = face.adjusted(2, 2, -2, -2);
        if (!ring.isEmpty()) {
            const QPointF outline[] = {ring.topLeft(), ring.topRight() - QPointF(slant, 0),
                                      ring.bottomRight(), ring.bottomLeft() + QPointF(slant, 0)};
            painter.setPen(QPen(gold ? QColor(92, 49, 5) : QColor(255, 238, 161), focused ? 1.6 : 1.1,
                                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolygon(outline, 4);
        }
    }

    if (tab && primary) {
        painter.fillRect(QRectF(bounds.left() + 4, bounds.bottom() - 2, std::max(qreal(0), bounds.width() - 8), 2),
                         enabled ? QColor(255, 188, 45) : QColor(158, 138, 95));
    }

    const QColor ink = !enabled ? QColor(175, 188, 203) : gold ? QColor(35, 22, 7) : QColor(248, 250, 255);
    const int padding = std::clamp(qRound(face.height() * 0.27), 4, 9);
    auto label = face.adjusted(padding, 0, -padding, 0).toAlignedRect();
    if (pressed) label.translate(1, 1);
    const auto visual = [&](const QRect& logical) { return QStyle::visualRect(widget.layoutDirection(), rect, logical); };
    if (menu) {
        constexpr int arrow_width = 8;
        const auto arrow = visual(QRect(label.right() - arrow_width + 1, label.top(), arrow_width, label.height()));
        const QPointF center = QRectF(arrow).center();
        const QPointF triangle[] = {center + QPointF(-3.5, -1.5), center + QPointF(3.5, -1.5),
                                    center + QPointF(0, 2.5)};
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawPolygon(triangle, 3);
        label.adjust(0, 0, -arrow_width - 4, 0);
    }
    if (!icon.isNull() && !icon_size.isEmpty() && !label.isEmpty()) {
        icon_size.scale(label.size().boundedTo(icon_size), Qt::KeepAspectRatio);
        if (!icon_size.isEmpty()) {
            const auto slot = text.isEmpty() ? label : QRect(label.topLeft(), QSize(icon_size.width(), label.height()));
            icon.paint(&painter, visual(slot), Qt::AlignCenter, !enabled ? QIcon::Disabled : active ? QIcon::Active
                            : QIcon::Normal, (primary || state.testFlag(QStyle::State_On)) ? QIcon::On : QIcon::Off);
            label.adjust(icon_size.width() + 4, 0, 0, 0);
        }
    }
    if (!text.isEmpty() && !label.isEmpty()) paint_label(painter, widget, visual(label), text, ink, !gold);
}

// A styled drop-down suppresses Qt's stock glyph. Paint only its replacement;
// the combo still owns the subcontrol hit target, popup, and keyboard behavior.
class ComboArrow final : public QWidget {
public:
    static void ensure_visible(QComboBox& combo) {
        static const auto name = QStringLiteral("launcherComboArrow");
        if (!combo.findChild<QWidget*>(name, Qt::FindDirectChildrenOnly)) new ComboArrow(combo, name);
    }

private:
    ComboArrow(QComboBox& combo, const QString& name) : QWidget(&combo), combo_(combo) {
        setObjectName(name);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        combo_.installEventFilter(this);
        place();
        show();
    }

    bool eventFilter(QObject*, QEvent* event) override {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::StyleChange:
        case QEvent::LayoutDirectionChange:
            place();
            break;
        case QEvent::EnabledChange:
            update();
            break;
        default:
            break;
        }
        return false;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(isEnabled() ? QColor(255, 243, 207) : QColor(170, 187, 208));
        const auto center = QRectF(rect()).center();
        const QPointF arrow[] = {center + QPointF(-4.5, -2), center + QPointF(4.5, -2),
                                 center + QPointF(0, 3)};
        painter.drawPolygon(arrow, 3);
    }

    void place() {
        QStyleOptionComboBox option;
        option.initFrom(&combo_);
        option.editable = combo_.isEditable();
        setGeometry(combo_.style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, &combo_));
    }

    QComboBox& combo_;
};

void refresh_buttons(QWidget* container) {
    for (auto* child : container->children()) {
        if (auto* button = qobject_cast<QPushButton*>(child)) button->update();
        else if (auto* widget = qobject_cast<QWidget*>(child)) refresh_buttons(widget);
    }
}

} // namespace

class LauncherTabBar final : public QTabBar {
public:
    LauncherTabBar(LauncherControls& controls, QWidget* parent) : QTabBar(parent), controls_(&controls) {
        setAttribute(Qt::WA_Hover);
        setDrawBase(false);
        setExpanding(false);
        setElideMode(Qt::ElideNone);
        setUsesScrollButtons(true);
    }

protected:
    QSize tabSizeHint(int index) const override {
        const auto native = QTabBar::tabSizeHint(index);
        const auto label = QFontMetrics(control_font(font()), this).size(Qt::TextSingleLine | Qt::TextShowMnemonic,
                                                                        tabText(index));
        const auto icon = tabIcon(index).isNull() ? 0 : iconSize().width() + 4;
        return {std::max(native.width(), label.width() + icon + 20), std::max(native.height(), label.height() + 14)};
    }

    QSize minimumTabSizeHint(int index) const override { return tabSizeHint(index); }

    void paintEvent(QPaintEvent* event) override {
        if (!controls_) {
            QTabBar::paintEvent(event);
            return;
        }
        QPainter painter(this);
        const auto paint = [&](int index) {
            QStyleOptionTab option;
            initStyleOption(&option, index);
            if (!option.rect.intersects(event->rect())) return;
            paint_control(painter, *this, option.rect, option.state, option.text, option.icon, option.iconSize,
                          index == currentIndex(), false, true, controls_->art_);
        };
        const int current = currentIndex();
        for (int index = 0; index < count(); ++index)
            if (index != current && isTabVisible(index)) paint(index);
        if (current >= 0 && isTabVisible(current)) paint(current);
    }

private:
    QPointer<LauncherControls> controls_;
};

namespace {

class WorkspaceTabs final : public QTabWidget {
public:
    WorkspaceTabs(LauncherControls& controls, QWidget* parent) : QTabWidget(parent) {
        setTabBar(new LauncherTabBar(controls, this));
    }
};

} // namespace

LauncherControls::LauncherControls(QWidget* workspace) : workspace_(workspace) {
    // Widgets arrive through layouts after construction, and modal dialogs may
    // create their controls just before exec(). Only handle owned widgets.
    qApp->installEventFilter(this);
}

QTabWidget* LauncherControls::tabs() {
    if (!tabs_) tabs_ = new WorkspaceTabs(*this, workspace_);
    return tabs_;
}

void LauncherControls::set_art(const LauncherButtons& art) {
    art_ = art;
    if (!workspace_) return;
    refresh_buttons(workspace_);
    if (tabs_) tabs_->tabBar()->update();
    for (auto* child : workspace_->window()->children())
        if (auto* dialog = qobject_cast<QDialog*>(child)) refresh_buttons(dialog);
}

bool LauncherControls::owns(const QWidget& widget) const {
    if (!workspace_) return false;
    const auto* launcher = workspace_->window();
    for (auto* owner = widget.parentWidget(); owner; owner = owner->parentWidget()) {
        if (owner == workspace_) return true;
        if (owner->parentWidget() == launcher && qobject_cast<QDialog*>(owner)) return true;
        if (owner == launcher) break;
    }
    return false;
}

bool LauncherControls::eventFilter(QObject* target, QEvent* event) {
    const auto type = event->type();
    if (type == QEvent::Show) {
        if (auto* combo = qobject_cast<QComboBox*>(target); combo && owns(*combo))
            ComboArrow::ensure_visible(*combo);
        return false;
    }
    if (type != QEvent::Paint && type != QEvent::Enter && type != QEvent::Leave &&
        (type != QEvent::DynamicPropertyChange ||
         static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() != primary_property)) return false;
    auto* button = qobject_cast<QPushButton*>(target);
    if (!button || !owns(*button)) return false;
    if (type != QEvent::Paint) {
        button->update();
        return false;
    }

    QStyleOptionButton option;
    option.initFrom(button);
    if (button->isDown()) option.state |= QStyle::State_Sunken;
    if (button->isChecked()) option.state |= QStyle::State_On;
    const auto primary = button->isDefault() || button->objectName() == QStringLiteral("import") ||
                         button->property(primary_property).toBool();
    QPainter painter(button);
    paint_control(painter, *button, option.rect, option.state, button->text(), button->icon(), button->iconSize(),
                  primary, button->menu() != nullptr, false, art_);
    return true;
}

} // namespace boarder
