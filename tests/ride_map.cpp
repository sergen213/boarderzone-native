#include "ride_map.hpp"
#include "arcade.hpp"
#include "pose.hpp"
#include "race_field.hpp"
#include "remote_rider.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace {
using boarder::RideMap;

void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

bool near(glm::vec2 actual, glm::vec2 expected) {
    return std::abs(actual.x - expected.x) < .0001f && std::abs(actual.y - expected.y) < .0001f;
}

void projection() {
    const auto map = RideMap::Layout::make({64, 128}, 2.5f, {.875f, .75f}, .75f, .0625f);
    const auto start = map.marker({0, {0, 45, 0}, {0, -20, 0}});
    check(near(start.center, {-256, -96}), "Map origin isn't the lower left");
    check(near(start.across, {-32, 0}) && near(start.down, {0, 32}), "Vertical fall should face +Z");
    const auto edge = map.marker({7, {157.5f, -60, 317.5f}, {3, 99, 4}});
    check(near(edge.center, {-67, -477}), "Last sample should be one cell inside map bounds");
    check(near(edge.across, {-25.6f, -19.2f}) && near(edge.down, {-19.2f, 25.6f}),
          "Wrong board UV orientation or vertical speed affected heading");
    const auto wide = RideMap::Layout::make({256, 64}, .5f, {.875f, .75f}, .75f, .0625f);
    const auto outside = wide.marker({2, {-1, 0, 33}, {-1, 0, 0}});
    check(near(outside.center, {-451, -195}), "Wide map projection clamped to texture");
    check(near(outside.across, {0, 32}) && near(outside.down, {32, 0}), "Negative X heading reversed");
}

void threshold() {
    const auto map = RideMap::Layout::make({64, 64}, 1, {.95f, .95f}, .75f, .0625f);
    const auto slow = map.marker({0, {}, {0x1p-12f, 0, -0x1p-12f}});
    check(near(slow.down, {0, 32}), "Exactly epsilon squared speed must fall back to +Z");
    const auto moving = map.marker({0, {}, {0x1p-12f, 0, -0x1.000002p-12f}});
    check(near(moving.down, {-22.627416f, -22.62742f}), "First moving diagonal was lost");
}

namespace render = boarder::render;

class MapPictures final : public render::IRenderer {
    using Pixel = std::array<std::uint8_t, 4>;
    std::vector<Pixel> uploads_;
    [[noreturn]] static void unexpected() { throw std::logic_error("Unexpected map renderer operation"); }

public:
    struct Picture {
        glm::mat4 model;
        Pixel pixel;
    };
    std::vector<Picture> pictures;

    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        check(desc.pixels.size() == 16, "Expected the two-by-two map fixture");
        check(desc.filter == render::Filter::Linear && !desc.generateMips,
              "Minifying the map or marker would average the colored texel into its transparent neighbors");
        const auto p = desc.pixels;
        uploads_.push_back({p[0], p[1], p[2], p[3]});
        return static_cast<render::TextureHandle>(uploads_.size());
    }
    render::MeshHandle createMesh(const render::MeshDesc&) override { return 1; }
    void setScene(const render::SceneParams&) override {}
    void draw(const render::DrawItem& item) override {
        pictures.push_back({item.model, uploads_.at(item.material.baseTexture - 1)});
    }

    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};

