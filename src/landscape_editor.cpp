#include "landscape_editor.hpp"
#include "editor_recovery.hpp"
#include "terrain_brush.hpp"
#include "brush_map.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
class TerrainMap final : public BrushMap<TerrainBrush> {
    QString describe(QPoint at) const override {
        return at.x() < 0 ? tr("Move over a control") :
            tr("Column %1 · Row %2\nY %3 (down)").arg(at.x()).arg(at.y()).arg(brush_.height(at.x(), at.y()), 0, 'g', 7);
    }
    void beginStroke(QPoint at) override {
        brush_.begin(at.x(), at.y(), tool, radius, strength);
    }
    void shade(QRect patch) override {
        const double step = brush_.spacing();
        for (int z = patch.top(); z <= patch.bottom(); ++z) {
            auto* row = reinterpret_cast<QRgb*>(image_.scanLine(z));
            const int top = std::max(0, z - 1), bottom = std::min(z + 1, image_.height() - 1);
            for (int x = patch.left(); x <= patch.right(); ++x) {
                const int left = std::max(0, x - 1), right = std::min(x + 1, image_.width() - 1);
                // Local gradients, not a global min/max: extreme finite controls
                // in original maps must not wash out the rest of the course.
                const double dx = (brush_.height(right, z) - brush_.height(left, z)) / (step * std::max(1, right - left));
                const double dz = (brush_.height(x, bottom) - brush_.height(x, top)) / (step * std::max(1, bottom - top));
                const double light = (0.65 - 0.45 * dx - 0.60 * dz) / std::sqrt(1 + dx * dx + dz * dz);
                const int shade = std::clamp(static_cast<int>(105 + 135 * light), 0, 240);
                row[x] = qRgb(shade, 28 + 9 * shade / 10, 55 + 5 * shade / 6);
            }
        }
    }
public:
    TerrainTool tool = TerrainTool::raise;
    double strength = 2;

    TerrainMap(QWidget* parent, TerrainBrush& terrain, QLabel& readout)
        : BrushMap(parent, terrain, readout) {
        setAccessibleName(tr("Landscape control grid"));
        redraw();
    }
};

class LandscapeEditor final : public QDialog {
    TerrainBrush terrain_;
    EditorRecovery recovery_;
    QLabel* readout_ = new QLabel(this);
    TerrainMap* map_ = new TerrainMap(this, terrain_, *readout_);
    QPushButton *undo_, *redo_, *save_, *fit_;
    QWidget* tools_ = new QWidget(this);
    QLabel* status_ = new QLabel(this);

