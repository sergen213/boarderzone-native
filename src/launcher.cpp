#include "installation.hpp"
#include "diagnostics.hpp"
#include "graphics_menu.hpp"
#include "gamepad_navigation.hpp"
#include "record_book.hpp"
#include "save_data.hpp"
#include "menu_progress.hpp"
#include <QDialog>
#include <nlohmann/json.hpp>
#include "trajectory.hpp"
#include "replay_clock.hpp"
#include "world_config.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QProcess>
#include <QSettings>
#include <QDir>
#include <QDragEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPolygonF>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringListModel>
#include <QTabWidget>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace boarder {
namespace {

QString file_size(std::uintmax_t bytes) {
    return QLocale().formattedDataSize(static_cast<qint64>(bytes));
}

QString display_name(QString name) {
    name.replace('_', ' ');
    for (qsizetype index = 0; index < name.size(); ++index) {
        if (!index || name.at(index - 1).isSpace()) name[index] = name.at(index).toUpper();
    }
    return name;
}

// The original Y coordinate increases downhill. Trim the display range, not the
// data: a single extreme sample in Alpine would flatten the entire colour ramp.
QImage shaded_relief(const HeightField& terrain) {
    const auto& heights = terrain.heights;
    const auto count = std::min<std::size_t>(heights.size(), 4093);
    std::vector<float> sample(count);
    for (std::size_t index = 0; index < count; ++index)
        sample[index] = heights[index * heights.size() / count];
    std::ranges::sort(sample);
    const double summit = sample[count / 200];
    const double valley = sample[count - 1 - count / 200];
    const double range = valley > summit ? valley - summit : 1.0;
    const auto height = [&](std::size_t index) {
        return valley - std::clamp<double>(heights[index], summit, valley);
    };

    const auto width = static_cast<int>(terrain.columns);
    const auto rows = static_cast<int>(terrain.rows);
    QImage image(width, rows, QImage::Format_RGB32);
    if (image.isNull()) throw std::runtime_error("Not enough memory for this terrain preview.");
    const double slope_scale = 1.0 / (2.0 * terrain.spacing);
    for (int y = 0; y < rows; ++y) {
        auto* pixels = reinterpret_cast<QRgb*>(image.scanLine(y));
        const auto row = static_cast<std::size_t>(y) * terrain.columns;
        for (int x = 0; x < width; ++x) {
            const auto index = row + static_cast<std::size_t>(x);
            const double east = height(x + 1 < width ? index + 1 : index);
            const double west = height(x ? index - 1 : index);
            const double south = height(y + 1 < rows ? index + terrain.columns : index);
            const double north = height(y ? index - terrain.columns : index);
            const double dx = (east - west) * slope_scale;
            const double dy = (south - north) * slope_scale;
            const double light = (1 + dx + dy) / std::sqrt(1 + dx * dx + dy * dy);
            const double level = height(index) / range;
            const auto channel = [&](double base, double rise) {
                return static_cast<int>(std::clamp(base + rise * level + 52 * (light - 1), 0.0, 255.0));
            };
            pixels[x] = qRgb(channel(26, 196), channel(97, 149), channel(137, 118));
        }
    }
    return image;
}

QStringList course_recordings(const Installation& game, const std::string& config) {
    const auto directory = course_content_directory(config);
    QStringList paths;
    const auto guide = directory + "replays/guide.dat";
    if (game.files().contains(guide)) paths.append(QString::fromStdString(guide));
    for (const auto* stem : {"replays/replay_", "ai_paths/ai_path_"}) {
        const auto prefix = directory + stem;
        const auto first = paths.size();
        const auto& files = game.files();
        for (auto entry = files.lower_bound(prefix); entry != files.end(); ++entry) {
            std::string_view name = entry->first;
            if (!name.starts_with(prefix)) break;
            name.remove_prefix(prefix.size());
            if (!name.ends_with(".dat")) continue;
            name.remove_suffix(4);
            if (!name.empty() && name.find_first_not_of("0123456789") == std::string_view::npos)
                paths.append(QString::fromStdString(entry->first));
        }
        std::sort(paths.begin() + first, paths.end(), [](const QString& left, const QString& right) {
            return left.size() == right.size() ? left < right : left.size() < right.size();
        });
    }
    return paths;
}

// Installed keys are game-relative. Keep file-picker paths absolute and intact,
// even if a parent folder happens to be named "replays" or "ai_paths".
bool local_file(const QString& path) {
    return !path.isEmpty() && QDir::isAbsolutePath(path);
}

bool replay_file(const QString& path) {
    return local_file(path) || path.contains("/replays/");
}

struct RoutePreview {
    QPolygonF route;
    QString metadata;
};

RoutePreview route_preview(const Trajectory& data, double spacing, bool replay) {
    if (data.points.empty()) throw std::runtime_error("The path contains no samples.");
    RoutePreview result;
    result.route.reserve(static_cast<qsizetype>(data.points.size()));
    // A grid sample is at the centre of its pixel in the relief image.
    for (const auto& point : data.points)
        result.route.append(QPointF(point.x / spacing + 0.5, point.z / spacing + 0.5));
    if (replay) {
        const auto name = data.rider.empty() ? QString("Unnamed rider") :
                          QString::fromStdString(decode_player_text(data.rider)).left(48);
        result.metadata = QString("DAT v5   /   %1 s   /   %2 samples   /   %3 markers   /   ")
            .arg((data.points.size() - 1) / 100.0, 0, 'f', 2).arg(data.points.size()).arg(data.markers.size()) + name;
    }
    return result;
}

Trajectory local_replay(const QString& path) {
    if (!path.endsWith(".dat", Qt::CaseInsensitive) || !QFileInfo(path).isFile())
        throw std::runtime_error("Choose an existing .dat replay file.");
    return read_replay_motion(QFile::encodeName(path).toStdString());
}

class ReliefView final : public QWidget {
public:
    void show_map(QImage image) {
        image_ = std::move(image);
        show_route({});
    }

    void show_route(QPolygonF route) {
        route_ = std::move(route);
        sample_ = 0;
        update();
    }

    void select_sample(int index) {
        sample_ = index;
        update();
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(9, 24, 38));
        if (image_.isNull()) return;
        // Long, narrow courses fit better sideways in a landscape window.
        QSize area = size();
        if ((area.width() > area.height()) != (image_.width() > image_.height())) {
            painter.translate(area.width(), 0);
            painter.rotate(90);
            area.transpose();
        }
        QRect target(QPoint(), image_.size().scaled(area, Qt::KeepAspectRatio));
        target.moveCenter(QRect(QPoint(), area).center());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, image_);
        if (route_.empty() || target.isEmpty()) return;
        painter.setClipRect(target);
        painter.translate(target.topLeft());
        const double scale = static_cast<double>(target.width()) / image_.width();
        painter.scale(scale, static_cast<double>(target.height()) / image_.height());
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#192031"), 4 / scale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(route_);
        painter.setPen(QPen(QColor("#ffac48"), 2 / scale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(route_);
        painter.setPen(QPen(QColor("#192031"), 2 / scale));
        painter.setBrush(Qt::white);
        painter.drawEllipse(route_.at(sample_), 5 / scale, 5 / scale);
    }

    QImage image_;
    QPolygonF route_;
    int sample_ = 0;
};

struct Inspection {
    Catalog catalog;
    CourseDefaults defaults;
    Unlocks unlocks;
    QString revision;
    std::map<std::string, std::string> skeletons;
    QStringList files;
    QString error;
    bool present = false;

