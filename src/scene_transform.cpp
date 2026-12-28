#include "scene_transform.hpp"
#include "bone_math.hpp"
#include "course_project.hpp"
#include "world_config.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <numbers>
#include <utility>

namespace boarder {
bool can_edit_scene_transform(const Setting& field) {
    const QLatin1StringView name(field.name.data(), static_cast<qsizetype>(field.name.size()));
    auto is = [&](const char* key) { return name.compare(QLatin1StringView(key), Qt::CaseInsensitive) == 0; };
    switch (course_property(field)) {
    case CourseProperty::triple: return is("loc") || is("offset") || is("location_offset");
    case CourseProperty::rotation: return is("quat");
    case CourseProperty::scalar: return is("uniform_scale");
    default: return false;
    }
}

namespace {
using Components = std::array<float, 4>;

glm::quat quaternion(const Components& v) { return {v[0], v[1], v[2], v[3]}; }

std::from_chars_result read_component(const char* first, const char* last, float& value) {
    // Match the runtime's formatted input without losing the token's leading
    // plus in the saved text when only another component is edited.
    if (last - first >= 2 && first[0] == '+' && first[1] != '-') ++first;
    return std::from_chars(first, last, value);
}

QString decimal(float value) {
    char buffer[32];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, value).ptr;
    return QString::fromLatin1(buffer, end - buffer);
}

// Isometric world axes, with positive Y down. Each projected unit has the same
// length; cyclic pairs span the positive rotation planes X:YZ, Y:ZX, Z:XY.
const QPointF axes[]{{.8660254037844386, -.5}, {0, 1}, {-.8660254037844386, -.5}};
const QColor colors[]{{255, 122, 112}, {130, 230, 140}, {102, 190, 255}};
const QColor reference(126, 145, 165);

QPointF project(glm::vec3 v) { return axes[0] * v.x + axes[1] * v.y + axes[2] * v.z; }
double length(QPointF v) { return std::hypot(v.x(), v.y()); }
double cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }

class TransformCanvas final : public QWidget {
    CourseProperty kind_;
    Components original_, start_{};
    glm::mat3 basis_;
    int drag_ = -1, hover_ = -1;
    QPointF press_;
    double sweep_ = 0;