    void updateState() {
        const bool idle = !terrain_.painting();
        const bool dirty = !idle || terrain_.dirty();
        setWindowModified(dirty);
        tools_->setEnabled(idle);
        fit_->setEnabled(idle);
        undo_->setEnabled(terrain_.can_undo());
        redo_->setEnabled(terrain_.can_redo());
        save_->setEnabled(idle && dirty);
        status_->setText(!idle ? tr("Painting…") : dirty ? tr("Unsaved terrain") : tr("No unsaved edits"));
    }
    void changed() {
        updateState();
        if (!terrain_.painting()) recovery_.sync(terrain_);
    }
    void reject() override {
        map_->finish();
        if (terrain_.dirty() && QMessageBox::question(this, tr("Unsaved terrain"), tr("Discard unsaved terrain edits?"),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard) return;
        if (recovery_.discard()) QDialog::reject();
    }
    void save() {
        if (!terrain_.shared_courses().empty()) {
            QStringList names;
            for (const auto& key : terrain_.shared_courses()) names << QString::fromStdString(key);
            QMessageBox warning(QMessageBox::Warning, tr("Shared terrain"),
                tr("Saving also changes these courses when this project is active:\n\n%1").arg(names.join('\n')),
                QMessageBox::Save | QMessageBox::Cancel, this);
            warning.setTextFormat(Qt::PlainText);
            warning.setDefaultButton(QMessageBox::Cancel);
            if (warning.exec() != QMessageBox::Save) return;
        }
        try {
            terrain_.save();
            changed();
            status_->setText(tr("Saved to project"));
        } catch (const std::exception& error) {
            QMessageBox message(QMessageBox::Warning, tr("Cannot save terrain"), QString::fromUtf8(error.what()),
                                QMessageBox::Ok, this);
            message.setTextFormat(Qt::PlainText);
            message.exec();
        }
    }
    QPushButton* button(QHBoxLayout* row, const QString& title, auto operation, QKeySequence shortcut = {}) {
        auto* result = new QPushButton(title, this);
        result->setAutoDefault(false);
        if (!shortcut.isEmpty()) result->setShortcut(shortcut);
        connect(result, &QPushButton::clicked, this, operation);
        row->addWidget(result);
        return result;
    }
public:
    void edit() {
        if (!recovery_.open_model(terrain_)) return;
        if (terrain_.dirty()) map_->redraw();
        updateState();
        exec();
    }
    LandscapeEditor(QWidget* parent, const CourseProject& course)
        : QDialog(parent), terrain_(course), recovery_(parent, course, StudioAsset::terrain) {
        setWindowTitle(tr("Landscape[*] — Boarder Zone Studio"));
        auto* layout = new QVBoxLayout(this);
        auto* file = new QLineEdit(QString::fromStdString(terrain_.key()), this);
        file->setReadOnly(true);
        file->setAccessibleName(tr("Project terrain delta"));
        layout->addWidget(file);
        auto* content = new QHBoxLayout;
        layout->addLayout(content, 1);
        content->addWidget(map_, 1);
        auto* panel = new QVBoxLayout;
        content->addLayout(panel);
        panel->addWidget(new QLabel(tr("%1 × %2 controls · %3 apart").arg(terrain_.columns()).arg(terrain_.rows())
                                    .arg(terrain_.spacing()), this));
        if (!terrain_.shared_courses().empty()) {
            auto* warning = new QLabel(tr("Shared with %1 other course(s)").arg(terrain_.shared_courses().size()), this);
            auto font = warning->font();
            font.setBold(true);
            warning->setFont(font);
            panel->addWidget(warning);
        }
        auto* form = new QFormLayout(tools_);
        form->setContentsMargins(0, 0, 0, 0);
        auto* mode = new QComboBox(tools_);
        mode->addItems({tr("Raise"), tr("Lower"), tr("Smooth")});
        form->addRow(tr("&Brush"), mode);
        connect(mode, &QComboBox::currentIndexChanged, this, [this](int index) {
            map_->tool = static_cast<TerrainTool>(index);
        });
        auto* radius = new QSpinBox(tools_);
        radius->setRange(1, TerrainBrush::max_radius);
        radius->setValue(map_->radius);
        radius->setSuffix(tr(" cells"));
        form->addRow(tr("&Radius"), radius);
        connect(radius, &QSpinBox::valueChanged, this, [this](int value) { map_->radius = value; map_->update(); });
        auto* strength = new QDoubleSpinBox(tools_);
        strength->setRange(0.01, TerrainBrush::max_strength);
        strength->setSingleStep(0.5);
        strength->setValue(map_->strength);
        strength->setToolTip(tr("Maximum vertical change per stroke, in world units"));
        form->addRow(tr("S&trength"), strength);
        connect(strength, &QDoubleSpinBox::valueChanged, this, [this](double value) { map_->strength = value; });
        panel->addWidget(tools_);
        readout_->setMinimumHeight(3 * fontMetrics().height());
        panel->addWidget(readout_);
        panel->addWidget(new QLabel(tr("Drag to sculpt\nWheel to zoom\nMiddle-drag to pan\n\nX right · Z down\nRaise decreases Y"), this));
        auto* navigation = new QHBoxLayout;
        panel->addLayout(navigation);
        fit_ = button(navigation, tr("Fit map"), [this] { map_->fit(); });
        panel->addStretch();
        panel->addWidget(status_);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        undo_ = button(actions, tr("Undo"), [this] { terrain_.undo(); map_->redraw(); changed(); }, QKeySequence::Undo);
        redo_ = button(actions, tr("Redo"), [this] { terrain_.redo(); map_->redraw(); changed(); }, QKeySequence::Redo);
        actions->addStretch();
        save_ = button(actions, tr("Save to project"), [this] { save(); }, QKeySequence::Save);
        button(actions, tr("Close"), [this] { reject(); });
        map_->changed = [this] { changed(); };
        resize(QSize(760, 760).boundedTo(screen()->availableGeometry().size() * 0.9));
    }
};
} // namespace

void show_landscape_editor(QWidget* parent, const CourseProject& course) {
    LandscapeEditor(parent, course).edit();
}
} // namespace boarder
