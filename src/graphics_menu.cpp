#include "graphics_menu.hpp"
#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "detail_settings.hpp"
#include "display_modes.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace boarder {
namespace {
const QStringList renderers{"Automatic", "Vulkan", "OpenGL"};
const QStringList filters{"Off", "2×", "4×", "8×", "16×"};
const QStringList sampling{"Off", "2×", "4×"};
constexpr std::array ray_sample_counts{1, 4, 8};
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
// Reserve one spin-box step below the supported range for Display default.
constexpr int display_default = ViewOptions::min_frame_limit_fps - 1;
constexpr NumberSetting frame_limit{"frameLimit", display_default, ViewOptions::max_frame_limit_fps, display_default};

int frame_limit_fps(int selection) {
    return selection == display_default ? 0 : selection;
}

QSize read_resolution(const QSettings& settings) {
    if (!settings.contains(width_setting.key) && !settings.contains(height_setting.key)) return {};
    return {width_setting.read(settings), height_setting.read(settings)};
}

bool valid_resolution(QSize size) {
    return size.width() >= width_setting.minimum && size.width() <= width_setting.maximum &&
           size.height() >= height_setting.minimum && size.height() <= height_setting.maximum;
}

QSize automatic_resolution(QSize current) {
    if (current.isEmpty()) return {width_setting.initial, height_setting.initial};
    if (current.width() > width_setting.maximum || current.height() > height_setting.maximum)
        current.scale(width_setting.maximum, height_setting.maximum, Qt::KeepAspectRatio);
    return current.expandedTo({width_setting.minimum, height_setting.minimum});
}

QSize resolve_resolution(QSize fixed, const QScreen* screen) {
    if (!fixed.isEmpty()) return fixed;
    return automatic_resolution(screen ? current_screen_resolution(*screen) : QSize{});
}

QString resolution_label(QSize size) {
    return QString("%1 × %2").arg(size.width()).arg(size.height());
}

QString resolution_preset_label(QSize size) {
    constexpr std::array aspects{std::pair{5. / 4., "5:4"}, std::pair{4. / 3., "4:3"},
                                 std::pair{3. / 2., "3:2"}, std::pair{16. / 10., "16:10"},
                                 std::pair{16. / 9., "16:9"}, std::pair{32. / 9., "32:9"}};
    const auto ratio = double(size.width()) / size.height();
    for (const auto& [aspect, label] : aspects)
        if (std::abs(ratio - aspect) < aspect * .01) return resolution_label(size) + " · " + label;
    return ratio >= 2.2 ? resolution_label(size) + " · Ultrawide" : resolution_label(size);
}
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
    int renderer, camera, course_fog;
    QSize resolution;
    int frame_limit_fps;
    GraphicsQuality quality;
    int vertical_fov, flakes, extra_haze, light, hud_percent, crosswind;
    bool snow, lamps, replay_hud;
    std::optional<BoardTracks> tracks;
    std::optional<bool> powder;
    OriginalGraphics original;
    MenuPresentation menu;
    bool operator==(const Graphics&) const = default;
};

// Share the persisted names between reading and writing optional modern effects.
constexpr std::pair<const char*, bool GraphicsQuality::*> quality_switches[] = {
    {"replayClearance", &GraphicsQuality::clear_replay_camera},
    {"smoothRider", &GraphicsQuality::smooth_rider},
    {"smoothNormals", &GraphicsQuality::smooth_normals},
    {"shadows", &GraphicsQuality::shadows},
    {"contactShadows", &GraphicsQuality::contact_shadows},
    {"powderShadows", &GraphicsQuality::powder_shadows},
    {"smoothCamera", &GraphicsQuality::smooth_camera},
    {"foliageMips", &GraphicsQuality::foliage_mips},
    {"transparentMips", &GraphicsQuality::transparent_mips},
    {"terrainOcclusion", &GraphicsQuality::terrain_occlusion},
    {"lampHalos", &GraphicsQuality::lamp_halos},
    {"rayShadows", &GraphicsQuality::ray_shadows},
    {"rayOcclusion", &GraphicsQuality::ray_occlusion},
    {"rayBounce", &GraphicsQuality::ray_bounce},
    {"rayReflections", &GraphicsQuality::ray_reflections},
    {"rayDenoise", &GraphicsQuality::ray_denoise},
    {"snowBounce", &GraphicsQuality::snow_bounce},
    {"snowGlints", &GraphicsQuality::snow_glints},
    {"bloom", &GraphicsQuality::bloom},
    {"autoExposure", &GraphicsQuality::auto_exposure},
    {"driftingSnow", &GraphicsQuality::drifting_snow},
    {"clouds", &GraphicsQuality::clouds},
    {"mountainFog", &GraphicsQuality::mountain_fog},
    {"wobbleSnow", &GraphicsQuality::wobble_snow},
    {"finePowder", &GraphicsQuality::fine_powder},
    {"deckClearance", &GraphicsQuality::deck_clearance},
    {"fadeGhosts", &GraphicsQuality::fade_ghosts},
};

