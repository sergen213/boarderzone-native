#include "art_pack.hpp"
#include "art_release.hpp"
#include "diagnostics.hpp"
#include "asset_recovery.hpp"
#include "course_project.hpp"
#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "detail_settings.hpp"
#include "display_modes.hpp"
#include "graphics_menu.hpp"
#include "installation.hpp"
#include "material_audio_editor.hpp"
#include "score_table.hpp"
#include "snapshot.hpp"
#include <QAbstractItemModel>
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
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <iostream>

namespace {
using CourseLaunch = boarder::GraphicsEditor::CourseLaunch;

QString original;
QString game_directory, picked_replay, saved_replay, stale_replay;
QString recorded_replay, exported_replay;
QString storage_root;
QString art_pack_file;
bool download_art = false;
bool cancel_download = false;
bool saw_download_progress = false;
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
    launcher.append_course_arguments(preview, CourseLaunch::Terrain);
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

bool check_camera_preference(boarder::GraphicsEditor& launcher, QComboBox& camera) {
    const auto camera_argument = [](const QStringList& args) {
        const auto index = args.indexOf("--camera");
        return index < 0 ? QString{} : args.value(index + 1);
    };
    const auto selected = [&] {
        boarder::ViewOptions view;
        boarder::apply_live_graphics(view);
        return view.camera;
    };
    const auto arguments = [&](CourseLaunch mode) {
        QStringList args;
        launcher.append_course_arguments(args, mode);
        return args;
    };
    if (selected() || !camera_argument(boarder::live_graphics_arguments()).isEmpty() ||
        camera_argument(arguments(CourseLaunch::Replay)) != "1")
        return false;

    // The existing saved label "Behind 1" is an explicit override, not Original.
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("camera", "Behind 1");
    settings.sync();
    launcher.refresh();
    if (camera.currentText() != "Behind 1" || selected() != 1 ||
        camera_argument(boarder::live_graphics_arguments()) != "1") return false;

    camera.setCurrentText("First person");
    launcher.save();
    const auto course = arguments(CourseLaunch::CourseCameras);
    if (!course.contains("--course-cameras") || course.contains("--camera")) return false;
    const auto ride = arguments(CourseLaunch::Ride);
    const auto replay = arguments(CourseLaunch::Replay);
    const auto terrain = arguments(CourseLaunch::Terrain);
    if (selected() != 4 || camera_argument(boarder::live_graphics_arguments()) != "4" ||
        camera_argument(ride) != "4" || camera_argument(replay) != "4" || camera_argument(terrain) != "1" ||
        ride.contains("--course-cameras") || replay.contains("--course-cameras") || terrain.contains("--course-cameras"))
        return false;

    camera.setCurrentText("Original");
    launcher.save();
    return !selected() && camera_argument(boarder::live_graphics_arguments()).isEmpty() &&
           camera_argument(arguments(CourseLaunch::Replay)) == "1";
}

bool scenery_filters(const QStringList& args, bool trees, bool other) {
    return args.contains("--foliage-mips") == trees && args.contains("--no-foliage-mips") != trees &&
           args.contains("--transparent-mips") == other && args.contains("--no-transparent-mips") != other;
}

bool secondary_rays(const QStringList& args, bool bounce, bool reflections, bool denoise) {
    return args.contains("--ray-bounce") == bounce && args.contains("--no-ray-bounce") != bounce &&
           args.contains("--ray-reflections") == reflections && args.contains("--no-ray-reflections") != reflections &&
           args.contains("--ray-denoise") == denoise && args.contains("--no-ray-denoise") != denoise;
}

bool post_effects(const QStringList& args, bool bloom, bool auto_exposure) {
    return args.contains("--bloom") == bloom && args.contains("--auto-exposure") == auto_exposure;
}

bool check_frame_limit(boarder::GraphicsEditor& launcher, boarder::ViewOptions& view, int fps) {
    const auto matches = [fps](const QStringList& args) {
        const auto index = args.indexOf("--frame-limit");
        if (!fps) return index < 0;
        return index >= 0 && args.value(index + 1).toInt() == fps && args.lastIndexOf("--frame-limit") == index;
    };
    boarder::apply_live_graphics(view);
    if (view.frame_limit_fps != fps || !matches(boarder::live_graphics_arguments())) return false;
    QStringList ride, replay, rider;
    launcher.append_course_arguments(ride, CourseLaunch::Ride);
    launcher.append_course_arguments(replay, CourseLaunch::Replay);
    launcher.append_rider_arguments(rider);
    return matches(ride) && matches(replay) && matches(rider);
}

bool check_default_graphics(QSettings& settings) {
    boarder::ViewOptions live;
    boarder::apply_live_graphics(live);
    const auto args = boarder::live_graphics_arguments();
    if (live.quality != boarder::enhanced_quality || !scenery_filters(args, false, false) ||
        !post_effects(args, false, false) || !args.contains("--wobble-snow") ||
        !args.contains("--snow-glints") || !args.contains("--contact-shadows") ||
        !args.contains("--smooth-normals")) return false;

    settings.setValue("quality", "Classic");
    boarder::apply_live_graphics(live);
    if (live.quality != boarder::GraphicsQuality{}) return false;

    // A Custom selection saved by the current UI has individual keys and no old preset name.
    settings.remove("quality");
    settings.setValue("msaa", 4);
    boarder::apply_live_graphics(live);
    const auto custom = boarder::GraphicsQuality{.samples = 4};
    settings.remove("msaa");
    return live.quality == custom;
}

bool check_resolution_preference(boarder::GraphicsEditor& launcher, QComboBox& resolution) {
    const auto* screen = launcher.screen();
    if (!screen || !resolution.currentText().startsWith("Automatic") ||
        !resolution.currentText().contains("recommended")) return false;
    const auto current = boarder::current_screen_resolution(*screen);
    const int fixed = resolution.findData(current);
    if (fixed < 1) return false;

    const auto matches_size = [](const QStringList& arguments, QSize size) {
        const int width = arguments.indexOf("--width"), height = arguments.indexOf("--height");
        return width >= 0 && height >= 0 && arguments.contains("--size-in-pixels") &&
               arguments.value(width + 1).toInt() == size.width() &&
               arguments.value(height + 1).toInt() == size.height();
    };
    QStringList automatic;
    launcher.append_rider_arguments(automatic);
    if (!matches_size(automatic, current) || !matches_size(boarder::live_graphics_arguments(screen), current))
        return false;

    QSettings settings("boarderzone-native", "viewer");
    resolution.setCurrentIndex(fixed);
    launcher.save();
    settings.sync();
    if (settings.value("windowWidth").toInt() != current.width() ||
        settings.value("windowHeight").toInt() != current.height()) return false;

    resolution.setCurrentIndex(0);
    launcher.save();
    settings.sync();
    if (settings.contains("windowWidth") || settings.contains("windowHeight")) return false;

    // Manually entered sizes from an older install must survive reopening the selector.
    const QSize legacy{3440, 1440};
    settings.setValue("windowWidth", legacy.width());
    settings.setValue("windowHeight", legacy.height());
    settings.sync();
    launcher.refresh();
    if (resolution.currentData().toSize() != legacy ||
        !resolution.currentText().contains("3440 × 1440")) return false;

    QStringList course;
    launcher.append_course_arguments(course, CourseLaunch::Terrain);
    return matches_size(course, legacy);
}

bool check_graphics(QWidget* window) {
    boarder::GraphicsEditor* launcher = nullptr;
    for (auto* area : window->findChildren<QScrollArea*>())
        if (auto* editor = dynamic_cast<boarder::GraphicsEditor*>(area)) launcher = editor;
    if (!launcher) return false;
    auto* fov = field(launcher, "Vertical field of view");
    auto* flakes = field(launcher, "Flakes relative to course");
    QComboBox *light_snow = nullptr, *detail = nullptr, *powder = nullptr;
    auto* resolution = launcher->findChild<QComboBox*>("resolution");
    auto* frame_limit = launcher->findChild<QSpinBox*>("frameLimit");
    if (!frame_limit || !frame_limit->isEnabled() || frame_limit->value() != frame_limit->minimum()) return false;
    auto* foliage = checkbox(launcher, "Filter tree edges");
    auto* transparent = checkbox(launcher, "Filter other transparent scenery");
    auto* rays = checkbox(launcher, "Ray-traced shadows");
    auto* ray_occlusion = checkbox(launcher, "Ray-traced occlusion");
    auto* ray_bounce = checkbox(launcher, "Ray-traced bounce lighting");
    auto* reflections = checkbox(launcher, "Ray-traced reflections");
    auto* denoise = checkbox(launcher, "Denoise bounce lighting and reflections");
    QComboBox* ray_samples = nullptr;
    auto* contact = checkbox(launcher, "Board contact shadows");
    auto* powder_shadows = checkbox(launcher, "Powder cloud shadows");
    auto* bounce = checkbox(launcher, "Snow bounce lighting");
    auto* glints = checkbox(launcher, "Sun glints on snow");
    auto* bloom = checkbox(launcher, "Bloom");
    auto* exposure = checkbox(launcher, "Auto exposure");
    auto* powder_surface = checkbox(launcher, "Wobble FX snow surface");
    auto* smooth_normals = checkbox(launcher, "Smooth surface lighting");
    auto* fine_powder = checkbox(launcher, "Fine powder");
    if (!powder_surface || powder_surface->isChecked() ||
        !fine_powder || fine_powder->isChecked() || fine_powder->isEnabled()) return false;
    auto* lamps = checkbox(launcher, "Course lights");
    auto* halos = checkbox(launcher, "Lamp halos");
    auto* drift = checkbox(launcher, "Drifting snow (requires crosswind)");
    auto* clouds = checkbox(launcher, "Moving clouds");
    auto* fog = checkbox(launcher, "Mountain fog");
    auto* wind = field(launcher, "Crosswind (units/s)");
    auto* tracks = launcher->findChild<QComboBox*>("boardTracks");
    if (!tracks || tracks->currentText() != "Persistent") return false; // Legacy marks=true.
    if (!lamps || !halos || !drift || !clouds || !fog || !wind) return false;
    QComboBox *preset = nullptr, *filter = nullptr, *aa = nullptr, *visibility = nullptr, *course_fog = nullptr, *camera = nullptr;
    for (auto* box : launcher->findChildren<QComboBox*>()) {
        if (box->accessibleName() == "Follow camera") camera = box;
        if (box->accessibleName() == "Graphics preset") preset = box;
        if (box->accessibleName() == "Original graphics preset") detail = box;
        if (box->accessibleName() == "Board spray and landing powder") powder = box;
        if (box->accessibleName() == "Anisotropic filtering") filter = box;
        if (box->accessibleName() == "Anti-aliasing") aa = box;
        if (box->accessibleName() == "Ray samples") ray_samples = box;
        if (box->accessibleName() == "Scenery visibility width") visibility = box;
        if (box->accessibleName() == "Course fog") course_fog = box;
        if (box->accessibleName() == "Light falling snow") light_snow = box;
    }
    if (!fov || !resolution || !preset || !filter || !aa || !rays || !bounce || !glints) return false;
    if (!ray_occlusion || ray_occlusion->isChecked() || !ray_samples || ray_samples->currentData().toInt() != 1)
        return false;
    // An older Enhanced setting does not opt in to newer effects.
    const auto legacy = boarder::live_graphics_arguments();
    if (!ray_bounce || ray_bounce->isChecked() || !reflections || reflections->isChecked() ||
        !denoise || denoise->isChecked() || denoise->isEnabled() ||
        !secondary_rays(legacy, false, false, false)) return false;
    if (!bloom || bloom->isChecked() || !exposure || exposure->isChecked() ||
        !post_effects(legacy, false, false)) return false;
    if (!foliage || foliage->isChecked() || !transparent || transparent->isChecked() ||
        !scenery_filters(legacy, false, false)) return false;
    if (!smooth_normals || smooth_normals->isChecked() || !legacy.contains("--no-smooth-normals") ||
        legacy.contains("--smooth-normals")) return false;
    if (glints->isChecked() || !legacy.contains("--no-snow-glints") || !contact || contact->isChecked() ||
        !legacy.contains("--no-contact-shadows") || !powder_shadows || powder_shadows->isChecked() ||
        !legacy.contains("--no-powder-shadows") || legacy.contains("--powder-shadows") ||
        !legacy.contains("--no-fine-powder") || legacy.contains("--fine-powder")) return false;
    if (!camera || !check_camera_preference(*launcher, *camera)) return false;
    if (!powder || powder->currentText() != "On" || !detail || !check_original_preset(*launcher, *detail)) return false;
    if (!fov->text().startsWith("Original")) return false;
    if (!course_fog || course_fog->currentText() != "Original") return false;
    if (!flakes || flakes->text() != "Original" || !light_snow || light_snow->currentText() != "On") return false;
    if (!visibility || visibility->currentText() != "Original") return false;
    // Old Enhanced settings without a halo preference get authored halos, not new shadows or MSAA.
    if (filter->currentText() != "8×" || aa->currentText() != "Off" ||
        !halos->isChecked() || rays->isChecked() || bounce->isChecked()) return false;
    if (!check_resolution_preference(*launcher, *resolution)) return false;
    flakes->setValue(150);
    course_fog->setCurrentText("On");
    for (const auto& choice : boarder::graphics_presets) {
        rays->setChecked(true);
        ray_occlusion->setChecked(true);
        ray_bounce->setChecked(true);
        reflections->setChecked(true);
        denoise->setChecked(true);
        ray_samples->setCurrentText("8");
        foliage->setChecked(true);
        transparent->setChecked(true);
        bloom->setChecked(true);
        exposure->setChecked(true);
        preset->activated(preset->findText(choice.label));
        if (bloom->isChecked() || exposure->isChecked()) return false;
        if (foliage->isChecked() || transparent->isChecked()) return false;
        if (visibility->currentData().toInt() != choice.quality.visibility_width) return false;
        if (rays->isChecked() || bounce->isChecked() != choice.quality.snow_bounce) return false;
        if (ray_bounce->isChecked() || reflections->isChecked() || denoise->isChecked() || denoise->isEnabled())
            return false;
        if (ray_occlusion->isChecked() || ray_samples->currentData().toInt() != 1 ||
            preset->currentText() != choice.label) return false;
        if (glints->isChecked() != (choice.key == "enhanced" || choice.key == "cinematic")) return false;
        if (powder_shadows->isChecked() != (choice.key == "enhanced" || choice.key == "cinematic")) return false;
        if (fine_powder->isChecked() != (choice.key == "cinematic") ||
            fine_powder->isEnabled() != (choice.key == "enhanced" || choice.key == "cinematic")) return false;
        if (contact->isChecked() != (choice.key == "enhanced" || choice.key == "ultra" || choice.key == "cinematic"))
            return false;
        if (smooth_normals->isChecked() != contact->isChecked()) return false;
    }
    preset->activated(preset->findText("Enhanced"));
    launcher->save();
    launcher->refresh();
    const auto enhanced = boarder::live_graphics_arguments();
    boarder::ViewOptions network;
    network.weather = "day";
    boarder::apply_live_graphics(network);
    if (!network.quality.snow_glints || !network.quality.wobble_snow || !network.quality.contact_shadows ||
        !network.quality.powder_shadows || network.quality.fine_powder ||
        !network.quality.fade_ghosts || !network.quality.deck_clearance) return false;
    if (!enhanced.contains("--contact-shadows") || enhanced.contains("--no-contact-shadows") ||
        !enhanced.contains("--powder-shadows") || enhanced.contains("--no-powder-shadows") ||
        !enhanced.contains("--wobble-snow") || !enhanced.contains("--fade-ghosts") ||
        !enhanced.contains("--deck-clearance") || !network.quality.smooth_normals ||
        !enhanced.contains("--smooth-normals") || enhanced.contains("--no-smooth-normals")) return false;
    for (auto* option : {foliage, transparent, rays, ray_occlusion, ray_bounce, reflections, bloom, exposure,
                         smooth_normals}) {
        option->click();
        if (preset->currentText() != "Custom") return false;
        option->click();
        if (preset->currentText() != "Enhanced") return false;
    }
    ray_samples->setCurrentText("4");
    if (preset->currentText() != "Custom" || rays->isChecked() || ray_occlusion->isChecked()) return false;
    QStringList budget_only;
    launcher->append_course_arguments(budget_only, CourseLaunch::Ride);
    if (budget_only.contains("--ray-shadows") || budget_only.contains("--ray-occlusion") ||
        !secondary_rays(budget_only, false, false, false) ||
        budget_only.value(budget_only.indexOf("--ray-samples") + 1) != "4") return false;
    ray_occlusion->click();
    launcher->save();
    boarder::apply_live_graphics(network);
    const auto sky_only = boarder::live_graphics_arguments();
    if (!network.quality.ray_occlusion || network.quality.ray_shadows || network.quality.ray_samples != 4 ||
        !sky_only.contains("--ray-occlusion") || sky_only.contains("--ray-shadows") ||
        denoise->isEnabled() || !secondary_rays(sky_only, false, false, false) ||
        sky_only.value(sky_only.indexOf("--ray-samples") + 1) != "4") return false;
    ray_occlusion->click();
    bounce->click(); // Ray bounce does not require the raster option.
    ray_bounce->click();
    if (!denoise->isEnabled()) return false;
    denoise->click();
    launcher->save();
    boarder::apply_live_graphics(network);
    const auto indirect = boarder::live_graphics_arguments();
    if (!network.quality.ray_bounce || network.quality.ray_reflections || !network.quality.ray_denoise ||
        network.quality.snow_bounce || network.quality.ray_shadows || network.quality.ray_occlusion ||
        network.quality.ray_samples != 4 || !secondary_rays(indirect, true, false, true) ||
        indirect.contains("--snow-bounce")) return false;
    ray_bounce->click();
    if (denoise->isEnabled() || !denoise->isChecked()) return false;
    ray_bounce->click();
    denoise->click();
    ray_bounce->click();
    bounce->click();
    if (preset->currentText() != "Custom") return false;
    ray_samples->setCurrentText("1");
    if (preset->currentText() != "Enhanced") return false;
    contact->click();
    if (preset->currentText() != "Custom") return false;
    contact->click();
    if (preset->currentText() != "Enhanced") return false;
    powder_shadows->click();
    if (preset->currentText() != "Custom" || !contact->isChecked() || !powder_surface->isChecked() ||
        powder->currentText() != "On") return false;
    powder_shadows->click();
    if (preset->currentText() != "Enhanced") return false;
    powder_surface->click();
    powder->setCurrentText("Off");
    launcher->save();
    launcher->refresh();
    const auto without_powder = boarder::live_graphics_arguments();
    boarder::apply_live_graphics(network);
    if (preset->currentText() != "Custom" || !glints->isChecked() || powder_surface->isChecked() ||
        !contact->isEnabled() || !contact->isChecked() || !network.quality.contact_shadows || network.quality.shadows ||
        network.quality.wobble_snow || network.powder != false || !without_powder.contains("--no-wobble-snow") ||
        !without_powder.contains("--no-powder") || !without_powder.contains("--contact-shadows") ||
        without_powder.contains("--shadows") || !powder_shadows->isEnabled() || !powder_shadows->isChecked() ||
        !network.quality.powder_shadows || !without_powder.contains("--powder-shadows")) return false;
    powder->setCurrentText("On");
    powder_surface->click();
    if (preset->currentText() != "Enhanced" || !enhanced.contains("--smooth-camera") ||
        !enhanced.contains("--snow-bounce") || !enhanced.contains("--terrain-occlusion") ||
        !enhanced.contains("--snow-glints") || enhanced.contains("--no-snow-glints") ||
        !enhanced.contains("--tracks") || enhanced.contains("--ray-shadows")) return false;
    preset->activated(preset->findText("Cinematic"));
    powder->setCurrentText("Off");
    if (fine_powder->isEnabled() || !fine_powder->isChecked()) return false;
    powder->setCurrentText("Game settings");
    if (!fine_powder->isEnabled() || !fine_powder->isChecked()) return false;
    powder->setCurrentText("On");
    powder_surface->click();
    if (fine_powder->isEnabled() || !fine_powder->isChecked()) return false;
    powder_surface->click();
    fine_powder->click();
    if (preset->currentText() != "Custom") return false;
    fine_powder->click();
    if (preset->currentText() != "Cinematic") return false;
    glints->click();
    if (preset->currentText() != "Custom" || !bounce->isChecked()) return false;
    glints->click();
    if (preset->currentText() != "Cinematic") return false;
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
    foliage->click();
    bloom->click();
    reflections->click();
    fov->setValue(76);
    frame_limit->setValue(40);
    launcher->save();
    const auto cinematic = boarder::live_graphics_arguments();
    boarder::apply_live_graphics(network);
    if (!secondary_rays(cinematic, false, true, false) || network.quality.ray_bounce ||
        !network.quality.ray_reflections || network.quality.ray_denoise) return false;
    if (!network.quality.bloom || network.quality.auto_exposure || !post_effects(cinematic, true, false))
        return false;
    if (!network.quality.foliage_mips || network.quality.transparent_mips ||
        !scenery_filters(cinematic, true, false)) return false;
    if (!network.quality.fine_powder || !cinematic.contains("--fine-powder") ||
        cinematic.contains("--no-fine-powder")) return false;
    if (!cinematic.contains("--tracks") || cinematic.contains("--original-tracks")) return false;
    if (detail->currentText() != "Custom" || !cinematic.contains("--powder")) return false;
    QStringList persistent_replay;
    launcher->append_course_arguments(persistent_replay, CourseLaunch::Replay);
    if (!persistent_replay.contains("--tracks") || persistent_replay.contains("--original-tracks") ||
        !persistent_replay.contains("--snow-glints") || persistent_replay.contains("--no-snow-glints") ||
        !persistent_replay.contains("--fine-powder") || persistent_replay.contains("--no-fine-powder")) return false;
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
            auto* menu_limit = dialog->findChild<QSpinBox*>("frameLimit");
            auto* menu_tracks = dialog->findChild<QComboBox*>("boardTracks");
            auto* scale = field(dialog, "HUD scale");
            auto* tree_option = checkbox(dialog, "Filter tree edges");
            auto* other_option = checkbox(dialog, "Filter other transparent scenery");
            auto* ray_option = checkbox(dialog, "Ray-traced shadows");
            auto* sky_option = checkbox(dialog, "Ray-traced occlusion");
            auto* bounce_option = checkbox(dialog, "Ray-traced bounce lighting");
            auto* reflection_option = checkbox(dialog, "Ray-traced reflections");
            auto* denoise_option = checkbox(dialog, "Denoise bounce lighting and reflections");
            QComboBox* budget = nullptr;
            auto* contact_option = checkbox(dialog, "Board contact shadows");
            auto* powder_shadow_option = checkbox(dialog, "Powder cloud shadows");
            auto* fine_powder_option = checkbox(dialog, "Fine powder");
            auto* glint_option = checkbox(dialog, "Sun glints on snow");
            auto* bloom_option = checkbox(dialog, "Bloom");
            auto* exposure_option = checkbox(dialog, "Auto exposure");
            auto* motion = checkbox(dialog, "Reduce menu motion");
            auto* focus = checkbox(dialog, "High-contrast menu focus");
            auto* size = field(dialog, "Game menu size");
            QComboBox *intro = nullptr, *scenery = nullptr, *original_preset = nullptr;
            for (auto* option : dialog->findChildren<QComboBox*>()) {
                if (option->accessibleName() == "Opening movie") intro = option;
                if (option->accessibleName() == "Original graphics preset") original_preset = option;
                if (option->accessibleName() == "Scenery visibility width") scenery = option;
                if (option->accessibleName() == "Ray samples") budget = option;
            }
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!angle || angle->value() != 76 || !scale || !scale->isEnabled() || !ray_option ||
                !menu_limit || !menu_limit->isEnabled() || menu_limit->value() != 40 ||
                !sky_option || sky_option->isChecked() || !budget || budget->currentData().toInt() != 1 ||
                !bounce_option || bounce_option->isChecked() || !reflection_option || !reflection_option->isChecked() ||
                !denoise_option || !denoise_option->isEnabled() || denoise_option->isChecked() ||
                !tree_option || !tree_option->isChecked() || !other_option || other_option->isChecked() ||
                !menu_tracks || menu_tracks->currentText() != "Persistent" ||
                !original_preset || original_preset->currentText() != "Custom" ||
                !scenery || scenery->currentText() != "450" ||
                !contact_option || !contact_option->isChecked() || !glint_option || !glint_option->isChecked() ||
                !bloom_option || !bloom_option->isChecked() || !exposure_option || exposure_option->isChecked() ||
                !powder_shadow_option || !powder_shadow_option->isChecked() ||
                !fine_powder_option || !fine_powder_option->isChecked() || !fine_powder_option->isEnabled() ||
                ray_option->isChecked() || !buttons || !buttons->button(action) || !motion || !focus || !size || !intro) {
                dialog->close();
                return;
            }
            angle->setValue(88);
            menu_limit->setValue(60);
            original_preset->setCurrentText("Low");
            menu_tracks->setCurrentText("Original");
             scenery->setCurrentText("1200");
            scale->setValue(125);
            size->setValue(75);
            intro->setCurrentText("Skip");
            motion->setChecked(true);
            focus->setChecked(true);
            tree_option->click();
            other_option->click();
            ray_option->click();
            sky_option->click();
            bounce_option->click();
            denoise_option->click();
            budget->setCurrentText("8");
            contact_option->click();
            glint_option->click();
            bloom_option->click();
            exposure_option->click();
            powder_shadow_option->click();
            fine_powder_option->click();
            edited = true;
            buttons->button(action)->click();
        });
        boarder::show_graphics_menu(window);
        if (!edited) return false;
        launcher->refresh();
        if (fov->value() != (action == QDialogButtonBox::Cancel ? 68 : 88)) return false;
        const int fps = action == QDialogButtonBox::Cancel ? 40 : 60;
        if (frame_limit->value() != fps || !check_frame_limit(*launcher, network, fps)) return false;
        if (detail->currentText() != (action == QDialogButtonBox::Cancel ? "Custom" : "Low")) return false;
        if (tracks->currentText() != (action == QDialogButtonBox::Cancel ? "Persistent" : "Original")) return false;
         if (visibility->currentText() != (action == QDialogButtonBox::Cancel ? "450" : "1200")) return false;
        const auto menu = boarder::menu_presentation();
        if ((menu.intro == boarder::IntroPreference::skip) != (action == QDialogButtonBox::Ok)) return false;
        if (menu.highlight_focus != (action == QDialogButtonBox::Ok) || menu.highlight_focus != menu.reduce_motion ||
            menu.size_percent != (menu.highlight_focus ? 75 : 100)) return false;
        if (rays->isChecked() != (action == QDialogButtonBox::Ok) || !bounce->isChecked()) return false;
        if (!reflections->isChecked() || ray_bounce->isChecked() != (action == QDialogButtonBox::Ok) ||
            denoise->isChecked() != (action == QDialogButtonBox::Ok)) return false;
        if (ray_occlusion->isChecked() != (action == QDialogButtonBox::Ok) ||
            ray_samples->currentData().toInt() != (action == QDialogButtonBox::Ok ? 8 : 1)) return false;
        if (foliage->isChecked() != (action == QDialogButtonBox::Cancel) ||
            transparent->isChecked() != (action == QDialogButtonBox::Ok) ||
            glints->isChecked() != (action == QDialogButtonBox::Cancel) ||
            bloom->isChecked() != (action == QDialogButtonBox::Cancel) ||
            exposure->isChecked() != (action == QDialogButtonBox::Ok) ||
            contact->isChecked() != (action == QDialogButtonBox::Cancel) ||
            powder_shadows->isChecked() != (action == QDialogButtonBox::Cancel) ||
            fine_powder->isChecked() != (action == QDialogButtonBox::Cancel)) return false;
    }
    const auto saved_glints = QSettings("boarderzone-native", "viewer").value("snowGlints");
    if (!saved_glints.isValid() || saved_glints.toBool()) return false;

    launcher->save();
    QStringList replay;
    launcher->append_course_arguments(replay, CourseLaunch::Replay);
     if (replay.value(replay.indexOf("--visibility-width") + 1) != "1200") return false;
    if (!replay.contains("--original-tracks") || replay.contains("--tracks") ||
        !replay.contains("--powder") || replay.contains("--hud-scale")) return false;
    if (!replay.contains("--ray-shadows") || !replay.contains("--snow-bounce") ||
        !replay.contains("--ray-occlusion") || replay.value(replay.indexOf("--ray-samples") + 1) != "8" ||
        !replay.contains("--no-snow-glints") || replay.contains("--snow-glints") ||
        !replay.contains("--no-contact-shadows") || replay.contains("--contact-shadows") ||
        !replay.contains("--no-powder-shadows") || replay.contains("--powder-shadows") ||
        !replay.contains("--no-fine-powder") || replay.contains("--fine-powder")) return false;
    if (!replay.contains("--mountain-fog") || !replay.contains("--clouds") || !replay.contains("--drifting-snow") ||
        replay.value(replay.indexOf("--wind") + 1) != "-7") return false;
    QStringList path_preview;
    launcher->append_course_arguments(path_preview, CourseLaunch::Terrain);
    if (path_preview.contains("--tracks") || path_preview.contains("--original-tracks") ||
        path_preview.contains("--powder") || path_preview.contains("--fine-powder") ||
        path_preview.contains("--no-fine-powder")) return false;
     if (path_preview.value(path_preview.indexOf("--visibility-width") + 1) != "1200") return false;
    const auto live = boarder::live_graphics_arguments();
    if (!scenery_filters(live, false, true)) return false;
    if (live.contains("--weather") || !live.contains("--original-tracks") || live.contains("--tracks") ||
        !live.contains("--powder") ||
        !live.contains("--terrain-occlusion") || !live.contains("--lamp-halos") ||
        !live.contains("--ray-shadows") || !live.contains("--snow-bounce") ||
        !live.contains("--ray-occlusion") || live.value(live.indexOf("--ray-samples") + 1) != "8" ||
        !live.contains("--no-snow-glints") || live.contains("--snow-glints") ||
        !live.contains("--no-contact-shadows") || live.contains("--contact-shadows") ||
        !live.contains("--hud-scale") || live.value(live.indexOf("--hud-scale") + 1) != "1.25" ||
        !live.contains("--fov") || live.value(live.indexOf("--fov") + 1) != "88") return false;

    boarder::apply_live_graphics(network);
    const auto& quality = network.quality;
    if (!quality.ray_bounce || !quality.ray_reflections || !quality.ray_denoise ||
        !secondary_rays(replay, true, true, true) || !secondary_rays(live, true, true, true)) return false;
    if (quality.bloom || !quality.auto_exposure || !post_effects(replay, false, true) ||
        !post_effects(live, false, true)) return false;
    if (network.tracks != boarder::BoardTracks::original || network.powder != true ||
        network.original_graphics.preset != boarder::GameDetail::low ||
        replay.value(replay.indexOf("--game-detail") + 1) != "low") return false;
    if (quality.visibility_width != 1200 || live.value(live.indexOf("--visibility-width") + 1) != "1200") return false;
    if (network.width != 3440 || network.height != 1440 || quality.samples != 4 || quality.anisotropy != 1 ||
        quality.light_snow != true || !quality.shadows || !quality.clear_replay_camera || !quality.smooth_rider ||
        quality.foliage_mips || !quality.transparent_mips ||
        !quality.smooth_camera || !quality.terrain_occlusion || !quality.lamp_halos ||
        !quality.ray_shadows || !quality.snow_bounce || quality.snow_glints || quality.contact_shadows ||
        !quality.ray_occlusion || quality.ray_samples != 8 ||
        quality.powder_shadows || quality.fine_powder ||
        !quality.drifting_snow || !quality.mountain_fog || !quality.clouds || network.wind != -7 ||
        !live.contains("--light-snow") || !replay.contains("--smooth-rider")) return false;

    // Tree filtering, anisotropy, bloom and wind are pending in the launcher;
    // the other scenery filter, glints and exposure changed in game.
    // Both editors changed MSAA: the game wins on return, the launcher on direct Play.
    QSettings newer("boarderzone-native", "viewer");
    for (bool refresh : {true, false}) {
        const int filtering = refresh ? 4 : 8;
        const int crosswind = refresh ? -6 : -5;
        const bool snow_glints = refresh;
        const int samples = refresh ? 1 : 2;
        filter->setCurrentText(refresh ? "4×" : "8×");
        wind->setValue(crosswind);
        aa->setCurrentText("2×");
        foliage->click();
        bloom->click();
        newer.setValue("autoExposure", !refresh);
        newer.setValue("transparentMips", !refresh);
        newer.setValue("snowGlints", snow_glints);
        newer.setValue("msaa", refresh ? 1 : 4);
        newer.sync();
        if (refresh) {
            launcher->refresh();
            if (!foliage->isChecked() || transparent->isChecked()) return false;
            if (filter->currentText() != "4×" || wind->value() != crosswind ||
                !glints->isChecked() || aa->currentText() != "Off") return false;
        }
        launcher->save();
        boarder::apply_live_graphics(network);
        if (bloom->isChecked() != refresh || exposure->isChecked() != !refresh ||
            network.quality.bloom != refresh || network.quality.auto_exposure != !refresh) return false;
        if (foliage->isChecked() != refresh || transparent->isChecked() != !refresh ||
            network.quality.foliage_mips != refresh || network.quality.transparent_mips != !refresh) return false;
        if (glints->isChecked() != snow_glints || network.quality.snow_glints != snow_glints ||
            network.quality.anisotropy != filtering || network.quality.samples != samples ||
            network.wind != crosswind) return false;
        for (auto mode : {CourseLaunch::Ride, CourseLaunch::Replay, CourseLaunch::Terrain, CourseLaunch::CourseCameras}) {
            QStringList args;
            launcher->append_course_arguments(args, mode);
            if (!scenery_filters(args, refresh, !refresh) || !post_effects(args, refresh, !refresh)) return false;
            if (!args.contains(snow_glints ? "--snow-glints" : "--no-snow-glints") ||
                args.contains(snow_glints ? "--no-snow-glints" : "--snow-glints") ||
                args.value(args.indexOf("--anisotropy") + 1) != QString::number(filtering) ||
                args.value(args.indexOf("--msaa") + 1) != QString::number(samples) ||
                args.value(args.indexOf("--wind") + 1) != QString::number(crosswind)) return false;
        }
    }

    foliage->click();
    bloom->click();
    launcher->save();
    const auto combined = boarder::live_graphics_arguments();
    if (!scenery_filters(combined, true, true) || !post_effects(combined, true, true)) return false;
    preset->activated(preset->findText("Classic"));
    launcher->save();
    const auto classic = boarder::live_graphics_arguments();
    if (!scenery_filters(classic, false, false) || !post_effects(classic, false, false)) return false;
    if (classic.contains("--ray-shadows") || classic.contains("--ray-occlusion") || classic.contains("--ray-samples") ||
        !secondary_rays(classic, false, false, false))
        return false;
    if (classic.value(classic.indexOf("--visibility-width") + 1) != "original" ||
        !classic.contains("--lamp-halos") || classic.contains("--no-lamp-halos")) return false;
    boarder::apply_live_graphics(network);
    if (!network.quality.lamp_halos || network.vertical_fov != 88 ||
        network.tracks != boarder::BoardTracks::original) return false;

    lamps->click();
    launcher->save();
    boarder::apply_live_graphics(network);
    if (network.lamps || !network.quality.lamp_halos ||
        !boarder::live_graphics_arguments().contains("--no-lamps")) return false;
    lamps->click();

    halos->click();
    launcher->save();
    boarder::apply_live_graphics(network);
    const auto without_halos = boarder::live_graphics_arguments();
    QStringList replay_without_halos;
    launcher->append_course_arguments(replay_without_halos, CourseLaunch::Replay);
    if (!network.lamps || network.quality.lamp_halos ||
        !without_halos.contains("--no-lamp-halos") || without_halos.contains("--lamp-halos") ||
        !replay_without_halos.contains("--no-lamp-halos")) return false;
    halos->click();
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
    launcher->append_course_arguments(static_preview, CourseLaunch::Terrain);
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
    frame_limit->setValue(frame_limit->minimum());
    launcher->save();
    if (!check_frame_limit(*launcher, network, 0)) return false;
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

