#include "snow_field.hpp"
#include "career.hpp"
#include "texture_color.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;
void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void detail() {
    const auto packed = [](const char* source, bool reduce) {
        const SnowfallTexture texture(parse_settings("level", source));
        std::array<std::uint8_t, 4> color{0x1e, 0x2d, 0xb3, 0x72};
        reduce_color(color.data(), source_precision(texture_precision(texture.format, reduce), 32));
        return color;
    };
    require(packed("texture_name=\"flake.tga\";", false) == std::array<std::uint8_t, 4>{0x11, 0x22, 0xbb, 0x77},
            "Missing flake format inherited true color instead of the registered RGBA4444");
    require(packed("texture_format=\"565\";", true) == std::array<std::uint8_t, 4>{0x18, 0x2c, 0xb5, 0xff},
            "Authored RGB565 flake was quantized as the default alpha texture");
    require(!SnowfallTexture(parse_settings("level", "texture_use_mipmap=0; shadow_texture_use_mipmap=1;")).mipmaps &&
            SnowfallTexture(parse_settings("level", "shadow_texture_use_mipmap=0;")).mipmaps,
            "Flake mip selection ignored the texture switch or inherited the shadow switch");
    require(snowfall_count(10, .7f, 0) == 6 && snowfall_count(1, .5f, 0) == 0, "Detail rounded before truncation");
    require(snowfall_count(256, .5f, 0) == 128 && snowfall_count(256, .5f, 150) == 384,
            "Explicit density compounded the installed quality");
    require(snowfall_count(0, 1, 200) == 0 && snowfall_count(10000, 1, 200) == 16384, "Density limits");
    require(snowfall_count(10, 1.25f, 0) == 12 && snowfall_count(10, 1.25f, 50) == 5,
            "Installed file multiplier clamped or applied to the override");
    const vec3 color(.5f, .25f, 1);
    require(flake_illumination({3, 0, 4}, vec3(0), color, 12.5f, 5) == color * .5f, "Intensity or inclusive radius lost");
    require(flake_illumination({4, 0, 0}, {-0x1p-23f, 0, 0}, color, 1, 4) == vec3(0),
            "Light displacement rounded back onto the radius");
    require(flake_illumination(vec3(1), vec3(0), vec3(5.f / 16), 1, 2) == vec3(5.f / 48),
            "Light gain rounded before tinting");
    require(flake_illumination(vec3(0), vec3(0), color, 1, 10) == vec3(1), "Source coincidence must saturate");
    require(flake_illumination(vec3(0), vec3(0), color, .0005f, 10) == color * .5f,
            "Coincident weak lamp ignored the squared-distance floor");
}

void corners() {
    // Rolled camera: its up and right axes are neither world up nor world right.
    const glm::mat3 axes({0, 1, 0}, {0, 0, -1}, {-1, 0, 0});
    const auto view = glm::transpose(axes);
    const auto anchor = axes * vec3(.25f, .5f, -3);
    const auto positive = SnowflakeQuad(axes, .125f).corners(anchor);
    require(positive[0] == anchor &&
            view * positive[1] == vec3(.375f, .5f, -3) &&
            view * positive[2] == vec3(.25f, .625f, -3) &&
            view * positive[3] == vec3(.375f, .625f, -3),
            "A positive flake must extend right and up from its anchor without crossing depth planes");
    const auto negative = SnowflakeQuad(axes, -.125f).corners(anchor);
    require(view * negative[3] == vec3(.125f, .375f, -3), "Negative flake scale must reverse both camera axes");
    const auto zero = SnowflakeQuad(axes, -0.f).corners(vec3(-0.f, 1, -2));
    require(zero[3] == zero[0] && std::signbit(zero[3].x), "Zero scale must copy the anchor");
}

