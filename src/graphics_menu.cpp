#include "graphics_menu.hpp"
#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "detail_settings.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>
#include <bit>

namespace boarder {
namespace {
const QStringList renderers{"Automatic", "Vulkan", "OpenGL"};
const QStringList filters{"Off", "2×", "4×", "8×", "16×"};
const QStringList sampling{"Off", "2×", "4×"};
constexpr std::array visibility_widths{200, 225, 250, 300, 450, 600, 900, 1200};
const QStringList cameras{"Original", "Behind 1", "Behind 2", "Behind 3", "First person"};
const QStringList track_choices{"Game settings", "Off", "Original", "Persistent"};
const QStringList override_choices{"Original", "On", "Off"};
constexpr std::array<std::optional<bool>, 3> override_values{std::nullopt, true, false};

struct NumberSetting {
    const char* key;
    int minimum, maximum, initial;

    int read(const QSettings& settings) const {
        return std::clamp(settings.value(key, initial).toInt(), minimum, maximum);
    }
};
constexpr NumberSetting width_setting{"windowWidth", 64, 8192, 1280};
constexpr NumberSetting height_setting{"windowHeight", 64, 8192, 720};
// The spin box reserves the position below 20 for the non-integer
// original lens. Never serialize this UI position as a camera angle.
constexpr int original_lens = 19;
constexpr NumberSetting fov{"verticalFov", original_lens, 120, original_lens};
constexpr int original_density = 24;
constexpr NumberSetting density{"density", original_density, 200, original_density};
constexpr NumberSetting haze{"haze", 0, 100, 0};
constexpr NumberSetting sunlight{"sunlight", 0, 200, 100};
constexpr NumberSetting hud_scale{"hudScale", 50, 200, 100};
constexpr NumberSetting menu_size{"menuSize", 50, 200, 100};
constexpr NumberSetting intro_mode{"openingMovie", 0, 2, 0};
constexpr NumberSetting wind{"wind", -30, 30, 0};

MenuPresentation read_presentation(const QSettings& settings) {
    return {menu_size.read(settings), settings.value("reduceMenuMotion", false).toBool(),
            settings.value("highlightMenuFocus", false).toBool(), IntroPreference(intro_mode.read(settings))};
}

struct Graphics {
    int renderer, camera, course_fog, width, height;
    GraphicsQuality quality;
    int vertical_fov, flakes, extra_haze, light, hud_percent, crosswind;
    bool snow, lamps;
    std::optional<BoardTracks> tracks;
    std::optional<bool> powder;
    OriginalGraphics original;
    MenuPresentation menu;
    bool operator==(const Graphics&) const = default;
};

Graphics read_graphics(const QSettings& settings) {
    const auto index = [&](const char* key, const QStringList& choices) {
        return std::max(0, static_cast<int>(choices.indexOf(settings.value(key).toString())));
    };
    std::optional<BoardTracks> tracks;
    if (settings.contains("boardTracks")) {
        if (const auto choice = index("boardTracks", track_choices)) tracks = BoardTracks(choice - 1);
    } else if (settings.contains("marks")) {
        tracks = settings.value("marks").toBool() ? BoardTracks::persistent : BoardTracks::off;
    }
    std::optional<bool> powder;
    if (settings.contains("powder")) powder = settings.value("powder").toBool();
    const auto baseline = settings.value("quality").toString() == "Enhanced" ? enhanced_quality : GraphicsQuality{};
    const auto factor = [&](const char* key, int fallback, int maximum) {
        const int value = settings.value(key, fallback).toInt();
        return value >= 1 && value <= maximum && !(value & (value - 1)) ? value : fallback;
    };
    const int visibility = settings.value("visibilityWidth", 0).toInt();
    const auto light_snow = settings.value("lightSnow");
    const GraphicsQuality quality{
        .anisotropy = factor("anisotropy", baseline.anisotropy, 16),
        .samples = factor("msaa", 1, 4),
        .light_snow = light_snow.toString().isEmpty() ? baseline.light_snow : std::optional(light_snow.toBool()),
        .clear_replay_camera = settings.value("replayClearance", baseline.clear_replay_camera).toBool(),
        .smooth_rider = settings.value("smoothRider", baseline.smooth_rider).toBool(),
        .shadows = settings.value("shadows", false).toBool(),
        .contact_shadows = settings.value("contactShadows", false).toBool(),
        .powder_shadows = settings.value("powderShadows", false).toBool(),
        .smooth_camera = settings.value("smoothCamera", false).toBool(),
        .terrain_occlusion = settings.value("terrainOcclusion", false).toBool(),
        .lamp_halos = settings.value("lampHalos", baseline.lamp_halos).toBool(),
        .ray_shadows = settings.value("rayShadows", false).toBool(),
        .snow_bounce = settings.value("snowBounce", false).toBool(),
        .snow_glints = settings.value("snowGlints", false).toBool(),
        .drifting_snow = settings.value("driftingSnow", false).toBool(),
        .clouds = settings.value("clouds", false).toBool(),
        .mountain_fog = settings.value("mountainFog", false).toBool(),
        .wobble_snow = settings.value("wobbleSnow", false).toBool(),
        .fine_powder = settings.value("finePowder", false).toBool(),
        .deck_clearance = settings.value("deckClearance", false).toBool(),
        .fade_ghosts = settings.value("fadeGhosts", false).toBool(),
        .visibility_width = std::ranges::find(visibility_widths, visibility) != visibility_widths.end() ? visibility : 0};
    return {index("renderer", renderers), index("camera", cameras), index("courseFog", override_choices),
            width_setting.read(settings), height_setting.read(settings), quality,
            fov.read(settings), density.read(settings), haze.read(settings), sunlight.read(settings),
            hud_scale.read(settings), wind.read(settings), settings.value("snow", true).toBool(),
            settings.value("lamps", true).toBool(), tracks, powder,
            read_original_graphics(settings), read_presentation(settings)};
}

void append_renderer(QStringList& args, int renderer, int width, int height, const GraphicsQuality& quality) {
    if (renderer) args << "--renderer=" + renderers.at(renderer).toLower();
    args << "--width" << QString::number(width) << "--height" << QString::number(height)
         << "--anisotropy" << QString::number(quality.anisotropy) << "--msaa" << QString::number(quality.samples);
}

void append_detail(QStringList& args, const OriginalGraphics& original) {
    if (original.preset != GameDetail::installed)
        args << "--game-detail" << QString::fromStdString(detail_argument(original));
}

void append_course(QStringList& args, const Graphics& graphics, GraphicsEditor::CourseLaunch mode, bool show_hud) {
    using CourseLaunch = GraphicsEditor::CourseLaunch;
    const bool board_motion = mode != CourseLaunch::Terrain;
    append_renderer(args, graphics.renderer, graphics.width, graphics.height, graphics.quality);
    append_detail(args, graphics.original);
    if (mode == CourseLaunch::CourseCameras) args << "--course-cameras";
    // The viewer keeps camera 1 by default; a static preview has no rider.
    else if (graphics.camera || mode != CourseLaunch::Ride)
        args << "--camera" << QString::number(!graphics.camera || (!board_motion && graphics.camera == 4) ? 1 : graphics.camera);
    args << "--wind" << QString::number(graphics.crosswind)
         << "--fov" << (graphics.vertical_fov == original_lens ? "original" : QString::number(graphics.vertical_fov))
         << "--visibility-width" << (graphics.quality.visibility_width
                                       ? QString::number(graphics.quality.visibility_width) : "original");
    if (!graphics.snow) args << "--no-snow";
    if (!graphics.lamps) args << "--no-lamps";
    args << "--sunlight" << QString::number(graphics.light);
    if (graphics.quality.shadows) args << "--shadows";
    args << (graphics.quality.contact_shadows ? "--contact-shadows" : "--no-contact-shadows");
    args << (graphics.quality.powder_shadows ? "--powder-shadows" : "--no-powder-shadows");
    if (graphics.quality.smooth_camera) args << "--smooth-camera";
    if (const auto lit = graphics.quality.light_snow) args << (*lit ? "--light-snow" : "--no-light-snow");
    if (graphics.quality.terrain_occlusion) args << "--terrain-occlusion";
    args << (graphics.quality.lamp_halos ? "--lamp-halos" : "--no-lamp-halos");
    if (graphics.quality.ray_shadows) args << "--ray-shadows";
    if (graphics.quality.snow_bounce) args << "--snow-bounce";
    args << (graphics.quality.snow_glints ? "--snow-glints" : "--no-snow-glints");
    args << (graphics.quality.wobble_snow ? "--wobble-snow" : "--no-wobble-snow");
    if (graphics.quality.deck_clearance) args << "--deck-clearance";
    if (graphics.quality.fade_ghosts) args << "--fade-ghosts";
    if (graphics.quality.drifting_snow) args << "--drifting-snow";
    if (graphics.quality.clouds) args << "--clouds";
    if (graphics.quality.mountain_fog) args << "--mountain-fog";
    if (const auto fog = override_values[graphics.course_fog]) args << (*fog ? "--course-fog" : "--no-course-fog");
    if (board_motion) {
        if (graphics.tracks == BoardTracks::original) args << "--original-tracks";
        if (graphics.tracks == BoardTracks::persistent) args << "--tracks";
        if (graphics.tracks == BoardTracks::off) args << "--no-tracks";
        if (graphics.powder) args << (*graphics.powder ? "--powder" : "--no-powder");
        args << (graphics.quality.fine_powder ? "--fine-powder" : "--no-fine-powder");
    }
    if (graphics.quality.clear_replay_camera) args << "--replay-clearance";
    if (graphics.quality.smooth_rider) args << "--smooth-rider";
    args << "--snow-density" << (graphics.flakes == original_density ? "original" : QString::number(graphics.flakes))
         << "--haze" << QString::number(graphics.extra_haze);
    if (show_hud) args << "--hud-scale" << QString::number(graphics.hud_percent / 100.0);
}
} // namespace

MenuPresentation menu_presentation() {
    return read_presentation(QSettings("boarderzone-native", "viewer"));
}

struct GraphicsEditor::Form final : QWidget {
    QSettings& settings;
    Graphics saved;
    QComboBox* renderer = new QComboBox;
    QComboBox* original_preset = new QComboBox;
    QComboBox* preset = new QComboBox;
    QComboBox* filtering = new QComboBox;
    QComboBox* antialiasing = new QComboBox;
    QComboBox* visibility = new QComboBox;
    QComboBox* course_fog = new QComboBox;
    QSpinBox *window_width, *window_height;
    QComboBox* light_snow = new QComboBox;
    QCheckBox* clear_replay_camera = new QCheckBox("Lift race replay cameras over terrain");
    QCheckBox* smooth_rider = new QCheckBox("Smooth recorded rider and board turns");
    QComboBox* camera = new QComboBox;
    QCheckBox* snow = new QCheckBox("Snowfall");
    QCheckBox* lamps = new QCheckBox("Course lights");
    QCheckBox* shadows = new QCheckBox("Dynamic shadows");
    QCheckBox* contact_shadows = new QCheckBox("Board contact shadows");
    QCheckBox* powder_shadows = new QCheckBox("Powder cloud shadows");
    QCheckBox* fine_powder = new QCheckBox("Fine powder");
    QCheckBox* ray_shadows = new QCheckBox("Ray-traced shadows");
    QCheckBox* snow_bounce = new QCheckBox("Snow bounce lighting");
    QCheckBox* snow_glints = new QCheckBox("Sun glints on snow");
    QCheckBox* wobble_snow = new QCheckBox("Wobble FX snow surface");
    QCheckBox* deck_clearance = new QCheckBox("Keep the board above the visible snow");
    QCheckBox* fade_ghosts = new QCheckBox("Fade ghosts that obscure your rider");
    QCheckBox* drifting_snow = new QCheckBox("Drifting snow (requires crosswind)");
    QCheckBox* clouds = new QCheckBox("Moving clouds");
    QCheckBox* mountain_fog = new QCheckBox("Mountain fog");
    QCheckBox* smooth = new QCheckBox("Smooth follow and clear terrain crests");
    QSpinBox* vertical_fov;
    QSpinBox* flakes;
    QSpinBox* extra_haze;
    QSpinBox* light;
    QSpinBox* hud_percent;
    QSpinBox* menu_percent;
    QComboBox* intro = new QComboBox;
    QCheckBox* reduce_motion = new QCheckBox("Reduce menu motion");
    QCheckBox* highlight_focus = new QCheckBox("High-contrast menu focus");
    QSpinBox* crosswind;
    QCheckBox* occlusion = new QCheckBox("Terrain ambient occlusion");
    QCheckBox* halos = new QCheckBox("Lamp halos");
    QComboBox* tracks = new QComboBox;
    QComboBox* powder = new QComboBox;
    QCheckBox* save_run = nullptr;
    QCheckBox* replay_hud = nullptr;

