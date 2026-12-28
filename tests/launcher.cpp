#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "detail_settings.hpp"
#include "graphics_menu.hpp"
#include "installation.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <iostream>

namespace {
QString original;
QString game_directory, picked_replay, saved_replay, stale_replay;
const QString village = "data/levels/village/tracks/easy/resource_config.txt";

QSpinBox* field(QWidget* parent, const QString& label) {
    for (auto* box : parent->findChildren<QSpinBox*>())
        if (box->accessibleName() == label) return box;
    return nullptr;
}

QCheckBox* checkbox(QWidget* parent, const QString& label) {
    for (auto* box : parent->findChildren<QCheckBox*>())
        if (box->text() == label) return box;
    return nullptr;
}

bool check_original_preset(boarder::GraphicsEditor& launcher, QComboBox& detail) {
    if (detail.currentText() != "Installed" || boarder::live_graphics_arguments().contains("--game-detail"))
        return false;
    // The original menu saves while the launcher still displays Installed.
    QSettings settings("boarderzone-native", "viewer");
    boarder::OriginalGraphics custom;
    custom.preset = boarder::GameDetail::custom;
    custom.depth = boarder::TextureDepth::high_color;
    custom.player_trail = false;
    boarder::save_original_graphics(settings, custom);
    settings.sync();
    launcher.save();
    if (detail.currentText() != "Custom" || boarder::read_original_graphics(settings) != custom) return false;
    boarder::ViewOptions view;
    boarder::apply_live_graphics(view);
    if (view.original_graphics != custom || view.tracks != boarder::BoardTracks::persistent || view.powder != true)
        return false;
    // Rider previews use pending launcher edits without saving them.
    detail.setCurrentText("Very High");
    QStringList rider;
    launcher.append_rider_arguments(rider);
    if (rider.value(rider.indexOf("--game-detail") + 1) != "very-high") return false;
    launcher.save();
    QStringList preview;
    launcher.append_course_arguments(preview, false, false);
    if (preview.value(preview.indexOf("--game-detail") + 1) != "very-high") return false;
    // Updating the Custom draft must survive a preset change from the older form.
    custom.player_shadow = true;
    boarder::save_original_graphics(settings, custom);
    detail.setCurrentText("Standard");
    launcher.save();
    const auto standard = boarder::live_graphics_arguments();
    if (standard.value(standard.indexOf("--game-detail") + 1) != "standard") return false;
    detail.setCurrentText("Custom");
    launcher.save();
    const auto live = boarder::live_graphics_arguments();
    return live.contains("--game-detail") &&
           boarder::parse_detail_argument(live.value(live.indexOf("--game-detail") + 1).toStdString()) == custom;
}

bool check_graphics(QWidget* window) {
    boarder::GraphicsEditor* launcher = nullptr;
    for (auto* area : window->findChildren<QScrollArea*>())
        if (auto* editor = dynamic_cast<boarder::GraphicsEditor*>(area)) launcher = editor;
    if (!launcher) return false;
    auto* fov = field(launcher, "Vertical field of view");
    auto* flakes = field(launcher, "Flakes relative to course");
    QComboBox *light_snow = nullptr, *detail = nullptr, *powder = nullptr;
    auto* width = field(launcher, "Window width");
    auto* height = field(launcher, "Window height");
    auto* rays = checkbox(launcher, "Ray-traced shadows");
    auto* bounce = checkbox(launcher, "Snow bounce lighting");
    auto* drift = checkbox(launcher, "Drifting snow (requires crosswind)");
    auto* clouds = checkbox(launcher, "Moving clouds");
    auto* fog = checkbox(launcher, "Mountain fog");
    auto* wind = field(launcher, "Crosswind (units/s)");
    auto* tracks = launcher->findChild<QComboBox*>("boardTracks");
    if (!tracks || tracks->currentText() != "Persistent") return false; // Legacy marks=true.
    if (!drift || !clouds || !fog || !wind) return false;
    QComboBox *preset = nullptr, *filter = nullptr, *aa = nullptr, *visibility = nullptr, *course_fog = nullptr;
    for (auto* box : launcher->findChildren<QComboBox*>()) {
        if (box->accessibleName() == "Graphics preset") preset = box;
        if (box->accessibleName() == "Original graphics preset") detail = box;
        if (box->accessibleName() == "Board spray and landing powder") powder = box;
        if (box->accessibleName() == "Anisotropic filtering") filter = box;
        if (box->accessibleName() == "Anti-aliasing") aa = box;
        if (box->accessibleName() == "Scenery visibility width") visibility = box;
        if (box->accessibleName() == "Course fog") course_fog = box;
        if (box->accessibleName() == "Light falling snow") light_snow = box;
    }
    if (!fov || !width || !height || !preset || !filter || !aa || !rays || !bounce) return false;
    if (!powder || powder->currentText() != "On" || !detail || !check_original_preset(*launcher, *detail)) return false;
    if (!fov->text().startsWith("Original")) return false;
    if (!course_fog || course_fog->currentText() != "Original") return false;
    if (!flakes || flakes->text() != "Original" || !light_snow || light_snow->currentText() != "On") return false;
    flakes->setValue(150);
    course_fog->setCurrentText("On");
     if (!visibility || visibility->currentText() != "Original") return false;
    // Old Enhanced preferences must not silently enable new effects or MSAA.
    if (filter->currentText() != "8×" || aa->currentText() != "Off" || rays->isChecked() || bounce->isChecked())
        return false;
    width->setValue(3440);
    height->setValue(1440);
    for (const auto& choice : boarder::graphics_presets) {
        rays->setChecked(true);
        preset->activated(preset->findText(choice.label));
         if (visibility->currentData().toInt() != choice.quality.visibility_width) return false;
        if (rays->isChecked() || bounce->isChecked() != (choice.key == "cinematic")) return false;
    }
    preset->activated(preset->findText("Cinematic"));
    bounce->click();
    if (preset->currentText() != "Custom") return false;
    bounce->click();
    if (preset->currentText() != "Cinematic") return false;
     visibility->setCurrentText("450");
    if (preset->currentText() != "Custom") return false;
    wind->setValue(-7);
    drift->click();
    fog->click();
    clouds->click();
    if (preset->currentText() != "Custom") return false;
    filter->setCurrentIndex(0);
    if (preset->currentText() != "Custom" || aa->currentText() != "4×") return false;
    fov->setValue(76);
    launcher->save();
    const auto cinematic = boarder::live_graphics_arguments();
    if (!cinematic.contains("--tracks") || cinematic.contains("--original-tracks")) return false;
    if (detail->currentText() != "Custom" || !cinematic.contains("--powder")) return false;
    QStringList persistent_replay;
    launcher->append_course_arguments(persistent_replay, false, true);
    if (!persistent_replay.contains("--tracks") || persistent_replay.contains("--original-tracks")) return false;
    if (!cinematic.contains("--course-fog")) return false;
    if (!cinematic.contains("--snow-bounce") || cinematic.contains("--ray-shadows") || !cinematic.contains("--shadows"))
        return false;
    fov->setValue(68);

    for (auto action : {QDialogButtonBox::Cancel, QDialogButtonBox::Ok}) {
        bool edited = false;
        QTimer::singleShot(0, window, [&] {
            auto* dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            auto* angle = field(dialog, "Vertical field of view");
            auto* menu_tracks = dialog->findChild<QComboBox*>("boardTracks");
            auto* scale = field(dialog, "HUD scale");
            auto* ray_option = checkbox(dialog, "Ray-traced shadows");
            auto* motion = checkbox(dialog, "Reduce menu motion");
            auto* focus = checkbox(dialog, "High-contrast menu focus");
            auto* size = field(dialog, "Game menu size");
            QComboBox *intro = nullptr, *scenery = nullptr, *original_preset = nullptr;
            for (auto* option : dialog->findChildren<QComboBox*>()) {
                if (option->accessibleName() == "Opening movie") intro = option;
                if (option->accessibleName() == "Original graphics preset") original_preset = option;
                if (option->accessibleName() == "Scenery visibility width") scenery = option;
            }
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!angle || angle->value() != 76 || !scale || !scale->isEnabled() || !ray_option ||
                !menu_tracks || menu_tracks->currentText() != "Persistent" ||
                !original_preset || original_preset->currentText() != "Custom" ||
                !scenery || scenery->currentText() != "450" ||
                ray_option->isChecked() || !buttons || !buttons->button(action) || !motion || !focus || !size || !intro) {
                dialog->close();
                return;
            }
            angle->setValue(88);
            original_preset->setCurrentText("Low");
            menu_tracks->setCurrentText("Original");
             scenery->setCurrentText("1200");
            scale->setValue(125);
            size->setValue(75);
            intro->setCurrentText("Skip");
            motion->setChecked(true);
            focus->setChecked(true);
            ray_option->click();
            edited = true;
            buttons->button(action)->click();
        });
        boarder::show_graphics_menu(window);
        if (!edited) return false;
        launcher->refresh();
        if (fov->value() != (action == QDialogButtonBox::Cancel ? 68 : 88)) return false;
        if (detail->currentText() != (action == QDialogButtonBox::Cancel ? "Custom" : "Low")) return false;
        if (tracks->currentText() != (action == QDialogButtonBox::Cancel ? "Persistent" : "Original")) return false;
         if (visibility->currentText() != (action == QDialogButtonBox::Cancel ? "450" : "1200")) return false;
        const auto menu = boarder::menu_presentation();
        if ((menu.intro == boarder::IntroPreference::skip) != (action == QDialogButtonBox::Ok)) return false;
        if (menu.highlight_focus != (action == QDialogButtonBox::Ok) || menu.highlight_focus != menu.reduce_motion ||
            menu.size_percent != (menu.highlight_focus ? 75 : 100)) return false;
        if (rays->isChecked() != (action == QDialogButtonBox::Ok) || !bounce->isChecked()) return false;
    }
    launcher->save();
    QStringList replay;
    launcher->append_course_arguments(replay, false, true);
     if (replay.value(replay.indexOf("--visibility-width") + 1) != "1200") return false;
    if (!replay.contains("--original-tracks") || replay.contains("--tracks") ||
        !replay.contains("--powder") || replay.contains("--hud-scale")) return false;
    if (!replay.contains("--ray-shadows") || !replay.contains("--snow-bounce")) return false;
    if (!replay.contains("--mountain-fog") || !replay.contains("--clouds") || !replay.contains("--drifting-snow") ||
        replay.value(replay.indexOf("--wind") + 1) != "-7") return false;
    QStringList path_preview;
    launcher->append_course_arguments(path_preview, false, false);
    if (path_preview.contains("--tracks") || path_preview.contains("--original-tracks") ||
        path_preview.contains("--powder")) return false;
     if (path_preview.value(path_preview.indexOf("--visibility-width") + 1) != "1200") return false;
    const auto live = boarder::live_graphics_arguments();
    if (live.contains("--weather") || !live.contains("--original-tracks") || live.contains("--tracks") ||
        !live.contains("--powder") ||
        !live.contains("--terrain-occlusion") || !live.contains("--lamp-halos") ||
        !live.contains("--ray-shadows") || !live.contains("--snow-bounce") ||
        !live.contains("--hud-scale") || live.value(live.indexOf("--hud-scale") + 1) != "1.25" ||
        !live.contains("--fov") || live.value(live.indexOf("--fov") + 1) != "88") return false;

