#include "diagnostics.hpp"
#include "championship.hpp"
#include "diagnostic_pilot.hpp"
#include "gate_audio_probe.hpp"
#include "loopback_probe.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "live_ride.hpp"
#include "workspace.hpp"
#include "save_data.hpp"
#include "font_data.hpp"
#include "menu_data.hpp"
#include "movie_data.hpp"
#include "path_summary.hpp"
#include "config.hpp"
#include "media.hpp"
#include "music.hpp"
#include "simulation_clock.hpp"
#include "surface.hpp"
#include "surrender/hx.hpp"
#include "trajectory.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <optional>
#include <openssl/evp.h>

namespace boarder {
using nlohmann::json;
namespace {
std::string sha256(const fs::path& file) {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || !EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr))
        throw std::runtime_error("Cannot initialize SHA-256");
    std::ifstream input(file, std::ios::binary);
    std::array<char, 65536> buffer;
    while (input.read(buffer.data(), buffer.size()) || input.gcount())
        if (!EVP_DigestUpdate(context.get(), buffer.data(), input.gcount()))
            throw std::runtime_error("SHA-256 update failed");
    std::array<unsigned char, 32> digest;
    if (!input.eof() || !EVP_DigestFinal_ex(context.get(), digest.data(), nullptr))
        throw std::runtime_error("Cannot hash " + file.string());
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto byte : digest) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

json describe_settings(const std::vector<Setting>& settings) {
    json entries = json::array();
    for (const auto& setting : settings) {
        json record{{"name", setting.name}};
        if (setting.value.empty()) record["children"] = describe_settings(setting.children);
        else record["value"] = setting.value;
        entries.push_back(std::move(record));
    }
    return entries;
}

bool is_material_map(std::string_view key) {
    return key == "material_map.bin" || key == "material_map.bin1" ||
           key == "material_map.bin2" || key == "material_map.bin3";
}

json materials(const fs::path& path) {
    const auto map = inspect_material_map(path);
    return {{"format", "Material tiles"}, {"tile_columns", map.columns}, {"tile_rows", map.rows},
            {"tile_counts", map.tile_counts}, {"center_ids", {map.center.first, map.center.second}},
            {"center_weights", {map.center.first_weight, map.center.second_weight}}};
}

} // namespace

// Both original executables lack a reliable retail version string. Compare
// independent menu and simulation resources, not the executable name or size.
std::string data_revision(const Installation& game) {
    const auto credits = game.files().find("data/main_menu/credits.txt");
    const auto surface = game.files().find("data/levels/village/tracks/hard/land_materials.txt");
    if (credits != game.files().end() && surface != game.files().end() &&
        fs::file_size(credits->second) <= 8192 && fs::file_size(surface->second) <= 4096) {
        const auto menu = sha256(credits->second);
        if (menu == "4b4dbd11cee053eb76d3ebfc390cc333b679354c783080e3f672958c340157c7" &&
            sha256(surface->second) == "73eedd8b518c1f0fc46653fcf91be0e3460c7ee2d78bbd86be028122630157a5")
            return "US RIP data";
        if (menu == "ff2686dd0d3ca6ebde8d6a28d49f7ce73ce2ea91a959b2c63d4df2e27ecb4512" &&
            sha256(surface->second) == "6fc00801aa58ef69826da867345bc4573e83cacc87c0371a180dba2c8e8da3b0")
            return "European disc data";
    }
    return "Unverified";
}