GraphicsQuality read_quality(const QSettings& settings) {
    const auto previous_preset = settings.value("quality");
    bool has_preferences = previous_preset.isValid();
    const auto preference = [&](const char* key) {
        auto value = settings.value(key);
        has_preferences |= value.isValid();
        return value;
    };
    GraphicsQuality quality;
    if (previous_preset.toString() == "Enhanced") {
        // The old preset predated the newer lighting, snow and draw-distance effects.
        quality.anisotropy = enhanced_quality.anisotropy;
        quality.light_snow = enhanced_quality.light_snow;
        quality.clear_replay_camera = enhanced_quality.clear_replay_camera;
        quality.smooth_rider = enhanced_quality.smooth_rider;
    }
    const auto factor = [&](const char* key, int fallback, int maximum) {
        const int value = preference(key).toInt();
        return value >= 1 && value <= maximum && !(value & (value - 1)) ? value : fallback;
    };
    quality.anisotropy = factor("anisotropy", quality.anisotropy, 16);
    quality.samples = factor("msaa", quality.samples, 4);
    const int rays = preference("raySamples").toInt();
    if (std::ranges::contains(ray_sample_counts, rays)) quality.ray_samples = rays;
    const auto light_snow = preference("lightSnow");
    if (!light_snow.toString().isEmpty()) quality.light_snow = light_snow.toBool();
    const int visibility = preference("visibilityWidth").toInt();
    if (std::ranges::find(visibility_widths, visibility) != visibility_widths.end())
        quality.visibility_width = visibility;
    for (const auto& [key, field] : quality_switches) {
        const auto value = preference(key);
        if (value.isValid()) quality.*field = value.toBool();
    }
    return has_preferences ? quality : enhanced_quality;
}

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
    return {index("renderer", renderers), index("camera", cameras), index("courseFog", override_choices),
            read_resolution(settings), frame_limit_fps(frame_limit.read(settings)), read_quality(settings),
            fov.read(settings), density.read(settings), haze.read(settings), sunlight.read(settings),
            hud_scale.read(settings), wind.read(settings), settings.value("snow", true).toBool(),
            settings.value("lamps", true).toBool(), settings.value("replayHud", true).toBool(), tracks, powder,
            read_original_graphics(settings), read_presentation(settings)};
}