    boarder::ViewOptions network;
    network.weather = "day";
    boarder::apply_live_graphics(network);
    const auto& quality = network.quality;
    if (network.tracks != boarder::BoardTracks::original || network.powder != true ||
        network.original_graphics.preset != boarder::GameDetail::low ||
        replay.value(replay.indexOf("--game-detail") + 1) != "low") return false;
    if (quality.visibility_width != 1200 || live.value(live.indexOf("--visibility-width") + 1) != "1200") return false;
    if (network.width != 3440 || network.height != 1440 || quality.samples != 4 || quality.anisotropy != 1 ||
        quality.light_snow != true || !quality.shadows || !quality.clear_replay_camera || !quality.smooth_rider ||
        !quality.smooth_camera || !quality.terrain_occlusion || !quality.lamp_halos ||
        !quality.ray_shadows || !quality.snow_bounce ||
        !quality.drifting_snow || !quality.mountain_fog || !quality.clouds || network.wind != -7 ||
        !live.contains("--light-snow") || !replay.contains("--smooth-rider")) return false;
    preset->activated(preset->findText("Classic"));
    launcher->save();
    const auto classic = boarder::live_graphics_arguments();
    if (classic.value(classic.indexOf("--visibility-width") + 1) != "original") return false;
    boarder::apply_live_graphics(network);
    if (network.vertical_fov != 88 || network.tracks != boarder::BoardTracks::original) return false;
    tracks->setCurrentText("Off");
    powder->setCurrentText("Off");
    if (network.course_fog != true) return false;
    if (network.snow_density != 150 || network.quality.light_snow.has_value() ||
        classic.value(classic.indexOf("--snow-density") + 1) != "150") return false;
    light_snow->setCurrentText("Off");
    flakes->setValue(25);
    flakes->stepDown();
    course_fog->setCurrentText("Off");
    launcher->save();
    boarder::apply_live_graphics(network);
    const auto off = boarder::live_graphics_arguments();
    if (network.tracks != boarder::BoardTracks::off || off.contains("--tracks") || off.contains("--original-tracks") ||
        !off.contains("--no-tracks") || network.powder != false || !off.contains("--no-powder") || off.contains("--powder"))
        return false;
    QStringList static_preview;
    launcher->append_course_arguments(static_preview, false, false);
    if (static_preview.contains("--no-tracks") || static_preview.contains("--no-powder")) return false;
    if (network.course_fog != false || !off.contains("--no-course-fog")) return false;
    if (network.snow_density != 0 || network.quality.light_snow != false || !off.contains("--no-light-snow")) return false;
    tracks->setCurrentText("Game settings");
    powder->setCurrentText("Game settings");
    detail->setCurrentText("Installed");
    launcher->save();
    const auto inherited = boarder::live_graphics_arguments();
    boarder::apply_live_graphics(network);
    if (network.tracks || network.powder || network.original_graphics.preset != boarder::GameDetail::installed ||
        inherited.contains("--game-detail") || inherited.contains("--no-tracks") || inherited.contains("--tracks") ||
        inherited.contains("--original-tracks") || inherited.contains("--no-powder") || inherited.contains("--powder"))
        return false;
    powder->setCurrentText("On");
    tracks->setCurrentText("Persistent");
    light_snow->setCurrentText("Original");
    course_fog->setCurrentText("Original");
    fov->setValue(20);
    fov->stepDown();
    launcher->save();
    const auto restored = boarder::live_graphics_arguments();
    boarder::apply_live_graphics(network);
    if (!restored.contains("--fov") || restored.value(restored.indexOf("--fov") + 1) != "original") return false;
    if (network.course_fog || restored.contains("--course-fog") || restored.contains("--no-course-fog")) return false;
    if (restored.contains("--light-snow") || restored.contains("--no-light-snow") ||
        restored.value(restored.indexOf("--snow-density") + 1) != "original") return false;
    return boarder::menu_presentation() == boarder::MenuPresentation{75, true, true, boarder::IntroPreference::skip} &&
           network.quality == boarder::GraphicsQuality{} && network.width == 3440 && network.height == 1440 &&
           network.weather == "day" && network.hud && network.hud_scale == 1.25f &&
           network.vertical_fov == boarder::original_vertical_fov &&
           network.tracks == boarder::BoardTracks::persistent && network.powder == true;
}

