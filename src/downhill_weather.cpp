#include "new_downhill.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
struct Weather {
    std::string_view name, ambient, sun, direction, horizon;
    int fog_start, fog_end, flakes;
};

constexpr Weather weathers[] = {
    {"day",    "{0.37,0.45,0.56}", "{0.60,0.57,0.49}", "{-0.43,-0.85,0.34}", "{0.64,0.77,0.87}", 480, 900, 0},
    {"cloudy", "{0.49,0.54,0.62}", "{0.28,0.30,0.33}", "{-0.12,-0.96,0.25}", "{0.64,0.68,0.74}", 170, 415, 640},
    {"sunset", "{0.38,0.33,0.45}", "{0.66,0.42,0.28}", "{-0.79,-0.47,0.39}", "{0.66,0.43,0.46}", 300, 710, 0},
    {"night",  "{0.22,0.30,0.43}", "{0.24,0.34,0.46}", "{0.35,-0.85,0.22}", "{0.13,0.20,0.32}", 240, 570, 220},
};

std::string weather_level(const Weather& weather, CourseMode mode, std::string_view directory) {
    // A trick venue's terrain is above easy/, while its weather and shadows
    // are still relative to the content directory.
    constexpr std::string_view easy = "easy/";
    const auto ground = mode == CourseMode::Downhill ? directory : directory.substr(0, directory.size() - easy.size());
    // The original reads these as separate flags. All Halfpipe conditions
    // use pipe movement, unlike the original Practice sunset.
    const auto variables = mode == CourseMode::Halfpipe ? "Variable { halfpipe = 1; stadion = 0; };\n\n" : "";
    // No shadow textures are shipped: the native course loader bakes each
    // weather from the new terrain and scenery if its local shadow is absent.
    return std::format(R"({}Ground_Mesh_Resource {{
    ground_resource_file = "{}resource_config.txt";
    _distance_1__ = 24;
    _distance_2__ = 48;
    _distance_3__ = 72;
    _distance_4__ = 108;
    _distance_5__ = 144;
    u_tiling = 8;
    v_tiling = 8;
}};

Environment_Cube {{
    env_cube_file = "data/levels/alpine/bgr/cube.txt";
    env_cube_mat = "data/levels/alpine/bgr/{}/cube_matlist.txt";
    type = "normal";
    persp_scale = 0;
}};

Light_Class {{
    ambient_intensity = 1;
    ambient_color = {};
    sun_direction = {};
    sun_color = {};
    sun_intensity = 1;
    shadow_map_file = "{}{}/shadow.qua";
    background_color = {};
    fog_color = {};
    fog_start = {};
    fog_end = {};
    sun_flare_count = 0;
    num_of_dazzles = 0;
}};

Global_Snowing_Class {{
    num_of_snowflakes = {};
    texture_name = "testdata/flake.tga";
    texture_format = "565";
    flake_scale = 0.13;
    speed = 0.035;
    box_size = {{58,36,62}};
}};

Map {{
    right_x_loc = 0.96;
    bottom_y_loc = 0.96;
    size = 0.54;
    item_size = 0.026;
    texture_format = "4444";
}};
)", variables, ground, weather.name, weather.ambient, weather.direction, weather.sun, directory, weather.name,
        weather.horizon, weather.horizon, weather.fog_start, weather.fog_end, weather.flakes);
}

using Rgba = std::array<unsigned char, 4>;
constexpr Rgba ink{224, 240, 248, 255};
constexpr Rgba start_ink{64, 244, 169, 255};
constexpr Rgba dark{12, 22, 34, 255};
constexpr int tga_header = 18;

