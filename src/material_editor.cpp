#include "material_editor.hpp"
#include "editor_recovery.hpp"
#include "material_brush.hpp"
#include "surface.hpp"
#include "brush_map.hpp"

#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <exception>
#include <vector>

namespace boarder {
namespace {
QRgb swatch(unsigned id) {
    // Index colours are a legend, not a guess at the installed textures.
    static constexpr std::array colors{
        qRgb(226, 241, 252), qRgb(161, 88, 48), qRgb(35, 143, 219),
        qRgb(170, 118, 223), qRgb(67, 78, 95), qRgb(236, 70, 100),
        qRgb(34, 169, 116), qRgb(244, 184, 39)};
    if (id < colors.size()) return colors[id];
    return QColor::fromHsv((id * 137) % 360, 176, 210).rgb();
}

class MaterialPreview final : public BrushMap<MaterialBrush> {
    QComboBox& palette_;
    std::vector<QRgb> colors_;

    QString describe(QPoint at) const override {
        if (at.x() < 0) return tr("Move over a sample");
        const auto sample = brush_.sample(at.x(), at.y());
        const auto layer = [this](unsigned id, unsigned weight) {
            return tr("\n%1/255  %2").arg(weight).arg(palette_.itemText(id));
        };
        QString text = tr("Column %1 · Row %2").arg(at.x()).arg(at.y());
        text += layer(sample.first, sample.first_weight);
        if (sample.second_weight) text += layer(sample.second, sample.second_weight);
        return text;
    }
    void beginStroke(QPoint at) override {
        brush_.begin(at.x(), at.y(), palette_.currentIndex(), radius);
    }
    QRgb blend(MaterialBlend sample) const {
        const QRgb a = colors_[sample.first];
        if (sample.first_weight == 255 && !sample.second_weight) return a;
        const QRgb b = colors_[sample.second];
        // Constant tiles can have independent weights. Keep underweight samples
        // dark and avoid clipping channels when their sum exceeds 255.
        const unsigned scale = std::max(255u, sample.first_weight + sample.second_weight);
        const auto mix = [&](int x, int y) {
            return (x * sample.first_weight + y * sample.second_weight + scale / 2) / scale;
        };
        return qRgb(mix(qRed(a), qRed(b)), mix(qGreen(a), qGreen(b)), mix(qBlue(a), qBlue(b)));
    }
    void shade(QRect patch) override {
        for (int z = patch.top(); z <= patch.bottom(); ++z) {
            auto* row = reinterpret_cast<QRgb*>(image_.scanLine(z));
            for (int x = patch.left(); x <= patch.right(); ++x)
                row[x] = blend(brush_.sample(x, z));
        }
    }
public:
    MaterialPreview(QWidget* parent, MaterialBrush& brush, QLabel& readout, QComboBox& palette)
        : BrushMap(parent, brush, readout), palette_(palette) {
        setObjectName("materialMap");
        setAccessibleName(tr("Material sample grid"));
        colors_.reserve(brush.materials().size());
        for (const auto& name : brush.materials()) {
            const int id = palette_.count();
            colors_.push_back(swatch(id));
            QPixmap icon(20, 16);
            icon.fill(QColor::fromRgb(colors_.back()));
            const auto label = tr("%1 · %2").arg(id).arg(QString::fromStdString(name));
            palette_.addItem(QIcon(icon), label);
            palette_.setItemData(id, label, Qt::ToolTipRole);
        }
        redraw();
    }
};

class MaterialEditor final : public QDialog {
    MaterialBrush brush_;
    EditorRecovery recovery_;
    QLabel* readout_ = new QLabel(this);
    QWidget* tools_ = new QWidget(this);
    QComboBox* palette_ = new QComboBox(tools_);
    MaterialPreview* map_ = new MaterialPreview(this, brush_, *readout_, *palette_);
    QLabel* status_ = new QLabel(this);
    QPushButton *undo_, *redo_, *save_, *fit_;

