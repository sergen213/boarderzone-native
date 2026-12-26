#include "route_editor.hpp"
#include "editor_recovery.hpp"
#include "route_edit.hpp"
#include "world_config.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
// Shade local slopes instead of normalizing by global extrema: some stock
// grids have individual finite heights many orders above the rest of the map.
QImage relief(const HeightField& grid) {
    QImage image(int(grid.columns), int(grid.rows), QImage::Format_Grayscale8);
    if (image.isNull()) throw std::runtime_error("Cannot allocate course relief map");
    for (unsigned row = 0; row < grid.rows; ++row) {
        auto* pixels = image.scanLine(int(row));
        for (unsigned col = 0; col < grid.columns; ++col) {
            const auto i = row * grid.columns + col;
            const double height = grid.heights[i];
            const double dx = col ? height - grid.heights[i - 1] : 0;
            const double dz = row ? height - grid.heights[i - grid.columns] : 0;
            pixels[col] = static_cast<unsigned char>(85 + 55 * std::clamp((dx + dz) / grid.spacing, -1., 1.));
        }
    }
    return image;
}

QPointF xz(TrackPoint point) { return {point.x, point.z}; }

QColor tag_color(unsigned tag) {
    return tag == 1 ? QColor(240, 250, 255) : tag == 2 ? QColor(255, 166, 70) : QColor(246, 114, 203);
}

QString parameter_text(float parameter) {
    return QString::number(parameter, 'g', std::numeric_limits<float>::max_digits10);
}

class RouteMap final : public QWidget {
    QImage terrain_;
    QRectF course_, bounds_;
    std::vector<std::pair<QPointF, QString>> gates_;
    const Trajectory* path_ = nullptr;
    std::size_t selected_ = 0;
    double zoom_ = 1;
    QPointF center_, press_, preview_;
    Qt::MouseButton drag_ = Qt::NoButton;

    double scale() const {
        return zoom_ * std::min((width() - 32) / bounds_.width(), (height() - 32) / bounds_.height());
    }
    QPointF screen(QPointF world) const {
        return QPointF(width() / 2., height() / 2.) + (world - center_) * scale();
    }
    QPointF position(std::size_t i) const {
        return screen(i == selected_ && drag_ == Qt::LeftButton ? preview_ : xz(path_->points[i]));
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(23, 33, 46));
        if (!path_) return;
        const QRectF target(screen(course_.topLeft()), screen(course_.bottomRight()));
        painter.drawImage(target, terrain_, QRectF(terrain_.rect()));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QColor(200, 220, 233));
        painter.drawRect(target);
        painter.setPen(QPen(QColor(87, 224, 255), 1.5));
        QPointF previous = position(0);
        for (std::size_t i = 1; i < path_->points.size(); ++i) {
            const auto next = position(i);
            painter.drawLine(previous, next);
            previous = next;
        }
        painter.setPen(Qt::NoPen);
        const auto visible = QRectF(rect()).adjusted(-4, -4, 4, 4);
        for (std::size_t i = 0; i < path_->points.size(); ++i) {
            const auto point = position(i);
            if (!visible.contains(point)) continue;
            const auto tag = path_->tags[i];
            painter.setBrush(tag_color(tag));
            const double radius = tag == 1 ? 2 : 4;
            painter.drawEllipse(point, radius, radius);
        }
        painter.setPen(QPen(QColor(168, 255, 163), 2));
        painter.setBrush(Qt::NoBrush);
        for (const auto& [world, label] : gates_) {
            const auto point = screen(world);
            painter.drawRect(QRectF(point - QPointF(4, 4), QSizeF(8, 8)));
            painter.drawText(point + QPointF(9, 4), label);
        }
        painter.setPen(QPen(Qt::black, 1.5));
        painter.setBrush(QColor(255, 238, 83));
        painter.drawEllipse(position(selected_), 8, 8);
        painter.setBrush(tag_color(path_->tags[selected_]));
        painter.drawEllipse(position(selected_), 4, 4);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (!path_ || drag_ != Qt::NoButton) return;
        press_ = event->position();
        if (event->button() == Qt::RightButton) {
            drag_ = Qt::RightButton;
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        double best = 10;
        std::size_t nearest = path_->points.size();
        for (std::size_t i = 0; i < path_->points.size(); ++i) {
            const double distance = QLineF(press_, position(i)).length();
            if (distance < best || (distance == best && i == selected_)) {
                best = distance;
                nearest = i;
            }
        }
        if (nearest == path_->points.size()) return;
        select_sample(nearest);
        preview_ = xz(path_->points[nearest]);
        drag_ = Qt::LeftButton;
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (drag_ == Qt::NoButton) return;
        const auto delta = event->position() - press_;
        if (drag_ == Qt::RightButton) {
            center_ -= delta / scale();
            press_ = event->position();
        } else {
            preview_ = xz(path_->points[selected_]);
            if (delta.manhattanLength() >= 3) preview_ += delta / scale();
            constexpr double limit = RouteEdit::coordinate_limit;
            preview_.setX(std::clamp(preview_.x(), -limit, limit));
            preview_.setY(std::clamp(preview_.y(), -limit, limit));
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != drag_) return;
        mouseMoveEvent(event);
        drag_ = Qt::NoButton;
        if (event->button() == Qt::LeftButton) move_sample(float(preview_.x()), float(preview_.y()));
    }
    void wheelEvent(QWheelEvent* event) override {
        if (!path_ || drag_ != Qt::NoButton) return;
        const auto offset = event->position() - screen(center_);
        const double old = scale();
        zoom_ = std::clamp(zoom_ * std::pow(1.25, event->angleDelta().y() / 120.), 1., 256.);
        center_ += offset * (1 / old - 1 / scale());
        update();
    }
