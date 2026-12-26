#include "installation.hpp"
#include "path_report.hpp"

#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-paths-" + std::to_string(std::random_device{}()));
    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create path fixture");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void word(std::ostream& stream, std::uint32_t bits) {
    for (int shift = 0; shift < 32; shift += 8) stream.put(static_cast<char>(bits >> shift));
}
void scalar(std::ostream& stream, float value) { word(stream, std::bit_cast<std::uint32_t>(value)); }

void make_course(const fs::path& root) {
    const auto track = root / "Track";
    fs::create_directories(track / "AI_Paths");
    fs::create_directories(track / "Replays");
    fs::create_directories(root / "Other/Replays");
    std::ofstream(root / "Other/Replays/broken.dat") << "not selected";
    std::ofstream(track / "Resource_Config.txt") <<
        "binary_map_file = \"flat.bin\"; binary_map_scale = 1; height_map_pixel_size = 32;"
        "height_map_delta_file = \"flat.bin\";";
    std::ofstream grid(root / "flat.bin", std::ios::binary);
    word(grid, 2);
    word(grid, 2);
    for (int i = 0; i < 4; ++i) scalar(grid, 0);
    std::ofstream(track / "Object_Data.txt") <<
        "Finish_Point { loc = {5,0,30}; }; Start_Point { loc = {5,0,5}; };"
        "Check_Point_1 { loc = {55,0,10}; };"
        "Check_Point_1 { loc = {5,100,9}; offset = {0,2,1}; };"
        "Check_Point_2 { loc = {50,0,20}; };";
    std::ofstream ai(track / "AI_Paths/route.dat", std::ios::binary);
    for (unsigned tag : {1, 2, 3}) {
        word(ai, tag);
        scalar(ai, 5);
        scalar(ai, 10 * (tag - 1));
        word(ai, 0);
    }
    std::ofstream replay(track / "Replays/guide.DAT", std::ios::binary);
    for (unsigned field : {5, 5, 2, 1, 2, 4}) word(replay, field);
    replay.write("a", 2);
    word(replay, 1);
    word(replay, 5); // A boundary marker, not a valid sample subscript.
    constexpr char padding[53]{};
    for (int z : {0, 10, 10, 40, 70, 0}) {
        replay.write(padding, 44);
        scalar(replay, 5);
        scalar(replay, z == 70 ? -100 : -3);
        scalar(replay, z);
        replay.write(padding, 53);
    }
}

void inspect(const fs::path& root) {
    const boarder::Installation game(root);
    const auto report = boarder::inspect_course_paths(game, "TRACK\\resource_config.txt");
    const auto& paths = report.at("paths");
    if (paths.size() != 2) throw std::runtime_error("Course paths leaked between directories");
    const auto& ai = paths.at(0);
    const auto& replay = paths.at(1);
    if (ai.contains("peak_speed") || ai.contains("clearance_range") || ai.at("length") != 20 ||
        ai.at("stages").at("finish_point").contains("closest_forward") ||
        ai.at("stages").at("check_point_1").at("closest_forward").at("segment_tags") != json::array({1, 2}))
        throw std::runtime_error("Inferred AI timing, elevation, finish, or wrong waypoint interval");
    const auto& stages = replay.at("stages");
    const auto& checkpoint = stages.at("check_point_1");
    const auto& crossing = checkpoint.at("closest_forward");
    if (checkpoint.at("forward_planes") != 2 || crossing.at("index") != 1 || crossing.at("local_x") != 0 ||
        crossing.at("local_y") != -5 || crossing.at("nearest_marker") != 1 || !crossing.at("inside_local_quad").get<bool>() ||
        stages.at("check_point_2").at("closest_forward").at("inside_local_quad").get<bool>())
        throw std::runtime_error("Incorrect alternative, height, or repeated on-plane crossing");
    if (replay.at("outside_grid") != 1 || replay.at("clearance_range") != json::array({3, 3}) ||
        replay.at("longest_stationary_intervals") != 1 || replay.at("seconds") != 0.04 ||
        std::abs(replay.at("peak_speed").get<double>() - std::hypot(30., 97.) * 100) > 1e-8 ||
        !replay.at("observed_planes_in_order").get<bool>())
        throw std::runtime_error("Invalid sample interval, outside-terrain height or tail inclusion");
    std::ofstream(root / "Track/Object_Data.txt") <<
        "Finish_Point { loc = {5,0,5}; }; Start_Point { loc = {5,0,10}; };"
        "Check_Point_1 { loc = {5,0,15}; quat = {0,{0,1,0}}; };"
        "Check_Point_2 { loc = {5,0,15}; quat = {1,{1,0,0}}; };";
    const auto reversed = boarder::inspect_course_paths(game, "track/resource_config.txt");
    if (reversed.at("paths").at(1).at("observed_planes_in_order").get<bool>())
        throw std::runtime_error("Reversed gate order went undetected");
    const auto& rotated = reversed.at("paths").at(0).at("stages");
    if (rotated.at("check_point_1").at("backward_planes") != 1 ||
        rotated.at("check_point_2").at("comparable") != 0)
        throw std::runtime_error("Ignored gate rotation or invented a waypoint height");
}
} // namespace

int main() try {
    Fixture fixture;
    make_course(fixture.root);
    inspect(fixture.root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