QListWidget* course_list(QWidget* window) {
    for (auto* list : window->findChildren<QListWidget*>())
        if (list->accessibleName() == "Courses") return list;
    return nullptr;
}

bool select_course(QWidget* window, const QString& config) {
    auto* list = course_list(window);
    if (!list) return false;
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->data(Qt::UserRole).toString() == config) {
            list->setCurrentRow(row);
            return true;
        }
    }
    return false;
}

bool click_visible(QPushButton* button) {
    if (!button || !button->isVisible() || !button->isEnabled()) return false;
    button->click();
    return true;
}

bool capture(QWidget& widget, const char* path) {
    if (widget.isVisible() && widget.grab().save(path)) {
        std::cout << path << '\n';
        return true;
    }
    std::cerr << "Could not capture " << path << '\n';
    return false;
}

void press_key(QWidget& widget, Qt::Key key) {
    QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(&widget, &event);
}

const char* check_surface_sound_history(QWidget* window) {
    const auto project = QFileInfo(game_directory).dir().filePath("studio");
    const boarder::CourseProject course(game_directory.toStdString(), village.toStdString(), project.toStdString());
    const auto recovery = [&] { return boarder::AssetRecovery(course, boarder::StudioAsset::sound); };
    QString overlay, original_au, saved_au;
    QByteArray saved;
    const auto unchanged = [&] {
        QFile file(overlay);
        return file.open(QIODevice::ReadOnly) && file.readAll() == saved;
    };
    const auto exercise = [&](QDialog* editor, bool restored) -> const char* {
        auto* source = editor->findChild<QComboBox*>("materialAudio_riding_source");
        auto* volume = editor->findChild<QLineEdit*>("materialAudio_riding_volume");
        auto* undo = editor->findChild<QPushButton*>("materialAudioUndo");
        auto* redo = editor->findChild<QPushButton*>("materialAudioRedo");
        auto* save = editor->findChild<QPushButton*>("materialAudioSave");
        if (!source || !volume || !undo || !redo || !save || !volume->isEnabled() || source->count() < 2)
            return "Surface sounds must offer an editable riding cue and history controls";
        const auto type_volume = [&](const QString& text) {
            volume->setFocus();
            volume->selectAll();
            for (const auto ch : text) {
                QKeyEvent key(QEvent::KeyPress, ch.unicode(), Qt::NoModifier, QString(ch));
                QApplication::sendEvent(volume, &key);
            }
        };
        const auto cue = [&](const QString& au, const QString& level) {
            return source->currentText() == au && volume->text() == level;
        };
        const auto confirm = [editor](QMessageBox::StandardButton answer) {
            QTimer::singleShot(0, editor, [answer] {
                if (auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    if (auto* button = prompt->button(answer)) button->click();
                    else prompt->reject();
                }
            });
        };
        if (!restored) {
            original_au = source->currentText();
            const auto original_volume = volume->text();
            const bool first = source->currentIndex() == 0;
            press_key(*source, first ? Qt::Key_Down : Qt::Key_Up);
            saved_au = source->currentText();
            type_volume("0.73");
            if (saved_au == original_au || !cue(saved_au, "0.73") ||
                !click_visible(undo) || !cue(saved_au, original_volume) ||
                !click_visible(undo) || !cue(original_au, original_volume) ||
                undo->isEnabled() || save->isEnabled() || recovery().pending())
                return "Undo must revert typed volume as one step, then the AU, clearing recovery";
            if (!click_visible(redo) || !cue(saved_au, original_volume) ||
                !click_visible(redo) || !cue(saved_au, "0.73") || !recovery().pending())
                return "Redo must restore the AU and volume in order and autosave the draft";
            overlay = QDir(project).filePath(QString::fromStdString(std::string(recovery().key())));
            if (QFile::exists(overlay)) return "Sound history published a material before Save";
            confirm(QMessageBox::Save);
            QFile file(overlay);
            if (!click_visible(save) || recovery().pending() || !file.open(QIODevice::ReadOnly))
                return "Saving surface sounds must publish the material and clear the draft";
            saved = file.readAll();
            press_key(*source, first ? Qt::Key_Up : Qt::Key_Down);
            type_volume("0.42");
            if (!cue(original_au, "0.42") || !recovery().pending() || !unchanged())
                return "A second sound draft must not replace the saved material";
            return nullptr;
        }
        if (!cue(original_au, "0.42") || !click_visible(undo) || !cue(saved_au, "0.73") ||
            undo->isEnabled() || save->isEnabled() || recovery().pending() || !unchanged())
            return "One Undo must restore both saved sound fields after recovery";
        if (!click_visible(redo) || !cue(original_au, "0.42") || redo->isEnabled() ||
            !recovery().pending() || !unchanged() || !click_visible(undo))
            return "One Redo must recover the complete sound draft without publishing it";
        type_volume("0.54");
        if (!cue(saved_au, "0.54") || redo->isEnabled() || !recovery().pending() || !unchanged())
            return "A divergent volume edit must invalidate the recovered redo";
        confirm(QMessageBox::Discard);
        if (!click_visible(editor->findChild<QPushButton*>("materialAudioClose")) ||
            editor->isVisible() || recovery().pending() || !unchanged())
            return "Discard must remove the sound draft but preserve the saved material";
        return nullptr;
    };

    for (bool restored : {false, true}) {
        const char* error = "Surface sound editor did not open";
        QObject session;
        const auto inspect = [&] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                error = exercise(dialog, restored);
                // End the first session without invoking Close/Discard, as on interruption.
                if (dialog->isVisible()) dialog->accept();
            }
        };
        if (restored) {
            QTimer::singleShot(0, &session, [&] {
                auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!prompt) return inspect();
                QTimer::singleShot(0, &session, inspect);
                if (auto* restore = prompt->defaultButton()) restore->click();
                else prompt->reject();
            });
        } else QTimer::singleShot(0, &session, inspect);
        boarder::edit_material_audio(window, course);
        if (error) return error;
    }
    return nullptr;
}