void lighting() {
    // Red rounds a tie up; green rounds a tie down only if scaled to a
    // float first. Blue distinguishes rounding from truncation.
    require(snowflake_color({.5f, .3f, .25f}) == 0xff404c80u, "Flake color lost its RGBA packing or nearest-even ties");
    const float nan = std::bit_cast<float>(0x7fc00000u);
    const auto channels = flake_illumination({1, 0, 0}, vec3(0), {nan, -nan, -0.f}, 1, 1);
    require(channels == vec3(1, 0, 0) && !std::signbit(channels.b), "Lamp did not saturate by channel sign");
    require(flake_illumination({nan, 0, 0}, vec3(0), vec3(1), .0005f, 1) == vec3(.5f),
            "Unordered lamp distance did not use the attenuation floor");

    const std::array<LampGrid::Lamp, 3> lamps{{{6, -14, 2}, {6, -14, 2}, {6, -14, 2}}};
    const LampGrid grid(lamps);
    const std::array colors{vec3(2, .25f, -1), vec3(0, 0x1p-25f, .25f), vec3(0, 0x1p-25f, .25f)};
    const auto contribution = [&](unsigned id, vec3 position) {
        const auto& lamp = lamps[id];
        return flake_illumination({lamp.x, 18, lamp.z}, position, colors[id], 1, lamp.range);
    };
    const SnowLighting light(grid, {-.5f, 0x1p-25f, -.125f}, {0, .5f, 0}, contribution);
    // The two half-ULP green additions round away individually after the
    // first lamp. Summing them first would change the final color.
    require(light.sample({6, 17, -14}) == vec3(.5f, .75f, .375f),
            "Snow lighting changed grid axes, lamp order or the per-light clamps");
    require(light.sample({6, 21, -14}) == vec3(0, .5f, 0), "Lamp selection ignored vertical separation");
    const SnowLighting sky(grid, {nan, -nan, -0.f}, {0, 0, -0.f}, contribution);
    const auto outside = sky.sample({-14, 17, 6});
    require(outside == vec3(1, 0, 0) && !std::signbit(outside.b), "Empty snow cell skipped final clamp");
}

void motion() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    const vec3 box(32, 16, 32), forward(0, 0, 1), eye(0, 0, -16);
    SnowField field(flat, box, .5f, 1);
    field.paint(eye, forward, 0, 1);
    const auto first = field.particles().front().position;
    require(first == vec3(6334.f / 1024 - 16, 18467.f / 2048 - 8, 41.f / 1024 - 16), "First Z/Y/X draw");
    field.paint(eye, forward, 1, 1);
    require(field.particles()[0].position.y == -8, "Ground collision preserved excess fall");
    field.paint(eye, forward, 16, 1);
    require(field.particles()[0].position.y == 0, "Large displacement triggered maintenance or got capped");
    field.paint(eye, forward, 2, 1);
    require(field.particles()[0].position.y == 1, "Maintenance at accumulator equality");
    field.paint(eye, forward, 1, 1);
    require(field.particles()[0].position.y == -8, "Maintenance after crossing one unit");

    SnowField paced(flat, box, .5f, 1), skipped(flat, box, .5f, 1);
    paced.paint(eye, forward, 0, 1);
    skipped.paint(eye, forward, 0, 1);
    for (int paint = 0; paint < 3; ++paint) paced.paint(eye, forward, 1, 1);
    skipped.paint(eye, forward, 3, 1);
    require(paced.particles()[0].position.y == -7 && skipped.particles()[0].position.y == first.y + 1.5f,
            "Skipped paints were subdivided into separate maintenance passes");

    // The product is above one in double but rounds to one for translation.
    SnowField spill(flat, box, 0x1.000002p-1f, 1);
    spill.paint(eye, forward, 2, 0x1.fffffep-1f);
    require(spill.particles()[0].position.y == first.y + 1, "Maintenance compared the stored displacement");

    const HeightField deep{4, 4, 1, std::vector<float>(16, 32)};
    SnowField uphill(deep, box, .5f, 1), seeds(deep, box, 0, 2);
    seeds.paint(eye, forward, 0, 1);
    uphill.paint(eye, forward, 2, 1);
    require(uphill.particles()[0].position == first + vec3(0, 1, 0), "First paint lost accepted cycles");
    uphill.paint(eye, forward, 10, 0);
    require(uphill.particles()[0].position == first + vec3(0, 1, 0), "Stopped playback advanced snowfall");
    uphill.paint(eye, forward, 2, -1);
    require(uphill.particles()[0].position == first, "Reverse playback did not retain and raise the flake");
    uphill.paint(eye, forward, 19, -1);
    require(uphill.particles()[0].position.y == first.y - 9.5f, "Large uphill displacement triggered maintenance");
    uphill.paint(eye, forward, 1, -1);
    require(uphill.particles()[0].position == seeds.particles()[1].position, "Uphill recycle reset or skipped the next draw");

    SnowField paused(flat, box, .5f, 257);
    paused.paint(eye, forward, 0, 1);
    paused.paint(eye + forward * 4.f, forward, 0, 1);
    require(paused.particles()[0].position == first, "Recenter at threshold equality");
    paused.paint(eye + forward * 5.f, forward, 4, 0);
    require(paused.particles()[0].position == first + forward * 32.f, "Wrapped flake also collided with ground");
    paused.paint(eye + vec3(0, 16, 5), forward, 4, 0);
    // All 257 are now above the box. The next 256 draws go backwards
    // through the first batch; the last draw belongs to the tail batch.
    SnowField sequence(flat, box, 0, 514);
    sequence.paint(eye, forward, 0, 1);
    const auto replacement = [&](unsigned draw) {
        const auto seed = sequence.particles()[draw].position;
        return vec3(seed.x, 4 - .5f * seed.y, seed.z + 5);
    };
    const auto replaced = paused.particles()[256].position;
    require(paused.particles()[255].position == replacement(257) && paused.particles()[0].position == replacement(512)
            && replaced == replacement(513), "Batch order or terrain-limited height changed");
    paused.paint(eye + vec3(0, 16, 5), forward, 4, 0);
    require(paused.particles()[256].position == replaced, "Repeated paused paint spent RNG");
}