    Form(QSettings& preferences, Context context) : settings(preferences), saved(read_graphics(settings)) {
        auto* layout = new QFormLayout(this);
        const auto number = [&](const char* label, NumberSetting option, const char* suffix) {
            auto* box = new QSpinBox;
            box->setAccessibleName(label);
            box->setRange(option.minimum, option.maximum);
            box->setSuffix(suffix);
            layout->addRow(label, box);
            return box;
        };
        renderer->addItems(renderers);
        layout->addRow("Renderer", renderer);
        window_width = number("Window width", width_setting, " px");
        window_height = number("Window height", height_setting, " px");
        original_preset->addItems({"Installed", "Low", "Standard", "High", "Very High", "Custom"});
        original_preset->setAccessibleName("Original graphics preset");
        layout->addRow("Original graphics preset", original_preset);
        auto* detail_help = new QLabel("Installed follows the game's saved settings. To edit Custom, open "
                                       "Options → Graphics → Custom → Configure Custom in the original menus. "
                                       "Modern settings below can override the game preset.");
        detail_help->setWordWrap(true);
        layout->addRow(detail_help);
        for (const auto& choice : graphics_presets) preset->addItem(choice.label);
        preset->addItem("Custom");
        preset->setAccessibleName("Graphics preset");
        layout->addRow("Modern graphics preset", preset);
        filtering->addItems(filters);
        filtering->setAccessibleName("Anisotropic filtering");
        layout->addRow("Anisotropic filtering", filtering);
        antialiasing->addItems(sampling);
        antialiasing->setAccessibleName("Anti-aliasing");
        layout->addRow("Anti-aliasing (MSAA)", antialiasing);
        vertical_fov = number("Vertical field of view", fov, "°");
        vertical_fov->setSpecialValueText("Original (73.74°)");
        vertical_fov->setToolTip("Original gives a 90° horizontal view at 4:3. Enter 20–120° to override, "
                                 "or step below 20° to restore Original.");
        visibility->addItem("Original", 0);
        for (int width : visibility_widths) visibility->addItem(QString::number(width), width);
        visibility->setAccessibleName("Scenery visibility width");
        visibility->setToolTip("Full width of the scenery cube, roughly half in each direction. "
                               "Original uses the game's detail settings.");
        layout->addRow("Scenery visibility width", visibility);
        layout->addRow(snow);
        light_snow->addItems(override_choices);
        light_snow->setAccessibleName("Light falling snow");
        layout->addRow("Light falling snow", light_snow);
        connect(snow, &QCheckBox::toggled, light_snow, &QComboBox::setEnabled);
        flakes = number("Flakes relative to course", density, "%");
        flakes->setSpecialValueText("Original");
        flakes->setToolTip("Original uses the game's detail settings. Enter 25–200% of the course count, "
                           "or step below 25% to restore Original.");
        connect(snow, &QCheckBox::toggled, flakes, &QSpinBox::setEnabled);
        course_fog->addItems(override_choices);
        course_fog->setAccessibleName("Course fog");
        course_fog->setToolTip("Original follows the game's detail settings. The supplied courses "
                               "start fog beyond normal viewing distance. Use Additional haze for closer mist.");
        layout->addRow("Course fog", course_fog);
        extra_haze = number("Additional haze", haze, "%");
        layout->addRow(clouds);
        layout->addRow(mountain_fog);
        layout->addRow(lamps);
        layout->addRow(halos);
        connect(lamps, &QCheckBox::toggled, halos, &QCheckBox::setEnabled);
        layout->addRow(occlusion);
        light = number("Directional light", sunlight, "%");
        layout->addRow(shadows);
        layout->addRow(ray_shadows);
        auto* shadow_help = new QLabel("Ray tracing covers static geometry only and requires Vulkan KHR ray queries. "
                                       "Otherwise the game uses shadow maps. Dynamic shadows work without ray tracing.");
        shadow_help->setWordWrap(true);
        layout->addRow(shadow_help);
        contact_shadows->setToolTip("Soft ambient shading beneath the board, independent of dynamic shadows and snow effects.");
        layout->addRow(contact_shadows);
        wobble_snow->setToolTip("Carve wind-shaped snow, kick up powder and collect snow on the deck. "
                                "Course markings and riding physics stay unchanged.");
        layout->addRow(wobble_snow);
        layout->addRow(deck_clearance);
        layout->addRow(fade_ghosts);
        layout->addRow(snow_bounce);
        layout->addRow(snow_glints);
        layout->addRow(smooth);
        layout->addRow(clear_replay_camera);
        layout->addRow(smooth_rider);
        camera->addItems(cameras);
        camera->setAccessibleName("Follow camera");
        layout->addRow("Follow camera", camera);
        crosswind = number("Crosswind (units/s)", wind, "");
        layout->addRow(drifting_snow);
        tracks->addItems(track_choices);
        tracks->setObjectName("boardTracks");
        tracks->setAccessibleName("Board tracks");
        tracks->setToolTip("Game settings uses Persistent with Wobble FX snow. Original leaves short marks. "
                           "Persistent carves the snow and pushes it aside.");
        layout->addRow("Board tracks", tracks);
        powder->addItems({"Game settings", "On", "Off"});
        powder->setAccessibleName("Board spray and landing powder");
        powder->setToolTip("Game settings turns on spray, landing plumes and board coating with Wobble FX snow.");
        layout->addRow("Board spray and powder", powder);
        powder_shadows->setToolTip("Board spray casts shadows on Wobble FX snow only in direct sunlight.");
        fine_powder->setToolTip("Uses a finer powder simulation at higher CPU cost. "
                                "Requires Wobble FX snow and board spray.");
        auto* powder_quality = new QHBoxLayout;
        powder_quality->addWidget(powder_shadows);
        powder_quality->addWidget(fine_powder);
        powder_quality->addStretch();
        layout->addRow(powder_quality);
        auto* board_help = new QLabel("Choose Game settings to follow the original graphics preset. "
                                      "Off disables the effect even if the game enables it.");
        board_help->setWordWrap(true);
        layout->addRow(board_help);
        layout->addRow(new QLabel("<b>Accessibility</b>"));
        hud_percent = number("HUD scale", hud_scale, "%");
        menu_percent = number("Game menu size", menu_size, "%");
        intro->addItems({"Use game setting", "Play", "Skip"});
        intro->setAccessibleName("Opening movie");
        layout->addRow("Opening movie", intro);
        layout->addRow(reduce_motion);
        layout->addRow(highlight_focus);
        auto* motion_help = new QLabel("Reduce motion skips the opening movie unless set to Play, "
                                       "skips page transitions and freezes previews. "
                                       "Use Up and Down to scroll results.");
        motion_help->setWordWrap(true);
        layout->addRow(motion_help);
        display();

        connect(preset, &QComboBox::activated, this, [this](int index) {
            if (index >= 0 && index < int(graphics_presets.size())) display_quality(graphics_presets[index].quality);
        });
        for (auto* box : {filtering, antialiasing, visibility, light_snow})
            connect(box, &QComboBox::currentIndexChanged, this, &Form::match_preset);
        for (auto* box : {clear_replay_camera, smooth_rider, shadows, contact_shadows, powder_shadows,
                          smooth, occlusion, halos, ray_shadows, snow_bounce, snow_glints, drifting_snow, clouds, mountain_fog,
                          wobble_snow, fine_powder, deck_clearance, fade_ghosts})
            connect(box, &QCheckBox::toggled, this, &Form::match_preset);
        const auto enable_fine_powder = [this] {
            fine_powder->setEnabled(wobble_snow->isChecked() && override_values[powder->currentIndex()] != false);
        };
        connect(wobble_snow, &QCheckBox::toggled, this, enable_fine_powder);
        connect(powder, &QComboBox::currentIndexChanged, this, enable_fine_powder);
        enable_fine_powder();

        QString help = "Modern presets leave window size, weather and field of view unchanged. "
                       "Automatic tries Vulkan first, then OpenGL.";
        if (context == Context::Launcher) {
            setObjectName("graphicsPanel");
            save_run = new QCheckBox("Save completed ride as a replay");
            save_run->setToolTip("Choose a new DAT before riding. Only a finish with all checkpoints is saved, on exit.");
            layout->addRow(save_run);
            replay_hud = new QCheckBox("Time and speed on selected recordings (H to toggle)");
            replay_hud->setChecked(settings.value("replayHud", true).toBool());
            layout->addRow(replay_hud);
            hud_percent->setEnabled(replay_hud->isChecked());
            connect(replay_hud, &QCheckBox::toggled, hud_percent, &QSpinBox::setEnabled);
            help.prepend("Settings are saved when opening a course or the original menus. ");
            help += "\n\nSpace: pause or resume. Left / Right: one sample, or hold Shift for one second. "
                    "Home / End: start or finish. F: free camera. Use the mouse and W A S D to fly, "
                    "E / Q for height, Shift for speed. F1 nearer, F2 farther, C cycles cameras. − and = change speed. Esc: close.";
        }
        auto* note = new QLabel(help);
        note->setWordWrap(true);
        layout->addRow(note);
    }