bool tab_has_name(const QTabWidget& tabs, int index, const QString& name) {
    const auto title = tabs.tabText(index);
    return title == name || title.startsWith(name + ' ');
}

QWidget* next_tab(QTabWidget& tabs, const QString& name) {
    auto* bar = tabs.tabBar();
    bar->setFocus();
    if (!bar->hasFocus()) return nullptr;
    press_key(*bar, bar->layoutDirection() == Qt::RightToLeft ? Qt::Key_Left : Qt::Key_Right);
    auto* page = tabs.currentWidget();
    return page && page->isVisible() && tab_has_name(tabs, tabs.currentIndex(), name) ? page : nullptr;
}

bool check_gallery(QWidget& page, const char* preview_name) {
    auto* list = page.findChild<QListWidget*>();
    auto* preview = page.findChild<QLabel*>(preview_name);
    if (!list || !list->isVisible() || !list->isEnabled() || list->count() < 2 ||
        !preview || !preview->isVisible())
        return false;
    if (list->currentRow() < 0) list->setCurrentRow(0);
    const int row = list->currentRow();
    const auto name = preview->text();
    const int next = row + 1 == list->count() ? row - 1 : row + 1;
    list->setFocus();
    if (!list->hasFocus()) return false;
    press_key(*list, next > row ? Qt::Key_Down : Qt::Key_Up);
    if (list->currentRow() != next || name.isEmpty() || preview->text().isEmpty() || preview->text() == name)
        return false;
    list->setCurrentRow(row);
    return true;
}