json inspect_file(const fs::path& path) {
    const auto key = resource_key(path.filename().string());
    if (key.ends_with(".hx")) {
        const auto database = surrender::load_hx(path);
        json meshes = json::array();
        for (const auto& mesh : database.meshes)
            meshes.push_back({{"name", mesh.name}, {"vertices", mesh.positions.size()},
                              {"triangles", mesh.triangles.size()}, {"uv_faces", mesh.texture_coordinates.size()},
                              {"transform", mesh.transform}});
        return {{"format", "SurRender HX"}, {"chunks", database.chunk_count}, {"payloads", database.payload_count},
                {"meshes", std::move(meshes)}, {"texture_references", database.texture_paths}};
    }
    if (is_font_data(key)) return inspect_font_data(path);
    if (key == "summary.lst") return inspect_path_summary(path);
    if (key.ends_with(".hms") || key.ends_with(".avi")) return inspect_movie_data(path);
    if (key.ends_with(".vue")) {
        auto scene = inspect_vue(path);
        if (!scene.frames) return {{"format", "VUE camera"}, {"cameras", scene.cameras}};
        return {{"format", "VUE 202"}, {"frames", scene.frames}, {"first_frame", scene.first_frame},
                {"transforms", scene.transforms}, {"cameras", scene.cameras}, {"lights", scene.lights}};
    }
    if (key.ends_with(".dat")) return inspect_trajectory(path);
    if (key.ends_with(".adp")) return inspect_music(path);
    if (key.ends_with("_high_times.txt") || key.ends_with("_high_scores.txt")) return inspect_scores(path);
    if (is_save_data(key)) {
        // The game also ships unrelated Data/*/Available_*.txt settings.
        const auto parent = path.parent_path().filename().string();
        if (!key.starts_with("available_") ||
            (parent.size() == std::string_view("saved_data").size() && resource_key(parent) == "saved_data"))
            return inspect_save_data(path);
    }
    if (key.ends_with(".txt") || key.ends_with(".mat") || key.ends_with(".cnf"))
        return {{"settings", describe_settings(read_settings(path))}};
    if (is_material_map(key)) return materials(path);
    return inspect_media(path);
}

json inspect_terrain(const Installation& game, std::string_view config) {
    const auto grid = read_terrain(game, config);
    return {{"config", config}, {"columns", grid.columns}, {"rows", grid.rows}, {"spacing", grid.spacing},
            {"center_surface_y", surface_height(grid, grid.columns * grid.spacing / 2, grid.rows * grid.spacing / 2)}};
}

json inventory(const Installation& game) {
    json entries = json::array();
    for (const auto& [key, path] : game.files())
        entries.push_back({{"path", key}, {"bytes", fs::file_size(path)}, {"sha256", sha256(path)}});
    return entries;
}

namespace {
constexpr auto village = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto character = "data/characters/akiko/plrcnf.txt";
constexpr auto board = "data/boards/board_1/boardcnf.txt";
constexpr auto village_recording = "data/levels/village/tracks/easy/replays/replay_0.dat";

void check_pose(const RiderPose& pose) {
    if (pose.positions.empty()) throw std::runtime_error("Empty rider pose");
    for (const auto& v : pose.positions)
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            throw std::runtime_error("Non-finite rider pose");
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(pose.board[column][row])) throw std::runtime_error("Non-finite board attachment");
}

// No reference recording or graphics device. Exercise the same input path as
// a solo race and ensure that a return and a restart reset different state.
json check_start(LiveRide& ride) {
    const auto origin = ride.frame().position;
    auto run = [&] {
        for (int tick = 0; tick < 301; ++tick) ride.step({});
        if (!ride.frame().released || ride.frame().position != origin)
            throw std::runtime_error("Unexpected position or release at the end of the countdown");
        for (int tick = 0; tick < 212; ++tick)
            ride.step({.forward = tick >= 40 && tick < 140, .jump = tick >= 140 && tick < 200});
        auto state = ride.report();
        if (state.at("pushes") != 1 || state.at("jumps") != 1 || ride.frame().phase != RacePhase::running)
            throw std::runtime_error("Village start, push or charged jump failed");
        return state;
    };
    const auto first = run();
    const auto pose = ride.pose();
    check_pose(pose);
    const auto vertices = pose.positions.size();
    ride.step({}, true);
    if (ride.frame().falling || ride.report().at("manual_recoveries") != 1)
        throw std::runtime_error("Return to track failed");
    ride.restart();
    if (run() != first) throw std::runtime_error("Restart did not reproduce the same movement and score");
    return {{"status", "PASS"}, {"course", village}, {"weather", "night"}, {"character", character},
            {"board", board}, {"tick", first.at("tick")}, {"position", first.at("position")},
            {"start_tick", first.at("gate_ticks").at(0)}, {"pushes", first.at("pushes")},
            {"jumps", first.at("jumps")}, {"posed_vertices", vertices},
            {"return_to_track", "PASS"}, {"restart", "PASS"}};
}

