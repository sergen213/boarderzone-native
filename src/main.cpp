#include "diagnostics.hpp"
#include "desktop_entry.hpp"
#include "detail_arguments.hpp"
#include "gamepad_navigation.hpp"
#include "ride_device.hpp"
#include "course_view.hpp"
#include "course_project.hpp"
#include "launcher_payload.hpp"
#include "record_book.hpp"
#include "championship.hpp"
#include "championship_menu.hpp"
#include "player_profiles.hpp"
#include "menu_progress.hpp"
#include "music.hpp"
#include "pose.hpp"
#include "trajectory.hpp"
#include "menu_surface.hpp"
#include "menu_view.hpp"
#include "mod_manager.hpp"
#include "mod_profiles.hpp"
#include "network_game.hpp"
#include "network_trace.hpp"
#include "race_messages.hpp"
#include "path_report.hpp"
#include "replay_metrics.hpp"
#include "jump_charge.hpp"
#include "motion_trace.hpp"
#include "board_contact.hpp"
#include "race_timing.hpp"
#include "ride_audio.hpp"
#include "ride_forces.hpp"
#include "ride_controls.hpp"
#include "start_body.hpp"
#include "ride_surface.hpp"
#include "simulation_clock.hpp"
#include "sound.hpp"
#include "sound_browser.hpp"
#include "studio.hpp"
#include <QApplication>
#include <QFile>
#include <QSettings>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <ctime>

#include <iostream>
#include <stdexcept>
#include <thread>

namespace boarder {
namespace {
constexpr auto usage = R"(Boarder Zone Native — game data and preservation tools
Usage: boarderzone-native [--game-dir PATH] [command]
  (no command)                     Open the graphical importer and track browser
  --portable                       Keep data, configuration and cache beside the AppImage or executable
  --import SOURCE                  Import to a new or managed game folder
  --disc-language NAME             Select English, Finnish, French or German during disc import
  --validate-installation          Check catalog references and required files
  --verify-assets                  Also parse roster configs and decode course grids and HX meshes
  --inventory                      Report file sizes and SHA-256 digests as JSON
  --inspect-archive SOURCE         List importable game paths and sizes without installing
  --list-tracks | --list-characters | --list-boards
  --self-test | --self-test-json   Scan assets, test a Village replay and race, round-trip a temporary championship
    [--test-audio]                 Check race gate sounds on an isolated dummy output
    [--test-loopback]              Run a two-rider TCP race on 127.0.0.1 without discovery
    [--test-gameplay]              Check equipment, impact, Practice, Halfpipe and a Championship season
    [--test-motion TRACE.jsonl]    Compare a full US Village Easy night keyboard observation
    [--renderer=opengl|vulkan]     Also benchmark four hidden Village replay frames (display needed)
  --terrain RESOURCE_CONFIG        Inspect a game-relative terrain configuration
  --inspect FILE                   Inspect a standalone model, media, config or recording
  --network-menu[=join]            Open the multiplayer lobby on Host or Join
  --find-races DESTINATION_IP      List advertised races as JSON (500 ms; optional --port N)
  --host-race CONFIG --name NAME   Host a downhill race; wait up to 90 s for a full, ready lobby
    [--bind IP] [--players 2..8] [--rounds 1..20] [--race-ticks 1..120000]
    [--weather night|day|sunset|cloudy] [--allow IP (repeatable) | --advertise]
    Defaults: loopback, 2 players, 1 round, 60000 ticks, night, no advertisement
  --join-race IP --name NAME       Join and ready automatically; the host sets the rules
    Host or join: --name uses 1..19 printable Latin-1 characters
    [--port N]                     Default 27999; host may use 0 to request a free port
    [--rider PLAYER_CONFIG BOARD_CONFIG] [--ride-script FILE.jsonl] [--record-ride NEW.jsonl]
    [--record-network NEW.bzrace]  Save all lanes and per-tick checksums, one file per round
    Course display settings apply. Use --headless for simulation or --headless --dump-frame NEW.png
  --verify-network FILE.bzrace     Replay a network round offline with the installed game data
  --compare-network A.bzrace B.bzrace
                                   Locate the first difference between two peers' traces
  --championship                   Open championship profiles, qualifying and racing (test)
  --new-career NEW_DIR NAME        Create a player, optionally with --rider PLAYER BOARD
  --equip-board DIR BOARD_ID       Select an unlocked board before qualifying
  --import-career NEW_DIR FILE     Copy a version 005 Savegame_N.sav to a new profile
    [--career-seed NUMBER]         Repeat a new or imported profile's random draws
  --export-career DIR NEW_DIR      Write a separate Windows 005 Saved_Data tree (no qualifying grid)
  --career DIR                     Show the saved standings and next starting grid
  --career-run DIR ACTION          practice, pipe, air, time, skip or race; same live controls
                                   Exhibition: air-practice, air-event, pipe-practice, pipe-event
  --verify-replay FILE             Validate a version 5 recording and summarize its path
  --measure-replay CONFIG DAT      Measure recorded motion and gate crossings on an installed course
  --check-clock                    Verify 100 Hz dispatch against presentation schedules and stalls
  --ride-surface CONFIG X Z        Sample terrain, material weights and movement coefficients
  --ride-forces PLAYER SPEED       Inspect rider drag at a nonnegative speed
  --ride-controls PLAYER TICKS     Compare steering, cant and squat from rest
  --board-contact CONFIG DAT INDEX Compare the recorded contact flag to terrain at a sample
  --race-timing CONFIG DAT         Compare gate timing with recorded splits
  --ride-audio CONFIG              Inspect rider sound cues and event thresholds
  --jump-charge PLAYER TICKS       Inspect one eligible jump charge and impulse
  --start-body CONFIG PLAYER BOARD Show the solo start, mass, inertia and reset pose
  --verify-ride CONFIG PLAYER BOARD WEATHER TRACE.jsonl [--goofy]
                                   Compare continuous physics from the solo start
                                   using observed animation and intersections
  --verify-motion CONFIG PLAYER TRACE.jsonl
                                   Compare native steps to a private Boarder Zone observation
    [--record-input NEW.jsonl]     Save original keyboard polls from this observation
  --play-input FILE.jsonl          Replay keyboard polls through the native steering filter
  --replay-pose FILE INDEX         Inspect recorded clip blends, cant angle and contact
  --menu [--dump-frame NEW.png]    Use the installed game menus
  --controls                       Choose a riding device and configure keys
  --play-music FILE                Play an original ADP track
  --play-sound FILE                Play an original AU sample
  --sounds                         Open the sound and music browser
  --studio CONFIG PROJECT          Edit a course in a separate overlay directory
  --mods                           Manage mod profiles
  --overlay DIR | --profile FILE   Views and ride diagnostics: repeat directories or choose one profile
  --safe-mode | --no-mods          Ignore overlays, profiles and the enhanced art pack
  --check-paths CONFIG             Measure course-relative AI and recorded paths
  --pose PLAYER SKL_OR_DAT SECONDS Sample a clip or a v5 replay's local pose blend
  --view-rider PLAYER SKL_OR_DAT BOARD  Show a rider with an installed clip or replay
    [--seconds TIME] [--speed RATE] [--paused] [--classic|--enhanced|--preset NAME] [--dump-frame NEW.png]
  --records RESOURCE_CONFIG        Show high times or trick scores; add --record-book DIR for local results
  --play-course RESOURCE_CONFIG    Downhill, Practice, Big Air or Halfpipe (experimental)
    [--guide]                      Follow the Guide in Practice, tricks or Time Attack
    [--rider PLAYER_CONFIG BOARD_CONFIG] [--weather night|day|sunset|cloudy]
    [--arcade] [--arcade-seed N]   One downhill race against the Arcade roster (default seed 1)
    [--time-attack]                Race the course record, even without a ghost
    [--name NAME]                  Use a player name for this run and its records
    [--record-book DIR]            Keep local ranks and scores outside the installation
    [--keep-ghost]                 Promote an eligible Time trial recording to the local Top Five
    [--compare GAME_RELATIVE_DAT]  Race up to five timed ghosts from this course (repeatable)
    [--compare-local FILE]         Start a time trial with local v5 ghosts instead (repeatable, up to five)
    [--goofy]                      Start with the opposite foot forward
    [--record-replay NEW.dat]      Save a completed run as a v5 recording
    [--record-ai-path PROJECT]     Ride solo downhill on a Studio project and save a new AI route there
    [--smooth-camera]              Frame the rider and clear sampled terrain crests without roll
    [--original-tracks | --tracks | --no-tracks] Short trail, persistent tracks or none
    [--powder | --no-powder]       Override contact spray and landing powder
    [--fine-powder | --no-fine-powder]  More detailed powder at higher CPU cost (on in Cinematic);
                                       requires Wobble FX snow and board spray
    [--[no-]contact-shadows]      Soft ambient shading beneath the board
    [--[no-]powder-shadows]       Board spray casts shadows on Wobble FX snow in direct sunlight
    [--ride-script FILE.jsonl] [--record-ride NEW.jsonl] [--sample TICKS] [--headless] [--dump-frame NEW.png]
    Arrows: steer/tuck/brake. Shift: sharpen. Ctrl: charge/release. Space: pause.
    F1/F2: nearer/farther. C: cycle cameras. F3: return to track. R: restart. Esc or Backspace: menu.
  --view-course RESOURCE_CONFIG    3D recorded course viewer (not interactive riding)
    [--weather night|day|sunset|cloudy] [--sample N]
    [--recording GAME_RELATIVE_DAT | --local-replay FILE]  Select an installed or local v5 recording
    [--compare GAME_RELATIVE_DAT | --compare-local FILE]  Up to five comparisons, all installed or all local
    Choose the matching course for local files; v5 recordings do not identify the course.
    [--camera 1|2|3|4 | --course-cameras] [--distance SCALE] [--speed RATE] [--original-tracks | --tracks] [--wind SPEED]
    --course-cameras uses authored spectator shots and requires a recording.
    J toggles course cameras; C/F1/F2 select a rider camera.
    [--smooth-camera] [--snow-density original|PERCENT] [--haze PERCENT] [--powder]
    [--rider PLAYER_CONFIG BOARD_CONFIG]  Animate this rig on the recording and comparisons
    [--hud] [--hud-scale SCALE]      Show recorded time and speed (0.5–2×)
    [--renderer=opengl|vulkan] [--width N] [--height N] [--size-in-pixels] [--fov original|DEGREES]
    Original vertical FOV is 73.74 degrees. Manual range: 20–120.
    [--frame-limit FPS]           Limit visible 3D views to 30–1000 FPS (0: display default)
    [--classic|--enhanced|--preset classic|classic-plus|enhanced|low|medium|high|ultra|cinematic]
    [--game-detail installed|low|standard|high|very-high|custom] Original detail, independent of --preset
    [--visibility-width original|N]  Scenery visibility cube width (100–1200); set after preset
    [--anisotropy 1|2|4|8|16] [--msaa 1|2|4] [--no-snow] [--no-lamps] [--sunlight PERCENT] [--paused]
    [--[no-]light-snow] [--[no-]replay-clearance] [--[no-]smooth-rider] [--[no-]shadows] [--[no-]smooth-camera]
    [--[no-]foliage-mips] [--[no-]transparent-mips]
    [--[no-]smooth-normals]       Smooth lighting across rounded terrain, scenery and riders.
    [--[no-]terrain-occlusion] [--[no-]lamp-halos] [--[no-]snow-bounce] [--[no-]snow-glints]
    [--[no-]bloom] [--[no-]auto-exposure]  SDR highlights and scene brightness, before the HUD
    [--[no-]contact-shadows] [--[no-]powder-shadows] [--[no-]wobble-snow] [--[no-]fine-powder]
    [--[no-]deck-clearance] [--[no-]fade-ghosts]
    [--[no-]drifting-snow] [--[no-]clouds] [--[no-]mountain-fog]
    [--[no-]course-fog]           Override installed enable_fog, independent of additional haze
    Drifting snow needs nonzero --wind. --no-snow disables falling flakes only.
    [--[no-]ray-shadows]           Static sun shadows; falls back to shadow maps.
    [--[no-]ray-occlusion]         Local sky occlusion on the ground; falls back to terrain ambient occlusion.
    [--[no-]ray-bounce]            Indirect light; falls back to raster snow bounce.
    [--[no-]ray-reflections]       Static reflections; falls back to the original environment maps.
    [--[no-]ray-denoise]           Spatial filtering for ray bounce and reflections only.
    [--ray-samples 1|4|8]          Rays per enabled effect (default 1). Requires Vulkan KHR ray queries.
    [--dump-frame NEW.png] [--benchmark FRAMES [--profile-frames] [--benchmark-window]]
    --benchmark-window shows the otherwise hidden benchmark and requests VSync.
    Cannot be combined with --headless, --paused, --dump-frame or --export-video.
    [--export-video NEW.mkv [--video-fps FPS] [--video-frames COUNT]]
  --benchmark-all-tracks FRAMES    Measure the same weather on all installed courses
  --preview FILE.hx                Orbit a raw mesh in the diagnostic viewer
    [--renderer=opengl|vulkan|software] [--dump-frame NEW.bmp]
Course captures require an OpenGL or Vulkan capable display, which may be private.
)";

void print_json(const nlohmann::json& value) {
    std::cout << value.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
}

bool confirm_career_ceremony(const Installation& game, const nlohmann::json& round,
                             bool exhibition, int next_club) {
    return show_club_ceremony(QApplication::activeWindow(), game, round, exhibition, next_club);
}

template<class Number>
Number numeric(std::string_view value, Number minimum, Number maximum) {
    Number output;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, output);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !(output >= minimum && output <= maximum))
        throw std::runtime_error("Invalid numeric argument: " + std::string(value));
    return output;
}