const char* enter_catalog(QWidget& window, QLineEdit& source, QTabWidget& tabs) {
    auto* home = window.findChild<QWidget*>("launcherHome");
    if (!home || !home->isVisible() || source.isVisible())
        return "A successful first import must open the launcher home";
    auto* play = home->findChild<QPushButton*>("playGame");
    if (!play || !play->isVisible() || !play->isEnabled())
        return "Play Game must be available from the installed launcher home";
    // Play Game starts a separate game process; this test only drives the launcher.
    window.resize(960, 650);
    if (!capture(window, "launcher-home.png")) return "Home screenshot failed";
    auto* controls = home->findChild<QPushButton*>("openControls");
    auto* settings = home->findChild<QPushButton*>("openSettings");
    if (!controls || !settings || !controls->isVisible() || !controls->isEnabled() ||
        !home->rect().contains(controls->geometry()) || controls->geometry().intersects(settings->geometry()))
        return "Home must expose a usable Controls button next to 3D settings";
    settings->setFocus();
    press_key(*settings, Qt::Key_Down);
    if (window.focusWidget() != controls) return "Controls must be reachable from 3D settings with Down";

    auto* courses = course_list(&window);
    if (!click_visible(home->findChild<QPushButton*>("browseCourses")) || home->isVisible() ||
        !courses || !courses->isVisible() || !courses->isEnabled() ||
        !tab_has_name(tabs, tabs.currentIndex(), "Tracks"))
        return "Browse Courses must show the installed Tracks tab";
    if (!capture(window, "launcher-tracks.png")) return "Tracks screenshot failed";
    if (!next_tab(tabs, "Characters")) return "Characters must open from the keyboard";
    return nullptr;
}

