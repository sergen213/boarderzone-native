#include "launcher_workspace.hpp"
#include "installation.hpp"
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QSizePolicy>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
const QColor gold(255, 195, 38);

void paint_snow(QPainter& painter, const QRectF& bounds, const QImage& ice) {
    // The Home screen uses the same tile region, clear of the printed credits and dial.
    const auto snow = QRectF(211, 0, 502, 712).intersected(QRectF(ice.rect()));
    if (snow.isEmpty()) {
        painter.fillRect(bounds, QColor(25, 55, 89));
        return;
    }
    QRectF source(QPointF(), bounds.size().scaled(snow.size(), Qt::KeepAspectRatio));
    source.moveCenter(snow.center());
    painter.drawImage(bounds, ice, source);
}

void wordmark(QPainter& painter, QPointF baseline, const QString& text, int height,
              qreal available, const QColor& fill) {
    auto type = painter.font();
    type.setPixelSize(height);
    type.setWeight(QFont::Black);
    type.setItalic(true);
    painter.save();
    painter.setFont(type);
    painter.translate(baseline);
    painter.scale(std::min<qreal>(1, available / painter.fontMetrics().horizontalAdvance(text)), 1);
    painter.setPen(QColor(3, 12, 25));
    painter.drawText(QPointF(1, 2), text);
    painter.setPen(fill);
    painter.drawText(QPointF(), text);
    painter.restore();
}

void cutout(QPainter& painter, const QImage& image, QPointF center, qreal height, qreal angle = 0) {
    if (image.isNull()) return;
    const auto width = height * image.width() / image.height();
    painter.save();
    painter.translate(center);
    painter.rotate(angle);
    painter.drawImage(QRectF(-width / 2, -height / 2, width, height), image);
    painter.restore();
}

class ImportCard final : public QWidget {
public:
    ImportCard() {
        setMaximumWidth(594);
        setAccessibleName("Game data drop area");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(30, 55, 30, 25);
        layout->setSpacing(7);
        auto add = [&](const char* text, const char* name = nullptr) {
            auto* label = new QLabel(QString::fromUtf8(text));
            if (name) label->setObjectName(QString::fromLatin1(name));
            label->setTextFormat(Qt::PlainText);
            label->setAlignment(Qt::AlignCenter);
            label->setWordWrap(true);
            layout->addWidget(label);
        };
        add("DROP GAME DATA HERE", "importEyebrow");
        add("Add your copy of the game", "importTitle");
        add("Drop a source here or choose File… or Folder… above. Accepted sources:");
        add("Installed game folder, Windows prefix, extracted disc, Setup.exe, data1.cab, offline installer, ISO, CUE/BIN, ZIP or 7z.", "importFormats");
        add("Press Import to copy and check the files. Your source stays untouched.");
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal right = width() - .5, bottom = height() - .5;
        constexpr qreal notch = 19;
        QPainterPath card;
        card.moveTo(.5, .5);
        card.lineTo(right - notch, .5);
        card.lineTo(right, notch);
        card.lineTo(right, bottom);
        card.lineTo(notch, bottom);
        card.lineTo(.5, bottom - notch);
        card.closeSubpath();
        QLinearGradient ink(0, 0, width() * .68, height());
        ink.setColorAt(0, QColor(24, 55, 91, 251));
        ink.setColorAt(1, QColor(5, 17, 33, 251));
        painter.fillPath(card, ink);
        painter.setPen(QColor(102, 133, 169));
        painter.drawPath(card);
        painter.setPen(QPen(gold, 2));
        painter.drawPolyline(QPolygonF{{2, 16}, {2, 2}, {68, 2}});
        painter.drawPolyline(QPolygonF{{right - 66, bottom - 1}, {right - 1, bottom - 1}, {right - 1, bottom - 15}});

        // A tray and downhill arrow read as a drop affordance without pretending to be a button.
        painter.translate(width() * .5, 24);
        painter.setPen(QPen(gold, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{-16, 7}, {-16, 16}, {16, 16}, {16, 7}});
        painter.drawLine(QPointF(0, -9), QPointF(0, 7));
        painter.drawPolyline(QPolygonF{{-6, 1}, {0, 7}, {6, 1}});
    }
};
} // namespace