fs::path portable_storage_root() {
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto usr = bin.parent_path();
    const auto appdir = usr.parent_path();
    if (bin.filename() != "bin" || usr.filename() != "usr" ||
        !fs::is_regular_file(appdir / "AppRun") ||
        !fs::is_regular_file(appdir / "io.github.sergen213.BoarderZoneNative.desktop"))
        return bin / "BoarderZoneData";

    // Both AppImage launch modes set APPDIR to this payload. Other programs
    // can leave their APPIMAGE variables in the environment of a child.
    std::error_code error;
    if (const auto* runtime_dir = std::getenv("APPDIR");
        runtime_dir && *runtime_dir && fs::equivalent(runtime_dir, appdir, error)) {
        if (const auto image = running_appimage()) return image->parent_path() / "BoarderZoneData";
        throw std::runtime_error("Cannot locate the running AppImage for portable storage");
    }

    const auto root = appdir / "BoarderZoneData";
    const auto previous = bin / "BoarderZoneData";
    if (fs::exists(fs::symlink_status(previous)))
        throw std::runtime_error("Portable storage found at " + previous.string() +
                                 "; move it to " + root.string() +
                                 " or set it aside before using --portable. No files were moved.");
    return root;
}

void use_portable_storage() {
    const auto root = portable_storage_root();
    const auto data = root / "data", config = root / "config", cache = root / "cache";
    for (const auto* path : {&root, &data, &config, &cache}) {
        const auto status = fs::symlink_status(*path);
        if (fs::exists(status) && !fs::is_directory(status))
            throw std::runtime_error("Portable storage requires a directory, not a file or link: " + path->string());
    }
    if (setenv("XDG_DATA_HOME", data.c_str(), 1) ||
        setenv("XDG_CONFIG_HOME", config.c_str(), 1) ||
        setenv("XDG_CACHE_HOME", cache.c_str(), 1))
        throw std::runtime_error("Cannot select portable storage");
}