void authored_map() {
    using namespace boarder;
    const Workspace fixture(std::filesystem::temp_directory_path() / "map-material");
    const auto pixel_file = [&](const std::filesystem::path& path, std::uint8_t red = 0x5c) {
        const auto file = fixture.root / path;
        std::filesystem::create_directories(file.parent_path());
        const std::array<std::uint8_t, 34> tga{
            0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28, 0x93, 0x47, red, 0x76
        };
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(tga.data()), tga.size());
    };
    const std::string track = "data/levels/test/tracks/easy/";
    const std::string missing_map = "data/levels/test/tracks/hard/";
    pixel_file(track + "map.tga");
    pixel_file(track + "lores/24bit/map.tga", 0x63);
    pixel_file(missing_map + "hires/24bit/map.tga");
    for (unsigned i = 0; i < 8; ++i)
        pixel_file("data/general/map/plr" + std::to_string(i) + ".tga");
    const Installation game(fixture.root);
    const HeightField grid{256, 128, 1, {}};
    const auto pictures = [&](const std::string& directory, std::string_view map_block, TextureChoice choice = {}) {
        MapPictures renderer;
        TextureLibrary textures(game, renderer, choice);
        const CourseSource source{game, grid, directory, directory + "resource_config.txt", "day",
            parse_settings("level_data.txt", map_block), textures, renderer, ModelAxes(Settings{})};
        const RideMap::Rider riders[] = {
            {0, {0, 0, 0}, {0, 0, 0}}, {2, {64, 0, 64}, {0, 0, 0}},
        };
        RideMap(source).draw(renderer, 1920, 768, 1, 0, riders);
        return std::move(renderer.pictures);
    };

    check(pictures(track, "").empty(), "A texture without a Map scene block enabled the map");
    const auto without_background = pictures(missing_map, "Map {};");
    const std::array<std::uint8_t, 4> rgba{0x5c, 0x47, 0x93, 0x76};
    check(without_background.size() == 2 && without_background[0].pixel == rgba &&
          without_background[1].pixel == rgba &&
          near(glm::vec2(without_background[0].model[3]), {-409.6f, -19.2f}) &&
          near(glm::vec2(without_background[1].model[3]), {-313.6f, -115.2f}),
          "A missing map picture suppressed or displaced the markers");

    const auto defaults = pictures(track, "Map {};");
    check(defaults.size() == 3 && defaults[0].pixel == rgba &&
          near(glm::vec2(defaults[0].model[3]), {-217.6f, -115.2f}) &&
          near(glm::vec2(defaults[1].model[0]), {-25.6f, 0}),
          "Empty Map block did not use the original texture and layout defaults");

    const auto standard = pictures(track, "Map { texture_format=\"4444\"; };",
                                   {TextureResolution::low, TextureDepth::high_color});
    check(standard.size() == 3 && standard[0].pixel == std::array<std::uint8_t, 4>{0x63, 0x47, 0x93, 0x76} &&
          standard[1].pixel == rgba, "Stock map lost the selected quality variant or reduced its RGBA channels");

    const auto authored = pictures(track, "Map { bottom_y_loc=.5; item_size=.125;"
                                         " texture_format=\"565\"; size=.5; right_x_loc=.75; };");
    check(authored.size() == 3 && authored[0].pixel == std::array<std::uint8_t, 4>{0x5a, 0x45, 0x94, 0xff} &&
          authored[1].pixel == rgba && near(glm::vec2(authored[0].model[3]), {-256, -256}) &&
          near(glm::vec2(authored[1].model[0]), {-64, 0}),
          "Authored Map fields did not reach the map picture or changed the fixed marker format");

    const auto empty_format = pictures(track, "Map { texture_format=\"\"; };");
    check(!empty_format.empty() && empty_format.front().pixel == rgba, "Empty texture format reduced the map colors");
}

void ghost_markers() {
    const auto mark = [](unsigned slot, std::span<const boarder::TrackPoint> points,
                         const boarder::LiveGhostClock& clock, std::size_t completed) {
        const auto pair = clock.pair_at(completed);
        const auto origin = boarder::interpolate_position(points, pair.current, pair.fraction);
        return RideMap::Rider::ghost(slot, {origin.x, origin.y, origin.z}, points, pair.current);
    };
    const auto map = RideMap::Layout::make({128, 128}, 1, {.75f, .75f}, .5f, .0625f);
    const boarder::TrackPoint path[] = {{10, 20, 30}, {20, 50, 30}, {20, 40, 20}, {15, 10, 20}};
    const boarder::LiveGhostClock clock(path);
    const auto before = map.marker(mark(3, path, clock, 1));
    check(near(before.center, {-344, -156}) && near(before.down, {-32, 0}),
          "Odd tick should reach the next point without changing segment heading");
    for (unsigned completed : {3u, 4u, 10000u}) {
        const auto ghost = mark(3, path, clock, completed);
        const auto marker = map.marker(ghost);
        check(ghost.slot == 3 && near(marker.center, {-354, -136}) && near(marker.down, {32, 0}),
              "Ghost lost its slot, endpoint or heading at the end of the recording");
    }

    // A single-sample DAT has no segment. Even coincident markers retain
    // their own headings and share the projected position without offsets.
    const boarder::TrackPoint still[] = {{20, 0, 20}};
    const auto single = map.marker(mark(7, still, boarder::LiveGhostClock(still), 10));
    const auto moving = map.marker(mark(3, path, clock, 2));
    check(near(single.center, moving.center) && near(single.down, {0, 32}),
          "Stationary ghost displaced or inherited another marker's heading");

    const boarder::TrackPoint early[] = {{0, .001f, 0}, {0, 0, 0}, {0, -0.f, 0}, {20, 40, 20}, {15, 10, 20}};
    const boarder::LiveGhostClock early_clock(early);
    check(mark(3, early, early_clock, 1).position == glm::vec3(0),
          "Nonzero height or a zero destination ended the ghost before its next segment");
    for (unsigned completed : {2u, 3u, 10000u}) {
        // Roll back to tick 1 but select segment 3: t = -2, not zero.
        const auto ghost = mark(3, early, early_clock, completed);
        check(ghost.position == glm::vec3(30, 100, 20) && near(map.marker(ghost).down, moving.down),
              "Early end discarded the rolled-back clock or the final segment heading");
    }
    const boarder::TrackPoint odd[] = {{1, 1, 1}, {0, 0, 0}, {9, 1, 2}, {20, 40, 20}, {15, 10, 20}};
    const auto held = mark(3, odd, boarder::LiveGhostClock(odd), 10);
    check(held.position == glm::vec3(20, 40, 20) && near(map.marker(held).down, moving.down),
          "A zero at an odd index ended playback or an even last index was consumed");
}

