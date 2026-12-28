#include "media.hpp"
#include "new_downhill.hpp"
#include "snow_field.hpp"
#include "workspace.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <set>
#include <stdexcept>

namespace {
using namespace boarder;

constexpr std::string_view course = "data/levels/test/tracks/easy/";

void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

const std::string& contents(const DownhillFiles& files, const std::string& leaf) {
    const auto file = std::ranges::find(files, leaf, &DownhillFile::leaf);
    if (file == files.end()) throw std::logic_error("Missing generated course asset: " + leaf);
    return file->contents;
}

void weather_variants(const DownhillFiles& files) {
    std::set<std::string> sky_materials;
    std::array<glm::vec3, 4> slope_light;
    const std::array<std::string_view, 4> weathers{"day", "cloudy", "sunset", "night"};
    for (std::size_t i = 0; i < weathers.size(); ++i) {
        const auto leaf = std::string(weathers[i]) + "/level_data.txt";
        const auto level = parse_settings(leaf, contents(files, leaf));
        const auto& ground = block(level, "Ground_Mesh_Resource");
        expect(text(ground, "ground_resource_file") == std::string(course) + "resource_config.txt",
               "Weather redirected the ride to a different terrain");
        const auto& sky = block(level, "Environment_Cube");
        expect(!text(sky, "env_cube_file").empty() && sky_materials.insert(text(sky, "env_cube_mat")).second,
               "A weather has no usable or distinct sky");

        const auto& light = block(level, "Light_Class");
        const auto fog = course_fog(light);
        expect(fog.start > 100 && fog.end > 300, "Fog obscures the race corridor at riding distance");
        const auto local_shadow = std::string(course) + std::string(weathers[i]) + "/";
        expect(text(light, "shadow_map_file").starts_with(local_shadow), "Weather reused another level's baked light");
        const auto direction = vector3(light, "sun_direction");
        expect(direction.y < 0, "The sun must illuminate the slope from above");
        const auto ambient = vector3(light, "ambient_color") * number(light, "ambient_intensity");
        const auto normal = glm::normalize(glm::vec3(0, -1, 0.35f));
        const float incidence = std::max(0.f, glm::dot(normal, glm::normalize(direction)));
        slope_light[i] = ambient + vector3(light, "sun_color") * incidence;
        expect(glm::all(glm::greaterThan(slope_light[i], glm::vec3(0.2f))), "Unreadably dark snow on the race slope");

        const auto& snow = block(level, "Global_Snowing_Class");
        const auto flakes = snowfall_count(number(snow, "num_of_snowflakes"), 1, 0);
        expect((flakes > 0) == (weathers[i] == "cloudy" || weathers[i] == "night"),
               "Snowfall is missing or enabled for the wrong conditions");
        if (flakes) {
            const SnowfallTexture flake(snow);
            expect(!flake.name.empty() && number(snow, "flake_scale") > 0 &&
                   glm::all(glm::greaterThan(vector3(snow, "box_size"), glm::vec3(0))),
                   "Snow particles have no drawable sprite or volume");
        }
    }
    expect(slope_light[0].r > slope_light[3].r && slope_light[2].r > slope_light[2].b &&
           slope_light[3].b > slope_light[3].r, "The snow must read as sunny, warm at sunset and cool at night");
}

void project_map(const DownhillFiles& files, const DownhillDesign& design) {
    const Workspace fixture(std::filesystem::temp_directory_path() / "downhill-map");
    const auto path = fixture.root / "map.tga";
    const auto& bytes = contents(files, "map.tga");
    {
        std::ofstream out(path, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.write(bytes.data(), bytes.size());
    }
    const auto level = parse_settings("day/level_data.txt", contents(files, "day/level_data.txt"));
    const auto& map = block(level, "Map");
    for (const auto axis : {"right_x_loc", "bottom_y_loc"}) {
        const float location = number(map, axis);
        expect(location > 0.5f && location < 1.f, "Mini-map is not anchored inside the lower-right corner");
    }
    expect(number(map, "item_size") > 0 && number(map, "item_size") < number(map, "size") / 4,
           "Rider markers cannot fit over the map");

    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    decode_tga(path, [&](int w, int h) -> std::span<std::uint8_t> {
        width = w;
        height = h;
        pixels.resize(std::size_t(w) * h * 4);
        return pixels;
    }, texture_precision(text(map, "texture_format"), true));
    const auto at = [&](int x, int y) {
        return glm::ivec4{pixels.at(4 * (y * width + x)), pixels.at(4 * (y * width + x) + 1),
                          pixels.at(4 * (y * width + x) + 2), pixels.at(4 * (y * width + x) + 3)};
    };
    const auto row = [&](int world_z) {
        const double v = 1 - double(world_z) / (design.rows() * design.spacing);
        return int(v * height);
    };
    const int x = width * design.center / (design.columns * design.spacing);
    const int start = row(design.start), finish = row(design.finish());
    const auto start_ring = at(x + 4, start);
    expect(start_ring.g > start_ring.r + 64 && start_ring.a > 200, "Start stamp is not under the rider's grid");
    const auto check_left = at(x - 4, finish), check_right = at(x - 1, finish);
    expect(check_left.r > check_right.r + 128 && check_left.a > 200, "Finish stamp does not meet the finish marker");
    const auto on_route = at(x, row(design.start + design.length / 2));
    const auto off_route = at(x + 20, row(design.start + design.length / 2));
    expect(on_route.g > off_route.g + 64 && on_route.a > 200, "The projected rider is not on a readable course line");
    const auto runoff = at(x, row(design.finish() + 80));
    expect(runoff.g + 64 < on_route.g, "The race line continues past the finish into the runout");
}
} // namespace

int main() {
    for (int length : {384, 1024}) {
        const DownhillDesign design{.length = length};
        DownhillFiles files;
        add_downhill_weather(files, design, course);
        if (length == 384) weather_variants(files);
        project_map(files, design);
    }
}