    double radius() const { return std::min(width(), height()) / 2. - 28; }
    QPointF center() const { return {width() / 2., height() / 2.}; }
    double pixels_per_unit() const { return radius() / 8; }
    QPointF displacement() const {
        return project({value[0] - original_[0], value[1] - original_[1], value[2] - original_[2]}) * pixels_per_unit();
    }
    QPointF pivot() const {
        const auto d = displacement();
        return center() + d / std::max(1., length(d) / (.4 * radius()));
    }
    double scale_step() const { return (width() / 2. - 18 - .2 * radius()) / 4; }
    QPointF handle() const {
        return center() + QPointF(.2 * radius() + (2 + std::log10(double(value[0]))) * scale_step(), 0);
    }
    double ring_radius() const { return radius() * std::sqrt(2. / 3); }
    QPointF ring(int i, double angle) const {
        return ring_radius() * (std::cos(angle) * axes[(i + 1) % 3] + std::sin(angle) * axes[(i + 2) % 3]);
    }
    // Invert the projection on the selected ring's plane before measuring
    // the angle. Screen-space atan2 would turn unevenly around the ellipse.
    double angle(int i, QPointF p) const {
        p -= center();
        return std::atan2(cross(axes[(i + 1) % 3], p), cross(p, axes[(i + 2) % 3]));
    }
    int hit(QPointF p) const {
        if (kind_ == CourseProperty::scalar) return length(p - handle()) <= 13 ? 0 : -1;
        double best = 11;
        int result = -1;
        for (int i = 0; i < 3; ++i) {
            QPointF target;
            if (kind_ == CourseProperty::rotation) target = center() + ring(i, angle(i, p));
            else {
                const auto along = QPointF::dotProduct(p - pivot(), axes[i]);
                target = pivot() + axes[i] * std::clamp(along, 12., .6 * radius());
            }
            const auto distance = length(p - target);
            if (distance < best) { best = distance; result = i; }
        }
        return result;
    }
    void arrow(QPainter& painter, QPointF from, QPointF direction, int i, bool label) const {
        const auto tip = from + direction;
        const auto unit = direction / std::max(1., length(direction));
        const QPointF side(-unit.y(), unit.x());
        painter.setPen(QPen(colors[i], label && i == hover_ ? 5 : 2.5));
        painter.drawLine(from, tip);
        const auto back = tip - unit * std::min(9., length(direction) / 3);
        painter.drawLine(tip, back + 4 * side);
        painter.drawLine(tip, back - 4 * side);
        if (label) painter.drawText(tip + 14 * unit + QPointF(-5, 5), QString("XYZ").mid(i, 1));
    }
    void translation(QPainter& painter) const {
        const auto p = pivot();
        const auto origin = p - displacement();
        const double step = 2 * pixels_per_unit();
        painter.setPen(QColor(48, 65, 83));
        for (int i : {0, 2}) {
            const auto u = axes[i];
            const QPointF normal(-u.y(), u.x());
            const double pitch = step * axes[0].x();
            const double offset = std::remainder(QPointF::dotProduct(origin - center(), normal), pitch);
            for (int line = -10; line <= 10; ++line) {
                const auto start = center() + normal * (offset + line * pitch);
                painter.drawLine(start - width() * u, start + width() * u);
            }
        }
        painter.setPen(QPen(reference, 1.5, Qt::DashLine));
        painter.drawLine(origin, p);
        painter.drawEllipse(origin, 5, 5);
        for (int i = 0; i < 3; ++i) arrow(painter, p, axes[i] * (.6 * radius()), i, true);
        painter.setBrush(Qt::white);
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(p, 4, 4);
    }
    void frame(QPainter& painter) const {
        const bool scaling = kind_ == CourseProperty::scalar;
        // The mesh uses the stored quaternion verbatim, not a normalized
        // replacement. Show that same local frame against its previous axes.
        const auto current = scaling ? basis_ : bone::basis(quaternion(value));
        const double before = scaling ? original_[0] : 1.;
        const double after = scaling ? value[0] : 1.;
        double extent = 1;
        for (int i = 0; i < 3; ++i)
            extent = std::max({extent, length(project(basis_[i])), length(project(current[i]))});
        const double unit = radius() / (extent * (before + after));
        painter.setPen(QPen(reference, 1.5, Qt::DashLine));
        for (int i = 0; i < 3; ++i) painter.drawLine(center(), center() + project(basis_[i]) * (before * unit));
        for (int i = 0; i < 3; ++i) arrow(painter, center(), project(current[i]) * (after * unit), i, false);
    }
    void rings(QPainter& painter) const {
        for (int i = 0; i < 3; ++i) {
            const auto u = axes[(i + 1) % 3], v = axes[(i + 2) % 3];
            painter.save();
            painter.setTransform(QTransform(u.x(), u.y(), v.x(), v.y(), center().x(), center().y()));
            painter.setPen(QPen(colors[i], i == hover_ ? 5 : 2));
            painter.drawEllipse(QPointF(), ring_radius(), ring_radius());
            painter.restore();
            painter.setPen(colors[i]);
            const auto label = ring(i, -std::numbers::pi / 4) * (1 + 14 / radius());
            painter.drawText(center() + label + QPointF(-5, 5), QString("XYZ").mid(i, 1));
        }
        if (drag_ >= 0) {
            painter.setPen(Qt::white);
            painter.drawText(QPointF(12, 21), tr("%1°").arg(sweep_ * 180 / std::numbers::pi, 0, 'f', 1));
            painter.setBrush(colors[drag_]);
            painter.drawEllipse(center() + ring(drag_, angle(drag_, press_) + sweep_), 5, 5);
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(23, 33, 46));
        painter.setRenderHint(QPainter::Antialiasing);
        if (kind_ == CourseProperty::triple) return translation(painter);
        frame(painter);
        if (kind_ == CourseProperty::rotation) return rings(painter);
        painter.setPen(QPen(reference, 1.5));
        painter.drawLine(center(), QPointF(width() - 18, center().y()));
        painter.setBrush(hover_ == 0 ? QColor(Qt::white) : QColor(255, 206, 91));
        painter.drawRect(QRectF(handle() - QPointF(8, 8), QSizeF(16, 16)));
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        press_ = event->position();
        drag_ = hover_ = hit(press_);
        start_ = value;
        sweep_ = 0;
        update();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        const auto p = event->position();
        if (drag_ < 0) {
            const int next = hit(p);
            if (next != hover_) { hover_ = next; update(); }
            return;
        }
        if (kind_ == CourseProperty::triple) {
            const double delta = QPointF::dotProduct(p - press_, axes[drag_]) / pixels_per_unit();
            value[drag_] = float(std::clamp(start_[drag_] + delta, -100000., 100000.));
        } else if (kind_ == CourseProperty::scalar) {
            const double factor = std::pow(10., (p.x() - press_.x()) / scale_step());
            value[0] = float(std::clamp(start_[0] * factor, .01, 100.));
        } else {
            if (length(p - center()) < 4) return;
            const auto delta = angle(drag_, p) - angle(drag_, press_);
            sweep_ += std::remainder(delta - sweep_, 2 * std::numbers::pi);
            glm::vec3 axis(0);
            axis[drag_] = 1;
            const auto q = glm::angleAxis(float(sweep_), axis) * quaternion(start_);
            value = {q.w, q.x, q.y, q.z};
        }
        changed();
        update();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || drag_ < 0) return;
        mouseMoveEvent(event);
        drag_ = -1;
        hover_ = hit(event->position());
        update();
    }
    void leaveEvent(QEvent*) override {
        if (drag_ < 0) { hover_ = -1; update(); }
    }