bool select_course(QWidget* window, const QString& config) {
    for (auto* list : window->findChildren<QListWidget*>()) {
        if (list->accessibleName() != "Courses") continue;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->data(Qt::UserRole).toString() == config) {
                list->setCurrentRow(row);
                return true;
            }
        }
    }
    return false;
}

bool choose_ghosts(QWidget* picker, QCheckBox* trial, QCheckBox* guide, int overlay) {
    if (!picker || picker->isVisible() || guide->isVisible() || guide->isChecked()) return false;
    trial->click();
    if (!guide->isVisible() || guide->isChecked()) return false;
    guide->click();
    if (!guide->isChecked()) return false;
    trial->click();
    if (guide->isVisible() || guide->isChecked()) return false;
    trial->click();
    QPushButton* all = nullptr;
    for (auto* button : picker->findChildren<QPushButton*>())
        if (button->text() == "Select all") all = button;
    auto boxes = picker->findChildren<QCheckBox*>();
    if (!picker->isVisible() || !all || !all->isEnabled() || boxes.size() != 5) return false;
    for (int slot = 0; slot < 5; ++slot) {
        auto* box = boxes.at(slot);
        if (!box->isVisible() || box->text() != QString::number(slot) ||
            box->isChecked() != (slot == overlay) || !box->isEnabled()) return false;
    }
    boxes.at(overlay)->click();
    if (boxes.at(overlay)->isChecked() || !trial->isChecked()) return false;
    all->click();
    if (guide->isChecked()) return false;
    guide->click();
    for (auto* box : boxes)
        if (!box->isChecked()) return false;
    boxes.at(4)->click();
    if (boxes.at(4)->isChecked() || !all->isEnabled()) return false;
    all->click();
    return boxes.at(4)->isChecked() && !all->isEnabled() && guide->isChecked();
}