void write_graphics(QSettings& settings, const Graphics& graphics, bool edit_replay_hud) {
    settings.setValue("renderer", renderers.at(graphics.renderer));
    settings.setValue(frame_limit.key, graphics.frame_limit_fps);
    if (graphics.resolution.isEmpty()) {
        settings.remove(width_setting.key);
        settings.remove(height_setting.key);
    } else {
        settings.setValue(width_setting.key, graphics.resolution.width());
        settings.setValue(height_setting.key, graphics.resolution.height());
    }
    const auto& quality = graphics.quality;
    settings.setValue("anisotropy", quality.anisotropy);
    settings.setValue("msaa", quality.samples);
    settings.setValue("raySamples", quality.ray_samples);
    if (quality.light_snow) settings.setValue("lightSnow", *quality.light_snow);
    else settings.remove("lightSnow");
    for (const auto& [key, field] : quality_switches) settings.setValue(key, quality.*field);
    settings.setValue("visibilityWidth", quality.visibility_width);
    settings.remove("quality");

    if (graphics.camera) settings.setValue("camera", cameras.at(graphics.camera));
    else settings.remove("camera");
    if (graphics.vertical_fov == original_lens) settings.remove(fov.key);
    else settings.setValue(fov.key, graphics.vertical_fov);
    if (graphics.flakes == original_density) settings.remove(density.key);
    else settings.setValue(density.key, graphics.flakes);
    settings.setValue("courseFog", override_choices.at(graphics.course_fog));
    settings.setValue(haze.key, graphics.extra_haze);
    settings.setValue(sunlight.key, graphics.light);
    settings.setValue(hud_scale.key, graphics.hud_percent);
    settings.setValue(menu_size.key, graphics.menu.size_percent);
    settings.setValue(intro_mode.key, int(graphics.menu.intro));
    settings.setValue("reduceMenuMotion", graphics.menu.reduce_motion);
    settings.setValue("highlightMenuFocus", graphics.menu.highlight_focus);
    settings.setValue(wind.key, graphics.crosswind);
    settings.setValue("snow", graphics.snow);
    settings.setValue("lamps", graphics.lamps);
    if (graphics.tracks) settings.setValue("boardTracks", track_choices.at(int(*graphics.tracks) + 1));
    else settings.remove("boardTracks");
    settings.remove("marks");
    if (graphics.powder) settings.setValue("powder", *graphics.powder);
    else settings.remove("powder");
    if (edit_replay_hud) settings.setValue("replayHud", graphics.replay_hud);
}

enum class Merge { refresh, save };

Graphics merge_graphics(const Graphics& previous, Graphics draft, const Graphics& disk, Merge operation) {
    // On return from the game, apply its changed fields without dropping unrelated edits.
    // Before a launch/save, a pending deliberate edit wins over a newer disk value.
    const auto merge_field = [operation](const auto& before, auto& pending, const auto& saved) {
        if (saved != before && (operation == Merge::refresh || pending == before))
            pending = saved;
    };
    const auto accept_change = [&](auto field) {
        merge_field(previous.*field, draft.*field, disk.*field);
    };
    accept_change(&Graphics::renderer);
    accept_change(&Graphics::camera);
    accept_change(&Graphics::course_fog);
    accept_change(&Graphics::resolution);
    accept_change(&Graphics::frame_limit_fps);
    accept_change(&Graphics::vertical_fov);
    accept_change(&Graphics::flakes);
    accept_change(&Graphics::extra_haze);
    accept_change(&Graphics::light);
    accept_change(&Graphics::hud_percent);
    accept_change(&Graphics::crosswind);
    accept_change(&Graphics::snow);
    accept_change(&Graphics::lamps);
    accept_change(&Graphics::replay_hud);
    accept_change(&Graphics::tracks);
    accept_change(&Graphics::powder);
    accept_change(&Graphics::menu);

    // The preset is derived from the individual settings, not a single edit.
    const auto accept_quality = [&](auto field) {
        merge_field(previous.quality.*field, draft.quality.*field, disk.quality.*field);
    };
    accept_quality(&GraphicsQuality::anisotropy);
    accept_quality(&GraphicsQuality::samples);
    accept_quality(&GraphicsQuality::ray_samples);
    accept_quality(&GraphicsQuality::light_snow);
    accept_quality(&GraphicsQuality::visibility_width);
    for (const auto& setting : quality_switches) accept_quality(setting.second);

    if (operation == Merge::refresh && previous.original.preset != disk.original.preset)
        draft.original = disk.original;
    return draft;
}

void append_renderer(QStringList& args, int renderer, QSize resolution, int limit_fps, const GraphicsQuality& quality) {
    if (renderer) args << "--renderer=" + renderers.at(renderer).toLower();
    if (limit_fps) args << "--frame-limit" << QString::number(limit_fps);
    args << "--size-in-pixels" << "--width" << QString::number(resolution.width())
         << "--height" << QString::number(resolution.height())
         << "--anisotropy" << QString::number(quality.anisotropy) << "--msaa" << QString::number(quality.samples);
}

void append_detail(QStringList& args, const OriginalGraphics& original) {
    if (original.preset != GameDetail::installed)
        args << "--game-detail" << QString::fromStdString(detail_argument(original));
}