void recenter() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    const vec3 box(32, 16, 32), forward(0, 0, 1), eye(0, 0, -16);
    SnowField edge(flat, box, 0, 1);
    edge.paint(eye + vec3(4, 0, 1.f / 1024), forward, 0, 1);
    require(edge.particles()[0].position.y == -8, "Squared movement rounded down to the four-unit threshold");

    SnowField vertical(flat, {32, 50, 32}, 0, 1);
    vertical.paint({0, -12.5f, 0}, {0, 1, 0}, 0, 1);
    require(vertical.particles()[0].position.y == -21, "Vertical look-ahead rounded before adding the eye");

    SnowField jump(flat, box, 0, 1), direct(flat, box, 0, 1);
    jump.paint(eye + vec3(6 - 0x1p-21f, 0, 0), forward, 0, 1);
    jump.paint(eye + vec3(38, 0, 0), forward, 0, 1);
    direct.paint(eye + vec3(38, 0, 0), forward, 0, 1);
    require(jump.particles()[0].position == direct.particles()[0].position,
            "Horizontal shift just over one box wrapped instead of refilling");

    SnowField falling(flat, box, 0x1p-22f, 1);
    falling.paint(eye, forward, 0, 1);
    falling.paint(eye + vec3(0, 16, 0), forward, 1, 1);
    require(falling.particles()[0].position.y == 8, "Tiny fall lost from vertical refill threshold");

    HeightField ridge{32, 4, 1, std::vector<float>(128, 8)};
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned column = 20; column < 24; ++column) ridge.heights[row * 32 + column] = -4;
    SnowField wrapped(ridge, box, .5f, 1);
    wrapped.paint(eye, forward, 0, 1);
    const auto first = wrapped.particles()[0];
    require(std::abs(first.ground - 8) < 0x1p-18f, "Origin fill failed to sample ground");
    wrapped.paint(eye + vec3(8, 0, 0), forward, 1, 0);
    require(wrapped.particles()[0].position == first.position + vec3(32, 0, 0) &&
            std::abs(wrapped.particles()[0].ground + 4) < 0x1p-18f,
            "Wrapped flake kept stale terrain or hit the ground during wrap");
    wrapped.paint(eye + vec3(13, 0, 0), forward, 1, 0);
    require(wrapped.particles()[0].position == vec3(first.position.x + 32, -8, first.position.z),
            "Next maintenance ignored the wrapped flake's cached ground");

    SnowField low(ridge, box, 0, 1), high(ridge, box, 0, 1);
    low.paint(eye, forward, 0, 1);
    high.paint(eye, forward, 0, 1);
    low.paint(eye + vec3(first.position.x + 16, 0, 0), forward, 0, 1);
    high.paint(eye + vec3(first.position.x - 16, 0, 0), forward, 0, 1);
    require(low.particles()[0].position == first.position &&
            high.particles()[0].position == first.position - vec3(32, 0, 0), "Horizontal bounds are not half-open");
}