void remote_markers(const boarder::Installation& game, const boarder::LiveRide& local) {
    using namespace boarder;
    PoseSampler sampler(game, local.sampler().player_config(), local.foot_animation());
    RemoteRider remote;
    RideMap::RemoteMarker slot;
    const auto layout = RideMap::Layout::make({128, 128}, 1, {.75f, .75f}, .5f, .0625f);
    const auto update = [&]() { return slot.update(5, remote); };
    constexpr RideBasis basis{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const auto receive = [&](unsigned tick, glm::vec3 position, unsigned generation) {
        remote.receive(tick, position, basis, local.foot_animation(), generation, false, sampler);
    };

    check(!update(), "A remote marker appeared before the first pose arrived");
    receive(10, {10, 24, 20}, 0);
    auto marker = update();
    check(marker && marker->slot == 5 && near(layout.marker(*marker).center, {-364, -136}) &&
          near(layout.marker(*marker).down, {0, 32}),
          "The first remote sample should appear with its own slot and the stationary heading");

    receive(20, {20, 24, 20}, 0);
    remote.step();
    marker = update();
    check(marker && near(layout.marker(*marker).center, {-362, -136}) &&
          near(layout.marker(*marker).down, {-32, 0}) &&
          std::abs(marker->velocity.x - 41.7f) < .01f,
          "A moving remote marker should use the predicted position and capped sample estimate");

    receive(30, {70, 18, 90}, 1);
    const auto held = update();
    check(held && held->position == marker->position && held->velocity == marker->velocity,
          "Recovery hid the marker or advanced it without a valid timestamp");
    receive(40, {12, 24, 30}, 1);
    marker = update();
    check(marker && near(layout.marker(*marker).center, {-360, -156}) &&
          near(layout.marker(*marker).down, {0, 32}),
          "The first fresh pose after recovery should release the held marker");
}

void live_markers(const char* directory) {
    using namespace boarder;
    Workspace overlay(std::filesystem::temp_directory_path() / "map-grid");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // Angled starts give each rider lateral launch velocity. The small
    // X separation forces a sideways impulse as soon as contacts open.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731.125,0,225}; quat={1,{0,0.5,0}}; };"
        "Player_Start_Location { loc={731,0,225}; quat={1,{0,0.5,0}}; };"
        "Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,250}; };";
    const Installation game(directory, {overlay.root});
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(1);
    LiveRide human(game, race.course, career_character(race.human), career_board(race.human), "night");
    RaceField field(game, race, human);
    const auto& rival = field.rider(1);
    const auto map = RideMap::Layout::make({1024, 1024}, 1, {.875f, .75f}, .75f, .0625f);
    const auto heading = [&](unsigned lane) {
        return map.marker(RideMap::Rider::live(lane, field.rider(lane))).down;
    };
    const float launch = rival.frame().velocity.x;
    check(launch > 0 && near(heading(0), {0, 32}) && near(heading(1), {0, 32}),
          "Countdown markers followed unpublished launch velocities");
    for (int tick = 0; tick < 500 && !rival.frame().released; ++tick) field.step({}, false);
    check(rival.frame().released && rival.frame().velocity.x != launch &&
          near(heading(0), {0, 32}) && near(heading(1), {0, 32}),
          "The release contact rotated a marker before movement published its velocity");
    const auto local_start = human.frame().display_position();
    const auto rival_start = rival.frame().display_position();
    field.step({}, false);
    check(heading(0).x < 0 && heading(1).x < 0, "Moving markers did not turn with the riders");
    const auto follows_model = [&](unsigned lane, glm::vec3 start) {
        const auto& ride = field.rider(lane);
        const auto center = map.marker(RideMap::Rider::live(lane, ride)).center;
        return near(center, map.marker({lane, start, {}}).center) &&
               !near(center, map.marker({lane, ride.frame().position, {}}).center);
    };
    check(follows_model(0, local_start) && follows_model(1, rival_start),
          "Local or rival map marker moved ahead of its visible rider");
    remote_markers(game, human);
}

void fit() {
    const auto map = RideMap::Layout::make({128, 128}, 1, {.95f, .95f}, .75f, .05f);
    check(map.fit(1920, 768, 1, 144) == 1, "Wide screen changed map proportions");
    const auto corner = map.marker({0, {0, 0, 128}, {1, 0, 1}});
    const float top = corner.center.y + .5f * (corner.across.y - corner.down.y);
    const float left = corner.center.x + .5f * (corner.across.x + corner.down.x);
    check(std::abs(768 + top * map.fit(1024, 768, 1, 400) - 400) < .0001f,
          "Rotated marker overlaps clock");
    check(std::abs(640 + left * map.fit(640, 960, 1, 144) - 320) < .0001f,
          "Portrait map intrudes into left HUD");
    check(map.fit(640, 480, 2, 260) == 0, "Exhausted vertical space inverted map");
}
} // namespace

int main(int argc, char** argv) {
    projection();
    threshold();
    authored_map();
    ghost_markers();
    fit();
    for (int i = 1; i < argc; ++i) live_markers(argv[i]);
}