void play_network_race(const Installation& game, const NetworkOptions& options, ViewOptions& view) {
    NetworkSession session(game, options);
    if (options.host) std::cerr << "Listening on port " << session.port() << std::endl;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    bool ready_sent = false;
    while (!session.poll_lobby()) {
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("Timed out waiting for the race lobby");
        const auto& lobby = session.lobby();
        if (!ready_sent && !lobby.seats.empty()) {
            session.ready(true);
            ready_sent = true;
        }
        if (options.host && lobby.seats.size() == options.rules.capacity && session.can_start())
            session.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    print_json(run_network_game(game, session, std::move(view)));
}

void check_renderer(nlohmann::json& report, const fs::path& root, const std::string& renderer) {
    auto& performance = report["performance"];
    performance = {{"status", "BLOCKED"}, {"requested_renderer", renderer}};
    const auto blocked = [&] {
        report["renderer"] = report["gpu"] = "BLOCKED";
        if (report.at("status") != "FAIL") report["status"] = "BLOCKED";
    };
    if (report.at("resources").at("status") != "PASS") {
        performance["reason"] = "Needs a successful installation and resource scan";
        blocked();
        return;
    }

    ViewOptions probe;
    probe.renderer = renderer;
    probe.course = "data/levels/village/tracks/easy/resource_config.txt";
    probe.player = "data/characters/akiko/plrcnf.txt";
    probe.board = "data/boards/board_1/boardcnf.txt";
    probe.width = 512;
    probe.height = 288;
    probe.benchmark_frames = 4;
    try {
        const Installation game(root.empty() ? default_installation() : root);
        for (const auto* key : {&probe.course, &probe.player, &probe.board}) {
            if (game.files().contains(*key)) continue;
            performance["missing"] = *key;
            blocked();
            return;
        }
        constexpr const char* recordings[] = {"data/levels/village/tracks/easy/replays/replay_0.dat",
                                              "data/levels/village/tracks/easy/replays/guide.dat"};
        for (const auto* recording : recordings) {
            if (!game.files().contains(recording)) continue;
            probe.recording = recording;
            break;
        }
        if (probe.recording.empty()) {
            performance["missing"] = nlohmann::json::array({recordings[0], recordings[1]});
            blocked();
            return;
        }

        auto result = view_course(game, probe);
        if (result.at("renderer") != renderer)
            throw std::runtime_error("Did not use the requested renderer: " + renderer);
        if (result.at("route") != probe.recording || result.at("frames") != probe.benchmark_frames ||
            result.at("visible_terrain") == 0 || result.at("riders_submitted") != 1 || result.at("triangles") == 0)
            throw std::runtime_error("Incomplete Village replay frame submissions");
        report["renderer"] = result.at("renderer");
        report["gpu"] = result.at("device");
        result["status"] = "PARTIAL";
        result["requested_renderer"] = renderer;
        performance = std::move(result);
    } catch (const std::runtime_error& error) {
        report["failed_tests"].push_back({{"test", "render_replay"}, {"error", error.what()}});
        report["renderer"] = performance["status"] = report["status"] = "FAIL";
    }
}

int run(int argc, char** argv, nlohmann::json* menu_result = nullptr);

// Use the same course options and validation as direct launches. The menu
// already owns the application, so return the report without a process or pipe.
nlohmann::json menu_race(const QStringList& arguments) {
    std::vector<QByteArray> storage;
    storage.reserve(arguments.size() + 1);
    storage.emplace_back("boarderzone-native");
    for (const auto& argument : arguments) storage.push_back(QFile::encodeName(argument));
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (auto& value : storage) argv.push_back(value.data());
    argv.push_back(nullptr);
    nlohmann::json result;
    run(int(storage.size()), argv.data(), &result);
    return result;
}

int run(int argc, char** argv, nlohmann::json* menu_result) {
    std::string command, parameter, renderer, disc_language;
    std::string career_argument;
    bool weather_selected = false;
    SelfTestOptions probes;
    NetworkOptions network;
    bool host_option = false, port_selected = false, playback_option = false;
    bool join_tab = false;
    std::optional<std::uint32_t> career_seed;
    fs::path destination, capture, motion_trace, input_output, peer_trace;
    double surface_x = 0, surface_z = 0, ride_speed = 0;
    unsigned held_ticks = 0;
    bool headless = false, view_option = false, course_option = false, safe_mode = false, rider_time = false;
    bool portable = false;
    ViewOptions view;
    std::size_t pose_index = 0;
    std::vector<fs::path> overlays;
    fs::path project, profile, ai_path_project;
    for (int index = 1; index < argc; ++index) {
        const std::string option(argv[index]);
        auto argument = [&]() -> std::string {
            if (++index >= argc || !argv[index][0]) throw std::runtime_error("Missing value for " + option);
            return argv[index];
        };
        if (option == "--help" || option == "-h") {
            std::cout << usage;
            return 0;
        }
        if (option == "--game-dir") destination = argument();
        else if (option == "--disc-language") disc_language = argument();
        else if (option == "--portable") portable = true;
        else if (option == "--career-seed") career_seed = numeric(argument(), 0u, UINT32_MAX);
        else if (option == "--reopen-downhill-standings")
            view.reopened_club_revision = numeric(argument(), 0u, UINT32_MAX);
        else if (option == "--headless") headless = true;
        else if (option == "--test-audio") probes.audio = true;
        else if (option == "--test-loopback") probes.loopback = true;
        else if (option == "--test-gameplay") probes.gameplay = true;
        else if (option == "--test-motion") {
            if (!probes.motion_trace.empty()) throw std::runtime_error("Supply only one --test-motion recording");
            probes.motion_trace = argument();
        }
        else if (option == "--name") network.rider.name = argument();
        else if (option == "--port") {
            port_selected = true;
            network.port = numeric<std::uint16_t>(argument(), 0, UINT16_MAX);
        }
        else if (option == "--bind" || option == "--players" || option == "--rounds" ||
                 option == "--race-ticks" || option == "--allow" || option == "--advertise") {
            host_option = true;
            if (option == "--bind") network.address = argument();
            else if (option == "--players") network.rules.capacity = numeric(argument(), 2u, max_race_players);
            else if (option == "--rounds") network.rules.rounds = numeric(argument(), 1u, 20u);
            else if (option == "--race-ticks") network.rules.ticks = numeric(argument(), 1u, 120000u);
            else if (option == "--allow") network.allowlist.push_back(argument());
            else network.advertise = true;
        }
        else if (option.starts_with("--renderer=")) renderer = option.substr(11);
        else if (option == "--dump-frame") capture = argument();
        else if (option == "--export-video") view.video = argument();
        else if (option == "--video-fps") view.video_fps = numeric(argument(), 1, 120);
        else if (option == "--video-frames") view.video_frames = numeric(argument(), 1, 10000000);
        else if (option == "--record-input") input_output = argument();
        else if (option == "--ride-script") view.ride_script = argument();
        else if (option == "--record-ride") view.record_ride = argument();
        else if (option == "--record-network") {
            if (!view.record_network.empty()) throw std::runtime_error("Specify only one --record-network file");
            view.record_network = argument();
        }
        else if (option == "--record-replay") view.record_replay = argument();
        else if (option == "--record-ai-path") ai_path_project = argument();
        else if (option == "--arcade") {
            if (!view.arcade_seed) view.arcade_seed = 1;
        }
        else if (option == "--arcade-seed") view.arcade_seed = numeric(argument(), 0u, UINT32_MAX);
        else if (option == "--time-attack") view.time_attack = true;
        else if (option == "--record-book") view.record_book = argument();
        else if (option == "--keep-ghost") view.keep_ghost = true;
        else if (option == "--guide") view.guide = true;
        else if (option == "--menu-guide") view.menu_guide = true;
        else if (option == "--menu-ghosts") view.menu_ghosts = numeric(argument(), 0, 31);
        else if (option == "--goofy") view.goofy = true;
        else if (option == "--course-cameras") view.course_cameras = true;
        else if (option == "--overlay") overlays.emplace_back(argument());
        else if (option == "--profile") profile = argument();
        else if (option == "--safe-mode" || option == "--no-mods") safe_mode = true;
        else if (option == "--size-in-pixels") view_option = view.size_in_pixels = true;
        else if (option == "--frame-limit") {
            view_option = true;
            view.frame_limit_fps = numeric(argument(), 0, ViewOptions::max_frame_limit_fps);
            if (view.frame_limit_fps && view.frame_limit_fps < ViewOptions::min_frame_limit_fps)
                throw std::runtime_error("--frame-limit requires 0 or 30–1000 FPS");
        }
        else if (option == "--width" || option == "--height" || option == "--fov" || option == "--paused" ||
                 option == "--speed" || option == "--enhanced" || option == "--classic" ||
                 option == "--msaa" || option == "--anisotropy" || option == "--preset" || option == "--game-detail") {
            view_option = true;
            if (option == "--width") view.width = numeric(argument(), 64, 8192);
            else if (option == "--height") view.height = numeric(argument(), 64, 8192);
            else if (option == "--fov") {
                const auto value = argument();
                view.vertical_fov = value == "original" ? original_vertical_fov : numeric(value, 20.f, 120.f);
            }
            else if (option == "--speed") {
                playback_option = true;
                view.speed = numeric(argument(), 0.125, 8.0);
            }
            else if (option == "--paused") view.paused = true;
            else if (option == "--game-detail") {
                view.original_graphics = parse_detail_argument(argument());
                if (view.original_graphics.depth == TextureDepth::compressed)
                    throw std::runtime_error("Compressed textures unavailable; use depth=8, 16 or 24");
            }
            else if (option == "--msaa" || option == "--anisotropy") {
                const int factor = numeric(argument(), 1, option == "--msaa" ? 4 : 16);
                if (factor & (factor - 1)) throw std::runtime_error(option + " requires a power of two");
                if (option == "--msaa") view.quality.samples = factor;
                else view.quality.anisotropy = factor;
            } else if (option == "--preset") {
                const auto name = argument();
                const auto preset = std::ranges::find(graphics_presets, name, &GraphicsPreset::key);
                if (preset == graphics_presets.end()) throw std::runtime_error("Unknown graphics preset: " + name);
                view.quality = preset->quality;
            } else view.quality = option == "--enhanced" ? enhanced_quality : GraphicsQuality{};
        } else if (option == "--seconds") {
            rider_time = true;
            view.seconds = numeric(argument(), 0.0, 86400.0);
        } else if (option == "--local-replay" || option == "--compare-local") {
            fs::path file = argument();
            if (!fs::is_regular_file(file)) throw std::runtime_error("Not a file: " + file.string());
            if (option == "--local-replay") {
                if (!view.local_replay.empty()) throw std::runtime_error("Select only one --local-replay");
                view.local_replay = std::move(file);
            } else {
                if (view.local_comparisons.size() >= 5)
                    throw std::runtime_error("Select at most five comparison recordings");
                for (const auto& other : view.local_comparisons)
                    if (fs::equivalent(file, other)) throw std::runtime_error("Select distinct comparison recordings");
                view.local_comparisons.push_back(std::move(file));
            }
        } else if (option == "--weather" || option == "--recording" || option == "--sample" ||
                   option == "--hud" || option == "--hud-scale" || option == "--sunlight" ||
                   option == "--camera" || option == "--distance" || option == "--compare" ||
                   option == "--wind" || option == "--tracks" || option == "--original-tracks" || option == "--benchmark" ||
                   option == "--profile-frames" || option == "--benchmark-window" ||
                   option == "--snow-density" || option == "--powder" || option == "--smooth-camera" || option == "--haze" ||
                   option == "--no-tracks" || option == "--no-powder" ||
                   option == "--fine-powder" || option == "--no-fine-powder" ||
                   option == "--no-snow" || option == "--no-lamps" || option == "--shadows" || option == "--rider" ||
                   option == "--no-shadows" || option == "--no-smooth-camera" ||
                   option == "--contact-shadows" || option == "--no-contact-shadows" ||
                   option == "--powder-shadows" || option == "--no-powder-shadows" ||
                   option == "--light-snow" || option == "--no-light-snow" ||
                   option == "--visibility-width" ||
                   option == "--foliage-mips" || option == "--no-foliage-mips" ||
                   option == "--transparent-mips" || option == "--no-transparent-mips" ||
                   option == "--terrain-occlusion" || option == "--no-terrain-occlusion" ||
                   option == "--lamp-halos" || option == "--no-lamp-halos" ||
                   option == "--bloom" || option == "--no-bloom" ||
                   option == "--auto-exposure" || option == "--no-auto-exposure" ||
                   option == "--ray-shadows" || option == "--no-ray-shadows" ||
                   option == "--ray-occlusion" || option == "--no-ray-occlusion" || option == "--ray-samples" ||
                   option == "--ray-bounce" || option == "--no-ray-bounce" ||
                   option == "--ray-reflections" || option == "--no-ray-reflections" ||
                   option == "--ray-denoise" || option == "--no-ray-denoise" ||
                   option == "--snow-bounce" || option == "--no-snow-bounce" ||
                   option == "--snow-glints" || option == "--no-snow-glints" ||
                   option == "--wobble-snow" || option == "--no-wobble-snow" ||
                   option == "--deck-clearance" || option == "--no-deck-clearance" ||
                   option == "--fade-ghosts" || option == "--no-fade-ghosts" ||
                   option == "--drifting-snow" || option == "--no-drifting-snow" ||
                   option == "--clouds" || option == "--no-clouds" ||
                   option == "--mountain-fog" || option == "--no-mountain-fog" ||
                   option == "--course-fog" || option == "--no-course-fog" ||
                   option == "--replay-clearance" || option == "--no-replay-clearance" ||
                   option == "--smooth-rider" || option == "--no-smooth-rider" ||
                   option == "--smooth-normals" || option == "--no-smooth-normals") {
            course_option = true;
            if (option == "--weather") {
                view.weather = argument();
                weather_selected = true;
            }
            else if (option == "--recording") view.recording = argument();
            else if (option == "--sample") {
                playback_option = true;
                view.sample = numeric(argument(), 0.0, 10000000.0);
            }
            else if (option == "--camera") view.camera = numeric(argument(), 1, 4);
            else if (option == "--distance") view.distance = numeric(argument(), 0.25f, 8.f);
            else if (option == "--wind") view.wind = numeric(argument(), -30.f, 30.f);
            else if (option == "--tracks" || option == "--original-tracks" || option == "--no-tracks") {
                const auto tracks = option == "--tracks" ? BoardTracks::persistent :
                                    option == "--original-tracks" ? BoardTracks::original : BoardTracks::off;
                if (view.tracks && *view.tracks != tracks)
                    throw std::runtime_error("Select only one of --tracks, --original-tracks and --no-tracks");
                view.tracks = tracks;
            }
            else if (option == "--rider") {
                view.player = argument();
                view.board = argument();
            }
            else if (option == "--hud" || option == "--hud-scale") {
                view.hud = true;
                if (option == "--hud-scale") view.hud_scale = numeric(argument(), 0.5f, 2.f);
            }
            else if (option == "--powder" || option == "--no-powder") view.powder = option == "--powder";
            else if (option == "--fine-powder" || option == "--no-fine-powder")
                view.quality.fine_powder = option == "--fine-powder";
            else if (option == "--contact-shadows" || option == "--no-contact-shadows")
                view.quality.contact_shadows = option == "--contact-shadows";
            else if (option == "--powder-shadows" || option == "--no-powder-shadows")
                view.quality.powder_shadows = option == "--powder-shadows";
            else if (option == "--smooth-camera" || option == "--no-smooth-camera")
                view.quality.smooth_camera = option == "--smooth-camera";
            else if (option == "--light-snow" || option == "--no-light-snow")
                view.quality.light_snow = option == "--light-snow";
            else if (option == "--course-fog" || option == "--no-course-fog")
                view.course_fog = option == "--course-fog";
            else if (option == "--visibility-width") {
                const auto width = argument();
                view.quality.visibility_width = width == "original" ? 0 : numeric(width, 100, 1200);
            } else if (option == "--foliage-mips" || option == "--no-foliage-mips")
                view.quality.foliage_mips = option == "--foliage-mips";
            else if (option == "--transparent-mips" || option == "--no-transparent-mips")
                view.quality.transparent_mips = option == "--transparent-mips";
            else if (option == "--terrain-occlusion" || option == "--no-terrain-occlusion")
                view.quality.terrain_occlusion = option == "--terrain-occlusion";
            else if (option == "--lamp-halos" || option == "--no-lamp-halos")
                view.quality.lamp_halos = option == "--lamp-halos";
            else if (option == "--bloom" || option == "--no-bloom")
                view.quality.bloom = option == "--bloom";
            else if (option == "--auto-exposure" || option == "--no-auto-exposure")
                view.quality.auto_exposure = option == "--auto-exposure";
            else if (option == "--ray-shadows" || option == "--no-ray-shadows")
                view.quality.ray_shadows = option == "--ray-shadows";
            else if (option == "--ray-occlusion" || option == "--no-ray-occlusion")
                view.quality.ray_occlusion = option == "--ray-occlusion";
            else if (option == "--ray-bounce" || option == "--no-ray-bounce")
                view.quality.ray_bounce = option == "--ray-bounce";
            else if (option == "--ray-reflections" || option == "--no-ray-reflections")
                view.quality.ray_reflections = option == "--ray-reflections";
            else if (option == "--ray-denoise" || option == "--no-ray-denoise")
                view.quality.ray_denoise = option == "--ray-denoise";
            else if (option == "--ray-samples") {
                const int samples = numeric(argument(), 1, 8);
                if (samples != 1 && samples != 4 && samples != 8)
                    throw std::runtime_error("--ray-samples requires 1, 4 or 8");
                view.quality.ray_samples = samples;
            } else if (option == "--snow-bounce" || option == "--no-snow-bounce")
                view.quality.snow_bounce = option == "--snow-bounce";
            else if (option == "--snow-glints" || option == "--no-snow-glints")
                view.quality.snow_glints = option == "--snow-glints";
            else if (option == "--wobble-snow" || option == "--no-wobble-snow")
                view.quality.wobble_snow = option == "--wobble-snow";
            else if (option == "--smooth-normals" || option == "--no-smooth-normals")
                view.quality.smooth_normals = option == "--smooth-normals";
            else if (option == "--deck-clearance" || option == "--no-deck-clearance")
                view.quality.deck_clearance = option == "--deck-clearance";
            else if (option == "--fade-ghosts" || option == "--no-fade-ghosts")
                view.quality.fade_ghosts = option == "--fade-ghosts";
            else if (option == "--drifting-snow" || option == "--no-drifting-snow")
                view.quality.drifting_snow = option == "--drifting-snow";
            else if (option == "--clouds" || option == "--no-clouds")
                view.quality.clouds = option == "--clouds";
            else if (option == "--mountain-fog" || option == "--no-mountain-fog")
                view.quality.mountain_fog = option == "--mountain-fog";
            else if (option == "--smooth-rider" || option == "--no-smooth-rider")
                view.quality.smooth_rider = option == "--smooth-rider";
            else if (option == "--replay-clearance" || option == "--no-replay-clearance")
                view.quality.clear_replay_camera = option == "--replay-clearance";
            else if (option == "--snow-density") {
                const auto density = argument();
                view.snow_density = density == "original" ? 0 : numeric(density, 25, 200);
            }
            else if (option == "--haze") view.haze = numeric(argument(), 0, 100);
            else if (option == "--compare") {
                if (view.comparisons.size() >= 5) throw std::runtime_error("Select at most five comparison recordings");
                auto key = resource_key(argument());
                if (std::ranges::contains(view.comparisons, key))
                    throw std::runtime_error("Select distinct comparison recordings");
                view.comparisons.push_back(std::move(key));
            } else if (option == "--benchmark") view.benchmark_frames = numeric(argument(), 1, 36000);
            else if (option == "--profile-frames") view.profile_frames = true;
            else if (option == "--benchmark-window") view.benchmark_window = true;
            else if (option == "--no-snow") view.snow = false;
            else if (option == "--no-lamps") view.lamps = false;
            else if (option == "--sunlight") view.sunlight = numeric(argument(), 0, 200);
            else if (option == "--shadows" || option == "--no-shadows") view.quality.shadows = option == "--shadows";
        } else {
            if (!command.empty()) throw std::runtime_error("Specify only one command; see --help");
            join_tab = option == "--network-menu=join";
            command = join_tab ? "--network-menu" : option;
            if (option == "--career" || option == "--records") parameter = argument();
            if (option == "--host-race" || option == "--join-race" || option == "--find-races") parameter = argument();
            if (option == "--verify-network" || option == "--compare-network") parameter = argument();
            if (option == "--compare-network") peer_trace = argument();
            if (option == "--career-run" || option == "--new-career" || option == "--import-career" ||
                option == "--export-career" || option == "--equip-board") {
                parameter = argument();
                career_argument = argument();
            }
            if (option == "--import" || option == "--inspect-archive" || option == "--inspect" || option == "--terrain" ||
                option == "--preview" || option == "--verify-replay" || option == "--view-course" || option == "--play-course" ||
                option == "--play-music" || option == "--play-sound" || option == "--pose" ||
                option == "--view-rider" || option == "--studio" || option == "--check-paths") parameter = argument();
            if (option == "--benchmark-all-tracks") view.benchmark_frames = numeric(argument(), 1, 6000);
            if (option == "--studio") project = argument();
            if (option == "--play-input" || option == "--ride-audio") parameter = argument();
            if (option == "--ride-forces") {
                parameter = argument();
                ride_speed = numeric(argument(), 0., 1e9);
            }
            if (option == "--verify-motion" || option == "--start-body" || option == "--verify-ride") {
                parameter = argument();
                view.player = argument();
                if (option != "--verify-motion") view.board = argument();
                if (option == "--verify-ride") view.weather = argument();
                if (option != "--start-body") motion_trace = argument();
            }
            if (option == "--ride-surface") {
                parameter = argument();
                surface_x = numeric(argument(), -1e9, 1e9);
                surface_z = numeric(argument(), -1e9, 1e9);
            }
            if (option == "--jump-charge" || option == "--ride-controls") {
                parameter = argument();
                held_ticks = numeric(argument(), option == "--ride-controls" ? 1u : 0u, 1000000u);
            }
            if (option == "--measure-replay" || option == "--race-timing" || option == "--board-contact") {
                parameter = argument();
                view.recording = argument();
                if (option == "--board-contact") pose_index = numeric(argument(), 0, 10000000);
            }
            if (option == "--replay-pose") {
                parameter = argument();
                pose_index = numeric(argument(), 0, 10000000);
            }
            if (option == "--pose" || option == "--view-rider") {
                view.player = parameter;
                view.animation = argument();
                if (option == "--view-rider") view.board = argument();
                else view.seconds = numeric(argument(), 0.0, 86400.0);
            }
        }
    }
    if (view.benchmark_window) {
        if (menu_result || command != "--view-course" || !view.benchmark_frames)
            throw std::runtime_error("--benchmark-window requires standalone --view-course with --benchmark");
        if (headless || view.paused || !capture.empty() || !view.video.empty())
            throw std::runtime_error("--benchmark-window cannot be combined with --headless, --paused, --dump-frame or --export-video");
    }
    if (view.course_cameras) {
        if (command != "--view-course")
            throw std::runtime_error("--course-cameras requires --view-course");
        if (view.camera)
            throw std::runtime_error("Select either --camera or --course-cameras, not both");
    }
    if (!view.local_replay.empty() && (command != "--view-course" || !view.recording.empty()))
        throw std::runtime_error("--local-replay requires --view-course without --recording");
    if (!view.local_comparisons.empty()) {
        if (command != "--view-course" && command != "--play-course")
            throw std::runtime_error("--compare-local requires --view-course or --play-course");
        if (!view.comparisons.empty()) throw std::runtime_error("Do not mix --compare and --compare-local");
        if (!view.local_replay.empty()) {
            for (const auto& file : view.local_comparisons)
                if (fs::equivalent(file, view.local_replay))
                    throw std::runtime_error("Choose comparisons other than the primary recording");
        }
    }
    if (!ai_path_project.empty()) {
        if (command != "--play-course" || view.arcade_seed)
            throw std::runtime_error("--record-ai-path requires a solo downhill --play-course ride");
        if (!overlays.empty() || !profile.empty() || safe_mode)
            throw std::runtime_error("--record-ai-path uses the Studio project as its only overlay");
        if (!view.record_book.empty())
            throw std::runtime_error("--record-book requires an unmodified course, without --record-ai-path");
    }
    const bool self_check = command == "--self-test" || command == "--self-test-json";
    if (!self_check && (probes.audio || probes.loopback || probes.gameplay || !probes.motion_trace.empty()))
        throw std::runtime_error("--test-audio, --test-loopback, --test-gameplay and --test-motion require --self-test or --self-test-json");
    if (portable) use_portable_storage();
    if (!self_check)
        set_audio_output(QSettings("boarderzone-native", "viewer").value(audio_output_key).toString().toStdString());
    if ((view.menu_guide || view.menu_ghosts) && (command != "--play-course" || view.guide || view.arcade_seed ||
            !view.comparisons.empty() || !view.local_comparisons.empty() || (view.menu_ghosts && !view.time_attack)))
        throw std::runtime_error("Menu ghost choices require a solo ride without explicit recordings and numbered slots require Time Attack");
    if (command == "--play-course" && (!view.comparisons.empty() || !view.local_comparisons.empty()))
        view.time_attack = true;
    if (view.profile_frames && (command != "--view-course" || !view.benchmark_frames))
        throw std::runtime_error("--profile-frames requires --view-course with --benchmark");
    if (!view.video.empty()) {
        if (command != "--view-course" || view.benchmark_frames || !capture.empty() || view.paused)
            throw std::runtime_error("--export-video requires --view-course without --benchmark, --dump-frame or --paused");
        if (!view.video_fps) view.video_fps = 60;
    } else if (view.video_fps || view.video_frames) {
        throw std::runtime_error("--video-fps and --video-frames require --export-video");
    }
    network.host = command == "--host-race";
    const bool network_race = network.host || command == "--join-race";
    const bool discovery = command == "--find-races";
    if (host_option && !network.host)
        throw std::runtime_error("--bind, --players, --rounds, --race-ticks, --allow and --advertise require --host-race");
    if (port_selected && !network_race && !discovery)
        throw std::runtime_error("--port requires --host-race, --join-race or --find-races");
    if (!network.host && !network.port) throw std::runtime_error("Only --host-race accepts --port 0");
    if (!network.rider.name.empty() && !network_race) {
        if (command != "--play-course" || !valid_race_name(network.rider.name))
            throw std::runtime_error("--name requires a ride or network race and 1..19 printable Latin-1 characters");
        view.player_name = std::move(network.rider.name);
    }
    if (!view.record_network.empty()) {
        if (!network_race) throw std::runtime_error("--record-network requires --host-race or --join-race");
        if (destination.empty()) destination = default_installation();
        const auto output = fs::absolute(view.record_network);
        if (!output.has_filename() || fs::exists(fs::symlink_status(output)) || !fs::is_directory(output.parent_path()))
            throw std::runtime_error("Choose a new network recording in an existing folder: " + output.string());
        view.record_network = fs::weakly_canonical(output);
        const auto relative = view.record_network.lexically_relative(fs::canonical(destination));
        if (relative.empty() || *relative.begin() != "..")
            throw std::runtime_error("Choose a network recording outside the game installation");
        for (const auto* other : {&capture, &view.record_ride})
            if (!other->empty() && view.record_network == fs::weakly_canonical(fs::absolute(*other)))
                throw std::runtime_error("Choose separate network recording, input log and capture files");
    }
    if ((network_race || discovery || command == "--network-menu" ||
         command == "--verify-network" || command == "--compare-network") &&
        (safe_mode || !overlays.empty() || !profile.empty()))
        throw std::runtime_error("Network commands use unmodified game data without mod options");
    if (network_race) {
        if (network.rider.name.empty()) throw std::runtime_error("Specify --name for a network race");
        if (network.advertise && !network.allowlist.empty())
            throw std::runtime_error("Private races with --allow cannot use --advertise");
        if (!network.host && weather_selected) throw std::runtime_error("Only the host selects --weather");
        if (!headless && !capture.empty()) throw std::runtime_error("Network captures require --headless");
        if (playback_option || view.paused || view.time_attack || view.guide ||
            !view.comparisons.empty() || !view.record_replay.empty())
            throw std::runtime_error("Network races do not support playback, pause, solo modes, ghosts or replay recording");
        if (network.host) {
            network.rules.course = resource_key(parameter);
            network.rules.weather = view.weather;
        } else network.address = parameter;
    }
    if (!disc_language.empty() && command != "--import" && command != "--inspect-archive")
        throw std::runtime_error("--disc-language requires --import or --inspect-archive");
    if (view.arcade_seed && (command != "--play-course" || view.time_attack || view.guide))
        throw std::runtime_error("Arcade requires --play-course without a time trial, ghost or guide");
    const bool career_run = command == "--career-run";
    if (view.reopened_club_revision && !career_run)
        throw std::runtime_error("--reopen-downhill-standings requires --career-run");
    const bool scoring_career = career_run &&
        (career_argument == "race" || career_argument == "air-event" || career_argument == "pipe-event");
    if (view.goofy && command != "--play-course" && command != "--verify-ride" && !career_run && !network_race)
        throw std::runtime_error("--goofy requires a ride, network race or --verify-ride");
    const bool create = command == "--new-career" || command == "--import-career";
    if (career_seed && !create) throw std::runtime_error("Use --career-seed with --new-career or --import-career");
    if (!view.record_book.empty()) {
        if (command != "--play-course" && command != "--records" && !scoring_career)
            throw std::runtime_error("Use --record-book for records, races and scored events only");
        if (!overlays.empty() || !profile.empty())
            throw std::runtime_error("Use unmodified course data with local records");
        if (destination.empty()) destination = default_installation();
        const auto root = fs::canonical(destination);
        const auto folder = fs::weakly_canonical(fs::absolute(view.record_book));
        const auto relative = folder.lexically_relative(root);
        if (relative.empty() || *relative.begin() != ".." || fs::is_symlink(view.record_book))
            throw std::runtime_error("Choose a record book folder outside the game installation");
        view.record_book = folder;
    }
    if (view.keep_ghost && (view.record_book.empty() || command != "--play-course" || !view.time_attack))
        throw std::runtime_error("Use --keep-ghost with a Time trial and --record-book DIR");
    const bool equip = command == "--equip-board";
    const bool export_save = command == "--export-career";
    if (career_run || create || equip || export_save) {
        if (destination.empty()) destination = default_installation();
        const auto root = fs::canonical(destination);
        const auto profile_path = fs::weakly_canonical(fs::absolute(parameter));
        const auto relative = profile_path.lexically_relative(root);
        if (relative.empty() || *relative.begin() != "..")
            throw std::runtime_error("Choose a profile folder outside the game installation");
        if (view.time_attack || view.guide || !view.comparisons.empty() || !overlays.empty() || !profile.empty())
            throw std::runtime_error("Championships use the original data without ghosts or overlays");
        if (career_run && !view.player.empty()) throw std::runtime_error("The saved player supplies the rider and board");
        if (create || equip || export_save) {
            if (!view.ride_script.empty() || !view.record_ride.empty() || !view.record_replay.empty() || !capture.empty())
                throw std::runtime_error("Use --career-run for riding and recording");
            const Installation game(root);
            if (export_save) {
                if (!view.player.empty()) throw std::runtime_error("The saved player supplies the rider and board");
                const auto folder = fs::absolute(career_argument);
                export_championship(game, root, fs::absolute(parameter), folder, menu_promotions(root));
                print_json({{"saved_data", (folder / "Saved_Data").string()}, {"version", "005"},
                            {"slot", 0}, {"qualifying_grid_exported", false}});
                return 0;
            }
            if (equip) {
                if (!view.player.empty()) throw std::runtime_error("Use a board ID, not --rider");
                auto session = load_championship(parameter);
                session.recover_unlocks(game);
                menu_promotions(root).apply(*session.unlocks);
                session.equip(game, career_argument);
                save_championship(parameter, session);
                print_json({{"championship", session.summary()}});
                return 0;
            }
            // B 452107, E 4520f7: srand(time(nullptr)) at game startup.
            const auto seed = career_seed ? *career_seed : static_cast<std::uint32_t>(std::time(nullptr));
            if (command == "--import-career" && !view.player.empty())
                throw std::runtime_error("Imported saves supply the rider and board");
            if (command == "--new-career" && view.player.empty()) {
                view.player = "data/characters/akiko/plrcnf.txt";
                view.board = "data/boards/board_1/boardcnf.txt";
            }
            auto session = command == "--new-career"
                ? new_championship(game, root, seed, career_argument, view.player, view.board)
                : import_championship(game, root, seed, career_argument);
            session.fixed_clock = career_seed;
            save_championship(parameter, session);
            print_json({{"championship", session.summary()}});
            return 0;
        }
    }
    const bool live = command == "--play-course" || career_run || network_race;
    const bool course = live || command == "--view-course" || command == "--benchmark-all-tracks";
    if (!live && (view.time_attack || view.guide || !view.ride_script.empty() ||
                  !view.record_ride.empty() || !view.record_replay.empty()))
        throw std::runtime_error("--guide, --time-attack, --ride-script, --record-ride and --record-replay require --play-course");
    if (live) {
        if (!view.record_replay.empty()) {
            const auto& path = view.record_replay;
            if (!resource_key(path.filename().string()).ends_with(".dat") ||
                fs::exists(fs::symlink_status(path)))
                throw std::runtime_error("Choose a new .dat file for --record-replay");
            const auto output = fs::weakly_canonical(fs::absolute(path));
            for (const auto& other : {&capture, &view.record_ride})
                if (!other->empty() && output == fs::weakly_canonical(fs::absolute(*other)))
                    throw std::runtime_error("Choose separate files for replay, input log and capture");
        }
        if (!view.recording.empty() || view.benchmark_frames || view.speed != 1)
            throw std::runtime_error("Recordings, playback speed and benchmarks require --view-course");
        if (view.sample != unsigned(view.sample) || view.sample > 1000000)
            throw std::runtime_error("Use an integer number of ride ticks from 0 to 1000000");
        if (view.player.empty()) {
            view.player = "data/characters/akiko/plrcnf.txt";
            view.board = "data/boards/board_1/boardcnf.txt";
        }
        view.hud = true;
        view.simulate_only = headless && capture.empty();
    }
    if (!input_output.empty() && command != "--verify-motion")
        throw std::runtime_error("--record-input requires an original --verify-motion trace");
    if (course_option && !course) throw std::runtime_error("Course options require a course viewer");
    if (rider_time && command != "--view-rider")
        throw std::runtime_error("--seconds requires --view-rider");
    view.skip_art_pack = safe_mode || !overlays.empty() || !profile.empty() || !ai_path_project.empty();
    if (safe_mode) {
        overlays.clear();
        profile.clear();
    }
    if (!overlays.empty() && !profile.empty()) throw std::runtime_error("Use a profile or overlay directories, not both");
    if (!profile.empty()) overlays = profile_overlays(profile);
    constexpr std::string_view installation_views[]{
        "--view-rider", "--sounds", "--menu", "--controls", "--pose", "--check-paths", "--measure-replay",
        "--race-timing", "--board-contact", "--ride-audio", "--ride-surface", "--ride-controls",
        "--ride-forces", "--start-body", "--jump-charge", "--verify-motion", "--verify-ride",
        "--terrain", "--list-tracks", "--list-characters", "--list-boards", "--inventory",
        "--validate-installation", "--verify-assets"
    };
    if (!overlays.empty() && !course && !std::ranges::contains(installation_views, command))
        throw std::runtime_error("Asset overlays are only accepted by installation views and ride diagnostics");
    if (course || command == "--view-rider") {
        if (!live && headless && capture.empty() && !view.benchmark_frames && view.video.empty())
            throw std::runtime_error("Headless viewing requires --dump-frame, --export-video or a course benchmark");
        if (!renderer.empty() && renderer != "opengl" && renderer != "vulkan")
            throw std::runtime_error("3D views need --renderer=opengl or --renderer=vulkan");
        if (view.weather != "day" && view.weather != "night" && view.weather != "sunset" && view.weather != "cloudy")
            throw std::runtime_error("Unknown course lighting: " + view.weather);
        view.renderer = renderer;
        view.capture = capture;
        view.course = parameter;
        if (destination.empty()) destination = default_installation();
        // QImageReader needs the executable directory to resolve the packaged JPEG plugin.
        // Only a live scored ride can need a Qt window after SDL has closed.
        const bool interactive_scoring = scoring_career && !view.simulate_only && view.capture.empty();
        std::optional<QApplication> gui_application;
        std::optional<QCoreApplication> core_application;
        if (!menu_result) {
            if (interactive_scoring) {
                gui_application.emplace(argc, argv);
                install_gamepad_navigation();
            } else core_application.emplace(argc, argv);
        }
        const auto finish_ride = [&](nlohmann::json report) {
            if (menu_result) *menu_result = std::move(report);
            else print_json(report);
        };
        std::optional<CourseProject> route_project;
        if (!ai_path_project.empty()) {
            if (!fs::is_directory(fs::symlink_status(ai_path_project)))
                throw std::runtime_error("Choose an existing Studio project folder for --record-ai-path");
            route_project.emplace(destination, parameter, ai_path_project);
            view.ai_route_project = &*route_project;
        }
        const Installation game = route_project ? route_project->current_installation() : Installation(destination, overlays);
        if (gui_application) set_raw_gamepad_navigation(raw_navigation_selected(game));
        if (command == "--view-rider") print_json(view_rider(game, view));
        else if (network_race) {
            network.rider.player = resource_key(view.player);
            network.rider.board = resource_key(view.board);
            network.rider.goofy = view.goofy;
            play_network_race(game, network, view);
        }
        else if (career_run) {
            if (!weather_selected) view.weather.clear();
            const auto* surface = MenuSurface::active();
            auto report = run_career(game, parameter, career_argument, view,
                                     interactive_scoring ? &confirm_career_ceremony : nullptr,
                                     surface ? surface->club_handoff : nullptr);
            // Only publish after the new profile generation has committed.
            if (career_argument == "race" && report.contains("round")) {
                const auto club = report.at("championship").at("club").get<int>();
                if (club > report.at("round").at("previous_club").get<int>() && !save_promotion(destination, club))
                    std::cerr << "Championship saved, but other menus could not save the promotion.\n";
            }
            finish_ride(std::move(report));
        }
        else if (live) finish_ride(play_course(game, view));
        else if (command == "--benchmark-all-tracks") {
            if (!capture.empty() || !view.recording.empty() || view.sample || !view.comparisons.empty() ||
                view.tracks.value_or(BoardTracks::off) != BoardTracks::off || view.powder.value_or(false) ||
                view.hud || !view.player.empty())
                throw std::runtime_error("Select one course for a capture, recording, rider or start sample");
            nlohmann::json results = nlohmann::json::array();
            for (const auto& [key, file] : game.files()) {
                if (!key.starts_with("data/levels/") || !key.ends_with("/resource_config.txt")) continue;
                view.course = key;
                results.push_back(view_course(game, view));
            }
            if (results.empty()) throw std::runtime_error("No courses in this installation");
            print_json(results);
        } else finish_ride(view_course(game, view));
        return 0;
    }
    if (view_option) throw std::runtime_error("View options require --view-course or --view-rider");
    if (command == "--menu" || command == "--controls") {
        if (!renderer.empty()) throw std::runtime_error("The menu uses Qt's raster painter");
        if (command == "--controls" && (headless || !capture.empty()))
            throw std::runtime_error("Control settings require an interactive window");
        if (headless && capture.empty()) throw std::runtime_error("Headless menus require --dump-frame NEW.png");
        if (destination.empty()) destination = default_installation();
        if (headless) qputenv("QT_QPA_PLATFORM", "offscreen");
        QApplication application(argc, argv);
        if (capture.empty()) install_gamepad_navigation();
        if (command == "--controls") show_original_controls(destination, overlays, view.skip_art_pack);
        else show_original_menu(destination, overlays, capture, play_network_session, menu_race, view.skip_art_pack);
        return 0;
    }
    if (command == "--preview") {
        if (headless && capture.empty()) throw std::runtime_error("Headless preview requires --dump-frame FILE.bmp");
        if (!renderer.empty() && renderer != "opengl" && renderer != "vulkan" && renderer != "software")
            throw std::runtime_error("Unknown preview renderer: " + renderer);
        preview_mesh(parameter, renderer, capture);
        return 0;
    }
    if (self_check && !renderer.empty() && renderer != "opengl" && renderer != "vulkan")
        throw std::runtime_error("Self-test requires --renderer=opengl or --renderer=vulkan");
    if ((!renderer.empty() && !self_check) || !capture.empty())
        throw std::runtime_error("Rendering options require a viewer or renderer self-test");
    if (discovery) {
        auto races = nlohmann::json::array();
        for (const auto& race : discover_races(parameter, network.port, 500))
            races.push_back({{"address", race.address}, {"port", race.port}, {"host", race.host},
                             {"course", race.course}, {"players", race.players}, {"capacity", race.capacity}});
        print_json(races);
        return 0;
    }
    if (command == "--play-music" || command == "--play-sound") {
        if (command == "--play-music") play_music(parameter);
        else play_sound(parameter);
        return 0;
    }
    if (command == "--pose") {
        if (destination.empty()) destination = default_installation();
        print_json(inspect_pose(Installation(destination, overlays), parameter, view.animation, view.seconds));
        return 0;
    }
    if (command == "--verify-network" || command == "--compare-network") {
        const auto result = command == "--compare-network" ? compare_network_traces(parameter, peer_trace) :
            verify_network_trace(Installation(destination.empty() ? default_installation() : destination), parameter);
        print_json(result);
        return result.at("status") == "PASS" ? 0 : 1;
    }
    if (command == "--inspect-archive") {
        print_json(inspect_archive(parameter, disc_language));
        return 0;
    }
    if (command == "--inspect" || command == "--verify-replay" || command == "--replay-pose") {
        if (!fs::is_regular_file(parameter)) throw std::runtime_error("Not a file: " + parameter);
        if (command == "--inspect") print_json(inspect_file(parameter));
        else if (command == "--replay-pose") print_json(inspect_replay_pose(parameter, pose_index));
        else print_json(inspect_trajectory(parameter, true));
        return 0;
    }
    if (command.empty()) {
        if (headless) throw std::runtime_error("Select a headless command; see --help");
        return show_launcher(destination, argc, argv, !portable, view.skip_art_pack);
    }
    if (destination.empty() && !self_check) destination = default_installation();
    if (command == "--network-menu") {
        if (headless) throw std::runtime_error("Use --host-race or --join-race for headless multiplayer");
        return show_network_menu(destination, argc, argv, join_tab);
    }
    if (command == "--records") {
        const Installation game(destination, overlays);
        print_json(RecordBook(game, resource_key(parameter), view.record_book).summary());
        return 0;
    }
    if (command == "--career") {
        print_json({{"championship", load_championship(parameter).summary()}});
        return 0;
    }
    if (command == "--mods" || command == "--studio" || command == "--sounds" || command == "--championship") {
        if (headless) throw std::runtime_error("Select a headless command; see --help");
        QApplication application(argc, argv);
        QApplication::setApplicationName("boarderzone-native");
        install_gamepad_navigation();
        if (command == "--sounds") {
            const Installation game(destination, overlays);
            set_raw_gamepad_navigation(raw_navigation_selected(game));
            show_sound_browser(nullptr, game);
        } else if (command == "--championship") {
            show_championship_menu(nullptr, destination);
        } else {
            set_raw_gamepad_navigation(raw_navigation_selected());
            if (command == "--mods") show_mod_manager(nullptr, destination);
            else show_studio(nullptr, destination, parameter, project);
        }
        return 0;
    }
    if (command == "--check-clock") {
        print_json(inspect_simulation_clock());
        return 0;
    }
    if (command == "--start-body") {
        print_json(inspect_start_body(Installation(destination, overlays), parameter, view.player, view.board));
        return 0;
    }
    if (command == "--verify-ride") {
        const auto result = verify_ride(Installation(destination, overlays), parameter, view.player, view.board,
                                        view.weather, motion_trace, view.goofy);
        print_json(result);
        return result.at("status") == "PASS" ? 0 : 1;
    }
    if (command == "--verify-motion" || command == "--play-input") {
        const auto result = command == "--play-input" ? play_recorded_input(parameter) :
            verify_motion(Installation(destination, overlays), parameter, view.player, motion_trace, input_output);
        print_json(result);
        return result.at("status") == "PASS" ? 0 : 1;
    }
    if (command == "--ride-surface") {
        print_json(inspect_ride_surface(Installation(destination, overlays), parameter, surface_x, surface_z));
        return 0;
    }
    if (command == "--jump-charge") {
        print_json(inspect_jump_charge(Installation(destination, overlays), parameter, held_ticks));
        return 0;
    }
    if (command == "--ride-controls") {
        print_json(inspect_ride_controls(Installation(destination, overlays), parameter, held_ticks));
        return 0;
    }
    if (command == "--ride-forces") {
        print_json(inspect_ride_forces(Installation(destination, overlays), parameter, ride_speed));
        return 0;
    }
    if (command == "--ride-audio") {
        print_json(inspect_ride_audio(Installation(destination, overlays), parameter));
        return 0;
    }
    if (command == "--measure-replay" || command == "--race-timing" || command == "--board-contact") {
        const Installation game(destination, overlays);
        if (command == "--measure-replay") print_json(verify_replay(game, parameter, view.recording));
        else if (command == "--race-timing") print_json(inspect_race_timing(game, parameter, view.recording));
        else print_json(inspect_board_contact(game, parameter, view.recording, pose_index));
        return 0;
    }
    if (command == "--check-paths") {
        print_json(inspect_course_paths(Installation(destination, overlays), parameter));
        return 0;
    }
    if (command == "--import") {
        import_game(parameter, destination, {}, disc_language);
        std::cout << "Imported or already verified: " << destination << '\n';
        if (!portable) {
            try {
                install_desktop_entry(destination);
            } catch (const std::exception& error) {
                std::cerr << "Warning: could not install the application shortcut: " << error.what()
                          << "\nTo retry, open Storage > Install application shortcut in the launcher.\n";
            }
        }
        return 0;
    }
    if (self_check) {
        auto report = self_test(destination, probes);
        if (!renderer.empty()) {
            // As in the course viewer, let Qt resolve image plugins relative
            // to the packaged executable. SDL still owns the display.
            QCoreApplication application(argc, argv);
            check_renderer(report, destination, renderer);
        }
        auto skipped = nlohmann::json::array();
        const auto collect = [&](this const auto& self, const nlohmann::json& fields, const std::string& prefix) -> void {
            for (const auto& [name, value] : fields.items()) {
                if (name == "status" || (prefix.empty() && name == "language")) continue;
                if (value.is_object()) {
                    auto path = prefix + name;
                    const auto status = value.find("status");
                    if (status != value.end() && (*status == "NOT TESTED" || *status == "BLOCKED"))
                        skipped.push_back(path);
                    self(value, path + '.');
                } else if (value == "NOT TESTED" || value == "BLOCKED") {
                    skipped.push_back(prefix + name);
                }
            }
        };
        collect(report, {});
        report["skipped_tests"] = std::move(skipped);

        const auto& status = report.at("status");
        if (command == "--self-test-json") print_json(report);
        else {
            std::cout << status.get<std::string>() << ": " << report.at("edition").get<std::string>() << '\n';
            if (report.at("installation").contains("reason"))
                std::cout << report.at("installation").at("reason").get<std::string>() << '\n';
            for (const auto* key : {"resource_checks", "native_checks", "performance", "missing_resources",
                                    "missing_disc_media", "unresolved_shadows", "skipped_tests"}) {
                const auto entry = report.find(key);
                if (entry != report.end() && (entry->is_object() || entry->is_array()) && !entry->empty()) {
                    std::cout << key << ": ";
                    print_json(*entry);
                }
            }
            const auto& native = report.at("native_checks");
            for (const auto& failure : report.at("failed_tests")) {
                if (failure.is_object() && failure.contains("test")) {
                    const auto probe = native.find(failure.at("test").get_ref<const std::string&>());
                    if (probe != native.end() && probe->contains("error")) continue; // Already shown above.
                }
                std::cout << "failed: ";
                print_json(failure);
            }
        }
        return status == "PASS" || status == "PARTIAL" ? 0 : 1;
    }
    if (command != "--inventory" && command != "--terrain" && command != "--verify-assets" &&
        command != "--validate-installation" && command != "--list-tracks" && command != "--list-boards" &&
        command != "--list-characters") throw std::runtime_error("Unknown option: " + command + "; see --help");
    const Installation game(destination, overlays);
    if (command == "--inventory") print_json(inventory(game));
    else if (command == "--terrain") print_json(inspect_terrain(game, parameter));
    else if (command == "--verify-assets") {
        verify_installation(game);
        std::cout << "Catalog, roster configurations, track grids and HX files verified.\n";
    } else {
        const auto catalog = inspect_installation(game);
        if (command == "--validate-installation")
            print_json({{"edition", catalog.edition}, {"installation_version", data_revision(game)},
                        {"language", catalog.language},
                        {"files", game.files().size()}, {"bytes", catalog.bytes},
                        {"missing", catalog.missing}, {"missing_disc_media", catalog.missing_disc_media}});
        else {
            const auto& names = command == "--list-tracks" ? catalog.tracks :
                                command == "--list-boards" ? catalog.boards : catalog.characters;
            for (const auto& name : names) std::cout << name << '\n';
            for (const auto& missing : catalog.missing) std::cerr << "Missing: " << missing << '\n';
        }
        if (!catalog.missing.empty()) return 1;
    }
    return 0;
}
} // namespace
} // namespace boarder

int main(int argc, char** argv) {
    try {
        return boarder::run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "boarderzone-native: " << error.what() << '\n';
        return 1;
    }
}