void race_weather() {
    struct Directory {
        fs::path root;
        Directory() {
            auto pattern = (fs::temp_directory_path() / "boarder-race-snow-XXXXXX").string();
            require(mkdtemp(pattern.data()), "Cannot create race snow fixture");
            root = pattern;
        }
        ~Directory() { std::error_code error; fs::remove_all(root, error); }
    } temp;
    const auto data = temp.root / "data";
    const auto track = data / "levels/village/tracks/easy";
    const auto write_weather = [&](const char* name, const char* settings) {
        const auto path = track / name;
        fs::create_directories(path);
        std::ofstream(path / "level_data.txt") << settings;
    };
    write_weather("day", "Variable {};");
    write_weather("night", "Global_Snowing_Class { num_of_snowflakes=1; };");
    write_weather("sunset", "Global_Snowing_Class {};");
    write_weather("cloudy", "Global_Snowing_Class { num_of_snowflakes=5; box_size={32,16,32}; speed=.25; };");
    std::ofstream(data / "detail_config.txt") << "amount_of_snowflakes=1;";
    std::ofstream(data / "medium_config.txt") << "amount_of_snowflakes=.5;";
    const Installation game(temp.root);
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    const HeightField flat{4, 4, 1, std::vector<float>(16, 128)};
    require(!SnowField::race_weather(game, course, "day", flat) &&
            !SnowField::race_weather(game, course, "night", flat),
            "A weather without effective snowfall kept a race field");
    const auto defaults = SnowField::race_weather(game, course, "sunset", flat);
    require(defaults && defaults->particles().size() == 800, "Sparse snow class lost the registered count");
    auto field = SnowField::race_weather(game, course, "cloudy", flat);
    require(field && field->particles().size() == 2, "Race snow did not use the installed preset multiplier");

    constexpr vec3 box(32, 16, 32), eye(64, 0, -16), forward(0, 0, 1);
    std::uint32_t seed = 0xf9fd817a, expected_seed = seed;
    const auto position = [&](vec3 low) {
        const float z = career_random(expected_seed) / 32768.f;
        const float y = career_random(expected_seed) / 32768.f;
        const float x = career_random(expected_seed) / 32768.f;
        return low + vec3(x, y, z) * box;
    };
    const auto first = position({48, -8, -16});
    const auto second = position({48, -8, -16});
    field->paint_race(eye, forward, 0, seed);
    require(seed == expected_seed && field->particles()[0].position == first &&
            field->particles()[1].position == second, "First race refill spent origin draws or reordered Z/Y/X");

    const auto wrapped_eye = eye + vec3(32, 0, 0);
    field->paint_race(wrapped_eye, forward, 0, seed);
    require(seed == expected_seed && field->particles()[0].position == first + vec3(32, 0, 0) &&
            field->particles()[1].position == second + vec3(32, 0, 0), "Box-width wrap drew random replacements");

    const auto raised_eye = wrapped_eye + vec3(0, 16, 0);
    const auto last_recycled = position({80, 8, -16});
    const auto first_recycled = position({80, 8, -16});
    field->paint_race(raised_eye, forward, 0, seed);
    require(seed == expected_seed && field->particles()[0].position == first_recycled &&
            field->particles()[1].position == last_recycled, "Race recycle did not visit the batch in reverse order");
    field->paint_race(raised_eye, forward, 1, seed);
    require(seed == expected_seed && field->particles()[0].position == first_recycled + vec3(0, .25f, 0),
            "A single race cycle ignored the authored speed or spent draws without replacement");
}

void race_origin() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 128)};
    constexpr vec3 box(32, 16, 32), eye(0, 0, -16), forward(0, 0, 1), distant(64, 0, 0);
    SnowField race(flat, box, 0, 1), visual(flat, box, 0, 1), origin_sequence(flat, box, 0, 2);
    std::uint32_t seed = 9;
    race.paint_race(eye, forward, 0, seed);
    origin_sequence.paint(eye, forward, 0, 1);
    require(seed == 9 && race.particles()[0].position == origin_sequence.particles()[0].position,
            "A retained origin box took race draws or lost its initial flakes");
    visual.paint(eye + distant, forward, 0, 1);
    require(visual.particles()[0].position == origin_sequence.particles()[1].position + distant,
            "Visual refill no longer advances past the discarded origin draws");
}