void append_course(QStringList& args, const Graphics& graphics, GraphicsEditor::CourseLaunch mode, bool show_hud,
                   const QScreen* screen) {
    using CourseLaunch = GraphicsEditor::CourseLaunch;
    const bool board_motion = mode != CourseLaunch::Terrain;
    append_renderer(args, graphics.renderer, resolve_resolution(graphics.resolution, screen),
                    graphics.frame_limit_fps, graphics.quality);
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
    args << (graphics.quality.foliage_mips ? "--foliage-mips" : "--no-foliage-mips");
    args << (graphics.quality.transparent_mips ? "--transparent-mips" : "--no-transparent-mips");
    args << (graphics.quality.smooth_normals ? "--smooth-normals" : "--no-smooth-normals");
    if (graphics.quality.terrain_occlusion) args << "--terrain-occlusion";
    args << (graphics.quality.lamp_halos ? "--lamp-halos" : "--no-lamp-halos");
    if (graphics.quality.ray_shadows) args << "--ray-shadows";
    if (graphics.quality.ray_occlusion) args << "--ray-occlusion";
    args << (graphics.quality.ray_bounce ? "--ray-bounce" : "--no-ray-bounce");
    args << (graphics.quality.ray_reflections ? "--ray-reflections" : "--no-ray-reflections");
    args << (graphics.quality.ray_denoise ? "--ray-denoise" : "--no-ray-denoise");
    if (graphics.quality.ray_samples != 1) args << "--ray-samples" << QString::number(graphics.quality.ray_samples);
    if (graphics.quality.snow_bounce) args << "--snow-bounce";
    args << (graphics.quality.snow_glints ? "--snow-glints" : "--no-snow-glints");
    if (graphics.quality.bloom) args << "--bloom";
    if (graphics.quality.auto_exposure) args << "--auto-exposure";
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

QSize selected_display_resolution() {
    return read_resolution(QSettings("boarderzone-native", "viewer"));
}

struct GraphicsEditor::Form final : QWidget {
    QSettings& settings;
    Graphics saved;
    std::function<void()> quality_changed;
    QComboBox* renderer = new QComboBox;
    QComboBox* original_preset = new QComboBox;
    QComboBox* preset = new QComboBox;
    QComboBox* filtering = new QComboBox;
    QCheckBox* foliage_mips = new QCheckBox("Filter tree edges");
    QCheckBox* transparent_mips = new QCheckBox("Filter other transparent scenery");
    QComboBox* antialiasing = new QComboBox;
    QComboBox* visibility = new QComboBox;
    QComboBox* course_fog = new QComboBox;
    QComboBox* resolution = new QComboBox;
    QSpinBox* limit_fps;
    ScreenResolutions resolutions;
    QMetaObject::Connection window_screen_changed, screen_geometry_changed;
    QComboBox* light_snow = new QComboBox;
    QCheckBox* clear_replay_camera = new QCheckBox("Lift race replay cameras over terrain");
    QCheckBox* smooth_rider = new QCheckBox("Smooth recorded rider and board turns");
    QCheckBox* smooth_normals = new QCheckBox("Smooth surface lighting");
    QComboBox* camera = new QComboBox;
    QCheckBox* snow = new QCheckBox("Snowfall");
    QCheckBox* lamps = new QCheckBox("Course lights");
    QCheckBox* shadows = new QCheckBox("Dynamic shadows");
    QCheckBox* contact_shadows = new QCheckBox("Board contact shadows");
    QCheckBox* powder_shadows = new QCheckBox("Powder cloud shadows");
    QCheckBox* fine_powder = new QCheckBox("Fine powder");
    QCheckBox* ray_shadows = new QCheckBox("Ray-traced shadows");
    QCheckBox* ray_occlusion = new QCheckBox("Ray-traced occlusion");
    QCheckBox* ray_bounce = new QCheckBox("Ray-traced bounce lighting");
    QCheckBox* ray_reflections = new QCheckBox("Ray-traced reflections");
    QCheckBox* ray_denoise = new QCheckBox("Denoise bounce lighting and reflections");
    QComboBox* ray_samples = new QComboBox;
    QCheckBox* snow_bounce = new QCheckBox("Snow bounce lighting");
    QCheckBox* snow_glints = new QCheckBox("Sun glints on snow");
    QCheckBox* bloom = new QCheckBox("Bloom");
    QCheckBox* auto_exposure = new QCheckBox("Auto exposure");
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
        resolution->setObjectName("resolution");
        resolution->setAccessibleName("Resolution");
        resolution->setToolTip("Automatic uses the current screen resolution. Fixed sizes do not change when you move to another screen.");
        layout->addRow("Resolution", resolution);
        limit_fps = number("Frame limit", frame_limit, " FPS");
        limit_fps->setObjectName(frame_limit.key);
        limit_fps->setSpecialValueText("Display default");
        limit_fps->setToolTip("Enter a frame rate such as 40 or 60 FPS. Step below 30 FPS to restore "
                              "Display default, which adds no frame limit.");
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
        preset->setToolTip("Enhanced is recommended for new installations. Classic uses the original presentation.");
        layout->addRow("Modern graphics preset", preset);
        filtering->addItems(filters);
        filtering->setAccessibleName("Anisotropic filtering");
        layout->addRow("Anisotropic filtering", filtering);
        foliage_mips->setToolTip("Reduce color fringes on distant branches where trees use mipmaps.");
        transparent_mips->setToolTip("Reduce color fringes on other distant, non-animated scenery with transparency and mipmaps.");
        layout->addRow(foliage_mips);
        layout->addRow(transparent_mips);
        smooth_normals->setToolTip("Hide the facets and seams on snow, rocks, trees and riders. "
                                   "Sharp edges stay sharp and riding stays unchanged.");
        layout->addRow(smooth_normals);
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
        ray_occlusion->setToolTip("Trace how much sky reaches the ground instead of using baked terrain occlusion.");
        layout->addRow(ray_occlusion);
        ray_bounce->setToolTip("Light surfaces with color bounced from nearby terrain and scenery.");
        layout->addRow(ray_bounce);
        ray_reflections->setToolTip("Reflect nearby terrain and scenery using approximate surface colors.");
        layout->addRow(ray_reflections);
        ray_denoise->setToolTip("Reduce grain in ray-traced bounce lighting and reflections only.");
        layout->addRow(ray_denoise);
        for (int count : ray_sample_counts) ray_samples->addItem(QString::number(count), count);
        ray_samples->setAccessibleName("Ray samples");
        ray_samples->setToolTip("Rays per pixel for each enabled effect. More rays reduce noise but cost more GPU time.");
        auto* ray_budget = new QHBoxLayout;
        ray_budget->addWidget(new QLabel("Ray samples"));
        ray_budget->addWidget(ray_samples);
        ray_budget->addStretch();
        layout->addRow(ray_budget);
        auto* ray_help = new QLabel("Rays trace only the static course, not riders or moving objects. "
                                    "Without Vulkan ray queries, the selected effects use shadow maps, terrain "
                                    "occlusion, snow bounce lighting or the game's environment maps instead.");
        ray_help->setWordWrap(true);
        layout->addRow(ray_help);
        contact_shadows->setToolTip("Soft ambient shading beneath the board, independent of dynamic shadows and snow effects.");
        layout->addRow(contact_shadows);
        wobble_snow->setToolTip("Carve wind-shaped snow, kick up powder and collect snow on the deck. "
                                "Course markings and riding physics stay unchanged.");
        layout->addRow(wobble_snow);
        layout->addRow(deck_clearance);
        layout->addRow(fade_ghosts);
        layout->addRow(snow_bounce);
        layout->addRow(snow_glints);
        auto* effects = new QHBoxLayout;
        effects->addWidget(bloom);
        effects->addWidget(auto_exposure);
        effects->addStretch();
        layout->addRow(effects);
        auto* effects_help = new QLabel("Bloom adds a soft glow around highlights. Auto exposure adjusts the "
                                        "course image to the light in the scene, not your screen brightness. "
                                        "Neither effect changes the HUD.");
        effects_help->setWordWrap(true);
        layout->addRow(effects_help);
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
        display(saved);

        connect(preset, &QComboBox::activated, this, [this](int index) {
            if (index >= 0 && index < int(graphics_presets.size())) display_quality(graphics_presets[index].quality);
        });
        for (auto* box : {filtering, antialiasing, visibility, light_snow, ray_samples})
            connect(box, &QComboBox::currentIndexChanged, this, &Form::match_preset);
        for (auto* box : {foliage_mips, transparent_mips, clear_replay_camera, smooth_rider, smooth_normals,
                          shadows, contact_shadows, powder_shadows,
                          smooth, occlusion, halos, ray_shadows, ray_occlusion, ray_bounce, ray_reflections,
                          ray_denoise, snow_bounce, snow_glints,
                          bloom, auto_exposure, drifting_snow, clouds, mountain_fog,
                          wobble_snow, fine_powder, deck_clearance, fade_ghosts})
            connect(box, &QCheckBox::toggled, this, &Form::match_preset);
        const auto enable_ray_denoise = [this] {
            ray_denoise->setEnabled(ray_bounce->isChecked() || ray_reflections->isChecked());
        };
        connect(ray_bounce, &QCheckBox::toggled, this, enable_ray_denoise);
        connect(ray_reflections, &QCheckBox::toggled, this, enable_ray_denoise);
        enable_ray_denoise();
        const auto enable_fine_powder = [this] {
            fine_powder->setEnabled(wobble_snow->isChecked() && override_values[powder->currentIndex()] != false);
        };
        connect(wobble_snow, &QCheckBox::toggled, this, enable_fine_powder);
        connect(powder, &QComboBox::currentIndexChanged, this, enable_fine_powder);
        enable_fine_powder();

        QString help = "Modern presets leave resolution, frame limit, weather and field of view unchanged. "
                       "The Automatic renderer tries Vulkan first, then OpenGL.";
        if (context == Context::Launcher) {
            setObjectName("graphicsPanel");
            save_run = new QCheckBox("Save completed ride as a replay");
            save_run->setToolTip("Choose a new DAT before riding. Only a finish with all checkpoints is saved, on exit.");
            layout->addRow(save_run);
            replay_hud = new QCheckBox("Time and speed on selected recordings (H to toggle)");
            replay_hud->setChecked(saved.replay_hud);
            layout->addRow(replay_hud);
            hud_percent->setEnabled(replay_hud->isChecked());
            connect(replay_hud, &QCheckBox::toggled, hud_percent, &QSpinBox::setEnabled);
            help.prepend("Settings are saved when opening a course or a game menu. ");
            help += "\n\nSpace: pause or resume. Left / Right: one sample, or hold Shift for one second. "
                    "Home / End: start or finish. F: free camera. Use the mouse and W A S D to fly, "
                    "E / Q for height, Shift for speed. F1 nearer, F2 farther, C cycles cameras. − and = change speed. Esc: close.";
        }
        auto* note = new QLabel(help);
        note->setWordWrap(true);
        layout->addRow(note);
    }

    OriginalGraphics selected_detail(OriginalGraphics original) const {
        // Only the preset is editable here. Keep the original menu's latest Custom draft.
        if (original_preset->currentIndex() != int(saved.original.preset))
            original.preset = GameDetail(original_preset->currentIndex());
        return original;
    }

    Graphics selection(const OriginalGraphics& original) const {
        return {renderer->currentIndex(), camera->currentIndex(), course_fog->currentIndex(),
                resolution->currentData().toSize(), frame_limit_fps(limit_fps->value()), quality(),
                vertical_fov->value(), flakes->value(),
                extra_haze->value(), light->value(), hud_percent->value(), crosswind->value(),
                snow->isChecked(), lamps->isChecked(), replay_hud ? replay_hud->isChecked() : saved.replay_hud,
                tracks->currentIndex() ? std::optional(BoardTracks(tracks->currentIndex() - 1)) : std::nullopt,
                override_values[powder->currentIndex()], selected_detail(original),
                {menu_percent->value(), reduce_motion->isChecked(), highlight_focus->isChecked(),
                 IntroPreference(intro->currentIndex())}};
    }

    void show_selection(const Graphics& value, const Graphics& draft) {
        if (value != draft) display(value);
        else original_preset->setCurrentIndex(int(value.original.preset));
    }

    GraphicsQuality quality() const {
        return {.anisotropy = 1 << filtering->currentIndex(),
                .samples = 1 << antialiasing->currentIndex(),
                .light_snow = override_values[light_snow->currentIndex()],
                .clear_replay_camera = clear_replay_camera->isChecked(),
                .smooth_rider = smooth_rider->isChecked(),
                .smooth_normals = smooth_normals->isChecked(),
                .shadows = shadows->isChecked(),
                .contact_shadows = contact_shadows->isChecked(),
                .powder_shadows = powder_shadows->isChecked(),
                .smooth_camera = smooth->isChecked(),
                .foliage_mips = foliage_mips->isChecked(),
                .transparent_mips = transparent_mips->isChecked(),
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
                .visibility_width = visibility->currentData().toInt(),
                .ray_occlusion = ray_occlusion->isChecked(),
                .ray_samples = ray_samples->currentData().toInt(),
                .bloom = bloom->isChecked(),
                .auto_exposure = auto_exposure->isChecked(),
                .ray_bounce = ray_bounce->isChecked(),
                .ray_reflections = ray_reflections->isChecked(),
                .ray_denoise = ray_denoise->isChecked()};
    }

    void match_preset() {
        const auto choice = std::ranges::find(graphics_presets, quality(), &GraphicsPreset::quality);
        preset->setCurrentIndex(int(choice - graphics_presets.begin()));
        if (quality_changed) quality_changed();
    }

    void display_quality(const GraphicsQuality& value) {
        filtering->setCurrentIndex(std::countr_zero(unsigned(value.anisotropy)));
        antialiasing->setCurrentIndex(std::countr_zero(unsigned(value.samples)));
        light_snow->setCurrentIndex(!value.light_snow ? 0 : *value.light_snow ? 1 : 2);
        clear_replay_camera->setChecked(value.clear_replay_camera);
        smooth_rider->setChecked(value.smooth_rider);
        smooth_normals->setChecked(value.smooth_normals);
        shadows->setChecked(value.shadows);
        contact_shadows->setChecked(value.contact_shadows);
        powder_shadows->setChecked(value.powder_shadows);
        smooth->setChecked(value.smooth_camera);
        foliage_mips->setChecked(value.foliage_mips);
        transparent_mips->setChecked(value.transparent_mips);
        occlusion->setChecked(value.terrain_occlusion);
        halos->setChecked(value.lamp_halos);
        ray_shadows->setChecked(value.ray_shadows);
        ray_occlusion->setChecked(value.ray_occlusion);
        ray_bounce->setChecked(value.ray_bounce);
        ray_reflections->setChecked(value.ray_reflections);
        ray_denoise->setChecked(value.ray_denoise);
        ray_samples->setCurrentIndex(ray_samples->findData(value.ray_samples));
        snow_bounce->setChecked(value.snow_bounce);
        snow_glints->setChecked(value.snow_glints);
        bloom->setChecked(value.bloom);
        auto_exposure->setChecked(value.auto_exposure);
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

    void display_resolutions(QSize selected) {
        const QSignalBlocker blocked(resolution);
        resolution->clear();
        resolution->addItem(QString("Automatic — %1 (recommended)")
                                .arg(resolution_label(automatic_resolution(resolutions.current))));
        for (const auto size : resolutions.presets)
            if (valid_resolution(size)) resolution->addItem(resolution_preset_label(size), size);

        int index = 0;
        if (!selected.isEmpty()) {
            index = resolution->findData(selected);
            if (index < 0) {
                index = resolution->count();
                resolution->addItem(resolution_label(selected) + " (custom)", selected);
            }
        }
        resolution->setCurrentIndex(index);
    }

    void update_resolutions(const QScreen* screen) {
        resolutions = screen ? screen_resolutions(*screen, false) : ScreenResolutions{};
        display_resolutions(resolution->currentData().toSize());
    }

    void follow_screen(QScreen* screen) {
        disconnect(screen_geometry_changed);
        if (screen)
            screen_geometry_changed = connect(screen, &QScreen::geometryChanged, this,
                                              [this, screen] { update_resolutions(screen); });
        update_resolutions(screen);
    }

    void follow_window(QWidget* owner) {
        disconnect(window_screen_changed);
        if (auto* handle = owner->windowHandle())
            window_screen_changed = connect(handle, &QWindow::screenChanged, this, &Form::follow_screen);
        follow_screen(owner->screen());
    }

    void display(const Graphics& value) {
        renderer->setCurrentIndex(value.renderer);
        display_resolutions(value.resolution);
        limit_fps->setValue(value.frame_limit_fps ? value.frame_limit_fps : display_default);
        original_preset->setCurrentIndex(int(value.original.preset));
        display_quality(value.quality);
        camera->setCurrentIndex(value.camera);
        vertical_fov->setValue(value.vertical_fov);
        flakes->setValue(value.flakes);
        course_fog->setCurrentIndex(value.course_fog);
        extra_haze->setValue(value.extra_haze);
        light->setValue(value.light);
        hud_percent->setValue(value.hud_percent);
        if (replay_hud) replay_hud->setChecked(value.replay_hud);
        menu_percent->setValue(value.menu.size_percent);
        intro->setCurrentIndex(int(value.menu.intro));
        reduce_motion->setChecked(value.menu.reduce_motion);
        highlight_focus->setChecked(value.menu.highlight_focus);
        crosswind->setValue(value.crosswind);
        snow->setChecked(value.snow);
        flakes->setEnabled(value.snow);
        lamps->setChecked(value.lamps);
        halos->setEnabled(value.lamps);
        tracks->setCurrentIndex(value.tracks ? int(*value.tracks) + 1 : 0);
        powder->setCurrentIndex(!value.powder ? 0 : *value.powder ? 1 : 2);
        light_snow->setEnabled(value.snow);
    }
};

GraphicsEditor::GraphicsEditor(QSettings& settings, Context context) : form_(new Form(settings, context)) {
    setWidgetResizable(true);
    setWidget(form_);
}

void GraphicsEditor::showEvent(QShowEvent* event) {
    QScrollArea::showEvent(event);
    form_->follow_window(window());
}

void GraphicsEditor::refresh() {
    form_->settings.sync();
    const auto disk = read_graphics(form_->settings);
    if (disk == form_->saved) return;
    const auto draft = form_->selection(disk.original);
    const auto merged = merge_graphics(form_->saved, draft, disk, Merge::refresh);
    form_->saved = disk;
    form_->show_selection(merged, draft);
}

void GraphicsEditor::save() {
    auto& settings = form_->settings;
    settings.sync();
    const auto disk = read_graphics(settings);
    const auto draft = form_->selection(disk.original);
    const auto merged = merge_graphics(form_->saved, draft, disk, Merge::save);
    if (merged.original.preset != disk.original.preset) save_original_graphics(settings, merged.original);
    if (merged != disk) write_graphics(settings, merged, form_->replay_hud != nullptr);
    form_->saved = merged;
    form_->show_selection(merged, draft);
}

GraphicsQuality GraphicsEditor::quality() const {
    return form_->quality();
}

void GraphicsEditor::on_quality_changed(std::function<void()> callback) {
    form_->quality_changed = std::move(callback);
}

void GraphicsEditor::append_rider_arguments(QStringList& arguments) const {
    append_renderer(arguments, form_->renderer->currentIndex(),
                    resolve_resolution(form_->resolution->currentData().toSize(), screen()),
                    frame_limit_fps(form_->limit_fps->value()), form_->quality());
    append_detail(arguments, form_->selected_detail(read_original_graphics(form_->settings)));
}

void GraphicsEditor::append_course_arguments(QStringList& arguments, CourseLaunch mode) const {
    const auto graphics = form_->selection(read_original_graphics(form_->settings));
    const bool show_hud = mode == CourseLaunch::Ride || (mode != CourseLaunch::Terrain && graphics.replay_hud);
    append_course(arguments, graphics, mode, show_hud, screen());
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

QStringList live_graphics_arguments(const QScreen* screen) {
    QStringList args;
    append_course(args, read_graphics(QSettings("boarderzone-native", "viewer")),
                  GraphicsEditor::CourseLaunch::Ride, true, screen);
    return args;
}

void apply_live_graphics(ViewOptions& view, const QScreen* screen) {
    const auto graphics = read_graphics(QSettings("boarderzone-native", "viewer"));
    view.renderer = graphics.renderer ? renderers.at(graphics.renderer).toLower().toStdString() : "";
    view.quality = graphics.quality;
    view.original_graphics = graphics.original;
    const auto resolution = resolve_resolution(graphics.resolution, screen);
    view.width = resolution.width();
    view.height = resolution.height();
    view.size_in_pixels = true;
    view.frame_limit_fps = graphics.frame_limit_fps;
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