json check_recording(const Installation& game, const LiveRide& ride, Trajectory& recording) {
    std::vector<ReplayAnimation> animations;
    recording = read_replay_motion(game.require(village_recording), true, &animations);
    // Recompute accepted gates before using any marker to select a pose.
    const auto ghost = ride.measure_ghost(recording);
    if (ghost.checkpoints != 2 || animations.size() != recording.points.size())
        throw std::runtime_error("Incomplete Village replay");
    PoseSampler sampler(game, character, std::move(animations));
    const auto last = int(recording.points.size()) - 1;
    unsigned poses = 0;
    for (int tick = 0; tick <= last; ++tick) {
        const auto index = replay_sample(0, last, std::chrono::milliseconds(10 * tick), 1.);
        if (index != tick) throw std::runtime_error("Replay cursor skipped a physics tick");
        const auto world = replay_transform(recording, index, false);
        const auto& point = recording.points[tick];
        if (world[3] != glm::vec4(point.x, point.y, point.z, 1) || glm::mat3(world) != recording.orientations[tick])
            throw std::runtime_error("Replay placement drifted from its recorded sample");
        // Sample the skin at 10 Hz and at the race boundaries, including runout.
        if (tick % 10 == 0 || tick == last || unsigned(tick) == ghost.start_tick || unsigned(tick) == ghost.finish_tick) {
            check_pose(sampler.sample(index / 100.));
            ++poses;
        }
    }
    return {{"status", "PASS"}, {"recording", village_recording}, {"samples", recording.points.size()},
            {"poses", poses}, {"character", character}, {"start_tick", ghost.start_tick},
            {"finish_tick", ghost.finish_tick}, {"checkpoints", ghost.checkpoints}, {"splits", ghost.results}};
}

json check_finish(LiveRide& ride, const Trajectory& recording, std::vector<GateCrossing>* crossings) {
    ride.restart();
    DiagnosticPilot pilot(recording.points);
    const auto& frame = ride.frame();
    for (unsigned tick = 0; tick < 22000 && !frame.terminal(); ++tick) {
        const auto input = pilot.steer(tick, frame);
        ride.step(input.keys, input.recover);
        if (crossings) {
            // The scoreboard keeps only the last hit per split. Audio sees
            // every hit, including consecutive ticks and alternate gates.
            const auto gates = ride.gate_ticks();
            for (std::size_t i = 0; i < gates.size(); ++i)
                if (gates[i] == int(tick)) crossings->push_back({tick, i});
        }
    }
    if (frame.phase != RacePhase::finished || frame.checkpoints != 2 ||
        !(frame.results[0] > 0 && frame.results[0] < frame.results[1] && frame.results[1] < frame.results[2]))
        throw std::runtime_error("Village steering test did not cross both checkpoints and finish within 22000 ticks");
    const auto result = ride.report();
    ride.step({.forward = true}, true);
    if (ride.report() != result) throw std::runtime_error("Input changed a completed race");
    return {{"status", "PASS"}, {"course", village}, {"weather", "night"}, {"steering_reference", village_recording},
            {"tick", frame.tick}, {"gate_ticks", result.at("gate_ticks")}, {"splits", frame.results},
            {"falls", result.at("falls")}, {"manual_recoveries", result.at("manual_recoveries")},
            {"result_frozen", true}};
}