public:
    std::function<void(std::size_t)> select_sample;
    std::function<void(float, float)> move_sample;

    RouteMap(QWidget* parent, const CourseProject& course, const HeightField& grid)
        : QWidget(parent), terrain_(relief(grid)), course_(0, 0, grid.columns * double(grid.spacing),
                                                          grid.rows * double(grid.spacing)) {
        setMinimumSize(280, 220);
        setFocusPolicy(Qt::ClickFocus);
        for (const auto& object : course.documents().front().records) {
            const auto name = QString::fromStdString(object.name).toLower();
            QString label;
            if (name == "start_point") label = tr("Start");
            else if (name == "check_point_1") label = tr("CP 1");
            else if (name == "check_point_2") label = tr("CP 2");
            else if (name == "finish_point") label = tr("Finish");
            else continue;
            const auto loc = vector3(object.children, "loc") + vector3(object.children, "offset", glm::vec3(0));
            gates_.emplace_back(QPointF(loc.x, loc.z), label);
        }
    }
    void fit(const Trajectory& path) {
        path_ = &path;
        bounds_ = course_;
        for (const auto point : path.points) {
            bounds_.setLeft(std::min(bounds_.left(), double(point.x)));
            bounds_.setRight(std::max(bounds_.right(), double(point.x)));
            bounds_.setTop(std::min(bounds_.top(), double(point.z)));
            bounds_.setBottom(std::max(bounds_.bottom(), double(point.z)));
        }
        zoom_ = 1;
        center_ = bounds_.center();
        drag_ = Qt::NoButton;
        update();
    }
    void select(std::size_t sample) {
        drag_ = Qt::NoButton;
        selected_ = sample;
        if (!QRectF(rect()).contains(position(selected_))) center_ = xz(path_->points[selected_]);
        update();
    }
};

class RouteDialog final : public QDialog {
    const CourseProject& course_;
    Installation& game_;
    const std::vector<std::string>& keys_;
    std::unique_ptr<RouteEdit> route_;
    EditorRecovery recovery_;
    int current_ = -1;
    bool refresh_files_ = false;
    RouteMap* map_;
    QComboBox* routes_ = new QComboBox(this);
    QSpinBox* sample_ = new QSpinBox(this);
    QDoubleSpinBox *x_ = new QDoubleSpinBox(this), *z_ = new QDoubleSpinBox(this);
    QLabel *status_ = new QLabel(this), *effect_ = new QLabel(this);
    QPushButton *undo_, *redo_, *save_, *fit_, *control_ = new QPushButton(tr("Edit control…"), this);