    void updateState() {
        const bool idle = !brush_.painting();
        const bool dirty = !idle || brush_.dirty();
        setWindowModified(dirty);
        tools_->setEnabled(idle);
        fit_->setEnabled(idle);
        undo_->setEnabled(idle && brush_.can_undo());
        redo_->setEnabled(idle && brush_.can_redo());
        save_->setEnabled(idle && dirty);
        status_->setText(!idle ? tr("Painting…") : dirty ? tr("Unsaved materials") : tr("No unsaved edits"));
    }
    void changed() {
        updateState();
        if (!brush_.painting()) recovery_.sync(brush_);
    }
    void reject() override {
        map_->finish();
        if (brush_.dirty()) {
            QMessageBox prompt(QMessageBox::Question, tr("Unsaved materials"), tr("Discard unsaved material edits?"),
                               QMessageBox::Discard | QMessageBox::Cancel, this);
            prompt.setObjectName("materialDiscardPrompt");
            prompt.setDefaultButton(QMessageBox::Cancel);
            if (prompt.exec() != QMessageBox::Discard) return;
        }
        if (recovery_.discard()) QDialog::reject();
    }
    void save() {
        if (!brush_.shared_courses().empty()) {
            QStringList names;
            for (const auto& key : brush_.shared_courses()) names << QString::fromStdString(key);
            QMessageBox warning(QMessageBox::Warning, tr("Shared material map"),
                tr("Saving also changes these courses when this project is active:\n\n%1").arg(names.join('\n')),
                QMessageBox::Save | QMessageBox::Cancel, this);
            warning.setObjectName("materialSharedPrompt");
            warning.setTextFormat(Qt::PlainText);
            warning.setDefaultButton(QMessageBox::Cancel);
            if (warning.exec() != QMessageBox::Save) return;
        }
        try {
            brush_.save();
            changed();
            status_->setText(tr("Saved to project"));
        } catch (const std::exception& error) {
            QMessageBox message(QMessageBox::Warning, tr("Cannot save materials"), QString::fromUtf8(error.what()),
                                QMessageBox::Ok, this);
            message.setObjectName("materialSaveError");
            message.setTextFormat(Qt::PlainText);
            message.exec();
        }
    }
    QPushButton* button(QHBoxLayout* row, const QString& name, const QString& title, auto operation,
                        QKeySequence shortcut = {}) {
        auto* result = new QPushButton(title, this);
        result->setObjectName(name);
        result->setAutoDefault(false);
        if (!shortcut.isEmpty()) result->setShortcut(shortcut);
        connect(result, &QPushButton::clicked, this, operation);
        row->addWidget(result);
        return result;
    }
public:
    void edit() {
        if (!recovery_.open_model(brush_)) return;
        if (brush_.dirty()) map_->redraw();
        updateState();
        exec();
    }
    MaterialEditor(QWidget* parent, const CourseProject& course)
        : QDialog(parent), brush_(course), recovery_(parent, course, StudioAsset::materials) {
        setObjectName("materialEditor");
        setWindowTitle(tr("Snow materials[*] — Boarder Zone Studio"));
        auto* layout = new QVBoxLayout(this);
        auto* file = new QLineEdit(QString::fromStdString(brush_.key()), this);
        file->setObjectName("materialKey");
        file->setReadOnly(true);
        file->setAccessibleName(tr("Project material map"));
        layout->addWidget(file);
        auto* content = new QHBoxLayout;
        layout->addLayout(content, 1);
        content->addWidget(map_, 1);
        auto* panel = new QVBoxLayout;
        content->addLayout(panel);
        panel->addWidget(new QLabel(tr("%1 × %2 samples").arg(brush_.columns()).arg(brush_.rows()), this));
        if (!brush_.shared_courses().empty()) {
            auto* warning = new QLabel(tr("Shared with %1 other course(s)").arg(brush_.shared_courses().size()), this);
            warning->setObjectName("materialSharedWarning");
            auto font = warning->font();
            font.setBold(true);
            warning->setFont(font);
            panel->addWidget(warning);
        }
        auto* form = new QFormLayout(tools_);
        form->setContentsMargins(0, 0, 0, 0);
        palette_->setObjectName("materialPalette");
        palette_->setAccessibleName(tr("Paint material"));
        palette_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        palette_->setMinimumContentsLength(14);
        palette_->setToolTip(palette_->currentText());
        connect(palette_, &QComboBox::currentTextChanged, palette_, &QWidget::setToolTip);
        form->addRow(tr("&Material"), palette_);
        auto* radius = new QSpinBox(tools_);
        radius->setObjectName("materialRadius");
        radius->setAccessibleName(tr("Brush radius"));
        radius->setRange(1, MaterialBrush::max_radius);
        radius->setValue(map_->radius);
        radius->setSuffix(tr(" samples"));
        form->addRow(tr("&Radius"), radius);
        connect(radius, &QSpinBox::valueChanged, this, [this](int value) { map_->radius = value; map_->update(); });
        panel->addWidget(tools_);
        readout_->setObjectName("materialReadout");
        readout_->setAccessibleName(tr("Sample location and material weights"));
        readout_->setTextFormat(Qt::PlainText);
        // Never let a long material name move the grid under a live stroke.
        readout_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        readout_->setMinimumHeight(3 * fontMetrics().height());
        panel->addWidget(readout_);
        const auto controls = tr("Left-click or drag to paint solid\nRadius 1 paints one sample\nWheel to zoom\nMiddle-drag to pan\n\nX right · Z down");
        map_->setAccessibleDescription(controls);
        panel->addWidget(new QLabel(controls, this));
        auto* navigation = new QHBoxLayout;
        panel->addLayout(navigation);
        fit_ = button(navigation, "materialFit", tr("Fit map"), [this] { map_->fit(); });
        panel->addStretch();
        status_->setObjectName("materialStatus");
        panel->addWidget(status_);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        undo_ = button(actions, "materialUndo", tr("Undo"), [this] {
            brush_.undo(); map_->redraw(); changed();
        }, QKeySequence::Undo);
        redo_ = button(actions, "materialRedo", tr("Redo"), [this] {
            brush_.redo(); map_->redraw(); changed();
        }, QKeySequence::Redo);
        actions->addStretch();
        save_ = button(actions, "materialSave", tr("Save to project"), [this] { save(); }, QKeySequence::Save);
        button(actions, "materialClose", tr("Close"), [this] { reject(); });
        map_->changed = [this] { changed(); };
        resize(QSize(800, 760).boundedTo(screen()->availableGeometry().size() * 0.9));
    }
};
} // namespace

void edit_materials(QWidget* parent, const CourseProject& course) {
    MaterialEditor(parent, course).edit();
}
} // namespace boarder