    bool preset_changed() const {
        return original_preset->currentIndex() != int(saved.original.preset);
    }

    OriginalGraphics selected_detail() const {
        // Only the preset is editable here. Keep the original menu's latest Custom draft.
        auto original = read_original_graphics(settings);
        if (preset_changed()) original.preset = GameDetail(original_preset->currentIndex());
        return original;
    }

    GraphicsQuality quality() const {
        return {.anisotropy = 1 << filtering->currentIndex(),
                .samples = 1 << antialiasing->currentIndex(),
                .light_snow = override_values[light_snow->currentIndex()],
                .clear_replay_camera = clear_replay_camera->isChecked(),
                .smooth_rider = smooth_rider->isChecked(),
                .shadows = shadows->isChecked(),
                .contact_shadows = contact_shadows->isChecked(),
                .powder_shadows = powder_shadows->isChecked(),
                .smooth_camera = smooth->isChecked(),
                .terrain_occlusion = occlusion->isChecked(),
                .lamp_halos = halos->isChecked(),
                .ray_shadows = ray_shadows->isChecked(),
                .snow_bounce = snow_bounce->isChecked(),
                .snow_glints = snow_glints->isChecked(),
                .drifting_snow = drifting_snow->isChecked(),
                .clouds = clouds->isChecked(),
                .mountain_fog = mountain_fog->isChecked(),
                .wobble_snow = wobble_snow->isChecked(),
                .fine_powder = fine_powder->isChecked(),
                .deck_clearance = deck_clearance->isChecked(),
                .fade_ghosts = fade_ghosts->isChecked(),
                .visibility_width = visibility->currentData().toInt()};
    }