void cold_race_origin() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 128)};
    constexpr vec3 box(32, 16, 32), eye(0, 0, -16), forward(0, 0, 1);
    // US Canyon Run cold load: srand word, first fence draw, launch, first replacement.
    constexpr std::uint32_t cold = 0x6b33b3ed, pre_placement = 0xe4c9faed, launch = 0x0ec5eb21;
    SnowField retained(flat, box, 0, 256);
    auto seed = cold;
    retained.fill_origin(seed);
    require(seed == pre_placement &&
            retained.particles().front().position == vec3(6.3974609375f, 6.79541015625f, -10.4716796875f) &&
            retained.particles().back().position == vec3(9.1962890625f, 7.28076171875f, 10.7900390625f) &&
            std::abs(retained.particles().front().ground - 128) < .0001f,
            "Cold snow failed to cache origin terrain or spend exactly 256 Z/Y/X triples");

    seed = launch; // Placement and playlist draws occurred after the origin fill.
    retained.fill_origin(seed);
    retained.paint_race(eye + vec3(5, 0, 0), forward, 0, seed);
    require(seed == launch &&
            retained.particles().front().position == vec3(6.3974609375f, 6.79541015625f, -10.4716796875f) &&
            retained.particles()[16].position == vec3(18.3134765625f, -3.515625f, 13.8134765625f),
            "First small race camera move reseeded the origin or failed to wrap it");

    SnowField redrawn(flat, box, 0, 256);
    seed = cold;
    redrawn.fill_origin(seed);
    seed = launch;
    redrawn.paint_race(eye + vec3(64, 0, 0), forward, 0, seed);
    require(seed == 0x9164e221 &&
            redrawn.particles().front().position == vec3(71.8203125f, 1.0146484375f, -6.08203125f) &&
            redrawn.particles().back().position == vec3(52.34765625f, -2.33837890625f, -10.033203125f),
            "First large race camera move did not replace the cold particles from the launch stream");
}

void race_paint_cadence() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    constexpr vec3 box(32, 16, 32), eye(64, 0, -16), forward(0, 0, 1);
    SnowField field(flat, box, .25f, 1);
    std::uint32_t seed = 1;
    // One cycle crosses the initial accumulator of one and resets it to zero.
    field.paint_race(eye, forward, 1, seed);
    const auto first = field.particles()[0].position;
    require(first.y == -8, "Initial race refill did not maintain the box");

    // Displacements over one unit still translate, but don't enter maintenance's accumulator.
    const auto after_first = seed;
    field.paint_race(eye, forward, 36, seed);
    require(field.particles()[0].position.y == 1 && seed == after_first,
            "Stationary race Paint capped or subdivided the accumulated cycles");
    field.paint_race(eye, forward, 4, seed);
    require(field.particles()[0].position.y == 2 && seed == after_first,
            "Stationary maintenance ran at accumulator equality");

    // Other race systems can advance the shared stream between Paints.
    career_random(seed);
    const auto after_other_draw = seed;
    field.paint_race(eye, forward, 0, seed);
    require(field.particles()[0].position.y == 2 && seed == after_other_draw,
            "Empty stationary Paint altered the flakes or shared stream");

    const auto wrapped_eye = eye + vec3(box.x, 0, 0);
    field.paint_race(wrapped_eye, forward, 0, seed);
    require(field.particles()[0].position == vec3(first.x + box.x, 2, first.z) && seed == after_other_draw,
            "An empty Paint did not wrap a one-box camera move without drawing");
    field.paint_race(wrapped_eye, forward, 1, seed);
    require(field.particles()[0].position.y == -8 && seed == after_other_draw,
            "Camera maintenance cleared the accumulated fall");

    const auto cut_eye = wrapped_eye + vec3(64, -32, 0);
    auto expected_seed = after_other_draw;
    const float z = career_random(expected_seed) / 32768.f;
    const float y = career_random(expected_seed) / 32768.f;
    const float x = career_random(expected_seed) / 32768.f;
    const auto low = cut_eye + forward * (box.z / 2) - box / 2.f;
    field.paint_race(cut_eye, forward, 0, seed);
    require(field.particles()[0].position == low + vec3(x, y, z) * box && seed == expected_seed,
            "A late empty Paint did not refill a cut from the current shared stream");
}