    bool complete() const { return present && error.isEmpty() && catalog.missing.empty(); }
};

class Launcher final : public QWidget {
    enum class Location { Open, Migrate, Default, Restore };
    struct PendingLocation {
        fs::path path;
        QString source;
        int language;
        int page;
        bool use_default;
        QString proposed_source;
    };

public:
    explicit Launcher(const fs::path& destination)
        : destination_(destination.empty() ? default_installation() : fs::absolute(destination)) {
        setWindowTitle("Boarder Zone  /  Supreme Snowboarding");
        setAcceptDrops(true);
        setObjectName("launcher");
        setStyleSheet(R"(
            #launcher, #coursePanel, #graphicsPanel, QDialog, QStackedWidget, QTabWidget::pane {
                background: #102437; color: #e5f5ff;
            }
            QLabel, QCheckBox { color: #d5e8f4; }
            QCheckBox:disabled { color: #88a2b5; }
            QLabel#title { color: #70e4df; font-weight: bold; font-style: italic; }
            QLineEdit, QListView, QPlainTextEdit {
                background: #091826; color: #e5f5ff; border: 1px solid #36536b;
                selection-background-color: #166579; selection-color: white; padding: 5px;
            }
            QLineEdit { border-radius: 4px; placeholder-text-color: #a0bbcf; }
            QListView::item { padding: 4px; }
            QListView::item:selected { background: #166579; color: white; }
            QPushButton, QTabBar::tab {
                background: #203e56; color: #e5f5ff; padding: 6px 11px; border: 1px solid #36536b;
            }
            QPushButton { border-radius: 4px; }
            QPushButton:hover, QTabBar::tab:hover { background: #29536d; }
            QPushButton#import:enabled, QTabBar::tab:selected { background: #70e4df; color: #091826; }
            QPushButton:disabled { color: #88a2b5; }
            QPushButton:focus, QLineEdit:focus, QListView:focus { border-color: #ffa956; }
            QTabWidget::pane { border: 1px solid #36536b; }
            QProgressBar { background: #203e56; border: none; }
            QProgressBar::chunk { background: #70e4df; }
        )");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        layout->setSpacing(10);
        auto* heading = new QHBoxLayout;
        auto* title = new QLabel("BOARDER ZONE");
        title->setObjectName("title");
        QFont title_font = font();
        title_font.setPointSizeF(title_font.pointSizeF() * 1.5);
        title->setFont(title_font);
        heading->addWidget(title);
        heading->addWidget(new QLabel("  /  Supreme Snowboarding"));
        heading->addStretch();
        auto* tools = new QMenu(tools_);
        tools->addAction("Original game menus…", this, [this] { run_tool({"--menu"}); });
        tools->addAction("Championship (test)…", this, [this] { run_tool({"--championship"}); });
        tools->addAction("Network Race…", this, [this] { run_tool({"--network-menu"}); });
        tools->addAction("Sound and music…", this, [this] { run_tool({"--sounds"}); });
        tools->addAction("Mod profiles…", this, [this] { run_tool({"--mods"}); });
        tools->addAction("Edit selected course…", this, [this] {
            if (!tracks_->currentItem()) return;
            const auto project = QFileDialog::getExistingDirectory(this, "Choose a separate Studio project directory");
            if (!project.isEmpty()) run_tool({"--studio", tracks_->currentItem()->data(Qt::UserRole).toString(), project});
        });
        tools_->setMenu(tools);
        heading->addWidget(tools_);
        heading->addWidget(verify_);
        layout->addLayout(heading);

        auto* location = new QHBoxLayout;
        destination_path_->setText(QFile::decodeName(destination_.c_str()));
        destination_path_->setReadOnly(true);
        destination_path_->setAcceptDrops(false);
        destination_path_->setAccessibleName("Game data folder");
        location->addWidget(new QLabel("Game data"));
        location->addWidget(destination_path_);
        auto* storage_menu = new QMenu(storage_);
        storage_menu->addAction("Install or migrate to another drive…", this, [this] {
            const auto parent = QFileDialog::getExistingDirectory(this, "Choose a parent folder for BoarderZone/game");
            if (parent.isEmpty()) return;
            change_location(fs::path(QFile::encodeName(parent).toStdString()) / "BoarderZone/game", Location::Migrate);
        });
        storage_menu->addAction("Open existing game folder…", this, [this] {
            const auto path = QFileDialog::getExistingDirectory(this, "Choose the existing game folder");
            if (!path.isEmpty()) change_location(QFile::encodeName(path).toStdString(), Location::Open);
        });
        storage_menu->addAction("Use default location", this, [this] {
            change_location(default_installation(), Location::Default);
        });
        storage_->setMenu(storage_menu);
        location->addWidget(storage_);
        layout->addLayout(location);
        auto* controls = new QHBoxLayout;
        source_->setPlaceholderText("Drop a disc image, archive or game folder here");
        source_->setAccessibleName("Import source");
        source_->setAcceptDrops(false);
        source_->setText(preferences_.value("importSource").toString());
        controls->addWidget(source_);
        controls->addWidget(file_);
        controls->addWidget(folder_);
        disc_language_->setAccessibleName("Disc language");
        disc_language_->setToolTip("For a multilingual disc. Automatic keeps your existing language on repair.");
        disc_language_->addItem("Auto language", QString{});
        for (auto name : {"English", "Finnish", "French", "German"})
            disc_language_->addItem(name, QString::fromLatin1(name));
        controls->addWidget(disc_language_);
        controls->addWidget(import_);
        import_->setObjectName("import");
        layout->addLayout(controls);

        auto* activity = new QHBoxLayout;
        status_->setTextFormat(Qt::PlainText);
        status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        activity->addWidget(status_, 1);
        progress_->setRange(0, 0);
        progress_->setTextVisible(false);
        progress_->setFixedHeight(6);
        activity->addWidget(progress_);
        activity->addWidget(cancel_);
        layout->addLayout(activity);
        errors_->setReadOnly(true);
        errors_->setAccessibleName("Installation report");
        errors_->setFixedHeight(fontMetrics().lineSpacing() * 3 + 18);
        layout->addWidget(errors_);

        auto* welcome = new QLabel(
            "<h2>Add your copy of the game</h2>"
            "<p>Choose an installed game folder, a Windows prefix or an extracted disc.<br>"
            "Or select Setup.exe, data1.cab, an offline installer, ISO, CUE, ZIP or 7z file.</p>"
            "<p>Press <b>Import</b> to copy and check the files. Your source stays untouched.</p>");
        welcome->setAlignment(Qt::AlignCenter);
        welcome->setWordWrap(true);
        pages_->addWidget(welcome);
        pages_->addWidget(tabs_);
        build_catalog();
        layout->addWidget(pages_, 1);

        connect(file_, &QPushButton::clicked, this, [this] {
            select_source(QFileDialog::getOpenFileName(this, "Choose game media", source_directory(),
                "Game media (*.iso *.ISO *.cue *.CUE *.bin *.BIN *.zip *.ZIP *.7z *.7Z *.exe *.EXE *.cab *.CAB);;All files (*)"));
        });
        connect(folder_, &QPushButton::clicked, this, [this] {
            select_source(QFileDialog::getExistingDirectory(this, "Choose game folder or disc", source_directory()));
        });
        connect(source_, &QLineEdit::textChanged, this, [this] { update_import_button(); });
        connect(verify_, &QPushButton::clicked, this, [this] { inspect({}, true); });
        connect(import_, &QPushButton::clicked, this, [this] {
            if (!pending_location_ && present_ && QMessageBox::question(this, "Reimport game data",
                    "Replace the imported game data? The previous managed copy will be kept as a backup.",
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            inspect(QFile::encodeName(source_->text()).toStdString());
        });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            if (!busy_) {
                close_pending_location();
                set_busy(false);
                status_->setText("Storage change cancelled");
                return;
            }
            cancelled_ = true;
            cancel_->setEnabled(false);
            status_->setText("Cancelling import…");
        });

        // Serialize disk access so reimport cannot swap a tree under a terrain read.
        worker_.setMaxThreadCount(1);
        resize(QSize(960, 650).boundedTo(screen()->availableGeometry().size() * 0.9));
        const auto saved = preferences_.value("gameFolder").toString();
        if (destination.empty() && !saved.isEmpty())
            change_location(QFile::encodeName(saved).toStdString(), Location::Restore);
        else
            inspect();
    }

    ~Launcher() override {
        if (viewer_.state() != QProcess::NotRunning) {
            viewer_.disconnect(this);
            viewer_.terminate();
            if (!viewer_.waitForFinished(1500)) viewer_.kill();
        }
        cancelled_ = true;
        worker_.clear();
        worker_.waitForDone();
    }

private:
    void build_catalog() {
        auto* split = new QSplitter;
        split->setChildrenCollapsible(false);
        split->addWidget(tracks_);
        tracks_->setAccessibleName("Courses");
        auto* preview = new QWidget;
        preview->setObjectName("coursePanel");
        auto* panel = new QVBoxLayout(preview);
        preview_title_->setTextFormat(Qt::PlainText);
        preview_title_->setWordWrap(true);
        panel->addWidget(preview_title_);
        relief_->setAccessibleName("Terrain relief");
        panel->addWidget(relief_, 1);
        relief_->setMinimumHeight(110);
        auto* files = new QHBoxLayout;
        auto* legend = new QLabel("Lighter = higher");
        legend->setWordWrap(true);
        files->addWidget(legend, 1);
        files->addWidget(add_replays_);
        files->addWidget(remove_replay_);
        files->addWidget(export_video_);
        panel->addLayout(files);
        add_replays_->setToolTip("Select one or more original or native v5 DATs for this course. DATs have no course ID.");
        remove_replay_->setToolTip("Forget this local replay for this course. The file will not be deleted.");
        export_video_->setToolTip("FFmpeg: silent, lossless MKV from the current sample at the selected speed. "
                                  "Use a new file and allow plenty of disk space.");
        connect(add_replays_, &QPushButton::clicked, this, &Launcher::add_replays);
        connect(remove_replay_, &QPushButton::clicked, this, &Launcher::remove_replay);
        connect(export_video_, &QPushButton::clicked, this, &Launcher::export_video);
        auto* overlay = new QHBoxLayout;
        recordings_->setAccessibleName("Course overlay");
        for (auto* list : {recordings_, comparison_}) {
            list->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            list->setMinimumContentsLength(10);
        }
        connect(comparison_, &QComboBox::currentIndexChanged, this, &Launcher::update_course_note);
        overlay->addWidget(recordings_, 1);
        play_->setMinimumWidth(play_->fontMetrics().horizontalAdvance("Play route") + 28);
        overlay->addWidget(play_);
        speed_->setAccessibleName("Replay speed");
        for (const auto rate : {0.25, 0.5, 1.0, 2.0, 4.0})
            speed_->addItem(QString::number(rate) + "×", rate);
        speed_->setCurrentIndex(2);
        overlay->addWidget(speed_);
        panel->addLayout(overlay);
        auto* timeline = new QHBoxLayout;
        scrubber_->setAccessibleName("Path sample");
        timeline->addWidget(scrubber_, 1);
        timeline->addWidget(sample_number_);
        panel->addLayout(timeline);
        auto* actors = new QHBoxLayout;
        course_rider_->setChecked(preferences_.value("courseRider", true).toBool());
        course_rider_->setToolTip("Choose the rider and board on Characters. R toggles riders in the course viewer.");
        comparison_->setAccessibleName("Comparison recording");
        actors->addWidget(course_rider_);
        actors->addWidget(comparison_, 1);
        panel->addLayout(actors);
        course_note_->setTextFormat(Qt::PlainText);
        course_note_->setWordWrap(true);
        course_note_->hide();
        panel->addWidget(course_note_);
        course_rider_->hide();
        comparison_->hide();

        auto* equipment = new QHBoxLayout;
        race_rider_->setAccessibleName("Race rider");
        race_board_->setAccessibleName("Race board");
        equipment->addWidget(new QLabel("Rider"));
        equipment->addWidget(race_rider_, 1);
        equipment->addWidget(new QLabel("Board"));
        equipment->addWidget(race_board_, 1);
        equipment->addWidget(goofy_);
        panel->addLayout(equipment);

        auto* ride_options = new QHBoxLayout;
        race_ghost_->setToolTip("Race the course record. Pick up to five ghosts, or uncheck them all.");
        guide_->setToolTip("Follow the recorded line in Practice, Time trial, Big Air or Halfpipe.");
        arcade_->setToolTip("Single downhill race against computer riders, without championship points.");
        ride_options->addWidget(arcade_);
        connect(arcade_, &QCheckBox::toggled, this, [this](bool checked) {
            if (checked) race_ghost_->setChecked(false);
            update_ghost_count();
        });
        ride_options->addWidget(race_ghost_);
        ride_options->addWidget(guide_);
        local_records_->setToolTip("Keep results outside the installation and race the local record.");
        local_records_->setChecked(preferences_.value("localRecords", true).toBool());
        auto* standings = new QHBoxLayout;
        standings->addWidget(local_records_);
        standings->addWidget(records_);
        standings->addStretch();
        connect(records_, &QPushButton::clicked, this, [this] { show_records(); });
        connect(local_records_, &QCheckBox::toggled, this, [this](bool enabled) {
            preferences_.setValue("localRecords", enabled);
            update_ghost_count();
        });
        ride_options->addStretch();
        panel->addLayout(ride_options);
        panel->addLayout(standings);
        race_ghost_->hide();
        guide_->hide();

        auto* picker = new QWidget;
        picker->setObjectName("trialGhosts");
        auto* choices = new QHBoxLayout(picker);
        choices->setContentsMargins(0, 0, 0, 0);
        choices->addWidget(new QLabel("Ghosts"));
        for (std::size_t slot = 0; slot < ghosts_.size(); ++slot) {
            auto* box = ghosts_[slot].box;
            box->setText(QString::number(slot));
            box->setAccessibleName(QString("Ghost %1").arg(slot));
            choices->addWidget(box);
            connect(box, &QCheckBox::toggled, this, &Launcher::update_ghost_count);
        }
        local_ghosts_->setMenu(local_ghost_menu_);
        local_ghost_menu_->setToolTipsVisible(true);
        local_ghosts_->setToolTip("Choose up to five local replays for this course.");
        choices->addWidget(local_ghosts_);
        choices->addWidget(select_all_ghosts_);
        choices->addStretch();
        panel->addWidget(picker);
        picker->hide();
        connect(race_ghost_, &QCheckBox::toggled, picker, &QWidget::setVisible);
        connect(race_ghost_, &QCheckBox::toggled, this, [this](bool checked) {
            if (checked) arcade_->setChecked(false);
            guide_->setChecked(false);
            guide_->setVisible(checked && has_guide_);
            for (const auto& ghost : ghosts_)
                ghost.box->setChecked(checked && ghost.row >= 0 && ghost.row == recordings_->currentIndex());
            for (auto* action : local_ghost_menu_->actions())
                action->setChecked(checked && action->data() == recordings_->currentData());
            update_ghost_count();
        });
        connect(select_all_ghosts_, &QPushButton::clicked, this, [this] {
            for (const auto& ghost : ghosts_)
                if (ghost.row >= 0) ghost.box->setChecked(true);
            for (auto* action : local_ghost_menu_->actions()) action->setChecked(true);
            update_ghost_count();
        });
        auto* scene_bar = new QHBoxLayout;
        weather_->setAccessibleName("Course weather");
        weather_->addItems({"Sunset", "Day", "Cloudy", "Night"});
        scene_bar->addWidget(weather_);
        scene_bar->addWidget(open_viewer_, 1);
        scene_bar->addWidget(race_, 1);
        panel->addLayout(scene_bar);
        connect(open_viewer_, &QPushButton::clicked, this, [this] { open_course(false); });
        connect(race_, &QPushButton::clicked, this, [this] { open_course(true); });
        connect(&viewer_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) viewer_closed(viewer_.errorString());
        });
        connect(&viewer_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            auto messages = QString::fromUtf8(viewer_.readAllStandardError()).trimmed();
            if (code || status != QProcess::NormalExit) messages.prepend("Tool failed. ");
            viewer_closed(messages, code == 0 && status == QProcess::NormalExit);
        });
        connect(play_, &QPushButton::clicked, this, [this] {
            if (playback_.isActive()) pause_replay();
            else {
                if (scrubber_->value() == scrubber_->maximum()) scrubber_->setValue(0);
                start_replay();
            }
        });
        connect(speed_, &QComboBox::currentIndexChanged, this, [this] {
            if (playback_.isActive()) start_replay();
        });
        connect(scrubber_, &QSlider::actionTriggered, this, &Launcher::pause_replay);
        connect(scrubber_, &QSlider::sliderPressed, this, &Launcher::pause_replay);
        connect(&playback_, &QTimer::timeout, this, [this] {
            const auto elapsed = std::chrono::steady_clock::now() - playback_start_;
            const int sample = replay_sample(first_sample_, scrubber_->maximum(), elapsed, speed_->currentData().toDouble());
            scrubber_->setValue(sample);
            if (sample == scrubber_->maximum()) pause_replay();
        });
        connect(tabs_, &QTabWidget::currentChanged, this, &Launcher::pause_replay);
        connect(recordings_, &QComboBox::currentIndexChanged, this, [this] { choose_recording(); });
        connect(scrubber_, &QSlider::valueChanged, this, [this](int index) {
            relief_->select_sample(index);
            sample_number_->setText(QString("%1 / %2").arg(index + 1).arg(scrubber_->maximum() + 1));
        });
        recording_error_->setTextFormat(Qt::PlainText);
        recording_error_->setWordWrap(true);
        panel->addWidget(recording_error_);
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(preview);
        split->addWidget(scroll);
        split->setStretchFactor(1, 1);
        tabs_->addTab(split, "Tracks");
        auto* riders = new QWidget;
        auto* rider_panel = new QVBoxLayout(riders);
        rider_panel->addWidget(characters_, 1);
        auto* rider_bar = new QHBoxLayout;
        clips_->setAccessibleName("Animation clip");
        rider_boards_->setAccessibleName("Animation board");
        rider_bar->addWidget(clips_, 1);
        rider_bar->addWidget(rider_boards_);
        rider_bar->addWidget(show_rider_);
        rider_panel->addLayout(rider_bar);
        auto* animation_help = new QLabel("Drag to rotate, scroll to zoom. Space pauses. Left / Right step by 10 ms. "
                                          "Replay blends show authored motion before leg or stance corrections.");
        animation_help->setWordWrap(true);
        rider_panel->addWidget(animation_help);
        connect(characters_, &QListWidget::currentRowChanged, this, [this] {
            select_character();
            update_course_rider();
        });
        connect(rider_boards_, &QComboBox::currentIndexChanged, this, [this] { update_course_rider(); });
        connect(show_rider_, &QPushButton::clicked, this, [this] {
            const auto* character = characters_->currentItem();
            if (!character || clips_->currentIndex() < 0 || rider_boards_->currentIndex() < 0) return;
            QStringList options{"--view-rider", character->data(Qt::UserRole).toString(),
                                clips_->currentData().toString(), rider_boards_->currentData().toString()};
            graphics_->append_rider_arguments(options);
            if (clips_->currentData().toString().endsWith(".dat")) {
                options << "--seconds" << QString::number(scrubber_->value() / 100.0, 'f', 2)
                        << "--speed" << QString::number(speed_->currentData().toDouble()) << "--paused";
            }
            run_tool(options);
        });
        tabs_->addTab(riders, "Characters");
        tabs_->addTab(boards_, "Boards");
        connect(tracks_, &QListWidget::currentRowChanged, this, [this] { preview_course(); });

        auto* resources = new QWidget;
        auto* list = new QVBoxLayout(resources);
        auto* filter = new QLineEdit;
        filter->setPlaceholderText("Filter resource paths");
        filter->setAccessibleName("Filter resource paths");
        filter->setAcceptDrops(false);
        auto* matches = new QSortFilterProxyModel(resources);
        matches->setSourceModel(files_);
        matches->setFilterCaseSensitivity(Qt::CaseInsensitive);
        auto* paths = new QListView;
        paths->setEditTriggers(QAbstractItemView::NoEditTriggers);
        paths->setModel(matches);
        paths->setTextElideMode(Qt::ElideNone);
        paths->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        connect(filter, &QLineEdit::textChanged, matches, &QSortFilterProxyModel::setFilterFixedString);
        connect(files_, &QStringListModel::modelReset, filter, &QLineEdit::clear);
        list->addWidget(filter);
        list->addWidget(paths);
        tabs_->addTab(resources, "Resources");
        tabs_->addTab(missing_, "Missing");
        tabs_->addTab(graphics_, "3D settings");
    }

    void viewer_closed(const QString& messages, bool success = false) {
        set_busy(false);
        const int movie = viewer_.arguments().indexOf("--export-video");
        if (movie >= 0) {
            recording_error_->setVisible(success);
            if (success) recording_error_->setText("Video saved: " + viewer_.arguments().at(movie + 1));
        }
        if (viewer_.arguments().contains("--menu")) graphics_->refresh();
        if (viewer_.arguments().contains("--championship") && installation_) {
            try {
                const auto unlocks = menu_unlocks(*installation_, destination_);
                if (unlocks != unlocks_) {
                    const auto player = race_rider_->currentData(), board = race_board_->currentData();
                    configure_racing(inspect_installation(*installation_), unlocks, player, board);
                    update_course_rider();
                }
            } catch (const std::exception& error) {
                errors_->setPlainText(QString::fromUtf8(error.what()));
                errors_->show();
            }
        }
        if (!messages.isEmpty()) {
            errors_->setPlainText(messages);
            errors_->show();
        }
    }

    void configure_racing(const Catalog& catalog, const Unlocks& unlocks,
                          const QVariant& player, const QVariant& board) {
        unlocks_ = unlocks;
        populate_equipment(*race_rider_, *race_board_, catalog, unlocks_);
        const auto select = [](QComboBox* choices, const QVariant& wanted) {
            const int index = choices->findData(wanted);
            if (index >= 0) choices->setCurrentIndex(index);
        };
        select(race_rider_, player);
        select(race_board_, board);
        for (int row = 0; row < tracks_->count(); ++row) {
            auto* item = tracks_->item(row);
            const auto path = item->data(Qt::UserRole).toString();
            const auto config = path.toStdString();
            const bool unlocked = course_unlocked(unlocks_, config);
            item->setData(Qt::UserRole + 1, unlocked);
            auto label = display_name(path.section('/', 2, 2)) + "   /   " + display_name(path.section('/', -2, -2));
            if (!unlocked) label += course_mode(config) == CourseMode::Preview ? " (preview)" : " (locked)";
            item->setText(label);
        }
    }

    void update_course_rider() {
        const auto* player = characters_->currentItem();
        const bool available = player && !player->data(Qt::UserRole + 1).toString().isEmpty() &&
                               rider_boards_->currentIndex() >= 0;
        course_rider_->setEnabled(available);
        const auto* track = tracks_->currentItem();
        const bool unlocked = track && track->data(Qt::UserRole + 1).toBool();
        race_->setEnabled(ready_ && unlocked && race_rider_->currentIndex() >= 0 && race_board_->currentIndex() >= 0);
        race_->setToolTip(!unlocked && course_mode_ == CourseMode::Downhill
            ? "Locked difficulty. Earn promotion in Championship. The 3D preview remains available."
            : "Arrows to ride, Shift to edge, Ctrl to jump, Alt for tricks, Space to pause, Backspace to recover, R to restart.");
        if (available) {
            const auto name = display_name(player->data(Qt::UserRole).toString().section('/', -2, -2));
            course_rider_->setText("Show " + name + " / " + rider_boards_->currentText());
        } else {
            course_rider_->setText("Choose a rider on Characters");
        }
    }

    void configure_time_trial(const QString& recording) {
        if (course_mode_ != CourseMode::Downhill) return;
        const bool local = local_file(recording);
        local_ghosts_->setVisible(local);
        if (local) {
            for (auto& ghost : ghosts_) {
                ghost.row = -1;
                ghost.box->hide();
            }
            for (int row = 1; row < recordings_->count(); ++row) {
                const auto path = recordings_->itemData(row).toString();
                if (!local_file(path) || recordings_->itemData(row, unavailable_role).toBool()) continue;
                auto* action = local_ghost_menu_->addAction(recordings_->itemText(row).replace("&", "&&"));
                action->setData(path);
                action->setToolTip(path.toHtmlEscaped());
                action->setCheckable(true);
                connect(action, &QAction::triggered, this, &Launcher::update_ghost_count);
            }
            race_ghost_->show();
            return;
        }
        const auto prefix = recording.left(recording.lastIndexOf('/') + 1) + "replay_";
        for (std::size_t slot = 0; slot < ghosts_.size(); ++slot) {
            auto& ghost = ghosts_[slot];
            ghost.row = recordings_->findData(prefix + QString::number(slot) + ".dat");
            ghost.box->setVisible(ghost.row >= 0);
            ghost.box->setToolTip("Include this replay in the time trial.");
            if (ghost.row == recordings_->currentIndex()) race_ghost_->show();
        }
    }

    void update_ghost_count() {
        int count = 0;
        int available = 0;
        for (const auto& ghost : ghosts_) {
            if (ghost.row >= 0) ++available;
            if (ghost.box->isChecked()) ++count;
        }
        if (!local_ghost_menu_->isEmpty()) {
            const auto actions = local_ghost_menu_->actions();
            available = static_cast<int>(actions.size());
            for (auto* action : actions)
                if (action->isChecked()) ++count;
            for (auto* action : actions)
                action->setEnabled(action->isChecked() || count < static_cast<int>(ghosts_.size()));
            local_ghosts_->setText(QString("Local &ghosts (%1/%2)").arg(count).arg(ghosts_.size()));
        }
        select_all_ghosts_->setVisible(available <= static_cast<int>(ghosts_.size()));
        select_all_ghosts_->setEnabled(count < available);
        const bool ranked = arcade_->isChecked() || race_ghost_->isChecked() ||
                            course_mode_ == CourseMode::BigAir || course_mode_ == CourseMode::Halfpipe;
        local_records_->setVisible(ranked);
        records_->setVisible(ranked || course_mode_ == CourseMode::Downhill);
        if (arcade_->isChecked()) race_->setText("Arcade race (test)");
        else if (course_mode_ == CourseMode::Practice) race_->setText("Practice (test)");
        else if (course_mode_ == CourseMode::Halfpipe) race_->setText("Halfpipe (test)");
        else if (course_mode_ == CourseMode::BigAir) race_->setText("Big Air (test)");
        else if (!count) race_->setText(race_ghost_->isChecked() ? "Race record (test)" : "Ride solo (test)");
        else if (count == 1) race_->setText("Race ghost (test)");
        else race_->setText(QString("Race %1 ghosts (test)").arg(count));
    }

    void offer_recorded_pose() {
        const auto recording = recordings_->currentData().toString();
        if (!local_file(recording) && recording.contains("/replays/"))
            clips_->insertItem(0, "Replay blend: " + recording.section('/', -1), recording);
    }

    void select_character() {
        clips_->clear();
        show_rider_->setEnabled(false);
        const auto* character = characters_->currentItem();
        if (!character) return;
        const auto skeleton = character->data(Qt::UserRole + 1).toString();
        if (skeleton.isEmpty()) return;
        const auto directory = skeleton.left(skeleton.lastIndexOf('/') + 1);
        for (const auto& file : files_->stringList()) {
            if (!file.startsWith(directory) || !file.endsWith(".skl")) continue;
            clips_->addItem(display_name(file.section('/', -1).chopped(4)), file);
        }
        offer_recorded_pose();
        const int default_clip = clips_->findData(skeleton);
        if (default_clip >= 0) clips_->setCurrentIndex(default_clip);
        show_rider_->setEnabled(ready_ && clips_->count() && rider_boards_->count());
    }

    void run_tool(QStringList arguments) {
        if (busy_ || !ready_ || pending_location_) return;
        if (arguments.contains("--menu")) {
            graphics_->save();
            preferences_.sync();
            if (preferences_.status() != QSettings::NoError) {
                QMessageBox::warning(this, "Game menus", "Could not save graphics and menu settings.");
                return;
            }
        }
        arguments.prepend(QFile::decodeName(destination_.c_str()));
        arguments.prepend("--game-dir");
        errors_->hide();
        set_busy(true);
        const bool movie = arguments.contains("--export-video");
        progress_->setVisible(movie);
        if (movie) {
            recording_error_->setText("Exporting a lossless video with FFmpeg…");
            recording_error_->show();
        }
        viewer_.setStandardOutputFile(QProcess::nullDevice());
        viewer_.start(QCoreApplication::applicationFilePath(), arguments);
    }

    fs::path record_folder() const { return default_installation().parent_path() / "records"; }

    void show_records() {
        if (busy_ || !tracks_->currentItem() || !installation_) return;
        try {
            const auto config = tracks_->currentItem()->data(Qt::UserRole).toString().toStdString();
            const RecordBook book(*installation_, config, record_folder());
            const auto report = book.summary();
            QDialog window(this);
            window.setWindowTitle("Course records");
            window.resize(580, 420);
            auto* layout = new QVBoxLayout(&window);
            layout->addWidget(new QLabel(report.at("revision") == 0 ? "Installed records" : "Local standings"));
            auto* list = new QListWidget;
            layout->addWidget(list);
            for (const auto& row : report.at("records")) {
                const auto value = row.contains("times") ?
                    QString::number(row.at("times")[2].get<float>(), 'f', 2) + " s" :
                    QString::number(row.at("total").get<float>(), 'f', 2) + " pts";
                const auto field = [&](const char* key) {
                    return QString::fromStdString(row.at(key).get_ref<const std::string&>());
                };
                QString line = QString("%1.   ").arg(list->count() + 1) + field("rider") +
                               "   " + value + "   " + field("light") + "   " + field("date");
                if (row.contains("slot")) line += QString("   Ghost %1").arg(row.at("slot").get<int>());
                list->addItem(line);
            }
            if (!list->count()) list->addItem("No recorded finishes yet");
            window.exec();
        } catch (const std::exception& error) {
            errors_->setPlainText(QString::fromUtf8(error.what()));
            errors_->show();
        }
    }

    void export_video() {
        pause_replay();
        auto file = QFileDialog::getSaveFileName(this, "Export from current sample — new lossless video", {},
            "Matroska video (*.mkv)", nullptr, QFileDialog::DontResolveSymlinks | QFileDialog::DontConfirmOverwrite);
        if (file.isEmpty()) return;
        if (!file.endsWith(".mkv", Qt::CaseInsensitive)) file += ".mkv";
        if (QFileInfo::exists(file)) {
            QMessageBox::warning(this, "Export video", "Choose a new .mkv file. Existing files cannot be replaced.");
            return;
        }
        open_course(false, file);
    }

    void open_course(bool live, const QString& video = {}) {
        const auto* item = tracks_->currentItem();
        if (!item || busy_ || (live && !race_->isEnabled())) return;
        preferences_.setValue("weather", weather_->currentText());
        QStringList args{live ? "--play-course" : "--view-course", item->data(Qt::UserRole).toString(),
                         "--weather", weather_->currentText().toLower()};
        const auto recording = recordings_->currentData().toString();
        const bool replay = !live && replay_file(recording);
        graphics_->save();
        graphics_->append_course_arguments(args, live, replay);
        if (live && graphics_->record_ride()) {
            const auto path = QFileDialog::getSaveFileName(this, "Save completed ride to a new replay file", {},
                                                            "Boarder Zone replay (*.dat)", nullptr,
                                                            QFileDialog::DontResolveSymlinks);
            if (path.isEmpty()) return;
            args << "--record-replay" << path;
        }
        if (live && local_records_->isVisible() && local_records_->isChecked()) {
            args << "--record-book" << QFile::decodeName(record_folder().c_str());
        }
        if (live && arcade_->isChecked()) args << "--arcade";
        if (live && guide_->isChecked()) args << "--guide";
        if (live && race_ghost_->isChecked()) {
            args << "--time-attack";
            if (local_file(recording)) {
                for (auto* action : local_ghost_menu_->actions())
                    if (action->isChecked()) args << "--compare-local" << action->data().toString();
            } else {
                for (const auto& ghost : ghosts_)
                    if (ghost.box->isChecked()) args << "--compare" << recordings_->itemData(ghost.row).toString();
            }
        }
        if (live) {
            const auto player = race_rider_->currentData().toString();
            const auto board = race_board_->currentData().toString();
            preferences_.setValue("racePlayer", player);
            preferences_.setValue("raceBoard", board);
            preferences_.setValue("goofy", goofy_->isChecked());
            if (goofy_->isChecked()) args << "--goofy";
            args << "--rider" << player << board;
        } else if (replay && course_rider_->isChecked() && course_rider_->isEnabled()) {
            const auto player = characters_->currentItem()->data(Qt::UserRole).toString();
            const auto board = rider_boards_->currentData().toString();
            preferences_.setValue("coursePlayer", player);
            preferences_.setValue("courseBoard", board);
            args << "--rider" << player << board;
        }
        if (replay) {
            args << (local_file(recording) ? "--local-replay" : "--recording") << recording
                 << "--sample" << QString::number(scrubber_->value());
            preferences_.setValue("courseRider", course_rider_->isChecked());
            const auto other = comparison_->currentData().toString();
            if (!other.isEmpty()) args << (local_file(other) ? "--compare-local" : "--compare") << other;
            args << "--speed" << QString::number(speed_->currentData().toDouble());
            if (!video.isEmpty()) args << "--export-video" << video;
            else if (!playback_.isActive()) args << "--paused";
        }
        run_tool(args);
    }

    void start_replay() {
        first_sample_ = scrubber_->value();
        playback_start_ = std::chrono::steady_clock::now();
        play_->setText("Pause");
        playback_.start(10);
    }

    void pause_replay() {
        playback_.stop();
        play_->setText("Play route");
    }

    void clear_overlay() {
        pause_replay();
        race_ghost_->setChecked(false);
        race_ghost_->hide();
        local_ghost_menu_->clear();
        export_video_->setEnabled(false);
        remove_replay_->setEnabled(false);
        play_->hide();
        speed_->hide();
        scrubber_->hide();
        sample_number_->hide();
        recording_error_->hide();
        relief_->show_route({});
    }

    void remember_location(bool use_default) {
        default_after_restore_failure_ = false;
        if (use_default) preferences_.remove("gameFolder");
        else preferences_.setValue("gameFolder", destination_path_->text());
    }

    void change_location(const fs::path& path, Location action) {
        const auto next = fs::absolute(path);
        std::error_code equivalent_error;
        if (next == destination_ || fs::equivalent(next, destination_, equivalent_error)) {
            if (action == Location::Restore) inspect();
            else if (action == Location::Default && ready_) remember_location(true);
            return;
        }
        set_busy(true);
        errors_->hide();
        status_->setText("Checking selected game data folder…");
        worker_.start([this, next, action] {
            Inspection result;
            std::unique_ptr<Installation> candidate;
            bool prepare = false;
            try {
                const bool exists = fs::symlink_status(next).type() != fs::file_type::not_found;
                prepare = !exists && (action == Location::Migrate || action == Location::Default);
                if (action == Location::Migrate && exists)
                    result.error = "The destination already exists. Open it separately or choose a new location.";
                else if (!prepare)
                    result = read_inspection(next, true, candidate);
            } catch (const std::exception& exception) {
                result.error = QString::fromUtf8(exception.what());
            }
            if (result.complete()) installation_ = std::move(candidate);
            QMetaObject::invokeMethod(this, [this, next, action, prepare, result = std::move(result)] {
                if (prepare) {
                    prepare_location(next, action);
                } else if (result.complete()) {
                    set_location(next);
                    if (action != Location::Restore) remember_location(action == Location::Default);
                    show_inspection(result, false, true);
                } else if (action == Location::Restore) {
                    // An unplugged drive must not become a new installation on the underlying filesystem.
                    default_after_restore_failure_ = true;
                    inspect();
                } else {
                    set_busy(false);
                    status_->setText("Could not open the selected game data folder.");
                    auto reason = result.error;
                    if (reason.isEmpty())
                        reason = result.catalog.missing.empty() ? QString("No game data found.")
                            : "Missing required game file: " + QString::fromStdString(result.catalog.missing.front());
                    errors_->setPlainText(QFile::decodeName(next.c_str()) + '\n' + reason);
                    errors_->show();
                }
            });
        });
    }

    void set_location(const fs::path& path) {
        destination_ = path;
        destination_path_->setText(QFile::decodeName(path.c_str()));
    }

    void prepare_location(const fs::path& path, Location action) {
        const auto proposed = action == Location::Migrate && ready_ ? QFile::decodeName(destination_.c_str()) : QString{};
        pending_location_.emplace(path, source_->text(), disc_language_->currentIndex(), pages_->currentIndex(),
                                  action == Location::Default, proposed);
        destination_path_->setText(QFile::decodeName(path.c_str()));
        if (!proposed.isEmpty()) {
            select_source(proposed);
            disc_language_->setCurrentIndex(0);
        }
        pages_->setCurrentIndex(0);
        set_busy(false);
        status_->setText(proposed.isEmpty() ? "Select a source to install at the new location."
                                            : "Import to copy the current game to the new location.");
    }

    void close_pending_location() {
        const auto previous = std::move(*pending_location_);
        pending_location_.reset();
        destination_path_->setText(QFile::decodeName(destination_.c_str()));
        source_->setText(previous.source);
        disc_language_->setCurrentIndex(previous.language);
        pages_->setCurrentIndex(previous.page);
    }

    QString source_directory() const {
        if (source_->text().isEmpty()) return {};
        const QFileInfo source(source_->text());
        return source.isDir() ? source.absoluteFilePath() : source.absolutePath();
    }

    void update_import_button() {
        import_->setEnabled(!busy_ && !source_->text().isEmpty());
    }

    void select_source(const QString& path) {
        if (path.isEmpty()) return;
        source_->setText(path);
        import_->setFocus();
    }

    static QString dropped_path(const QDropEvent* event) {
        const auto urls = event->mimeData()->urls();
        if (urls.size() != 1 || !urls.front().isLocalFile() || !urls.front().host().isEmpty()
            || !event->possibleActions().testFlag(Qt::CopyAction)) return {};
        return urls.front().toLocalFile();
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (!busy_ && !dropped_path(event).isEmpty()) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }

    void dropEvent(QDropEvent* event) override {
        const auto path = dropped_path(event);
        if (busy_ || path.isEmpty()) return;
        select_source(path);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

    void set_busy(bool busy, bool importing = false) {
        if (busy) pause_replay();
        busy_ = busy;
        source_->setEnabled(!busy);
        file_->setEnabled(!busy);
        folder_->setEnabled(!busy);
        storage_->setEnabled(!busy && !pending_location_);
        disc_language_->setEnabled(!busy);
        verify_->setEnabled(!busy && !pending_location_);
        tools_->setEnabled(!busy && ready_ && !pending_location_);
        tabs_->setEnabled(!busy && !pending_location_);
        progress_->setVisible(busy);
        const bool can_cancel = importing || (!busy && pending_location_);
        cancel_->setVisible(can_cancel);
        cancel_->setEnabled(can_cancel);
        import_->setText(!pending_location_ && present_ ? "&Reimport" : "&Import");
        update_import_button();
    }

    void inspect(fs::path source = {}, bool verify = false) {
        const bool importing = !source.empty();
        const bool switching = pending_location_.has_value();
        const auto target = switching ? pending_location_->path : destination_;
        const auto language = disc_language_->currentData().toString().toStdString();
        const bool migration_source = switching && !pending_location_->proposed_source.isEmpty() &&
                                      source_->text() == pending_location_->proposed_source;
        cancelled_ = false;
        set_busy(true, importing);
        errors_->hide();
        status_->setText(importing ? "Preparing import…" : "Checking game data…");
        worker_.start([this, source = std::move(source), target, verify, language, switching, migration_source]() mutable {
            QString saved_source;
            if (!source.empty()) {
                bool stopped = false;
                try {
                    source = fs::absolute(source);
                    if (cancelled_) {
                        stopped = true;
                        throw std::runtime_error("Import cancelled");
                    }
                    if (switching && fs::symlink_status(target).type() != fs::file_type::not_found)
                        throw std::runtime_error("The destination already exists. Open it separately or choose a new location.");
                    import_source(source, target, language, stopped);
                } catch (const std::exception& exception) {
                    QMetaObject::invokeMethod(this, [this, error = QString::fromUtf8(exception.what()), stopped] {
                        import_failed(error, stopped);
                    });
                    return;
                }
                if (!migration_source) saved_source = QFile::decodeName(source.c_str());
                QMetaObject::invokeMethod(this, [this] {
                    set_busy(true);
                    status_->setText("Checking imported game data…");
                });
            }
            std::unique_ptr<Installation> candidate;
            auto result = read_inspection(target, verify, candidate);
            if (!switching || result.complete()) installation_ = std::move(candidate);
            QMetaObject::invokeMethod(this, [this, result = std::move(result), target, imported = !source.empty(),
                                             verify, saved_source = std::move(saved_source)] {
                if (pending_location_) {
                    const bool use_default = pending_location_->use_default;
                    close_pending_location();
                    if (!result.complete()) {
                        auto reason = result.error;
                        if (reason.isEmpty()) reason = "The new game folder is incomplete.";
                        import_failed(reason, false);
                        return;
                    }
                    set_location(target);
                    remember_location(use_default);
                }
                if (imported && result.complete()) {
                    if (default_after_restore_failure_) remember_location(true);
                    if (!saved_source.isEmpty()) {
                        preferences_.setValue("importSource", saved_source);
                        source_->setText(saved_source);
                    }
                }
                show_inspection(result, imported, verify);
            });
        });
    }

    static Inspection read_inspection(const fs::path& path, bool verify, std::unique_ptr<Installation>& installation) {
        Inspection result;
        try {
            result.present = fs::exists(path) && !fs::is_empty(path);
            if (!result.present) return result;
            installation = std::make_unique<Installation>(path);
            result.catalog = inspect_installation(*installation);
            result.revision = QString::fromStdString(data_revision(*installation));
            if (result.catalog.missing.empty()) {
                if (verify) verify_installation(*installation);
                result.defaults = read_course_defaults(*installation);
                result.unlocks = menu_unlocks(*installation, path);
            }
            const auto roster = "data/characters/player_types.txt";
            if (installation->files().contains(roster)) {
                std::map<std::string, std::string> skeleton_by_rig;
                for (const auto& player : read_settings(installation->require(roster))) {
                    if (player.name != "player") continue;
                    const auto& fields = player.children;
                    const auto key = resource_key(text(fields, "player_config_file"));
                    const auto rig = resource_key(text(fields, "bone_config_file"));
                    if (!installation->files().contains(rig)) continue;
                    auto [entry, added] = skeleton_by_rig.try_emplace(rig);
                    if (added) {
                        const auto settings = read_settings(installation->require(rig));
                        entry->second = resource_key(text(block(settings, "bone_config"), "def_skl"));
                    }
                    result.skeletons.emplace(key, entry->second);
                }
            }
            result.files.reserve(static_cast<qsizetype>(installation->files().size()));
            for (const auto& entry : installation->files())
                result.files.append(QString::fromStdString(entry.first));
        } catch (const std::exception& exception) {
            result.error = QString::fromUtf8(exception.what());
        }
        return result;
    }

    void import_failed(const QString& error, bool stopped) {
        if (pending_location_) close_pending_location();
        set_busy(false);
        status_->setText(stopped ? "Import cancelled" : "Import failed — check the source and try again.");
        if (!stopped) {
            errors_->setPlainText(error);
            errors_->show();
        }
    }

    void import_source(const fs::path& source, const fs::path& target, std::string_view language, bool& stopped) {
        using Clock = std::chrono::steady_clock;
        Clock::time_point next_update{};
        import_game(source, target, [&](std::string_view message, std::uintmax_t bytes) {
            if (cancelled_) {
                stopped = true;
                return false;
            }
            const auto now = Clock::now();
            if (now >= next_update) {
                next_update = now + std::chrono::milliseconds(75);
                const auto text = QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()));
                QMetaObject::invokeMethod(this, [this, text, bytes] {
                    if (!cancelled_) status_->setText(file_size(bytes) + "   /   " + text);
                });
            }
            return true;
        }, language);
    }

    static void populate_assets(QListWidget* list, const std::vector<std::string>& entries) {
        list->clear();
        for (const auto& entry : entries) {
            const auto path = QString::fromStdString(entry);
            list->addItem(display_name(path.section('/', -2, -2)) + "     /     " + path);
            list->item(list->count() - 1)->setData(Qt::UserRole, path);
        }
    }

    void show_inspection(const Inspection& result, bool imported, bool verified) {
        ++preview_request_;
        present_ = result.present;
        ready_ = result.complete();
        set_busy(false);
        const auto& catalog = result.catalog;
        files_->setStringList(result.files);
        populate_assets(characters_, catalog.characters);
        populate_assets(boards_, catalog.boards);
        rider_boards_->clear();
        for (const auto& entry : catalog.boards) {
            const auto path = QString::fromStdString(entry);
            rider_boards_->addItem(display_name(path.section('/', -2, -2)), path);
        }
        const int selected_board = rider_boards_->findData(preferences_.value("courseBoard"));
        if (selected_board >= 0) rider_boards_->setCurrentIndex(selected_board);
        const auto selected_player = preferences_.value("coursePlayer", "data/characters/akiko/plrcnf.txt").toString();
        int selected_character = 0;
        for (int row = 0; row < characters_->count(); ++row) {
            auto* character = characters_->item(row);
            if (character->data(Qt::UserRole).toString() == selected_player) selected_character = row;
            const auto skeleton = result.skeletons.find(character->data(Qt::UserRole).toString().toStdString());
            if (skeleton != result.skeletons.end())
                character->setData(Qt::UserRole + 1, QString::fromStdString(skeleton->second));
        }
        characters_->setCurrentRow(selected_character);
        update_course_rider();
        missing_->clear();
        for (const auto& name : catalog.missing) missing_->addItem("Required   /   " + QString::fromStdString(name));
        for (const auto& name : catalog.missing_disc_media)
            missing_->addItem("Optional disc media   /   " + QString::fromStdString(name));
        tracks_->clear();
        int selected = -1;
        const auto preferred = default_course(result.defaults);
        for (const auto& track : catalog.tracks) {
            if (course_unlocked(result.unlocks, track) && (track == preferred ||
                (selected < 0 && course_mode(track) == CourseMode::Downhill))) selected = tracks_->count();
            const auto path = QString::fromStdString(track);
            auto* item = new QListWidgetItem(tracks_);
            item->setData(Qt::UserRole, path);
            item->setToolTip(path);
        }
        configure_racing(catalog, result.unlocks, preferences_.value("racePlayer", preferences_.value("coursePlayer")),
                         preferences_.value("raceBoard", preferences_.value("courseBoard")));
        weather_->setCurrentText(preferences_.value("weather", display_name(QString::fromStdString(result.defaults.weather))).toString());
        goofy_->setChecked(preferences_.value("goofy", result.defaults.goofy).toBool());
        tabs_->setTabText(0, QString("Tracks  %1").arg(tracks_->count()));
        tabs_->setTabText(1, QString("Characters  %1").arg(characters_->count()));
        tabs_->setTabText(2, QString("Boards  %1").arg(boards_->count()));
        tabs_->setTabText(3, QString("Resources  %1").arg(result.files.size()));
        tabs_->setTabText(4, QString("Missing  %1").arg(missing_->count()));
        tabs_->setTabVisible(4, missing_->count() > 0);
        tabs_->setCurrentIndex(catalog.missing.empty() ? 0 : 4);
        pages_->setCurrentWidget(result.files.empty() && !missing_->count() ? pages_->widget(0) : tabs_);
        tracks_->setCurrentRow(std::max(0, selected));
        if (!tracks_->count()) preview_course();
        if (!result.error.isEmpty()) {
            status_->setText(verified ? "Verification failed — see the report below."
                                      : "Could not inspect the game data folder.");
            errors_->setPlainText(result.error);
            errors_->show();
        } else if (!present_) {
            status_->setText("No game data found in this folder.");
        } else {
            QString prefix;
            if (!catalog.missing.empty()) prefix = "Incomplete — see Missing   /   ";
            else if (imported) prefix = "Imported   /   ";
            else if (verified) prefix = "Verified   /   ";
            status_->setText(prefix + QString::fromStdString(catalog.edition) + "   /   " + result.revision
                             + "   /   " + QString::fromStdString(catalog.language) + "   /   " + file_size(catalog.bytes));
        }
    }

    QString local_replays_key() const {
        return "localReplays/" + tracks_->currentItem()->data(Qt::UserRole).toString();
    }

    void save_local_list() {
        QStringList paths;
        for (int row = 1; row < recordings_->count(); ++row) {
            const auto path = recordings_->itemData(row).toString();
            if (local_file(path)) paths.append(path);
        }
        preferences_.setValue(local_replays_key(), paths);
        preferences_.sync();
        if (preferences_.status() != QSettings::NoError)
            QMessageBox::warning(this, "Local replays", "Could not save the list of replay files for this course.");
    }

    void append_local(const QString& path) {
        if (!local_file(path) || recordings_->findData(path) >= 0) return;
        const QFileInfo file(path);
        const auto label = "Local: " + file.fileName() + "   /   " + file.absolutePath();
        recordings_->addItem(label, path);
        recordings_->setItemData(recordings_->count() - 1, path.toHtmlEscaped(), Qt::ToolTipRole);
    }

    void remove_replay() {
        const int row = recordings_->currentIndex();
        recordings_->setCurrentIndex(0);
        recordings_->removeItem(row);
        save_local_list();
    }

    void add_replays() {
        const auto files = QFileDialog::getOpenFileNames(this,
            "Add replays to " + tracks_->currentItem()->text() + " — DATs have no course ID", {},
            "Boarder Zone replays (*.dat *.DAT);;All files (*)");
        if (files.isEmpty()) return;
        cancelled_ = false;
        set_busy(true);
        errors_->hide();
        worker_.start([this, files, spacing = spacing_] {
            QStringList accepted, rejected;
            RoutePreview first;
            for (const auto& path : files) {
                if (cancelled_) return;
                try {
                    const auto data = local_replay(path);
                    if (accepted.isEmpty()) first = route_preview(data, spacing, true);
                    accepted.append(path);
                } catch (const std::exception& error) {
                    const auto reason = QString::fromUtf8(error.what());
                    rejected.append(reason.startsWith(path) ? reason : path + ": " + reason);
                }
            }
            QMetaObject::invokeMethod(this, [this, accepted, rejected, first = std::move(first)]() mutable {
                set_busy(false);
                if (!accepted.isEmpty()) {
                    for (const auto& path : accepted) {
                        append_local(path);
                        recordings_->setItemData(recordings_->findData(path), false, unavailable_role);
                    }
                    save_local_list();
                    // The worker already read the primary route. Don't enqueue a second disk read.
                    const QSignalBlocker block(recordings_);
                    recordings_->setCurrentIndex(recordings_->findData(accepted.front()));
                    choose_recording(std::move(first));
                }
                if (!rejected.isEmpty()) {
                    errors_->setPlainText("Skipped files. Choose original or native v5 .dat replays, not AI paths.\n" +
                                          rejected.join('\n'));
                    errors_->show();
                }
            });
        });
    }

    void preview_course() {
        recordings_->clear();
        recordings_->hide();
        add_replays_->setEnabled(false);
        clear_overlay();
        const auto request = ++preview_request_;
        relief_->show_map({});
        const auto* item = tracks_->currentItem();
        const auto path = item ? item->data(Qt::UserRole).toString().toStdString() : std::string{};
        course_mode_ = course_mode(path);
        arcade_->setChecked(false);
        arcade_->setVisible(course_mode_ == CourseMode::Downhill);
        has_guide_ = false;
        guide_->setChecked(false);
        guide_->hide();
        update_course_rider();
        update_ghost_count();
        open_viewer_->setEnabled(false);
        if (!item) {
            preview_title_->setText("No track selected");
            return;
        }
        preview_title_->setText("Reading terrain…");
        worker_.start([this, path, request] {
            if (request != preview_request_) return;
            QImage image;
            QString caption;
            QStringList recordings;
            double spacing = 0;
            try {
                const auto terrain = read_terrain(*installation_, path);
                if (request != preview_request_) return;
                image = shaded_relief(terrain);
                spacing = terrain.spacing;
                recordings = course_recordings(*installation_, path);
                caption = QString("%1 × %2 samples   /   Grid spacing %3")
                    .arg(terrain.columns).arg(terrain.rows).arg(terrain.spacing);
            } catch (const std::exception& exception) {
                caption = "Terrain unavailable: " + QString::fromUtf8(exception.what());
            }
            QMetaObject::invokeMethod(this, [this, request, image, caption, recordings, spacing] {
                if (request != preview_request_) return;
                terrain_caption_ = caption;
                preview_title_->setText(caption);
                relief_->show_map(image);
                if (image.isNull()) return;
                add_replays_->setEnabled(true);
                spacing_ = spacing;
                recordings_->addItem("Terrain only");
                for (const auto& recording : recordings) {
                    if (recording.endsWith("/replays/guide.dat")) has_guide_ = true;
                    const auto stem = recording.section('/', -1).section('.', 0, 0);
                    recordings_->addItem(display_name(stem).replace("Ai Path", "AI path"), recording);
                }
                for (const auto& path : preferences_.value(local_replays_key()).toStringList()) append_local(path);
                guide_->setVisible(has_guide_ && course_mode_ != CourseMode::Preview && course_mode_ != CourseMode::Downhill);
                recordings_->show();
            });
        });
    }

    void update_course_note() {
        const auto primary = recordings_->currentData().toString();
        const auto other = comparison_->currentData().toString();
        recordings_->setToolTip(primary.toHtmlEscaped());
        comparison_->setToolTip(other.toHtmlEscaped());
        const bool local = local_file(primary) || local_file(other);
        course_note_->setVisible(local);
        if (local)
            course_note_->setText("Local DATs have no course ID. Check the selected course: " +
                                  tracks_->currentItem()->text());
    }

    void choose_recording(RoutePreview preview = {}) {
        const auto request = ++preview_request_;
        clear_overlay();
        course_rider_->hide();
        comparison_->hide();
        comparison_->clear();
        update_course_note();
        if (clips_->count() && clips_->itemData(0).toString().endsWith(".dat")) clips_->removeItem(0);
        offer_recorded_pose();
        preview_title_->setText(terrain_caption_);
        open_viewer_->setEnabled(ready_ && recordings_->currentIndex() == 0);
        const auto file = recordings_->currentData().toString();
        if (file.isEmpty()) return;
        remove_replay_->setEnabled(local_file(file));
        if (!preview.route.empty()) {
            show_recording(std::move(preview));
            return;
        }
        worker_.start([this, request, file, spacing = spacing_] {
            if (request != preview_request_) return;
            RoutePreview preview;
            QString error;
            try {
                if (local_file(file)) {
                    preview = route_preview(local_replay(file), spacing, true);
                } else {
                    const auto& path = installation_->require(file.toStdString());
                    const bool replay = replay_file(file);
                    const auto data = replay ? read_trajectory_data(path) : read_ai_path(path, false);
                    preview = route_preview(data, spacing, replay);
                }
            } catch (const std::exception& exception) {
                error = QString::fromUtf8(exception.what());
            }
            QMetaObject::invokeMethod(this, [this, request, preview = std::move(preview), error]() mutable {
                if (request != preview_request_) return;
                recordings_->setItemData(recordings_->currentIndex(), !error.isEmpty(), unavailable_role);
                if (!error.isEmpty()) {
                    recording_error_->setText(local_file(recordings_->currentData().toString()) ?
                        error + "\nRemove this entry and add a valid v5 .dat replay." : error);
                    recording_error_->show();
                    return;
                }
                show_recording(std::move(preview));
            });
        });
    }

    void show_recording(RoutePreview preview) {
        const int count = static_cast<int>(preview.route.size());
        scrubber_->setRange(0, count - 1);
        scrubber_->setValue(0);
        relief_->show_route(std::move(preview.route));
        sample_number_->setMinimumWidth(sample_number_->fontMetrics().horizontalAdvance(
            QString("%1 / %1").arg(count)));
        sample_number_->setText(QString("1 / %1").arg(count));
        sample_number_->show();
        scrubber_->show();
        if (preview.metadata.isEmpty()) return;

        preview_title_->setText(preview.metadata);
        play_->show();
        speed_->show();
        comparison_->addItem("No comparison");
        for (int row = 1; row < recordings_->count(); ++row) {
            const auto other = recordings_->itemData(row).toString();
            if (row == recordings_->currentIndex() || !replay_file(other) ||
                recordings_->itemData(row, unavailable_role).toBool()) continue;
            comparison_->addItem("Compare: " + recordings_->itemText(row), other);
            comparison_->setItemData(comparison_->count() - 1, other.toHtmlEscaped(), Qt::ToolTipRole);
        }
        course_rider_->show();
        configure_time_trial(recordings_->currentData().toString());
        comparison_->setVisible(comparison_->count() > 1);
        open_viewer_->setEnabled(ready_);
        export_video_->setEnabled(ready_);
    }

    fs::path destination_;
    std::optional<PendingLocation> pending_location_;
    QLineEdit* destination_path_ = new QLineEdit;
    QPushButton* storage_ = new QPushButton("&Storage");
    QComboBox* disc_language_ = new QComboBox;
    QProcess viewer_;
    QSettings preferences_{"boarderzone-native", "viewer"};
    QPushButton* open_viewer_ = new QPushButton("View course in 3D");
    QPushButton* race_ = new QPushButton("Ride solo (test)");
    QComboBox* weather_ = new QComboBox;
    GraphicsEditor* graphics_ = new GraphicsEditor(preferences_, GraphicsEditor::Context::Launcher);
    QThreadPool worker_;
    std::unique_ptr<Installation> installation_; // Accessed only on the serialized worker.
    std::atomic_bool cancelled_ = false;
    std::atomic_uint preview_request_ = 0;
    bool busy_ = false;
    bool present_ = false;
    bool ready_ = false;
    bool default_after_restore_failure_ = false;
    QPushButton* tools_ = new QPushButton("&Tools");
    QComboBox* clips_ = new QComboBox;
    QComboBox* rider_boards_ = new QComboBox;
    QComboBox* race_rider_ = new QComboBox;
    QComboBox* race_board_ = new QComboBox;
    QCheckBox* goofy_ = new QCheckBox("Goofy");
    Unlocks unlocks_;
    QPushButton* show_rider_ = new QPushButton("View animation");
    QPushButton* verify_ = new QPushButton("&Verify");
    QLineEdit* source_ = new QLineEdit;
    QPushButton* file_ = new QPushButton("&File…");
    QPushButton* folder_ = new QPushButton("F&older…");
    QPushButton* import_ = new QPushButton("&Import");
    QPushButton* cancel_ = new QPushButton("&Cancel");
    QProgressBar* progress_ = new QProgressBar;
    QLabel* status_ = new QLabel;
    QPlainTextEdit* errors_ = new QPlainTextEdit;
    QStackedWidget* pages_ = new QStackedWidget;
    QTabWidget* tabs_ = new QTabWidget;
    QListWidget* tracks_ = new QListWidget;
    QLabel* preview_title_ = new QLabel;
    QString terrain_caption_;
    QLabel* course_note_ = new QLabel;
    QPushButton* add_replays_ = new QPushButton("&Add replays…");
    QPushButton* remove_replay_ = new QPushButton("Re&move");
    QPushButton* export_video_ = new QPushButton("&Export video…");
    static constexpr int unavailable_role = Qt::UserRole + 1;
    ReliefView* relief_ = new ReliefView;
    double spacing_ = 0;
    QComboBox* recordings_ = new QComboBox;
    QCheckBox* course_rider_ = new QCheckBox;
    CourseMode course_mode_ = CourseMode::Preview;
    bool has_guide_ = false;
    QCheckBox* guide_ = new QCheckBox("Guide rider");
    QCheckBox* arcade_ = new QCheckBox("Arcade race");
    QCheckBox* local_records_ = new QCheckBox("Local records");
    QPushButton* records_ = new QPushButton("Records…");
    QCheckBox* race_ghost_ = new QCheckBox("Time trial");
    struct GhostChoice {
        QCheckBox* box = new QCheckBox;
        int row = -1;
    };
    std::array<GhostChoice, 5> ghosts_;
    QPushButton* local_ghosts_ = new QPushButton;
    QMenu* local_ghost_menu_ = new QMenu(local_ghosts_);
    QPushButton* select_all_ghosts_ = new QPushButton("Select all");
    QComboBox* comparison_ = new QComboBox;
    QPushButton* play_ = new QPushButton("Play route");
    QComboBox* speed_ = new QComboBox;
    QTimer playback_;
    std::chrono::steady_clock::time_point playback_start_;
    int first_sample_ = 0;
    QSlider* scrubber_ = new QSlider(Qt::Horizontal);
    QLabel* sample_number_ = new QLabel;
    QLabel* recording_error_ = new QLabel;
    QListWidget* characters_ = new QListWidget;
    QListWidget* boards_ = new QListWidget;
    QListWidget* missing_ = new QListWidget;
    QStringListModel* files_ = new QStringListModel(this);
};

} // namespace

int show_launcher(const fs::path& destination, int argc, char** argv) {
    QApplication application(argc, argv);
    QApplication::setApplicationName("boarderzone-native");
    QApplication::setApplicationDisplayName("Boarder Zone");
    install_gamepad_navigation();
    Launcher launcher(destination);
    launcher.show();
    return application.exec();
}

} // namespace boarder