    void match_preset() {
        const auto choice = std::ranges::find(graphics_presets, quality(), &GraphicsPreset::quality);
        preset->setCurrentIndex(int(choice - graphics_presets.begin()));
    }

    void display_quality(const GraphicsQuality& value) {
        filtering->setCurrentIndex(std::countr_zero(unsigned(value.anisotropy)));
        antialiasing->setCurrentIndex(std::countr_zero(unsigned(value.samples)));
        light_snow->setCurrentIndex(!value.light_snow ? 0 : *value.light_snow ? 1 : 2);
        clear_replay_camera->setChecked(value.clear_replay_camera);
        smooth_rider->setChecked(value.smooth_rider);
        shadows->setChecked(value.shadows);
        contact_shadows->setChecked(value.contact_shadows);
        powder_shadows->setChecked(value.powder_shadows);
        smooth->setChecked(value.smooth_camera);
        occlusion->setChecked(value.terrain_occlusion);
        halos->setChecked(value.lamp_halos);
        ray_shadows->setChecked(value.ray_shadows);
        snow_bounce->setChecked(value.snow_bounce);
        snow_glints->setChecked(value.snow_glints);
        wobble_snow->setChecked(value.wobble_snow);
        fine_powder->setChecked(value.fine_powder);
        deck_clearance->setChecked(value.deck_clearance);
        fade_ghosts->setChecked(value.fade_ghosts);
        drifting_snow->setChecked(value.drifting_snow);
        clouds->setChecked(value.clouds);
        mountain_fog->setChecked(value.mountain_fog);
        visibility->setCurrentIndex(visibility->findData(value.visibility_width));
        match_preset();
    }