const char* check_catalog_pages(QWidget& window, QTabWidget& tabs) {
    if (!check_gallery(*tabs.currentWidget(), "riderPreviewName"))
        return "Characters must preview the rider selected from the keyboard";
    if (!capture(window, "launcher-characters.png")) return "Characters screenshot failed";

    auto* boards = next_tab(tabs, "Boards");
    if (!boards || !check_gallery(*boards, "boardPreviewName"))
        return "Boards must open from the keyboard and preview the selected board";
    if (!capture(window, "launcher-boards.png")) return "Boards screenshot failed";

    auto* resources = next_tab(tabs, "Resources");
    auto* paths = resources ? resources->findChild<QListView*>() : nullptr;
    auto* filter = resources ? resources->findChild<QLineEdit*>() : nullptr;
    if (!paths || !paths->isVisible() || !paths->model() || !filter || !filter->isVisible() || !filter->isEnabled())
        return "Resources must expose the installed paths and their filter";
    const int count = paths->model()->rowCount();
    const QString roster = "data/characters/player_types.txt";
    filter->setText(roster);
    if (count < 2 || paths->model()->rowCount() != 1 ||
        paths->model()->index(0, 0).data().toString().compare(roster, Qt::CaseInsensitive) != 0)
        return "The Resources filter must narrow the catalog to the matching installed path";
    filter->clear();
    if (paths->model()->rowCount() != count) return "Clearing the Resources filter must restore the catalog";
    if (!capture(window, "launcher-resources.png")) return "Resources screenshot failed";

    for (int index = 0; index < tabs.count(); ++index) {
        if (!tabs.isTabVisible(index) || !tab_has_name(tabs, index, "Missing")) continue;
        auto* missing = next_tab(tabs, "Missing");
        auto* entries = missing ? missing->findChild<QListWidget*>() : nullptr;
        if (!entries || !entries->isVisible() || !entries->count())
            return "A visible Missing tab must expose its missing files";
        if (!capture(window, "launcher-missing.png")) return "Missing screenshot failed";
        break;
    }
    return nullptr;
}