public:
    Components value;
    std::function<void()> changed;

    TransformCanvas(QWidget* parent, CourseProperty kind, Components initial, const Settings& fields)
        : QWidget(parent), kind_(kind), original_(initial), basis_(placement_basis(fields)), value(initial) {
        setMinimumSize(220, 210);
        setMouseTracking(true);
        setFocusPolicy(Qt::ClickFocus);
    }
};
} // namespace

bool edit_scene_transform(QWidget* parent, CourseProject& project, std::size_t document,
                          std::size_t record, std::size_t field) {
    const auto& object = project.documents().at(document).records.at(record);
    const auto& setting = object.children.at(field);
    if (!can_edit_scene_transform(setting)) return false;
    const auto kind = course_property(setting);
    const int count = kind == CourseProperty::rotation ? 4 : kind == CourseProperty::triple ? 3 : 1;
    // CourseProject validates the grammar on load and on each edit. Retain
    // token boundaries so an axis edit never rewrites the other components.
    const auto& source = setting.value;
    Components initial{};
    std::array<std::size_t, 4> begin{}, end{};
    std::size_t cursor = 0;
    for (int i = 0; i < count; ++i) {
        begin[i] = source.find_first_not_of("{, \t\r\n", cursor);
        const auto result = read_component(source.data() + begin[i], source.data() + source.size(), initial[i]);
        end[i] = cursor = result.ptr - source.data();
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Transform · %1 #%2 · %3")
                              .arg(QString::fromLatin1(object.name.c_str()), QString::number(record + 1),
                                   QString::fromLatin1(setting.name.c_str())));
    auto* layout = new QVBoxLayout(&dialog);
    auto* canvas = new TransformCanvas(&dialog, kind, initial, object.children);
    layout->addWidget(canvas, 1);
    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* inputs = new QHBoxLayout;
    layout->addLayout(inputs);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Reset | QDialogButtonBox::Cancel, &dialog);
    auto* apply = buttons->button(QDialogButtonBox::Ok);
    apply->setText(QObject::tr("Apply"));
    layout->addWidget(buttons);
    std::array<QLineEdit*, 4> edits{};
    auto validate = [&](const Components& next, bool valid) {
        QString hint;
        if (kind == CourseProperty::rotation) {
            const auto q = quaternion(next);
            const auto norm = glm::dot(q, q);
            valid = valid && std::isfinite(norm) && norm >= 1e-12f;
            hint = valid ? QObject::tr("Drag a world-axis ring or enter the stored quaternion (W, X, Y, Z).")
                         : QObject::tr("Enter four finite numbers forming a nonzero quaternion.");
        } else if (kind == CourseProperty::triple) {
            for (int i = 0; i < 3; ++i) valid = valid && std::abs(next[i]) <= 100000;
            hint = valid ? QObject::tr("Drag an arrow to move along its axis. Y increases down. Grid: 2 units.")
                         : QObject::tr("Enter coordinates between −100000 and 100000.");
        } else {
            valid = valid && next[0] >= .01f && next[0] <= 100;
            hint = valid ? QObject::tr("Drag the square left to shrink or right to enlarge all three axes.")
                         : QObject::tr("Enter a scale from 0.01 to 100.");
        }
        if (valid) canvas->value = next;
        status->setText(hint);
        apply->setEnabled(valid && next != initial);
        canvas->setEnabled(valid);
        canvas->update();
    };
    auto typed = [&] {
        Components next{};
        for (int i = 0; i < count; ++i) {
            const auto text = edits[i]->text().trimmed().toLatin1();
            const auto* last = text.constData() + text.size();
            const auto result = read_component(text.constData(), last, next[i]);
            if (result.ec != std::errc{} || result.ptr != last || !std::isfinite(next[i])) return validate(next, false);
        }
        validate(next, true);
    };
    for (int i = 0; i < count; ++i) {
        const auto name = count == 1 ? QObject::tr("Scale") : QString("WXYZ").mid(4 - count + i, 1);
        auto* label = new QLabel("&" + name, &dialog);
        auto* edit = edits[i] = new QLineEdit(&dialog);
        label->setBuddy(edit);
        edit->setAccessibleName(name);
        inputs->addWidget(label);
        inputs->addWidget(edit, 1);
        QObject::connect(edit, &QLineEdit::textEdited, &dialog, typed);
    }
    canvas->changed = [&] {
        for (int i = 0; i < count; ++i) edits[i]->setText(decimal(canvas->value[i]));
        validate(canvas->value, true);
    };
    QObject::connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, &dialog, [&] {
        canvas->value = initial;
        canvas->changed();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    canvas->changed();
    edits[0]->setFocus();
    edits[0]->selectAll();
    dialog.resize(540, 400);
    if (dialog.exec() != QDialog::Accepted) return false;
    auto replacement = source;
    for (int i = count - 1; i >= 0; --i) {
        if (initial[i] != canvas->value[i])
            replacement.replace(begin[i], end[i] - begin[i], decimal(canvas->value[i]).toStdString());
    }
    project.edit(document, record, field, std::move(replacement));
    return true;
}
} // namespace boarder