std::string map_picture(const DownhillDesign& design) {
    constexpr int width = DownhillDesign::columns;
    const int rows = design.rows();
    const int world_depth = rows * DownhillDesign::spacing;
    if (world_depth <= 0)
        throw std::invalid_argument("Ride map requires a positive terrain depth");
    const int height = static_cast<int>(std::bit_ceil(static_cast<unsigned>(rows)));
    const int center = DownhillDesign::center / DownhillDesign::spacing;
    std::string image(tga_header + width * height * 4, '\0');
    image[2] = 2; // Uncompressed true color.
    image[12] = static_cast<char>(width & 255);
    image[13] = static_cast<char>(width >> 8);
    image[14] = static_cast<char>(height & 255);
    image[15] = static_cast<char>(height >> 8);
    image[16] = 32;
    image[17] = 0x28; // Top down, eight alpha bits.
    const auto paint = [&](int x, int y, Rgba color) {
        auto* pixel = image.data() + tga_header + 4 * (y * width + x);
        pixel[0] = static_cast<char>(color[2]);
        pixel[1] = static_cast<char>(color[1]);
        pixel[2] = static_cast<char>(color[0]);
        pixel[3] = static_cast<char>(color[3]);
    };
    // RideMap places Z=0 at the lower edge. Use the full grid extent, not
    // the race distance or the last terrain sample, just as the markers do.
    const auto row_for_z = [&](int z) { return (world_depth - z) * height / world_depth; };
    const int start = row_for_z(DownhillDesign::start), finish = row_for_z(design.finish());
    for (int y = 0; y < height; ++y) {
        const double z = (height - y - .5) * world_depth / height;
        const double ridge = 5 * std::sin(z / 83) + 3 * std::cos(z / 39);
        const int margin_y = std::min(y, height - 1 - y);
        for (int x = 0; x < width; ++x) {
            const int margin_x = std::min(x, width - 1 - x);
            const int edge = std::min({margin_x, margin_y, margin_x + margin_y - 4});
            const int offset = std::abs(x - center);
            const int band = static_cast<int>(offset + 10 + (x < center ? ridge : -ridge)) % 9;
            if (edge < 0) continue;
            if (edge < 2) paint(x, y, {109, 159, 185, 238});
            else if (offset <= 12) paint(x, y, offset == 12 ? Rgba{56, 91, 113, 238} : Rgba{29, 50, 70, 238});
            else if (band < 2) paint(x, y, {49, 77, 97, 221});
            else paint(x, y, {24, 40, 57, 221});
        }
    }

    if (design.mode == CourseMode::Downhill) {
        for (int z = DownhillDesign::start + 128; z < design.finish() - 24; z += 128) {
            const int row = row_for_z(z);
            for (int x = center - 11; x <= center + 11; ++x) paint(x, row, {94, 130, 148, 238});
        }
    }
    for (int y = finish; y <= start; ++y) {
        for (int dx = -3; dx <= 3; ++dx)
            paint(center + dx, y, std::abs(dx) <= 1 ? Rgba{103, 219, 240, 255} : dark);
    }
    if (design.mode == CourseMode::BigAir) {
        // Amber wedge: the bright edge sits on the takeoff lip, with the
        // narrower approach below it in the ride map's coordinate system.
        const int lip = row_for_z(DownhillDesign::ramp_lip);
        for (int dy = 0; dy <= 8; ++dy) {
            const int half_span = 7 - dy / 2;
            for (int dx = -half_span; dx <= half_span; ++dx) {
                const Rgba color = std::abs(dx) == half_span ? dark : dy <= 1 ? Rgba{255, 214, 116, 255}
                    : std::abs(dx) <= 1 ? Rgba{225, 151, 62, 255} : Rgba{115, 70, 46, 255};
                paint(center + dx, lip + dy, color);
            }
        }
    } else if (design.mode == CourseMode::Halfpipe) {
        // Follow the actual wall cut, leaving the flat entry and exit open.
        constexpr int half_width = DownhillDesign::pipe_half_width / DownhillDesign::spacing;
        for (int y = finish; y <= start; ++y) {
            const float z = static_cast<float>(height - y) * world_depth / height;
            const float floor = halfpipe_rise(design, DownhillDesign::center, z);
            const float lip = halfpipe_rise(design, DownhillDesign::center + DownhillDesign::pipe_half_width, z);
            if (lip - floor < 0.5f) continue;
            for (const int side : {-1, 1}) {
                paint(center + side * (half_width + 1), y, {66, 44, 111, 255});
                paint(center + side * half_width, y, {211, 155, 246, 255});
            }
        }
    }

    // The stamps sit on the exact timing line and are distinct even when
    // the miniature is too small to read the hand-drawn lettering.
    for (int dy = -5; dy <= 5; ++dy) {
        for (int dx = -5; dx <= 5; ++dx) {
            const int radius_squared = dx * dx + dy * dy;
            if (radius_squared <= 30) paint(center + dx, start + dy, radius_squared < 9 ? dark : start_ink);
        }
    }
    for (int dy = -3; dy < 3; ++dy) {
        for (int dx = -9; dx < 9; ++dx) {
            const bool white = (((dx + 9) / 3 + (dy + 3) / 3) % 2 == 0);
            paint(center + dx, finish + dy, white ? ink : dark);
        }
    }

    const auto label = [&](const std::array<std::string_view, 5>& glyphs, int row, Rgba color) {
        constexpr int scale = 2;
        const int left = center - 12 - scale * static_cast<int>(glyphs.front().size());
        for (int y = 0; y < scale * 5; ++y) {
            const auto line = glyphs[y / scale];
            for (int x = 0; x < scale * static_cast<int>(line.size()); ++x)
                paint(left + x, row - 5 + y, line[x / scale] == '#' ? color : dark);
        }
    };
    label({"### ### .#. ##. ###", "#.. .#. #.# #.# .#.", "### .#. ### ##. .#.",
           "..# .#. #.# #.# .#.", "### .#. #.# #.# .#."}, start, start_ink);
    label({"### ### #.# ### ### #.#", "#.. .#. ### .#. #.. #.#", "##. .#. ### .#. ### ###",
           "#.. .#. ### .#. ..# #.#", "#.. ### #.# ### ### #.#"}, finish, ink);
    return image;
}
} // namespace

 void add_downhill_weather(DownhillFiles& files, const DownhillDesign& design, std::string_view directory) {
     auto map = map_picture(design);
     for (const auto& weather : weathers)
         files.push_back({std::format("{}/level_data.txt", weather.name), weather_level(weather, design.mode, directory)});
     files.push_back({"map.tga", std::move(map)});
}
} // namespace boarder