class LauncherWorkspace::Masthead final : public QWidget {
public:
    explicit Masthead(LauncherWorkspace& workspace) : QWidget(&workspace), workspace_(workspace) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMinimumWidth(150);
        setFixedHeight(66);
        setAccessibleName("Boarder Zone");
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const qreal w = width(), h = height();
        const auto seam = std::clamp<qreal>(w * .47, 112, 285);
        constexpr qreal diagonal = 29;
        const QRectF ice_strip(seam - diagonal, 0, w - seam + diagonal, h);
        QLinearGradient ink(0, 0, seam, h);
        ink.setColorAt(0, QColor(32, 72, 117));
        ink.setColorAt(1, QColor(6, 19, 39));
        painter.fillRect(rect(), ink);
        painter.save();
        QPainterPath slope;
        slope.addPolygon(QPolygonF{{seam, 0}, {w, 0}, {w, h}, {seam - diagonal, h}});
        painter.setClipPath(slope);
        paint_snow(painter, ice_strip, workspace_.ice_);
        QLinearGradient frost(0, 0, 0, h);
        frost.setColorAt(0, QColor(49, 111, 170, 18));
        frost.setColorAt(1, QColor(12, 49, 94, 117));
        painter.fillRect(ice_strip, frost);
        const qreal rider = seam + (w - seam) * .57;
        cutout(painter, workspace_.equipment_.rider, {rider, h * 1.12}, h * 2.15);
        cutout(painter, workspace_.equipment_.board, {rider + 33, h * .96}, h * 1.62, 19);
        painter.restore();

        painter.setPen(QPen(QColor(9, 28, 51), 8));
        painter.drawLine(QPointF(seam, 0), QPointF(seam - diagonal, h));
        painter.setPen(QPen(gold, 3));
        painter.drawLine(QPointF(seam, 0), QPointF(seam - diagonal, h));
        painter.setPen(QColor(145, 179, 210, 110));
        painter.drawLine(QPointF(0, .5), QPointF(w, .5));
        painter.setPen(QColor(5, 17, 35));
        painter.drawLine(QPointF(0, h - .5), QPointF(w, h - .5));

        const bool european = workspace_.european_;
        wordmark(painter, {14, 31}, european ? QStringLiteral("SUPREME") : QStringLiteral("BOARDER"),
                 26, seam - 36, Qt::white);
        wordmark(painter, {14, 53}, european ? QStringLiteral("SNOWBOARDING") : QStringLiteral("ZONE"),
                 20, seam - 46, gold);
    }

    const LauncherWorkspace& workspace_;
};

LauncherWorkspace::LauncherWorkspace() : masthead_(new Masthead(*this)) {
    setObjectName("launcherWorkspace");
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void LauncherWorkspace::set_art(const LauncherArt& art, bool european) {
    ice_ = art.ice;
    equipment_ = art.equipment;
    european_ = european;
    masthead_->setAccessibleName(european ? "Supreme Snowboarding" : "Boarder Zone");
    masthead_->update();
    update();
}

QWidget* LauncherWorkspace::masthead() { return masthead_; }

QWidget* LauncherWorkspace::welcome() {
    if (!welcome_) {
        welcome_ = new QWidget(this);
        auto* center = new QVBoxLayout(welcome_);
        center->setContentsMargins(0, 0, 0, 0);
        center->addStretch();
        auto* band = new QHBoxLayout;
        band->addStretch(1);
        band->addWidget(new ImportCard, 9);
        band->addStretch(1);
        center->addLayout(band);
        center->addStretch();
    }
    return welcome_;
}

void LauncherWorkspace::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    paint_snow(painter, rect(), ice_);
    const qreal w = width(), h = height();
    QLinearGradient glaze(w * .22, -h * .1, w * .92, h * .26);
    glaze.setColorAt(0, QColor(5, 17, 36, 243));
    glaze.setColorAt(.58, QColor(8, 26, 50, 227));
    glaze.setColorAt(1, QColor(13, 36, 67, 195));
    // Keep a brighter edge inside the layout gutter, away from text and hit targets.
    const qreal gutter = ice_.isNull() ? 0 : 10;
    painter.fillRect(QRectF(0, 0, w - gutter, h), glaze);
    if (gutter > 0)
        painter.fillRect(QRectF(w - gutter, 0, gutter, h), QColor(22, 54, 95, 118));
    QLinearGradient edge(0, 0, 0, h);
    edge.setColorAt(0, QColor(255, 197, 49, 170));
    edge.setColorAt(.32, QColor(255, 197, 49, 54));
    edge.setColorAt(1, QColor(230, 244, 255, 20));
    painter.setPen(QPen(QBrush(edge), 2));
    painter.drawLine(QPointF(w * .9, 0), QPointF(w * .74, h));
}