const char* check_home_actions(QWidget* window, QLineEdit& source) {
    auto* home = window->findChild<QWidget*>("launcherHome");
    auto* browse = home->findChild<QPushButton*>("browseCourses");
    auto* settings = home->findChild<QPushButton*>("openSettings");
    auto* manage = home->findChild<QPushButton*>("manageData");
    auto* back = window->findChild<QPushButton*>("launcherHomeButton");
    auto* courses = course_list(window);
    const QString practice = "data/levels/practice/tracks/easy/resource_config.txt";
    if (!click_visible(back) || !click_visible(browse) || !courses->isVisible() || !select_course(window, practice))
        return "Browse Courses must still open a selectable Tracks tab after browsing the catalog";

    auto* resolution = window->findChild<QComboBox*>("resolution");
    if (!click_visible(back) || !home->isVisible() || courses->isVisible() ||
        !click_visible(settings) || home->isVisible() || courses->isVisible() ||
        !resolution || !resolution->isVisible() || !resolution->isEnabled())
        return "Open Settings must show the workspace 3D settings tab";
    if (!capture(*window, "launcher-3d-settings.png")) return "3D settings screenshot failed";
    window->resize(720, 650);
    if (!check_graphics(window))
        return "Graphics changes must survive reopening without changing weather or replay settings";

    if (!click_visible(back) || !home->isVisible() || !manage)
        return "The workspace must offer a visible return to the launcher home";
    manage->setFocus();
    if (!click_visible(manage) || home->isVisible() || !source.isVisible() || window->focusWidget() != &source)
        return "Manage Data must show the workspace and focus Import source";

    if (!click_visible(back) || !home->isVisible() || !click_visible(browse) || home->isVisible() ||
        !courses->isVisible() || !courses->currentItem() ||
        courses->currentItem()->data(Qt::UserRole).toString() != practice)
        return "Returning to Browse Courses must keep the selected installed course";
    return nullptr;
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

    using namespace boarder;
    // The previous ghost remains in round 1 after a faster ghost takes slot 0.
    constexpr auto table = "village_tracks_easy_high_times.txt";
    const auto records = default_installation().parent_path() / "records";
    const auto folder = records / (game_edition(game) + "-village_tracks_easy_high_times");
    fs::create_directories(records);
    const TimeRow previous{"Previous run", "Night", "2001/1/1", {6.f, 12.f, 24.f}, true};
    Snapshot first(folder, 0);
    if (!copy("data/levels/village/tracks/easy/replays/replay_3.dat",
              QFile::decodeName((first.directory() / "Player.dat").c_str()))) return false;
    write_new(first.saves() / table, encode_times(std::span(&previous, 1)));
    write_new(first.directory() / "slots.json", "[1,0,-1,-2,-3]");
    first.publish();
    Snapshot second(folder, 1);
    if (!copy("data/levels/village/tracks/easy/replays/replay_0.dat",
              QFile::decodeName((second.directory() / "Player.dat").c_str()))) return false;
    const std::array rows{
        TimeRow{"Time only", "Day", "2001/2/1", {2.f, 4.f, 8.f}, false},
        TimeRow{"New run", "Day", "2001/2/1", {4.f, 8.f, 16.f}, true},
        previous,
    };
    write_new(second.saves() / table, encode_times(rows));
    write_new(second.directory() / "slots.json", "[2,1,0,-1,-2]");
    second.publish();
    recorded_replay = QFile::decodeName((snapshot_directory(folder, 1) / "Player.dat").c_str());
    return true;
}

bool open_recorded_trial(QWidget* window) {
    QPushButton* button = nullptr;
    for (auto* candidate : window->findChildren<QPushButton*>())
        if (candidate->text() == "Records…") button = candidate;
    if (!button || !button->isVisible() || !button->isEnabled()) return false;

    bool opened = false;
    QTimer::singleShot(0, window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* rows = dialog->findChild<QListWidget*>();
        QPushButton *open = nullptr, *export_dat = nullptr;
        for (auto* action : dialog->findChildren<QPushButton*>()) {
            if (action->text() == "Open replay") open = action;
            if (action->text() == "Export replay DAT…") export_dat = action;
        }
        if (!rows || rows->count() != 3 || !open || !export_dat ||
            open->isEnabled() || export_dat->isEnabled()) {
            dialog->reject();
            return;
        }
        rows->setCurrentRow(2);
        if (!open->isEnabled() || !export_dat->isEnabled() || !capture(*dialog, "launcher-records.png")) {
            dialog->reject();
            return;
        }
        QTimer::singleShot(0, dialog, [dialog] {
            if (auto* file = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                file->selectFile(exported_replay);
                static_cast<QDialog*>(file)->accept();
                if (file->isVisible()) file->reject();
            }
            QTimer::singleShot(0, dialog, [] {
                if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    warning->reject();
            });
        });
        export_dat->click();
        opened = true;
        open->click();
    });
    button->click();
    return opened;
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