json check_save(const Installation& game, const fs::path& root) {
    const auto parent = fs::canonical(fs::temp_directory_path());
    const auto relative = parent.lexically_relative(fs::canonical(root));
    if (relative.empty() || *relative.begin() != "..")
        throw std::runtime_error("Choose a temporary directory outside the installation");
    Workspace scratch(parent / "boarderzone-self-test");
    Championship session;
    session.unlocks = read_unlocks(game);
    session.career = create_career(game, "Test", character, board, session.seed);
    session.equip(game, session.career.human.board);
    const auto folder = scratch.root / "race";
    save_championship(folder, session);
    const auto restored = load_championship(folder);
    if (session.revision != 1 || restored.summary() != session.summary() ||
        encode_career(restored.career) != encode_career(session.career))
        throw std::runtime_error("Championship did not survive save and reload");
    return {{"status", "PASS"}, {"profile", "temporary"}, {"revision", restored.revision}};
}

void check_gameplay(json& report, const Installation& game, const fs::path& root, SelfTestOptions options) {
    for (const auto* key : {village, character, board}) {
        if (!game.files().contains(key)) {
            report["native_checks"] = {{"status", "BLOCKED"}, {"missing", key}};
            return;
        }
    }
    auto& checks = report["native_checks"];
    const auto test = [&](const char* name, auto probe) {
        try {
            checks[name] = probe();
            return true;
        } catch (const std::runtime_error& error) {
            checks[name] = {{"status", "FAIL"}, {"error", error.what()}};
            report["failed_tests"].push_back({{"test", name}, {"error", error.what()}});
            return false;
        }
    };
    std::optional<LiveRide> ride;
    const bool start = test("solo_start", [&] {
        return check_start(ride.emplace(game, village, character, board, "night"));
    });
    report["movement_solver"] = start ? "PARTIAL" : "FAIL";
    report["game_modes"] = "PARTIAL";
    report["physics"]["solo_start"] = start ? "PASS" : "FAIL";
    if (start) {
        report["animation_playback"] = "PARTIAL";
        report["animation"]["live_pose"] = "PASS";
    }
    bool finished = false;
    std::vector<GateCrossing> crossings;
    if (!game.files().contains(village_recording)) {
        checks["original_replay"] = {{"status", "BLOCKED"}, {"missing", village_recording}};
    } else if (start) {
        Trajectory recording;
        const bool played = test("original_replay", [&] { return check_recording(game, *ride, recording); });
        report["original_replay_playback"] = played ? "PARTIAL" : "FAIL";
        if (played) {
            finished = test("solo_finish", [&] { return check_finish(*ride, recording, options.audio ? &crossings : nullptr); });
            report["race_completion"] = finished ? "PARTIAL" : "FAIL";
        }
    }
    if (options.audio) {
        if (!finished) {
            checks["gate_audio"] = {{"status", "BLOCKED"}, {"reason", "Needs a complete solo run"}};
        } else if (!game.files().contains("data/snd/beep.au")) {
            checks["gate_audio"] = {{"status", "BLOCKED"}, {"missing", "data/snd/beep.au"}};
        } else {
            const bool mixed = test("gate_audio", [&] { return check_gate_audio(game, crossings); });
            report["audio_playback"] = mixed ? "PARTIAL" : "FAIL";
        }
    }
    if (options.loopback) {
        constexpr auto guide = "data/levels/village/tracks/easy/replays/guide.dat";
        if (!game.files().contains(guide)) {
            checks["loopback_race"] = {{"status", "BLOCKED"}, {"missing", guide}};
        } else {
            const bool confirmed = test("loopback_race", [&] { return check_loopback_race(game); });
            report["multiplayer"] = confirmed ? "PARTIAL" : "FAIL";
        }
    }
    const bool saved = test("championship_save", [&] { return check_save(game, root); });
    report["save_roundtrip"] = saved ? "PASS" : "FAIL";
    if (!report.at("failed_tests").empty()) checks["status"] = "FAIL";
    else if (report["audio_playback"] == "BLOCKED" || report["multiplayer"] == "BLOCKED") checks["status"] = "BLOCKED";
    else checks["status"] = finished ? "PASS" : "PARTIAL";
}
} // namespace