LauncherTool::LauncherTool(QWidget* dialog)
    : workspace_(new LauncherWorkspace), layout_(new QVBoxLayout(workspace_)), controls_(workspace_) {
    dialog->setStyleSheet(launcher_stylesheet());
    auto* outer = new QVBoxLayout(dialog);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(workspace_);
    layout_->setContentsMargins(14, 12, 14, 12);
    layout_->setSpacing(7);
    layout_->addWidget(workspace_->masthead());
    art_worker_.setMaxThreadCount(1);
}

QVBoxLayout* LauncherTool::layout() { return layout_; }
QTabWidget* LauncherTool::tabs() { return controls_.tabs(); }

void LauncherTool::load(const fs::path& game_root) {
    art_worker_.start([this, game_root] {
        try {
            read_art(Installation(game_root));
        } catch (const std::runtime_error&) {
            // Art is nonessential; these tools work without indexed game files.
            post_art({}, false);
        }
    });
}

void LauncherTool::load(const Installation& game) {
    art_worker_.start([this, &game] { read_art(game); });
}

void LauncherTool::read_art(const Installation& game) {
    post_art(load_launcher_art(game), game_edition(game) == "Supreme Snowboarding");
}

void LauncherTool::post_art(LauncherArt art, bool european) {
    QMetaObject::invokeMethod(&art_context_, [this, art = std::move(art), european] {
        workspace_->set_art(art, european);
        controls_.set_art(art.buttons);
    }, Qt::QueuedConnection);
}