void race_paint_rate() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    constexpr vec3 box(32, 16, 32), eye(0, 0, -16), forward(0, 0, 1);
    SnowField field(flat, box, .25f, 1);
    std::uint32_t seed = 1;
    field.fill_origin(seed);
    const auto filled = seed;
    field.paint_race(eye, forward, 1, seed, .5f);
    require(field.particles()[0].position.y == -8, "Half-cycle fall did not trigger initial maintenance");

    // Reverse past the box, then resume forward. Maintenance counts absolute
    // travel, not net displacement, and only recycles strictly past one.
    field.paint_race(eye, forward, 7, seed, -.5f);
    require(field.particles()[0].position.y == -8.875f && seed == filled,
            "Slow reverse Paint rounded fractional cycles or recycled early");
    field.paint_race(eye, forward, 9, seed, 0.f);
    field.paint_race(eye, forward, 0, seed, -.5f);
    field.paint_race(eye, forward, 1, seed, .5f);
    require(field.particles()[0].position.y == -8.75f && seed == filled,
            "Paused or empty Paint disturbed the fractional maintenance threshold");

    auto expected = filled;
    career_random(expected);
    const float y = -8 + career_random(expected) / 4096.f;
    career_random(expected);
    field.paint_race(eye, forward, 1, seed, .5f);
    require(field.particles()[0].position.y == y && seed == expected,
            "Slow Paint did not recycle once from the shared stream after crossing one");
}

void seek() {
    HeightField terrain{16, 24, 2.75f, std::vector<float>(16 * 24)};
    for (unsigned z = 0; z < terrain.rows; ++z)
        for (unsigned x = 0; x < terrain.columns; ++x)
            terrain.heights[z * terrain.columns + x] = .25f * ((x * x + 5 * z + (x * z) % 7) % 33) - 4;
    constexpr vec3 box(14.625f, 7.375f, 17.25f), forward(0, .125f, 1);
    constexpr float speed = .03175f;
    SnowField field(terrain, box, speed, 512);
    const auto check = [&](vec3 eye, double tick, float wind) {
        field.seek(eye, forward, tick, wind);
        const auto center = vec3(glm::dvec3(eye) + glm::dvec3(forward) * glm::dvec3(box) * glm::dvec3(.5, .33f, .5));
        const auto low = center - box * .5f;
        const vec3 drift(float(std::fmod(tick * .01 * wind, box.x)), float(std::fmod(tick * speed, box.y)), 0);
        std::uint32_t seed = 1;
        for (const auto& flake : field.particles()) {
            const float z = career_random(seed) / 32768.f, y = career_random(seed) / 32768.f, x = career_random(seed) / 32768.f;
            auto expected = vec3(x, y, z) * box - box * .5f + drift;
            expected -= box * glm::floor((expected - low) / box);
            const float ground = float(ride_surface_height(terrain, expected.x, expected.z));
            if (expected.y >= ground && ground > low.y)
                expected.y = low.y + std::fmod(expected.y - ground, ground - low.y);
            require(flake.position == expected && flake.ground == ground,
                    "Seek changed a flake or its terrain sample across wind, wrap, or a camera cut");
        }
    };
    const vec3 eye(14.375f, -2.25f, 12.125f);
    check(eye, 343.25, -10);
    check(eye, 343.25, -10);
    check(eye, 345, -10);
    check(eye + vec3(1.25f, 1, .3125f), 350.25, 15);
    check(eye + vec3(0, 0, box.z), -110.5, -4);
    check(-eye, 605, 0);
    field.paint(eye, forward, 5, 1);
    check(-eye, 605, 0);
    check(eye, 343.25, -10);
}
} // namespace

int main() {
    try {
        detail(); corners(); lighting(); motion(); recenter();
        race_weather(); race_origin(); cold_race_origin(); race_paint_cadence(); race_paint_rate(); seek();
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