// Use private copies with the same basename, outside the installation. One
// saved path now contains a real AI route, which the v5 replay reader must reject.
bool prepare_replays() {
    const boarder::Installation game(game_directory.toStdString());
    const auto copy = [&](const char* key, const QString& path) {
        return QFile::copy(QFile::decodeName(game.require(key).c_str()), path);
    };
    if (!copy("data/levels/village/tracks/easy/replays/replay_0.dat", picked_replay) ||
        !copy("data/levels/village/tracks/easy/replays/replay_3.dat", saved_replay) ||
        !copy("data/levels/village/tracks/easy/ai_paths/ai_path_0.dat", stale_replay)) return false;
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("localReplays/" + village, QStringList{saved_replay, stale_replay});
    return true;
}

bool local_ghosts(QWidget* picker, QCheckBox* trial) {
    trial->click();
    auto* menu = picker->findChild<QMenu*>();
    if (!trial->isChecked() || !menu) return false;
    for (auto* box : picker->findChildren<QCheckBox*>())
        if (box->isVisible() || box->isChecked()) return false;
    QAction *picked = nullptr, *saved = nullptr;
    for (auto* option : menu->actions()) {
        const auto file = option->data().toString();
        if (file == picked_replay) picked = option;
        else if (file == saved_replay) saved = option;
        else return false;
    }
    if (!picked || !saved || !picked->isChecked() || saved->isChecked()) return false;
    saved->trigger();
    return picked->isChecked() && saved->isChecked();
}