    void display() {
        renderer->setCurrentIndex(saved.renderer);
        window_width->setValue(saved.width);
        window_height->setValue(saved.height);
        original_preset->setCurrentIndex(int(saved.original.preset));
        display_quality(saved.quality);
        camera->setCurrentIndex(saved.camera);
        vertical_fov->setValue(saved.vertical_fov);
        flakes->setValue(saved.flakes);
        course_fog->setCurrentIndex(saved.course_fog);
        extra_haze->setValue(saved.extra_haze);
        light->setValue(saved.light);
        hud_percent->setValue(saved.hud_percent);
        menu_percent->setValue(saved.menu.size_percent);
        intro->setCurrentIndex(int(saved.menu.intro));
        reduce_motion->setChecked(saved.menu.reduce_motion);
        highlight_focus->setChecked(saved.menu.highlight_focus);
        crosswind->setValue(saved.crosswind);
        snow->setChecked(saved.snow);
        flakes->setEnabled(saved.snow);
        lamps->setChecked(saved.lamps);
        halos->setEnabled(saved.lamps);
        tracks->setCurrentIndex(saved.tracks ? int(*saved.tracks) + 1 : 0);
        powder->setCurrentIndex(!saved.powder ? 0 : *saved.powder ? 1 : 2);
        light_snow->setEnabled(saved.snow);
    }
};

GraphicsEditor::GraphicsEditor(QSettings& settings, Context context) : form_(new Form(settings, context)) {
    setWidgetResizable(true);
    setWidget(form_);
}

void GraphicsEditor::refresh() {
    form_->settings.sync();
    const auto saved = read_graphics(form_->settings);
    // Changing just the original preset or draft shouldn't reset pending modern edits.
    if (saved.original.preset != form_->saved.original.preset)
        form_->original_preset->setCurrentIndex(int(saved.original.preset));
    form_->saved.original = saved.original;
    if (saved == form_->saved) return;
    form_->saved = saved;
    form_->display();
}

void GraphicsEditor::save() {
    auto& settings = form_->settings;
    settings.sync();
    if (form_->preset_changed()) save_original_graphics(settings, form_->selected_detail());
    settings.setValue("renderer", form_->renderer->currentText());
    settings.setValue(width_setting.key, form_->window_width->value());
    settings.setValue(height_setting.key, form_->window_height->value());
    const auto quality = form_->quality();
    settings.setValue("anisotropy", quality.anisotropy);
    settings.setValue("msaa", quality.samples);
    if (quality.light_snow) settings.setValue("lightSnow", *quality.light_snow);
    else settings.remove("lightSnow");
    settings.setValue("replayClearance", quality.clear_replay_camera);
    settings.setValue("smoothRider", quality.smooth_rider);
    settings.remove("quality");
    if (form_->camera->currentIndex()) settings.setValue("camera", form_->camera->currentText());
    else settings.remove("camera");
    if (form_->vertical_fov->value() == original_lens) settings.remove(fov.key);
    else settings.setValue(fov.key, form_->vertical_fov->value());
    if (form_->flakes->value() == original_density) settings.remove(density.key);
    else settings.setValue(density.key, form_->flakes->value());
    settings.setValue("courseFog", form_->course_fog->currentText());
    settings.setValue(haze.key, form_->extra_haze->value());
    settings.setValue(sunlight.key, form_->light->value());
    settings.setValue(hud_scale.key, form_->hud_percent->value());
    settings.setValue(menu_size.key, form_->menu_percent->value());
    settings.setValue(intro_mode.key, form_->intro->currentIndex());
    settings.setValue("reduceMenuMotion", form_->reduce_motion->isChecked());
    settings.setValue("highlightMenuFocus", form_->highlight_focus->isChecked());
    settings.setValue(wind.key, form_->crosswind->value());
    settings.setValue("snow", form_->snow->isChecked());
    settings.setValue("lamps", form_->lamps->isChecked());
    settings.setValue("shadows", form_->shadows->isChecked());
    settings.setValue("contactShadows", quality.contact_shadows);
    settings.setValue("powderShadows", quality.powder_shadows);
    settings.setValue("smoothCamera", form_->smooth->isChecked());
    settings.setValue("terrainOcclusion", form_->occlusion->isChecked());
    settings.setValue("lampHalos", form_->halos->isChecked());
    settings.setValue("rayShadows", quality.ray_shadows);
    settings.setValue("snowBounce", quality.snow_bounce);
    settings.setValue("snowGlints", quality.snow_glints);
    settings.setValue("wobbleSnow", quality.wobble_snow);
    settings.setValue("finePowder", quality.fine_powder);
    settings.setValue("deckClearance", quality.deck_clearance);
    settings.setValue("fadeGhosts", quality.fade_ghosts);
    settings.setValue("driftingSnow", quality.drifting_snow);
    settings.setValue("clouds", quality.clouds);
    settings.setValue("mountainFog", quality.mountain_fog);
    settings.setValue("visibilityWidth", quality.visibility_width);
    if (form_->tracks->currentIndex()) settings.setValue("boardTracks", form_->tracks->currentText());
    else settings.remove("boardTracks");
    settings.remove("marks");
    if (const auto powder = override_values[form_->powder->currentIndex()]) settings.setValue("powder", *powder);
    else settings.remove("powder");
    if (form_->replay_hud) settings.setValue("replayHud", form_->replay_hud->isChecked());
    form_->saved = read_graphics(settings);
    form_->original_preset->setCurrentIndex(int(form_->saved.original.preset));
}

void GraphicsEditor::append_rider_arguments(QStringList& arguments) const {
    append_renderer(arguments, form_->renderer->currentIndex(), form_->window_width->value(),
                    form_->window_height->value(), form_->quality());
    append_detail(arguments, form_->selected_detail());
}

void GraphicsEditor::append_course_arguments(QStringList& arguments, CourseLaunch mode) const {
    const bool show_hud = mode == CourseLaunch::Ride ||
                          (mode != CourseLaunch::Terrain && form_->replay_hud->isChecked());
    append_course(arguments, form_->saved, mode, show_hud);
}

bool GraphicsEditor::record_ride() const {
    return form_->save_run->isChecked();
}

void show_graphics_menu(QWidget* parent) {
    QSettings settings("boarderzone-native", "viewer");
    QDialog dialog(parent);
    dialog.setWindowTitle("Graphics");
    auto* layout = new QVBoxLayout(&dialog);
    auto* editor = new GraphicsEditor(settings, GraphicsEditor::Context::Menu);
    layout->addWidget(editor);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        editor->save();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(&dialog, "Graphics", "Could not save graphics settings.");
            return;
        }
        dialog.accept();
    });
    dialog.resize(480, 520);
    dialog.exec();
}