json self_test(const fs::path& root, SelfTestOptions options) {
    json report{{"build", {{"project", "boarderzone-native"}, {"version", BOARDERZONE_VERSION}, {"compiler", __VERSION__}}},
                {"status", "BLOCKED"}, {"edition", "Unknown"}, {"installation_version", "Unverified"},
                {"renderer", "NOT TESTED"}, {"gpu", "NOT TESTED"}, {"physics", {{"status", "NOT TESTED"}}},
                {"missing_resources", json::array()},
                {"failed_tests", json::array()}, {"skipped_tests", json::array()},
                {"known_deviations", {"No Windows code executes. Native repeatability is not original-game parity.",
                 "The finish probe covers one key-driven Village solo run. No visual or timing equivalence established."}}};
    report["audio_playback"] = options.audio ? "BLOCKED" : "NOT TESTED";
    report["multiplayer"] = options.loopback ? "BLOCKED" : "NOT TESTED";
    for (const auto* category : {"movement_solver", "game_modes", "performance", "animation_playback", "save_roundtrip"}) {
        report[category] = "NOT TESTED";
    }
    report["original_replay_playback"] = "BLOCKED";
    report["race_completion"] = "BLOCKED";
    try {
        const Installation game(root);
        const auto catalog = inspect_installation(game);
        report["edition"] = catalog.edition;
        report["installation_version"] = data_revision(game);
        report["language"] = catalog.language;
        report["physics"] = {{"status", "PARTIAL"}, {"host_clock", inspect_simulation_clock()},
                             {"original_motion_trace", "NOT TESTED"}, {"collision_response", "NOT TESTED"}};
        report["resources"] = {{"files", game.files().size()}, {"bytes", catalog.bytes}};
        report["missing_resources"] = catalog.missing;
        report["missing_disc_media"] = catalog.missing_disc_media;
        report["characters"] = {{"configurations", catalog.characters.size()}, {"selection", "NOT TESTED"}};
        report["boards"] = {{"configurations", catalog.boards.size()}, {"selection", "NOT TESTED"}};
        if (!catalog.missing.empty()) report["failed_tests"].push_back("Required catalog references are missing");
        std::map<std::string, std::size_t> counts;
        auto& checks = report["resource_checks"];
        for (const auto& [key, file] : game.files()) {
            try {
                const auto leaf = std::string_view(key).substr(key.rfind('/') + 1);
                if (key.ends_with(".hx")) {
                    const auto database = surrender::load_hx(file);
                    for (const auto& mesh : database.meshes) {
                        counts["triangles"] += mesh.triangles.size();
                        counts["vertices"] += mesh.positions.size();
                    }
                    counts["meshes"] += database.meshes.size();
                    ++counts["hx"];
                } else if (key.starts_with("data/levels/") && key.ends_with("/resource_config.txt")) {
                    report["terrain"].push_back(inspect_terrain(game, key));
                    ++counts["heightfields"];
                } else if (key.ends_with(".vue")) {
                    inspect_vue(file);
                    ++counts["vue"];
                } else if (key.ends_with(".hms") || key.ends_with(".avi")) {
                    inspect_movie_data(file);
                    ++counts[key.substr(key.rfind('.') + 1)];
                } else if (key.starts_with("data/fonts/") && is_font_data(leaf)) {
                    inspect_font_data(file);
                    ++counts["font_records"];
                } else if (key.ends_with("/ai_paths/summary.lst")) {
                    const auto stats = inspect_path_summary(file);
                    counts["ai_paths"] += stats.at("paths").size();
                    ++counts["ai_summaries"];
                } else if (leaf == "matlist.txt" || key.ends_with(".mat") || key.ends_with(".cnf")) {
                    if (read_settings(file).empty()) throw std::runtime_error("Empty material or object settings");
                    ++counts["material_configs"];
                } else if (has_targa_extension(key) || key.ends_with(".au") || key.ends_with(".skl") || key.ends_with(".skn") ||
                           key.ends_with(".jpg") || key.ends_with(".jpeg") || key.ends_with(".wav") ||
                           key == "editor_data/height_map.opt" || key == "editor_data/material_map.opt") {
                    const auto summary = inspect_media(file);
                    if (summary.value("empty", false)) report["empty_images"].push_back(key);
                    ++counts[key.substr(key.rfind('.') + 1)];
                } else if (key.ends_with(".dat") && (key.contains("/replays/") || key.contains("/ai_paths/"))) {
                    const bool replay = key.contains("/replays/");
                    // The summary reader validates every canonical numbered sibling.
                    if (!replay && !ai_path_digits(leaf).empty() &&
                        game.files().contains(key.substr(0, key.size() - leaf.size()) + "summary.lst")) continue;
                    if (replay) {
                        if (inspect_trajectory(file).at("format") != "Replay 5")
                            throw std::runtime_error("Wrong trajectory type");
                    } else {
                        read_ai_path(file, false);
                    }
                    ++counts[replay ? "replays" : "ai_paths"];
                } else if (key.ends_with(".adp")) {
                    inspect_music(file);
                    ++counts["adp"];
                } else if (key.starts_with("saved_data/") && is_save_data(leaf)) {
                    inspect_save_data(file);
                    ++counts["save_data"];
                } else if (key.ends_with("_high_times.txt")) {
                    inspect_scores(file);
                    ++counts["high_times"];
                } else if (is_material_map(leaf)) {
                    inspect_material_map(file);
                    ++counts["material_maps"];
                } else if (key.ends_with("/level_data.txt")) {
                    const auto settings = read_settings(file);
                    bool found_ground = false;
                    for (const auto& block : settings) for (const auto& field : block.children) {
                        if (field.name == "ground_resource_file" && field.value.size() > 2) {
                            game.require(field.value.substr(1, field.value.size() - 2));
                            found_ground = true;
                        }
                        if (field.name == "shadow_map_file" && field.value.size() > 2) {
                            const auto shadow = resource_key(field.value.substr(1, field.value.size() - 2)) + ".bin";
                            if (!game.files().contains(shadow)) report["unresolved_shadows"].push_back(key);
                        }
                    }
                    if (!found_ground) throw std::runtime_error("Missing ground resource");
                    ++counts["lighting_configs"];
                }
            } catch (const std::runtime_error& error) {
                report["failed_tests"].push_back({{"path", key}, {"error", error.what()}});
            }
        }
        checks = counts;
        for (const auto* required : {"meshes", "heightfields", "skl", "skn", "au", "tga"})
            if (!counts.contains(required) || counts.at(required) == 0)
                report["failed_tests"].push_back(std::string("No valid ") + required);
        report["animation"] = {{"clips_read", counts["skl"]}, {"skins_read", counts["skn"]}};
        report["audio"] = {{"au_read", counts["au"]}, {"adp_decoded", counts["adp"]}};
        report["saves"] = {{"high_time_tables_read", counts["high_times"]}};
        if (report["failed_tests"].empty()) check_gameplay(report, game, root, options);
        else report["native_checks"] = {{"status", "BLOCKED"}, {"reason", "Resource checks failed"}};
        if (!report["failed_tests"].empty()) report["status"] = "FAIL";
        else if (report["native_checks"]["status"] != "BLOCKED") report["status"] = "PARTIAL";
    } catch (const std::runtime_error& error) {
        report["failed_tests"].push_back(error.what());
    }
    return report;
}
} // namespace boarder