void drive_launcher() {
    auto* timer = new QTimer(qApp);
    timer->setInterval(25);
    QObject::connect(timer, &QTimer::timeout, [timer, step = 0, attempts = 0, checked_locks = false]() mutable {
        if (++attempts > 1600) {
            std::cerr << "Timed out waiting for launcher stage " << step << '\n';
            QApplication::exit(1);
            return;
        }
        QWidget* window = nullptr;
        for (auto* widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "launcher") window = widget;
        if (!window) return;
        for (auto* error : window->findChildren<QPlainTextEdit*>()) {
            if (error->isVisible() && !error->toPlainText().isEmpty()) {
                std::cerr << error->toPlainText().toStdString() << '\n';
                QApplication::exit(1);
                return;
            }
        }
        QComboBox* recordings = nullptr;
        for (auto* combo : window->findChildren<QComboBox*>())
            if (combo->accessibleName() == "Course overlay") recordings = combo;
        auto* slider = window->findChild<QSlider*>();
        QCheckBox* arcade = nullptr;
        QCheckBox* trial = nullptr;
        QCheckBox* guide = nullptr;
        for (auto* box : window->findChildren<QCheckBox*>()) {
            if (box->text() == "Arcade race") arcade = box;
            if (box->text() == "Time trial") trial = box;
            if (box->text() == "Guide rider") guide = box;
        }
        if (!trial || !guide || !arcade) return;
        if (step == 0) {
            auto* button = window->findChild<QPushButton*>("import");
            if (!button || !recordings || !slider) return;
            for (auto* field : window->findChildren<QLineEdit*>())
                if (field->accessibleName() == "Import source" && !field->isEnabled()) return;
            timer->stop();
            if (!check_graphics(window)) {
                std::cerr << "Graphics changes must survive reopening without changing weather or replay settings\n";
                QApplication::exit(1);
                return;
            }
            timer->start();
            QMimeData data;
            data.setUrls({QUrl::fromLocalFile(original)});
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
            const QPointF drag_position(30, 30);
#else
            const QPoint drag_position(30, 30);
#endif
            QDragEnterEvent enter(drag_position, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(window, &enter);
            QDropEvent drop(QPointF(30, 30), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(window, &drop);
            if (!drop.isAccepted() || !button->isEnabled()) {
                QApplication::exit(1);
                return;
            }
            window->resize(720, 650);
            button->click();
            ++step;
        } else if (step >= 15) {
            if (!recordings->isVisible() || !recordings->isEnabled()) return;
            auto* picker = window->findChild<QWidget*>("trialGhosts");
            QComboBox *comparison = nullptr, *clips = nullptr;
            for (auto* combo : window->findChildren<QComboBox*>()) {
                if (combo->accessibleName() == "Comparison recording") comparison = combo;
                if (combo->accessibleName() == "Animation clip") clips = combo;
            }
            QPushButton *add = nullptr, *remove = nullptr, *video = nullptr;
            for (auto* button : window->findChildren<QPushButton*>()) {
                if (button->text() == "&Add replays…") add = button;
                if (button->text() == "Re&move") remove = button;
                if (button->text() == "&Export video…") video = button;
            }
            if (!picker || !comparison || !clips || !add || !remove || !video) {
                QApplication::exit(1);
                return;
            }
            const int stale = recordings->findData(stale_replay);
            const int saved = recordings->findData(saved_replay);
            const int picked = recordings->findData(picked_replay);
            if (step == 15) {
                if (stale < 1 || saved < 1) {
                    std::cerr << "Saved local overlays must remain manageable after file changes\n";
                    QApplication::exit(1);
                    return;
                }
                recordings->setCurrentIndex(stale);
            } else if (step == 16) {
                const auto prefix = stale_replay + ": ";
                QString rejection;
                for (auto* label : window->findChildren<QLabel*>()) {
                    if (label->isVisible() && label->text().startsWith(prefix)) {
                        rejection = label->text();
                        break;
                    }
                }
                if (rejection.isEmpty()) return;
                if (!rejection.startsWith(prefix + "replay format is no longer supported\n") ||
                    !rejection.contains("Remove this entry and add a valid v5 .dat replay.")) {
                    std::cerr << "Expected the saved AI route to be rejected as a replay: "
                              << rejection.toStdString() << '\n';
                    QApplication::exit(1);
                    return;
                }
                if (video->isEnabled() || slider->isVisible() || trial->isVisible() || !remove->isEnabled()) {
                    std::cerr << "Invalid local DAT offered as a playable replay\n";
                    QApplication::exit(1);
                    return;
                }
                remove->click();
                if (recordings->findData(stale_replay) >= 0 || !QFile::exists(stale_replay)) {
                    std::cerr << "Removing an entry must forget only its path\n";
                    QApplication::exit(1);
                    return;
                }
                timer->stop();
                QTimer::singleShot(0, window, [] {
                    auto* active = QApplication::activeModalWidget();
                    auto* dialog = qobject_cast<QFileDialog*>(active);
                    if (!dialog) {
                        if (active) active->close();
                        return;
                    }
                    dialog->setFocus();
                    dialog->selectFile(picked_replay);
                    static_cast<QDialog*>(dialog)->accept();
                    if (dialog->isVisible()) dialog->reject();
                });
                add->click();
                timer->start();
            } else if (step == 17) {
                if (!slider->isVisible()) return;
                const auto installed = "data/levels/village/tracks/easy/replays/replay_0.dat";
                if (picked < 1 || recordings->currentData().toString() != picked_replay ||
                    slider->maximum() <= 0 || !video->isEnabled() || clips->findData(picked_replay) >= 0 ||
                    comparison->findData(installed) < 1 || comparison->findData(saved_replay) < 1 ||
                    comparison->findData(picked_replay) >= 0 || !local_ghosts(picker, trial)) {
                    std::cerr << "Local overlays must use the chosen file for playback and local-only trials\n";
                    QApplication::exit(1);
                    return;
                }
                recordings->setCurrentIndex(recordings->findData(installed));
            } else if (step == 18) {
                if (!slider->isVisible()) return;
                if (comparison->findData(picked_replay) < 1 || remove->isEnabled() ||
                    trial->isChecked() || !choose_ghosts(picker, trial, guide, 0)) {
                    std::cerr << "Returning to installed recordings must restore the five installed ghosts\n";
                    QApplication::exit(1);
                    return;
                }
                comparison->setCurrentIndex(comparison->findData(picked_replay));
                bool warned = false;
                for (auto* label : window->findChildren<QLabel*>())
                    if (label->isVisible() && label->text().contains("no course ID") &&
                        label->text().contains("Village") && label->text().contains("Easy")) warned = true;
                if (!warned || !select_course(window, "data/levels/practice/tracks/easy/resource_config.txt")) {
                    std::cerr << "A local comparison must identify the selected course and disclose missing course IDs\n";
                    QApplication::exit(1);
                    return;
                }
            } else if (step == 19) {
                if (picked >= 0 || saved >= 0 || !select_course(window, village)) {
                    std::cerr << "Local overlays leaked to another course\n";
                    QApplication::exit(1);
                    return;
                }
            } else {
                if (saved < 1 || picked < 1 || stale >= 0)
                    std::cerr << "Course switch lost local replay additions or removals\n";
                QApplication::exit(saved >= 1 && picked >= 1 && stale < 0 ? 0 : 1);
                return;
            }
            ++step;
        } else if (step == 13 || step == 14) {
            if (!recordings->isVisible() || !recordings->isEnabled()) return;
            const auto title = step == 13 ? "Big Air (test)" : "Halfpipe (test)";
            bool playable = false;
            for (auto* button : window->findChildren<QPushButton*>())
                if (button->text() == title && button->isVisible() && button->isEnabled()) playable = true;
            if (!playable || !guide->isVisible() || guide->isChecked() || trial->isVisible() || arcade->isVisible()) {
                std::cerr << "Trick venue must reset the guide and hide time trials: " << title << '\n';
                QApplication::exit(1);
                return;
            }
            if (step == 14) {
                if (!prepare_replays() || !select_course(window, village)) {
                    std::cerr << "Cannot prepare private local replay fixtures\n";
                    QApplication::exit(1);
                    return;
                }
                ++step;
                return;
            }
            guide->click();
            if (!select_course(window, "data/levels/forest/halfpipe/resource_config.txt")) {
                QApplication::exit(1);
                return;
            }
            ++step;
        } else if (step == 9) {
            if (!recordings->isVisible() || !recordings->isEnabled()) return;
            bool practice = false;
            for (auto* button : window->findChildren<QPushButton*>())
                if (button->text() == "Practice (test)" && button->isVisible() && button->isEnabled()) practice = true;
            const int route = recordings->findData("data/levels/practice/tracks/easy/replays/guide.dat");
            if (!practice || recordings->currentIndex() != 0 || route < 1 || trial->isVisible() ||
                !guide->isVisible() || guide->isChecked()) {
                std::cerr << "Practice must offer a guide without selecting a replay\n";
                QApplication::exit(1);
                return;
            }
            guide->click();
            recordings->setCurrentIndex(route);
            ++step;
        } else if (step % 2 == 1) {
            if (!recordings->isVisible() || !recordings->isEnabled()) return;
            if (!checked_locks) {
                QComboBox* equipment = nullptr;
                QComboBox* preview = nullptr;
                for (auto* combo : window->findChildren<QComboBox*>()) {
                    if (combo->accessibleName() == "Race board") equipment = combo;
                    if (combo->accessibleName() == "Animation board") preview = combo;
                }
                if (!equipment || !preview || equipment->count() != 4 || preview->count() <= equipment->count() ||
                    !select_course(window, "data/levels/village/tracks/hard/resource_config.txt")) {
                    std::cerr << "Fresh import: expected four unlocked boards and unrestricted preview assets\n";
                    QApplication::exit(1);
                    return;
                }
                bool blocked = false;
                for (auto* button : window->findChildren<QPushButton*>())
                    if (button->text() == "Ride solo (test)") blocked = !button->isEnabled();
                if (!blocked || !select_course(window, "data/levels/village/tracks/easy/resource_config.txt")) {
                    std::cerr << "Locked race was playable or Village Easy was unavailable\n";
                    QApplication::exit(1);
                    return;
                }
                checked_locks = true;
                return;
            }
            constexpr const char* overlays[] = {"/replays/replay_0.dat", "/replays/replay_3.dat",
                                                 "/ai_paths/ai_path_0.dat", "/replays/guide.dat"};
            const auto suffix = overlays[step == 11 ? 0 : step / 2];
            for (int index = 1; index < recordings->count(); ++index) {
                const auto file = recordings->itemData(index).toString();
                if (file.contains("/village/tracks/easy/") && file.endsWith(suffix)) {
                    recordings->setCurrentIndex(index);
                    ++step;
                    return;
                }
            }
        } else if (slider->isVisible() && slider->maximum() > 0) {
            if (step == 2) {
                for (auto* button : window->findChildren<QPushButton*>()) {
                    if (button->text() == "Play route" && button->isVisible()) {
                        slider->setValue(slider->maximum() / 2);
                        button->click();
                        return;
                    }
                    if (button->text() == "Pause" && slider->value() > slider->maximum() / 2) {
                        button->click();
                        break;
                    }
                }
                if (slider->value() <= slider->maximum() / 2) return;
            } else slider->setValue(slider->maximum() / 2);
            auto* picker = window->findChild<QWidget*>("trialGhosts");
            const bool numbered = step == 2 || step == 4 || step == 12;
            if (guide->isVisible() != (step == 10) || guide->isChecked() != (step == 10)) {
                std::cerr << "Guide must survive Practice preview changes but reset between courses and trials\n";
                QApplication::exit(1);
                return;
            }
            if (trial->isVisible() != numbered || trial->isChecked() || !picker || picker->isVisible()) {
                std::cerr << "Time trial must reset on overlay changes and hide on AI paths and guides\n";
                QApplication::exit(1);
                return;
            }
            for (auto* box : picker->findChildren<QCheckBox*>()) {
                if (box->isChecked()) {
                    std::cerr << "Ghost selection leaked across overlays\n";
                    QApplication::exit(1);
                    return;
                }
            }
            if (numbered && !choose_ghosts(picker, trial, guide, step == 4 ? 3 : 0)) {
                std::cerr << "Expected the overlay alone by default and five selectable ghosts\n";
                QApplication::exit(1);
                return;
            }
            if (numbered) {
                arcade->click();
                if (!arcade->isVisible() || !arcade->isChecked() || trial->isChecked() ||
                    guide->isChecked() || picker->isVisible()) {
                    std::cerr << "Arcade and trial riders cannot share a starting grid\n";
                    QApplication::exit(1);
                    return;
                }
                trial->click();
                if (arcade->isChecked() || !trial->isChecked()) {
                    std::cerr << "Returning to time trial kept Arcade enabled\n";
                    QApplication::exit(1);
                    return;
                }
            }
            if (step == 4) {
                ++step;
                return;
            }
            if (step == 8 || step == 10) {
                const auto target = step == 8 ? "data/levels/practice/tracks/easy/resource_config.txt"
                                              : "data/levels/village/tracks/easy/resource_config.txt";
                if (!select_course(window, target)) {
                    std::cerr << "Missing course: " << target << '\n';
                    QApplication::exit(1);
                    return;
                }
                ++step;
                return;
            }
            if (step == 12) {
                if (!select_course(window, "data/levels/special/tracks/easy/resource_config.txt")) {
                    std::cerr << "Missing Special course\n";
                    QApplication::exit(1);
                    return;
                }
                for (auto* button : window->findChildren<QPushButton*>()) {
                    if (button->text() == "Ride solo (test)" && !button->isEnabled() &&
                        !trial->isVisible() && !guide->isVisible() && !guide->isChecked()) {
                        if (!select_course(window, "data/levels/alpine/ramp/resource_config.txt")) {
                            QApplication::exit(1);
                            return;
                        }
                        ++step;
                        return;
                    }
                }
                std::cerr << "Special must not enable live riding\n";
                QApplication::exit(1);
                return;
            }
            const auto capture = step == 2 ? "launcher-replay.png" : "launcher-ai.png";
            if (!window->grab().save(capture)) {
                QApplication::exit(1);
                return;
            }
            std::cout << capture << ": " << slider->maximum() + 1 << " samples\n";
            ++step;
        }
    });
    timer->start();
}
Q_COREAPP_STARTUP_FUNCTION(drive_launcher)
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    original = QString::fromLocal8Bit(argv[1]);
    QTemporaryDir destination("launcher-test-XXXXXX");
    if (!destination.isValid()) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, QDir(destination.path()).absolutePath());
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("quality", "Enhanced");
    settings.setValue("marks", true);
    settings.setValue("powder", true);
    settings.setValue("replayHud", false);
    settings.setValue("weather", "Night");
    const QDir root(QDir(destination.path()).absolutePath());
    if (!root.mkdir("replays") || !root.mkdir("ai_paths")) return 1;
    game_directory = root.filePath("Données de jeu");
    picked_replay = root.filePath("replays/Ma descente.DAT");
    saved_replay = root.filePath("ai_paths/Ma descente.DAT");
    stale_replay = root.filePath("replays/stale.dat");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    return boarder::show_launcher(game_directory.toStdString(), argc, argv);
}