bool drop_source(QWidget& window, const QList<QUrl>& urls) {
    QMimeData data;
    data.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF drag_position(30, 30);
#else
    const QPoint drag_position(30, 30);
#endif
    QDragEnterEvent enter(drag_position, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent drop(QPointF(30, 30), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

void drive_storage() {
    const QDir root(storage_root);
    const auto bad_archive = root.filePath("Bad media.zip");
    const auto incomplete = root.filePath("Incomplète");
    const auto disconnected = root.filePath("Disconnected/game");
    const auto cancel_parent = root.filePath("Annuler");
    const auto cancel_target = QDir(cancel_parent).filePath("BoarderZone/game");
    const auto migrate_parent = root.filePath("Nouvelle destination");
    const auto migrate_target = QDir(migrate_parent).filePath("BoarderZone/game");
    auto* timer = new QTimer(qApp);
    timer->setInterval(25);
    QObject::connect(timer, &QTimer::timeout, [=, step = 0, attempts = 0, chosen_language = QString{},
                                             before_art = nlohmann::json{}]() mutable {
        const auto fail = [step](const char* message) {
            std::cerr << "Launcher storage step " << step << ": " << message << '\n';
            QApplication::exit(1);
        };
        if (++attempts > (download_art && step >= 2 ? 24000 : 1600)) return fail("timed out");
        QWidget* window = nullptr;
        for (auto* widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "launcher") window = widget;
        if (!window) return;
        QLineEdit *source = nullptr, *destination = nullptr;
        for (auto* line : window->findChildren<QLineEdit*>()) {
            if (line->accessibleName() == "Import source") source = line;
            if (line->accessibleName() == "Game data folder") destination = line;
        }
        if (!source || !destination || !source->isEnabled()) return;
        if (step == 1) {
            auto* home = window->findChild<QWidget*>("launcherHome");
            if (!home || !home->isVisible() || source->isVisible() ||
                !click_visible(home->findChild<QPushButton*>("manageData")) || home->isVisible())
                return fail("first import did not open the launcher home or allow return to game data");
        }
        if (!source->isVisible() || !destination->isVisible())
            return fail("game-data workspace is not visible");
        const auto button = [window](const QString& text) -> QPushButton* {
            for (auto* found : window->findChildren<QPushButton*>())
                if (found->text() == text) return found;
            return nullptr;
        };
        auto* storage = button("&Storage");
        const auto action = [storage](const QString& text) -> QAction* {
            if (!storage) return nullptr;
            for (auto* found : storage->menu()->actions())
                if (found->text().startsWith(text)) return found;
            return nullptr;
        };
        const auto choose = [&](auto open, const QString& path, bool directory = false) {
            timer->stop();
            bool seen = false;
            QTimer dialog_timer;
            dialog_timer.setSingleShot(true);
            QObject::connect(&dialog_timer, &QTimer::timeout, window, [&] {
                auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                if (!dialog) {
                    if (auto* active = QApplication::activeModalWidget()) active->close();
                    return;
                }
                seen = true;
                if (path.isEmpty()) {
                    dialog->reject();
                } else {
                    if (directory) dialog->setDirectory(path);
                    else dialog->selectFile(path);
                    static_cast<QDialog*>(dialog)->accept();
                    if (dialog->isVisible()) dialog->reject();
                }
            });
            dialog_timer.start(0);
            open();
            timer->start();
            return seen;
        };
        auto* load = window->findChild<QPushButton*>("import");
        auto* cancel = button("&Cancel");
        auto* tools = button("&Tools");
        auto* verify = button("&Verify");
        auto* migrate = action("Install or migrate");
        auto* open = action("Open existing");
        auto* use_default = action("Use default location");
        if (!load || !cancel || !tools || !verify || !migrate || !open || !use_default)
            return fail("storage controls not found");
        const auto game_language = [tools](const QString& text) -> QAction* {
            for (auto* entry : tools->menu()->actions()) {
                if (entry->text() != "&Game language") continue;
                for (auto* choice : entry->menu()->actions())
                    if (choice->isVisible() && choice->text() == text) return choice;
            }
            return nullptr;
        };
        const auto language_selected = [&game_language](const QString& text) {
            const auto* choice = game_language(text);
            return choice && choice->isChecked();
        };
        QSettings settings("boarderzone-native", "viewer");
        const auto saved_location = settings.value("gameFolder").toString();
        const auto saved_source = settings.value("importSource").toString();
        const auto is_active = [&](const QString& path) {
            return destination->text() == path && tools->isEnabled() && !cancel->isVisible();
        };
        const auto plan_migration = [&](const QString& parent) {
            return choose([&] { migrate->trigger(); }, parent, true);
        };
        const auto status_starts_with = [window](const QString& prefix) {
            for (auto* label : window->findChildren<QLabel*>())
                if (label->isVisible() && label->text().startsWith(prefix)) return true;
            return false;
        };
        if ((download_art || !art_pack_file.isEmpty()) && step >= 1) {
            if (!is_active(game_directory) || !saved_location.isEmpty() || saved_source != original ||
                source->text() != original)
                return fail("art pack changed the active game or import source");
            auto* toggle = action("Use art pack");
            switch (step) {
            case 1: {
                before_art = boarder::inventory(boarder::Installation(game_directory.toStdString()));
                if (download_art) {
                    auto* download = window->findChild<QPushButton*>("downloadArt");
                    auto* progress = window->findChild<QProgressBar*>("installationProgress");
                    if (!progress || boarder::art_pack_installed())
                        return fail("expected a clean art pack installation");
                    QObject::connect(progress, &QProgressBar::valueChanged, window, [progress, cancel](int value) {
                        if (value <= 0 || !progress->isVisible() || !cancel->isVisible() || !cancel->isEnabled()) return;
                        saw_download_progress = true;
                        if (cancel_download) cancel->click();
                    });
                    if (!click_visible(download) || !cancel->isVisible() || !cancel->isEnabled() || download->isEnabled())
                        return fail("one-click download unavailable or not cancellable (check BOARDERZONE_ART_URL)");
                    break;
                }
                storage->menu()->popup(storage->mapToGlobal(storage->rect().bottomLeft()));
                auto* install = action("Install " + QString::fromLatin1(boarder::art_filename));
                if (!install || !install->isVisible() || !install->isEnabled() ||
                    QFileInfo(install->data().toString()) != QFileInfo(art_pack_file))
                    return fail("one-click installation did not locate the adjacent art pack");
                storage->menu()->hide();
                install->trigger();
                break;
            }
            case 2:
                if (download_art) {
                    if (auto* report = window->findChild<QPlainTextEdit*>(); report && report->isVisible())
                        std::cerr << report->toPlainText().toStdString() << '\n';
                    if (!saw_download_progress) return fail("no visible art pack transfer progress");
                    if (cancel_download) {
                        if (!status_starts_with("Download cancelled") || boarder::art_pack_installed() ||
                            !window->findChild<QPushButton*>("downloadArt")->isEnabled() ||
                            before_art != boarder::inventory(boarder::Installation(game_directory.toStdString())))
                            return fail("cancel did not leave the game intact and allow retry");
                        std::cout << "Cancelled an in-progress art download; no pack installed, game unchanged\n";
                        return QApplication::exit(0);
                    }
                }
                if (!toggle || !toggle->isEnabled() || !toggle->isChecked() ||
                    !boarder::art_pack_installed() || !boarder::art_pack_enabled() || boarder::ArtPack::load().empty())
                    return fail("verified art pack was not installed and enabled");
                if (!status_starts_with("Art pack updated   /   On for Enhanced rendering only"))
                    return fail("launcher did not explain when the art pack is used");
                toggle->trigger();
                break;
            case 3: {
                if (!toggle || toggle->isChecked() || boarder::art_pack_enabled() || !boarder::ArtPack::load().empty())
                    return fail("turning the art pack off did not persist");
                if (!status_starts_with("Art pack updated   /   Original artwork"))
                    return fail("launcher did not report the return to original artwork");
                auto* pick = action("Choose art pack");
                QFile invalid(root.filePath("Corrupt.tar"));
                if (!invalid.open(QIODevice::WriteOnly) || !invalid.resize(static_cast<qint64>(boarder::art_bytes)))
                    return fail("could not create same-size corrupt pack");
                invalid.close();
                if (!pick || !choose([&] { pick->trigger(); }, invalid.fileName()))
                    return fail("local pack picker unavailable");
                break;
            }
            case 4:
                if (!status_starts_with("Could not update the art pack") || !toggle || toggle->isChecked() ||
                    !boarder::art_pack_installed() || boarder::art_pack_enabled())
                    return fail("corrupt pack did not preserve the installed archive and preference");
                toggle->trigger();
                break;
            case 5:
                if (!toggle || !toggle->isChecked() || !boarder::art_pack_enabled() || boarder::ArtPack::load().empty())
                    return fail("turning the art pack back on did not persist");
                if (before_art != boarder::inventory(boarder::Installation(game_directory.toStdString())))
                    return fail("art pack actions changed imported file names, sizes or contents");
                if (!click_visible(verify)) return fail("verification did not start");
                break;
            case 6:
                if (!status_starts_with("Verified ")) return fail("base verification failed after art pack install");
                std::cout << "Verified art pack " << (download_art ? "HTTPS download and " : "")
                          << "install, disable, rejected same-size replacement, re-enable; "
                          << before_art.size() << " imported files unchanged\n";
                return QApplication::exit(0);
            }
            ++step;
            return;
        }
        switch (step) {
        case 0: {
            if (destination->text() != game_directory || QFileInfo::exists(disconnected) ||
                saved_location != disconnected || source->text() != bad_archive)
                return fail("the missing remembered drive was reused or the saved source was lost");
            auto* report = window->findChild<QPlainTextEdit*>();
            if (!report || !report->isVisible() || !report->toPlainText().contains(disconnected) ||
                !report->toPlainText().contains("Open existing game folder") || tools->isEnabled())
                return fail("startup did not explain how to recover the unavailable saved game folder");
            if (!choose([&] { button("F&older…")->click(); }, incomplete, true) || source->text() != incomplete ||
                !choose([&] { button("&File…")->click(); }, {}, false) || source->text() != incomplete ||
                !choose([&] { button("&File…")->click(); }, bad_archive) || source->text() != bad_archive)
                return fail("file or directory chooser selected the wrong source or lost it on cancellation");
            if (drop_source(*window, {QUrl::fromLocalFile(original), QUrl::fromLocalFile(incomplete)}) ||
                drop_source(*window, {QUrl("file://remote.example/game.iso")}) || source->text() != bad_archive ||
                !drop_source(*window, {QUrl::fromLocalFile(original)}) || source->text() != original)
                return fail("drop accepted an ambiguous or remote source, or rejected the original");
            load->click();
            break;
        }
        case 1: {
            if (!is_active(game_directory) || !saved_location.isEmpty() || saved_source != original)
                return fail("successful import did not activate the default or remember its source");
            auto* choice = game_language("French");
            if (!choice) choice = game_language("English");
            if (!choice) return fail("installed menu language is unavailable");
            choice->trigger();
            chosen_language = choice->text();
            if (!language_selected(chosen_language)) return fail("language choice was not applied");
            if (!choose([&] { open->trigger(); }, incomplete, true))
                return fail("could not open the storage chooser");
            break;
        }
        case 2:
            if (!is_active(game_directory) || !saved_location.isEmpty() || source->text() != original)
                return fail("opening incomplete data displaced a verified game or source");
            if (!plan_migration(cancel_parent)) return fail("migration chooser did not open");
            break;
        case 3:
            if (destination->text() != cancel_target || source->text() != game_directory ||
                tools->isEnabled() || !cancel->isVisible())
                return fail("pending migration reused the old destination or exposed its tools");
            cancel->click();
            if (!is_active(game_directory) || source->text() != original || QFileInfo::exists(cancel_target))
                return fail("closing a pending switch lost the active installation or source");
            if (!language_selected(chosen_language)) return fail("cancelled migration lost the active language choice");
            if (!plan_migration(cancel_parent)) return fail("migration chooser did not reopen");
            break;
        case 4:
            if (destination->text() != cancel_target || !load->isEnabled())
                return fail("migration did not offer the current game as source");
            load->click();
            cancel->click();
            break;
        case 5:
            if (!is_active(game_directory) || source->text() != original || saved_source != original ||
                QFileInfo::exists(cancel_target))
                return fail("cancelling a running import published data or lost the active installation");
            if (!plan_migration(cancel_parent)) return fail("could not select a destination again");
            break;
        case 6:
            if (!drop_source(*window, {QUrl::fromLocalFile(bad_archive)}))
                return fail("pending migration did not accept a replacement source");
            load->click();
            break;
        case 7:
            if (!is_active(game_directory) || source->text() != original || saved_source != original ||
                QFileInfo::exists(cancel_target))
                return fail("failed import committed the destination or lost the source");
            if (!plan_migration(migrate_parent)) return fail("could not select a new destination");
            break;
        case 8:
            if (destination->text() != migrate_target || source->text() != game_directory || !load->isEnabled())
                return fail("migration did not offer the verified installation");
            load->click();
            break;
        case 9:
            if (!is_active(migrate_target) || saved_location != migrate_target || saved_source != original ||
                source->text() != original || !QFileInfo::exists(game_directory))
                return fail("migration did not preserve both copies and the original source");
            if (!language_selected("Installed default")) return fail("the previous language leaked into the new folder");
            use_default->trigger();
            break;
        case 10:
            if (!is_active(game_directory) || !saved_location.isEmpty() || source->text() != original)
                return fail("choosing the default did not activate and remember it");
            if (!language_selected(chosen_language)) return fail("returning to the previous folder lost its language choice");
            if (!plan_migration(migrate_parent)) return fail("storage chooser did not open for occupied target");
            break;
        case 11:
            if (!is_active(game_directory) || !saved_location.isEmpty())
                return fail("an occupied migration target was silently reused");
            if (!choose([&] { open->trigger(); }, migrate_target, true))
                return fail("could not explicitly select the existing copy");
            break;
        case 12:
            if (!is_active(migrate_target) || saved_location != migrate_target || source->text() != original)
                return fail("explicitly opening the verified copy did not activate and remember it");
            if (!click_visible(verify) || source->isEnabled()) return fail("verification did not start");
            break;
        case 13: {
            if (!is_active(migrate_target) || !status_starts_with("Verified "))
                return fail("verification did not finish in the workspace");
            timer->stop();
            bool confirmed = false;
            QTimer confirmation;
            confirmation.setSingleShot(true);
            QObject::connect(&confirmation, &QTimer::timeout, window, [&] {
                auto* active = QApplication::activeModalWidget();
                auto* dialog = qobject_cast<QMessageBox*>(active);
                if (dialog && dialog->windowTitle() == "Reimport game data") {
                    if (auto* yes = dialog->button(QMessageBox::Yes)) {
                        confirmed = true;
                        yes->click();
                        return;
                    }
                }
                if (active) active->close();
            });
            confirmation.start(0);
            const bool clicked = click_visible(load);
            timer->start();
            if (!clicked || !confirmed || source->isEnabled()) return fail("reimport did not start");
            break;
        }
        case 14:
            if (!is_active(migrate_target) || !status_starts_with("Imported ") ||
                saved_location != migrate_target || saved_source != original || source->text() != original)
                return fail("reimport did not finish in the workspace with the existing location and source");
            return QApplication::exit(0);
        }
        ++step;
    });
    timer->start();
}

void drive_launcher() {
    if (!storage_root.isEmpty()) return drive_storage();
    auto* timer = new QTimer(qApp);
    timer->setInterval(25);
    QObject::connect(timer, &QTimer::timeout,
                     [timer, step = 0, attempts = 0, entered_catalog = false,
                      checked_home = false, checked_locks = false]() mutable {
        if (++attempts > 1600) {
            if (entered_catalog && !checked_home)
                std::cerr << "Timed out waiting for the launcher gallery preview\n";
            else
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
        auto* course_cameras = checkbox(window, "Course cameras");
        if (!course_cameras) {
            std::cerr << "Tracks must provide a Course cameras choice\n";
            QApplication::exit(1);
            return;
        }
        for (auto* box : window->findChildren<QCheckBox*>()) {
            if (box->text() == "Arcade race") arcade = box;
            if (box->text() == "Time trial") trial = box;
            if (box->text() == "Guide rider") guide = box;
        }
        if (!trial || !guide || !arcade) return;
        if (step == 0 || !checked_home) {
            auto* button = window->findChild<QPushButton*>("import");
            QLineEdit* source = nullptr;
            for (auto* line : window->findChildren<QLineEdit*>())
                if (line->accessibleName() == "Import source") source = line;
            auto* tabs = window->findChild<QTabWidget*>();
            if (!button || !recordings || !slider || !source || !source->isEnabled() || !tabs) return;
            const auto fail = [](const char* message) {
                std::cerr << message << '\n';
                QApplication::exit(1);
            };
            if (step == 0) {
                const auto startup_size = window->size();
                window->resize(960, 650);
                const bool welcome = source->isVisible() && button->isVisible() && !button->isEnabled() &&
                                     !tabs->isVisible() && capture(*window, "launcher-welcome.png");
                window->resize(startup_size);
                if (!welcome || !drop_source(*window, {QUrl::fromLocalFile(original)}) || !click_visible(button))
                    return fail("The uninstalled launcher must open the game-data workspace and accept an import");
                ++step;
            } else if (!entered_catalog) {
                if (const auto* error = enter_catalog(*window, *source, *tabs)) return fail(error);
                entered_catalog = true;
            } else {
                const auto* status = tabs->currentWidget()->findChild<QLabel*>("riderPreviewStatus");
                if (!status || !status->isVisible()) return fail("Characters must show the rider preview status");
                if (status->text() == "Loading preview…") return;
                if (const auto* error = check_catalog_pages(*window, *tabs)) return fail(error);
                timer->stop();
                if (const auto* error = check_surface_sound_history(window)) return fail(error);
                if (const auto* error = check_home_actions(window, *source)) return fail(error);
                checked_home = true;
                timer->start();
            }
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
                if (video->isEnabled() || slider->isVisible() || trial->isVisible() ||
                    course_cameras->isVisible() || !remove->isEnabled()) {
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
                    slider->maximum() <= 0 || !video->isEnabled() || !course_cameras->isVisible() ||
                    course_cameras->isChecked() || clips->findData(picked_replay) >= 0 ||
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
            } else if (step == 20) {
                if (saved < 1 || picked < 1 || stale >= 0) {
                    std::cerr << "Course switch lost local replay additions or removals\n";
                    QApplication::exit(1);
                    return;
                }
                timer->stop();
                if (!open_recorded_trial(window)) {
                    std::cerr << "Records must open a saved ghost but not a time without a replay\n";
                    QApplication::exit(1);
                    return;
                }
                timer->start();
            } else {
                if (!slider->isVisible()) return;
                QFile exported(exported_replay), expected(recorded_replay);
                const bool same_replay = exported.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) &&
                    exported.size() == expected.size() && exported.readAll() == expected.readAll();
                const bool playable = recordings->currentData().toString() == recorded_replay &&
                                      slider->maximum() > 0 && trial->isVisible() &&
                                      video->isEnabled() && !remove->isEnabled();
                if (!playable || !same_replay)
                    std::cerr << "Opening and exporting a shifted record must use the exact saved DAT\n";
                QApplication::exit(playable && same_replay ? 0 : 1);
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
                course_cameras->isVisible() || course_cameras->isChecked() || !guide->isVisible() || guide->isChecked()) {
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
            if (course_cameras->isVisible() != (step != 6) || course_cameras->isChecked()) {
                std::cerr << "Course cameras must be optional on recordings only and reset across overlays\n";
                QApplication::exit(1);
                return;
            }
            if (step == 2) course_cameras->click();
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
    if (argc != 2 && argc != 3) return 1;
    const bool storage = argc == 3;
    // The two live HTTPS cases are explicit invocations only, never part of CTest.
    const auto option = QString::fromLocal8Bit(argv[1]);
    cancel_download = storage && option == "--cancel-art-download";
    download_art = cancel_download || (storage && option == "--download-art");
    const bool storage_option = storage && (option == "--storage" || download_art);
    if (storage && !storage_option) art_pack_file = QFileInfo(QString::fromLocal8Bit(argv[2])).absoluteFilePath();
    original = QFileInfo(QString::fromLocal8Bit(argv[storage_option ? 2 : 1])).absoluteFilePath();
    QTemporaryDir destination("launcher-test-XXXXXX");
    if (!destination.isValid()) return 1;
    const QDir root(QDir(destination.path()).absolutePath());
    const auto config = root.filePath("config");
    const auto data = root.filePath(storage ? "BoarderZoneData/data" : "data");
    if (!qputenv("XDG_CONFIG_HOME", QFile::encodeName(config)) ||
        !qputenv("XDG_CONFIG_DIRS", QFile::encodeName(config)) ||
        !qputenv("XDG_DATA_HOME", QFile::encodeName(data)) ||
        !qputenv("XDG_DATA_DIRS", QFile::encodeName(data)) ||
        !qputenv("XDG_CACHE_HOME", QFile::encodeName(root.filePath("cache"))) ||
        !qputenv("XDG_STATE_HOME", QFile::encodeName(root.filePath("state"))) ||
        !qputenv("XDG_RUNTIME_DIR", QFile::encodeName(root.absolutePath())))
        return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, config);
    QSettings settings("boarderzone-native", "viewer");
    if (!check_default_graphics(settings)) return 1;
    settings.setValue("quality", "Enhanced");
    settings.setValue("marks", true);
    settings.setValue("powder", true);
    settings.setValue("replayHud", false);
    settings.setValue("weather", "Night");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    if (storage) {
        storage_root = root.absolutePath();
        if (!root.mkdir("Incomplète") || !root.mkdir("Annuler") || !root.mkdir("Nouvelle destination")) return 1;
        QFile bad_media(root.filePath("Bad media.zip"));
        QFile incomplete(root.filePath("Incomplète/readme.txt"));
        if (!bad_media.open(QIODevice::WriteOnly) || bad_media.write("broken") != 6 ||
            !incomplete.open(QIODevice::WriteOnly) || incomplete.write("incomplete") != 10) return 1;
        bad_media.close();
        incomplete.close();
        game_directory = QDir(data).filePath("boarderzone-native/game");
        settings.setValue("gameFolder", root.filePath("Disconnected/game"));
        settings.setValue("importSource", bad_media.fileName());
        settings.sync();
        return boarder::show_launcher({}, argc, argv);
    }
    if (!root.mkdir("replays") || !root.mkdir("ai_paths")) return 1;
    game_directory = root.filePath("Données de jeu");
    picked_replay = root.filePath("replays/Ma descente.DAT");
    saved_replay = root.filePath("ai_paths/Ma descente.DAT");
    stale_replay = root.filePath("replays/stale.dat");
    exported_replay = root.filePath("replays/Exported run.dat");
    return boarder::show_launcher(game_directory.toStdString(), argc, argv);
}