QString launcher_stylesheet() {
    // Gold controls paint their own buttons and tabs; Home paints its own surface.
    return QStringLiteral(R"(
        #launcher, QDialog { background: #0b1c31; color: #e7f2fd; }
        QStackedWidget, QScrollArea, QScrollArea > QWidget#qt_scrollarea_viewport,
        QScrollArea > QWidget#qt_scrollarea_viewport > QWidget, #coursePanel, #graphicsPanel {
            background: transparent; border: none;
        }
        QTabWidget::pane { background: transparent; border: 1px solid #587497; border-top-color: #ae8947; }
        QSplitter::handle { background: rgba(104, 131, 165, 110); }
        QLabel, QCheckBox, QRadioButton, QGroupBox { color: #e7f2fd; }
        QLabel:disabled, QCheckBox:disabled, QRadioButton:disabled, QGroupBox:disabled { color: #a2b2c7; }
        QLabel#importEyebrow { color: #ffc545; font-size: 11px; font-weight: 700; }
        QLabel#importTitle { color: white; font-size: 25px; font-weight: 800; font-style: italic; }
        QLabel#importFormats { color: #f1f7ff; font-weight: 600; }
        QGroupBox { border: 1px solid #54708f; margin-top: .8em; }
        QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; }

        QLineEdit, QAbstractSpinBox, QAbstractItemView, QPlainTextEdit, QTextEdit, QComboBox {
            background: rgba(6, 20, 36, 225); color: #f1f7ff; border: 1px solid #5a7597;
            selection-background-color: #ffd16a; selection-color: #171000;
        }
        QLineEdit, QAbstractSpinBox, QPlainTextEdit, QTextEdit { padding: 4px 6px; }
        QLineEdit { placeholder-text-color: #afc0d1; }
        QLineEdit:read-only { background: rgba(7, 21, 38, 190); }
        QLineEdit:focus, QAbstractSpinBox:focus, QAbstractItemView:focus, QPlainTextEdit:focus,
        QTextEdit:focus, QComboBox:focus, QComboBox:on { border-color: #ffca52; }
        QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled, QAbstractItemView:disabled,
        QPlainTextEdit:disabled, QTextEdit:disabled { color: #99a9bd; border-color: #40546e; }
        QAbstractItemView { alternate-background-color: #142c48; }
        QAbstractItemView::item { padding: 3px 5px; }
        QAbstractItemView::item:hover:!selected { background: #294664; color: white; }
        QAbstractItemView::item:selected { background: #e9bb58; color: #171000; }
        QAbstractItemView::item:selected:active { background: #ffd16a; }
        QAbstractItemView::item:selected:disabled { background: #53657a; color: #edf2f8; }
        QHeaderView::section { background: #253f5d; color: #f1f7ff; border: 1px solid #5a7597; padding: 4px; }
        QTableView { gridline-color: #354c65; }
        QComboBox { padding: 3px 22px 3px 6px; }
        QComboBox::drop-down {
            width: 19px; subcontrol-origin: padding; subcontrol-position: top right;
            background: #405572; border-left: 1px solid #6f85a1;
        }
        QComboBox::drop-down:hover, QComboBox::drop-down:on { background: #77613a; }
        QComboBox:disabled { color: #afbfd1; }
        QComboBox::drop-down:disabled { background: #27374d; border-left-color: #52657e; }
        QComboBox QAbstractItemView { background: #11253c; border-color: #ba924f; }

        QMenu { background: #0d2037; color: #f1f7ff; border: 1px solid #9a7845; padding: 4px; }
        QMenu::item { padding: 5px 23px 5px 26px; }
        QMenu::item:selected { background: #ffd16a; color: #171000; }
        QMenu::item:disabled { color: #a2b2c7; }
        QMenu::separator { height: 1px; background: #56708e; margin: 3px 6px; }
        QToolTip { background: #11243c; color: #f1f7ff; border: 1px solid #d9aa50; padding: 4px; }

        QSlider::groove:horizontal { height: 5px; background: #071525; border: 1px solid #607a98; }
        QSlider::sub-page:horizontal { background: #ae8340; }
        QSlider::handle:horizontal {
            background: #ffd16a; border: 1px solid #5e420c; width: 13px; margin: -4px 0;
        }
        QSlider::handle:horizontal:hover { background: #ffe8ae; }
        QSlider::handle:horizontal:disabled { background: #75879c; border-color: #43566c; }
        QSlider::groove:horizontal:focus { border-color: #ffe8ae; }
        QScrollBar:horizontal, QScrollBar:vertical { background: #0c2136; margin: 0; }
        QScrollBar:horizontal { height: 11px; }
        QScrollBar:vertical { width: 11px; }
        QScrollBar::handle:horizontal, QScrollBar::handle:vertical { background: #587191; border: 1px solid #11243a; }
        QScrollBar::handle:horizontal { min-width: 25px; }
        QScrollBar::handle:vertical { min-height: 25px; }
        QScrollBar::handle:hover { background: #be9e63; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; background: transparent; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

        QCheckBox, QRadioButton { spacing: 5px; }
        QCheckBox::indicator, QRadioButton::indicator, QMenu::indicator, QAbstractItemView::indicator {
            width: 12px; height: 12px; background: #0a1a2d; border: 1px solid #8197b0;
        }
        QRadioButton::indicator { border-radius: 7px; }
        QCheckBox::indicator:checked, QRadioButton::indicator:checked,
        QMenu::indicator:checked, QAbstractItemView::indicator:checked {
            width: 8px; height: 8px; background: #ffca52; border: 3px solid #6e4e1c;
        }
        QCheckBox::indicator:indeterminate { background: #8a713e; }
        QCheckBox::indicator:hover, QRadioButton::indicator:hover,
        QCheckBox::indicator:focus, QRadioButton::indicator:focus { border-color: #ffe39b; }
        QCheckBox::indicator:disabled, QRadioButton::indicator:disabled,
        QMenu::indicator:disabled, QAbstractItemView::indicator:disabled {
            background: #20344c; border-color: #687e98;
        }
        QCheckBox::indicator:checked:disabled, QRadioButton::indicator:checked:disabled,
        QMenu::indicator:checked:disabled, QAbstractItemView::indicator:checked:disabled { background: #a2afc1; }
        QMenu::indicator { margin-left: 5px; }
        QProgressBar { background: #172e49; color: #f1f7ff; border: 1px solid #5a7597; text-align: center; }
        QProgressBar::chunk { background: #ffc545; }
    )");
}
} // namespace boarder