QStringList live_graphics_arguments() {
    QStringList args;
    append_course(args, read_graphics(QSettings("boarderzone-native", "viewer")), GraphicsEditor::CourseLaunch::Ride, true);
    return args;
}

void apply_live_graphics(ViewOptions& view) {
    const auto graphics = read_graphics(QSettings("boarderzone-native", "viewer"));
    view.renderer = graphics.renderer ? renderers.at(graphics.renderer).toLower().toStdString() : "";
    view.quality = graphics.quality;
    view.original_graphics = graphics.original;
    view.width = graphics.width;
    view.height = graphics.height;
    view.camera = graphics.camera ? std::optional(graphics.camera) : std::nullopt;
    view.vertical_fov = graphics.vertical_fov == original_lens ? original_vertical_fov : float(graphics.vertical_fov);
    view.wind = graphics.crosswind;
    view.snow = graphics.snow;
    view.snow_density = graphics.flakes == original_density ? 0 : graphics.flakes;
    view.course_fog = override_values[graphics.course_fog];
    view.haze = graphics.extra_haze;
    view.lamps = graphics.lamps;
    view.tracks = graphics.tracks;
    view.powder = graphics.powder;
    view.sunlight = graphics.light;
    view.hud = true;
    view.hud_scale = graphics.hud_percent / 100.f;
}
} // namespace boarder
