#include "course_assets.hpp"
#include "course_project.hpp"
#include "model_axes.hpp"
#include "ride_objects.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
// A single placement can consist of several fitted meshes or fence groups.
// Keep collision data borrowed; HX vertices are converted only at selection.
class Wireframe final : public QWidget {
    std::span<const RideObject> bodies_;
    std::vector<glm::vec3> vertices_;
    std::vector<surrender::Triangle> faces_;
    glm::dvec3 center_{};
    double radius_ = 1, yaw_ = 0, pitch_ = 0, zoom_ = 1;
    QPointF last_, pan_;

    void fit() {
        glm::dvec3 low{}, high{};
        bool first = true;
        auto include = [&](glm::dvec3 point) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
                throw std::runtime_error("Non-finite mesh vertex");
            if (first) low = high = point;
            first = false;
            low = glm::min(low, point);
            high = glm::max(high, point);
        };
        for (const auto& body : bodies_)
            for (const auto& face : body.triangles)
                for (auto vertex : face) include(body.world_point(vertex));
        for (auto vertex : vertices_) include(vertex);
        center_ = (high + low) * .5;
        radius_ = std::max(.001, glm::length(high - low) * .5);
        reset_view();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(17, 32, 46));
        painter.setPen(QColor(39, 61, 78));
        for (int x = width() / 2 % 32; x < width(); x += 32) painter.drawLine(x, 0, x, height());
        for (int y = height() / 2 % 32; y < height(); y += 32) painter.drawLine(0, y, width(), y);
        const double scale = zoom_ * .46 * std::min(width(), height()) / radius_;
        const double c = std::cos(yaw_), s = std::sin(yaw_), up = std::cos(pitch_), tilt = std::sin(pitch_);
        const auto project = [&](glm::dvec3 p) {
            p -= center_;
            return QPointF(width() * .5 + scale * (c * p.x + s * p.z),
                           height() * .5 + scale * (up * p.y + tilt * (c * p.z - s * p.x))) + pan_;
        };
        const auto triangle = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c) {
            const QPointF points[]{project(a), project(b), project(c), project(a)};
            painter.drawPolyline(points, 4);
        };
        painter.setPen(QColor(110, 223, 218));
        for (const auto& face : faces_) triangle(vertices_[face[0]], vertices_[face[1]], vertices_[face[2]]);
        painter.setPen(QColor(255, 187, 88));
        for (const auto& body : bodies_)
            for (const auto& p : body.triangles) triangle(body.world_point(p[0]), body.world_point(p[1]), body.world_point(p[2]));
    }
    void mousePressEvent(QMouseEvent* event) override { last_ = event->position(); }
    void mouseMoveEvent(QMouseEvent* event) override {
        const auto delta = event->position() - last_;
        last_ = event->position();
        if (event->buttons() & Qt::LeftButton) {
            yaw_ += delta.x() * .01;
            pitch_ = std::clamp(pitch_ + delta.y() * .01, -1.57, 1.57);
        } else if (event->buttons() & Qt::RightButton) pan_ += delta;
        update();
    }
    void wheelEvent(QWheelEvent* event) override {
        const auto factor = std::clamp(zoom_ * std::exp(event->angleDelta().y() * .0015), .1, 100.) / zoom_;
        const auto cursor = event->position() - QPointF(width() / 2., height() / 2.);
        pan_ = cursor + (pan_ - cursor) * factor;
        zoom_ *= factor;
        update();
    }
public:
    explicit Wireframe(QWidget* parent) : QWidget(parent) { setMinimumSize(240, 180); }
    void reset_view() {
        yaw_ = -.55;
        pitch_ = .4;
        zoom_ = 1;
        pan_ = {};
        update();
    }
    void clear() {
        bodies_ = {};
        vertices_.clear();
        faces_.clear();
        update();
    }
    QString collision(std::span<const RideObject> bodies) {
        bodies_ = bodies;
        std::size_t count = 0;
        for (const auto& body : bodies) count += body.triangles.size();
        fit();
        return tr("%1 collision bodies · %2 triangles · center {%3, %4, %5}")
            .arg(bodies.size()).arg(count).arg(center_.x).arg(center_.y).arg(center_.z);
    }
    QString asset(const fs::path& path, const ModelAxes& axes) {
        const auto database = surrender::load_hx(path);
        for (const auto& mesh : database.meshes) {
            if (mesh.triangles.empty()) continue;
            const auto base = vertices_.size();
            if (base + mesh.positions.size() > 1'000'000 || faces_.size() + mesh.triangles.size() > 250'000)
                throw std::runtime_error("Model too large for interactive wireframe");
            for (const auto& point : mesh.positions) vertices_.push_back(axes.position(mesh, point, glm::vec3(1)));
            for (auto face : mesh.triangles) {
                for (auto& index : face) {
                    if (index >= mesh.positions.size()) throw std::runtime_error("HX face outside its vertex list");
                    index += base;
                }
                faces_.push_back(face);
            }
        }
        if (faces_.empty()) throw std::runtime_error("No triangles in this HX resource");
        fit();
        return tr("%1 meshes · %2 triangles · %3 texture references")
            .arg(database.meshes.size()).arg(faces_.size()).arg(database.texture_paths.size());
    }
};
} // namespace

