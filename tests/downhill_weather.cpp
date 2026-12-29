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

void weather_variants(const DownhillFiles& files, CourseMode mode, std::string_view directory, std::string_view ground_file) {
    std::set<std::string> sky_materials;
    std::array<glm::vec3, 4> slope_light;
    const std::array<std::string_view, 4> weathers{"day", "cloudy", "sunset", "night"};
    for (std::size_t i = 0; i < weathers.size(); ++i) {
        const auto leaf = std::string(weathers[i]) + "/level_data.txt";
        const auto level = parse_settings(leaf, contents(files, leaf));
        const auto& ground = block(level, "Ground_Mesh_Resource");
        expect(text(ground, "ground_resource_file") == ground_file,
               "Weather redirected the ride to a different terrain");
        expect(halfpipe_level(level) == (mode == CourseMode::Halfpipe),
               "Weather selects the wrong movement and cameras for this venue");
        if (const auto* variables = find_setting(level, "Variable"))
            expect(number(variables->children, "stadion", 0) == 0, "Weather mislabels the venue as a stadium");
        const auto& sky = block(level, "Environment_Cube");
        expect(!text(sky, "env_cube_file").empty() && sky_materials.insert(text(sky, "env_cube_mat")).second,
               "A weather has no usable or distinct sky");

        const auto& light = block(level, "Light_Class");
        const auto fog = course_fog(light);
        expect(fog.start > 100 && fog.end > 300, "Fog obscures the race corridor at riding distance");
        const auto local_shadow = std::string(directory) + std::string(weathers[i]) + "/shadow.qua";
        expect(text(light, "shadow_map_file") == local_shadow, "Weather reused another level's baked light");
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

    if (design.mode == CourseMode::BigAir) {
        const auto lip = at(x, row(design.ramp_lip));
        const auto landing = at(x, row(design.ramp_lip + 24));
        expect(lip.r > lip.b + 64 && lip.a > 200 && landing.b > landing.r,
               "The amber takeoff marker must sit on the lip, not mark the landing");
    } else if (design.mode == CourseMode::Halfpipe) {
        const int span = design.pipe_half_width / design.spacing;
        for (const int side : {-1, 1}) {
            const auto wall = at(x + side * span, row(design.start + design.length / 2));
            const auto exit = at(x + side * span, row(design.finish() - 20));
            expect(wall.r > wall.g + 32 && wall.b > wall.r && wall.a > 200 && exit.r < wall.r - 64,
                   "The violet walls must bracket the pipe and end before the finish");
        }
    }
}
} // namespace

 int main() {
     {
         const DownhillDesign empty{.length = -DownhillDesign::start - 256};
         DownhillFiles files;
         bool rejected = false;
         try {
             add_downhill_weather(files, empty, course);
         } catch (const std::invalid_argument&) {
             rejected = true;
         }
         expect(rejected && files.empty(), "Zero-depth terrain must not produce weather or map files");
     }
     for (int length : {384, 1024}) {
        const DownhillDesign design{.length = length};
        DownhillFiles files;
        add_downhill_weather(files, design, course);
        if (length == 384) weather_variants(files, design.mode, course, "data/levels/test/tracks/easy/resource_config.txt");
        project_map(files, design);
    }
    for (const auto mode : {CourseMode::BigAir, CourseMode::Halfpipe}) {
        const auto design = DownhillDesign{.length = 384, .grade = 30, .mode = mode};
        const bool pipe = mode == CourseMode::Halfpipe;
        const auto directory = pipe ? "data/levels/test/halfpipe/easy/" : "data/levels/test/ramp/easy/";
        const auto ground_file = pipe ? "data/levels/test/halfpipe/resource_config.txt"
                                      : "data/levels/test/ramp/resource_config.txt";
        DownhillFiles files;
        add_downhill_weather(files, design, directory);
        weather_variants(files, mode, directory, ground_file);
        project_map(files, design);
    }
    for (const auto variables : {"Variable { stadion = 1; };", "Variable { halfpipe = 0; stadion = 1; };"})
        expect(!halfpipe_level(parse_settings("stadium/level_data.txt", variables)),
               "Stadium-only settings must not turn on halfpipe movement");
}