    bool discard() {
        if (route_ && route_->dirty() && QMessageBox::question(this, tr("Unsaved route"),
            tr("Discard this route's unsaved changes?"), QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Cancel) != QMessageBox::Discard) return false;
        return recovery_.discard();
    }
    void reject() override {
        if (discard()) QDialog::reject();
    }
    static QString control_effect(int tag) {
        if (tag == 1) return tr("Speed control: rivals can brake above this value or learn speeds from the next sample.");
        if (tag == 2) return tr("Jump marker: the parameter helps determine when a rival starts charging the jump.");
        return tr("Full collisions: rivals avoid simplified collisions nearby and skip this point on recovery. "
                  "The parameter still counts in speed lookahead.");
    }
    void edit_control() {
        const auto i = sample_->value();
        const auto& path = route_->path();
        QDialog dialog(this);
        dialog.setWindowTitle(tr("AI control · Sample %1").arg(i));
        auto* form = new QFormLayout(&dialog);
        auto* tag = new QComboBox(&dialog);
        tag->addItem(tr("1 · Speed control"));
        tag->addItem(tr("2 · Jump marker"));
        tag->addItem(tr("3 · Full collisions"));
        tag->setCurrentIndex(path.tags[i] - 1);
        tag->setEnabled(i != 0);
        form->addRow(tr("&Tag"), tag);
        if (i == 0) form->addRow(new QLabel(tr("The file must start with tag 1."), &dialog));
        const auto initial = parameter_text(path.parameters[i]);
        auto* parameter = new QLineEdit(initial, &dialog);
        form->addRow(tr("&Parameter"), parameter);
        auto* hint = new QLabel(&dialog);
        hint->setWordWrap(true);
        form->addRow(hint);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        float value = path.parameters[i];
        auto refresh = [&] {
            const auto text = parameter->text();
            bool valid = true;
            value = text == initial ? path.parameters[i] : text.toFloat(&valid);
            valid = valid && std::isfinite(value);
            buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
            hint->setText(valid ? control_effect(tag->currentIndex() + 1)
                                : tr("Enter a finite single-precision number, for example 12.5 or 1e-3."));
        };
        connect(tag, &QComboBox::currentIndexChanged, &dialog, refresh);
        connect(parameter, &QLineEdit::textChanged, &dialog, refresh);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        refresh();
        parameter->selectAll();
        parameter->setFocus();
        if (dialog.exec() != QDialog::Accepted) return;
        route_->set_control(i, tag->currentIndex() + 1, value);
        changed(i);
    }
    void changed(std::size_t i) {
        select(i);
        recovery_.sync(*route_);
    }
    void select(std::size_t i) {
        const QSignalBlocker sample_guard(sample_), x_guard(x_), z_guard(z_);
        const auto& path = route_->path();
        sample_->setMaximum(int(path.points.size()) - 1);
        sample_->setValue(int(i));
        x_->setValue(path.points[i].x);
        z_->setValue(path.points[i].z);
        status_->setText(tr("%1 samples · Tag %2 · Parameter %3 · %4").arg(path.points.size()).arg(int(path.tags[i]))
                             .arg(parameter_text(path.parameters[i]))
                             .arg(route_->dirty() ? tr("Unsaved edits") : tr("No unsaved edits")));
        effect_->setText(std::isfinite(path.parameters[i]) ? control_effect(path.tags[i])
            : tr("A rival cannot use this route until all non-finite parameters are replaced."));
        setWindowModified(route_->dirty());
        undo_->setEnabled(route_->can_undo());
        redo_->setEnabled(route_->can_redo());
        save_->setEnabled(route_->dirty());
        map_->select(i);
    }
    void report(const std::exception& error) {
        QMessageBox box(QMessageBox::Warning, tr("AI routes"), QString::fromUtf8(error.what()), QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.exec();
    }
    void open_route(int index) {
        if (index == current_) return;
        routes_->setCurrentIndex(current_);
        if (!discard()) return;
        try {
            if (refresh_files_) {
                game_ = Installation(course_.root(), {course_.project()});
                refresh_files_ = false;
            }
            route_ = std::make_unique<RouteEdit>(course_, game_, keys_.at(index));
        } catch (const std::exception& error) {
            report(error);
            return;
        }
        show_route(index);
    }
    void show_route(int index) {
        current_ = index;
        routes_->setCurrentIndex(index);
        map_->fit(route_->path());
        sample_->setEnabled(true);
        x_->setEnabled(true);
        z_->setEnabled(true);
        fit_->setEnabled(true);
        control_->setEnabled(true);
        select(0);
    }
    void save() {
        try {
            route_->save();
            refresh_files_ = true;
            changed(sample_->value());
        } catch (const std::exception& error) { report(error); }
    }
public:
    RouteDialog(QWidget* parent, const CourseProject& course, Installation& game, const std::vector<std::string>& keys)
        : QDialog(parent), course_(course), game_(game), keys_(keys), recovery_(parent, course, StudioAsset::route),
          map_(new RouteMap(this, course, read_terrain(game, course.course()))) {
        setWindowTitle(tr("AI routes[*] · Boarder Zone Studio"));
        resize(800, 620);
        auto* layout = new QVBoxLayout(this);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        for (const auto& key : keys) routes_->addItem(QString::fromStdString(key.substr(key.rfind('/') + 1)));
        routes_->setAccessibleName(tr("AI route"));
        actions->addWidget(routes_, 1);
        connect(routes_, &QComboBox::activated, this, &RouteDialog::open_route);
        auto button = [&](const QString& text, auto operation, QKeySequence shortcut = {}) {
            auto* result = new QPushButton(text, this);
            result->setAutoDefault(false);
            if (!shortcut.isEmpty()) result->setShortcut(shortcut);
            connect(result, &QPushButton::clicked, this, operation);
            actions->addWidget(result);
            return result;
        };
        fit_ = button(tr("Fit"), [this] { map_->fit(route_->path()); });
        undo_ = button(tr("Undo"), [this] { changed(route_->undo()); }, QKeySequence::Undo);
        redo_ = button(tr("Redo"), [this] { changed(route_->redo()); }, QKeySequence::Redo);
        save_ = button(tr("Save"), [this] { save(); }, QKeySequence::Save);
        button(tr("Close"), [this] { reject(); });
        layout->addWidget(map_, 1);
        auto* hint = new QLabel(tr("+X right · +Z down · Drag a sample to move · Wheel to zoom · Right-drag to pan"), this);
        hint->setWordWrap(true);
        layout->addWidget(hint);
        auto* fields = new QHBoxLayout;
        layout->addLayout(fields);
        sample_->setPrefix(tr("Sample "));
        sample_->setKeyboardTracking(false);
        fields->addWidget(sample_);
        for (auto* field : {x_, z_}) {
            field->setPrefix(field == x_ ? tr("X ") : tr("Z "));
            field->setDecimals(8);
            field->setRange(-RouteEdit::coordinate_limit, RouteEdit::coordinate_limit);
            field->setKeyboardTracking(false);
            field->setSingleStep(0.1);
            fields->addWidget(field);
        }
        auto* control_row = new QHBoxLayout;
        layout->addLayout(control_row);
        control_->setAutoDefault(false);
        control_->setEnabled(false);
        connect(control_, &QPushButton::clicked, this, &RouteDialog::edit_control);
        control_row->addWidget(control_);
        status_->setWordWrap(true);
        control_row->addWidget(status_, 1);
        effect_->setWordWrap(true);
        layout->addWidget(effect_);
        map_->select_sample = [this](std::size_t sample) { select(sample); };
        map_->move_sample = [this](float x, float z) {
            route_->move(sample_->value(), x, z);
            changed(sample_->value());
        };
        connect(sample_, &QSpinBox::valueChanged, this, [this](int i) { select(i); });
        connect(x_, &QDoubleSpinBox::valueChanged, this, [this](double x) {
            map_->move_sample(float(x), route_->path().points[sample_->value()].z);
        });
        connect(z_, &QDoubleSpinBox::valueChanged, this, [this](double z) {
            map_->move_sample(route_->path().points[sample_->value()].x, float(z));
        });
        for (auto* action : {fit_, undo_, redo_, save_}) action->setEnabled(false);
        sample_->setEnabled(false);
        x_->setEnabled(false);
        z_->setEnabled(false);
    }
    void edit() {
        if (!recovery_.open([&](std::string_view key, std::string_view data) {
            const auto found = std::ranges::find(keys_, key);
            if (found == keys_.end()) throw std::runtime_error("The recovered AI route is no longer in this course");
            route_ = std::make_unique<RouteEdit>(course_, game_, *found);
            route_->restore_recovery(data);
            show_route(int(found - keys_.begin()));
        })) return;
        if (!route_) open_route(0);
        exec();
    }
};
} // namespace

void show_route_editor(QWidget* parent, const CourseProject& course) {
    Installation game(course.root(), course.has_overlay() ? std::vector{course.project()} : std::vector<fs::path>{});
    const auto keys = course_routes(course, game);
    if (keys.empty()) {
        QMessageBox::information(parent, QObject::tr("AI routes"), QObject::tr("This course has no AI route files in AI_Paths."));
        return;
    }
    RouteDialog(parent, course, game, keys).edit();
}
} // namespace boarder