int browse_course_assets(QWidget* parent, const CourseProject& project, std::string_view weather, int selected) {
    const Installation game(project.root(), project.has_overlay() ? std::vector{project.project()} : std::vector<fs::path>{});
    const ModelAxes axes(game);
    std::optional<RideObjects> scene;
    QDialog dialog(parent);
    dialog.resize(940, 610);
    dialog.setWindowTitle(QObject::tr("Assets and collisions · Boarder Zone Studio"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* tools = new QHBoxLayout;
    layout->addLayout(tools);
    auto* mode = new QComboBox;
    mode->addItems({QObject::tr("Placed collisions"), QObject::tr("HX models")});
    tools->addWidget(mode);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText(QObject::tr("Filter by name, number or path"));
    filter->setClearButtonEnabled(true);
    tools->addWidget(filter, 1);
    auto* fit = new QPushButton(QObject::tr("Fit"));
    tools->addWidget(fit);
    auto* split = new QSplitter;
    auto* list = new QTreeWidget(split);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    auto* canvas = new Wireframe(split);
    split->setSizes({350, 550});
    layout->addWidget(split, 1);
    auto* info = new QLabel;
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);
    layout->addWidget(info);
    auto* footer = new QHBoxLayout;
    layout->addLayout(footer);
    footer->addWidget(new QLabel(QObject::tr("Drag: orbit · Right-drag: pan · Wheel: zoom")), 1);
    auto* choose = new QPushButton(QObject::tr("Select in scene"));
    auto* close = new QPushButton(QObject::tr("Close"));
    footer->addWidget(choose);
    footer->addWidget(close);
    QObject::connect(fit, &QPushButton::clicked, canvas, &Wireframe::reset_view);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(choose, &QPushButton::clicked, &dialog, &QDialog::accept);
    int selection = -1;
    auto show = [&] {
        canvas->clear();
        selection = -1;
        choose->setEnabled(false);
        auto* item = list->currentItem();
        if (!item) { info->setText(QObject::tr("No matching resources")); return; }
        try {
            if (mode->currentIndex() == 1) {
                info->setText(canvas->asset(game.require(item->text(0).toStdString()), axes));
            } else {
                const auto first = item->data(0, Qt::UserRole).toUInt();
                const auto count = item->data(0, Qt::UserRole + 1).toUInt();
                const auto bodies = scene->objects().subspan(first, count);
                info->setText(canvas->collision(bodies));
                selection = int(bodies.front().placement - 1);
                choose->setEnabled(true);
            }
        } catch (const std::exception& error) {
            canvas->clear();
            info->setText(QString::fromUtf8(error.what()));
        }
    };
    auto populate = [&] {
        const QSignalBlocker guard(list);
        list->clear();
        const auto query = filter->text().trimmed();
        QTreeWidgetItem* current = nullptr;
        if (mode->currentIndex() == 1) {
            list->setHeaderLabel(QObject::tr("Model resource · unplaced"));
            for (const auto& [key, path] : game.files()) {
                if (!key.ends_with(".hx")) continue;
                const auto label = QString::fromStdString(key);
                if (label.contains(query, Qt::CaseInsensitive)) new QTreeWidgetItem(list, {label});
            }
        } else {
            list->setHeaderLabel(QObject::tr("Object_Data · fitted shapes"));
            if (!scene) {
                try { scene.emplace(game, read_terrain(game, project.course()), project.course(), weather); }
                catch (const std::exception& error) {
                    show();
                    info->setText(QString::fromUtf8(error.what()));
                    return;
                }
            }
            const auto bodies = scene->objects();
            const auto& placements = project.documents().front().records;
            for (std::size_t first = 0, end; first < bodies.size(); first = end) {
                const auto number = bodies[first].placement;
                end = first + 1;
                while (end < bodies.size() && bodies[end].placement == number) ++end;
                const auto label = QString("#%1  %2").arg(number).arg(QString::fromStdString(placements.at(number - 1).name));
                if (!label.contains(query, Qt::CaseInsensitive)) continue;
                auto* item = new QTreeWidgetItem(list, {label});
                item->setData(0, Qt::UserRole, unsigned(first));
                item->setData(0, Qt::UserRole + 1, unsigned(end - first));
                if (int(number - 1) == selected) current = item;
            }
        }
        list->setCurrentItem(current ? current : list->topLevelItem(0));
        show();
    };
    QObject::connect(list, &QTreeWidget::currentItemChanged, &dialog, show);
    QObject::connect(filter, &QLineEdit::textChanged, &dialog, populate);
    QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, populate);
    populate();
    return dialog.exec() == QDialog::Accepted ? selection : -1;
}
} // namespace boarder
