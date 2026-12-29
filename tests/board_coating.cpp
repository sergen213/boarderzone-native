#include "board_coating.hpp"
#include "live_ride.hpp"
#include "snow_contact.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

glm::vec2 face_totals(const BoardSnowMap& map) {
    glm::vec2 total(0.f);
    for (const auto& cell : map.cells) total += cell;
    return total;
}

bool clear(const BoardSnowMap& map) {
    return map.amount() == 0.f && face_totals(map) == glm::vec2(0.f);
}

// The negative and positive halves of the sole in board-local coordinates.
glm::vec2 sole_halves(const BoardSnowMap& map, bool along_length) {
    glm::vec2 total(0.f);
    for (unsigned z = 0; z < BoardSnowMap::height; ++z)
        for (unsigned x = 0; x < BoardSnowMap::width; ++x) {
            const bool positive = along_length ? z >= BoardSnowMap::height / 2 : x >= BoardSnowMap::width / 2;
            total[positive] += map.cells[z * BoardSnowMap::width + x].y;
        }
    return total;
}

void mirrored_contact() {
    for (const bool along_length : {false, true}) {
        const auto slope = along_length ? glm::vec2(0.f, -.65f) : glm::vec2(-.65f, 0.f);
        const BoardCoatingTick negative{
            .speed = 1.f, .powder_depth = .08f, .touching = true, .slope = slope, .up = .76f
        };
        auto positive = negative;
        positive.slope = -slope;
        BoardCoating low_negative, low_positive;
        for (int i = 0; i < 120; ++i) {
            low_negative.step(negative);
            low_positive.step(positive);
        }
        const auto a = sole_halves(low_negative.map(), along_length);
        const auto b = sole_halves(low_positive.map(), along_length);
        check(a.x > a.y && b.y > b.x, "mirrored contact deposits on opposite edges or tips");

        const auto retained = low_negative.map();
        low_negative.step({.speed = 1.f, .slope = -slope, .up = -.76f});
        check(!clear(low_negative.map()), "turning over in the air does not lose the contact patch");
        for (unsigned i = 0; i < retained.cells.size(); ++i) {
            const auto old = retained.cells[i];
            const auto now = low_negative.map().cells[i];
            check(now.x <= old.x && now.y <= old.y, "a dry roll cannot move retained snow to other texels or faces");
        }

        for (int i = 0; i < 30; ++i) low_negative.step(positive);
        const auto both = sole_halves(low_negative.map(), along_length);
        check(both.x > b.x && both.y > a.y, "new contact builds on the other side without replacing the earlier patch");
    }
}

void contact_and_landing() {
    BoardCoating upright, inverted, bare, landed;
    for (int i = 0; i < 120; ++i) {
        upright.step({.speed = 1.f, .powder_depth = .165f, .touching = true});
        inverted.step({.speed = 1.f, .powder_depth = .165f, .touching = true, .up = -1.f});
        bare.step({.speed = 1.f, .touching = true});
    }
    const auto up = face_totals(upright.map());
    const auto down = face_totals(inverted.map());
    check(up.y > up.x && down.x > down.y && clear(bare.map()),
          "loose powder coats the lower face, even when the deck is upside down");

    const BoardCoatingTick contact{.speed = 3.f, .powder_depth = .165f, .landing_speed = 18.f, .touching = true};
    auto quiet_contact = contact;
    quiet_contact.landing_speed = 0.f;
    BoardCoating quiet;
    landed.step({.speed = 18.f});
    quiet.step({.speed = 18.f});
    landed.step(contact);
    quiet.step(quiet_contact);
    const auto first = landed.map();
    check(face_totals(first).y > face_totals(quiet.map()).y, "a hard descent adds a landing splash to ordinary contact");
    auto slow = landed;
    landed.step(contact);
    slow.step(quiet_contact);
    check(landed.map().cells == slow.map().cells, "staying in contact does not repeat the landing splash");

    for (int i = 0; i < 30; ++i) {
        landed.step({.speed = 20.f});
        slow.step({.speed = 1.f});
    }
    check(face_totals(landed.map()).y < face_totals(slow.map()).y, "fast travel sheds the landing coat faster");
    slow.reset();
    check(clear(slow.map()), "retry clears both faces");
    slow.step(contact);
    check(slow.map().cells == first.cells, "retry also clears the old contact latch");

    auto fast_impact = contact;
    fast_impact.speed = 32.f;
    auto fast_contact = fast_impact;
    fast_contact.landing_speed = 0.f;
    BoardCoating fast, fast_quiet;
    fast.step(fast_contact);
    fast_quiet.step(fast_contact);
    fast.step(fast_impact);
    fast_quiet.step(fast_contact);
    check(fast.map().cells == fast_quiet.map().cells, "remaining in racing contact does not repeat a landing splash");
    fast.step({.speed = fast_impact.speed});
    fast_quiet.step({.speed = fast_impact.speed});
    fast.step(fast_impact);
    fast_quiet.step(fast_contact);
    check(face_totals(fast.map()).y > face_totals(fast_quiet.map()).y, "a new racing-speed landing still splashes");
}

void racing_contact() {
    const BoardCoatingTick contact{.speed = 21.f, .powder_depth = .06f, .touching = true};
    auto dry = contact;
    dry.powder_depth = 0.f;
    BoardCoating snow, ice;
    snow.step(contact);
    const auto first = face_totals(snow.map());
    for (int i = 0; i < 24; ++i) {
        snow.step(contact);
        ice.step(dry);
    }
    const auto sustained = face_totals(snow.map());
    check(sustained.x == 0.f && sustained.y > first.y && sustained.y > 0.f,
          "steady racing contact accumulates packed snow on the immersed sole without a landing");
    check(clear(ice.map()), "grounded racing on ice deposits no snow");
    snow.step({.speed = contact.speed});
    const auto departed = face_totals(snow.map());
    check(departed.y > 0.f && departed.y < sustained.y, "leaving powder begins to shed the coat without clearing it");
    for (int i = 0; i < 60; ++i) snow.step({.speed = contact.speed});
    check(clear(snow.map()), "sustained exposed motion can shed the coat completely");
}

void live_racing_contact(const char* directory) {
    const Installation game(directory);
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt",
                  "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    const auto& grid = ride.terrain();
    SnowCover snow, ice;
    snow.map = &ride.material_map();
    snow.set_world_extent(grid.columns * grid.spacing, grid.rows * grid.spacing);
    snow.softness[0] = SnowCover::response(.2f, 0.f, .1f); // Village packed snow
    snow.softness[3] = 1.f; // Village powder
    BoardCoating coated, dry;
    float first = 0.f;
    unsigned settled = 0;
    for (int i = 0; i < 600; ++i) {
        ride.step({});
        const auto& frame = ride.frame();
        if (frame.airborne || frame.falling || frame.speed < 10.f) {
            if (settled) {
                coated.reset();
                dry.reset();
                settled = 0;
            }
            continue;
        }
        // Starting from an empty board on an already grounded tick isolates
        // ordinary pickup from falling snow and the impact splash.
        const float amount = coated.step(ride, snow, 0.f);
        dry.step(ride, ice, 0.f);
        check(clear(dry.map()), "the same live deck cannot pick up a coat with no loose snow");
        if (++settled == 1) first = amount;
        if (settled >= 16 && amount > first && face_totals(coated.map()).y > 0.f) return;
    }
    check(false, "real grounded Village speed did not accumulate snow without a landing");
}

void fresh_snow() {
    BoardCoating upright, inverted, moving, no_flakes;
    for (int i = 0; i < 700; ++i) {
        upright.step({.snowfall = 1.f});
        inverted.step({.snowfall = 1.f, .up = -1.f});
        moving.step({.speed = .3f, .snowfall = 1.f});
        no_flakes.step({});
    }
    const auto up = face_totals(upright.map());
    const auto down = face_totals(inverted.map());
    check(up.x > 0.f && up.y == 0.f && down.y > 0.f && down.x == 0.f,
          "falling snow dusts the sky-facing surface even without ground contact");
    check(clear(moving.map()) && clear(no_flakes.map()), "moving boards and clear weather accumulate no falling snow");
}

void replay_pickup_at_powder_edge() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 0.f)};
    constexpr std::array<unsigned char, 20> tile{2,0,0,0, 1,0,0,0, 0,0,0,0, 1,0,0,0, 255,0,1,0};
    const MaterialMap materials(MaterialTiles::from_bytes({reinterpret_cast<const char*>(tile.data()), tile.size()}, 2));
    SnowCover snow;
    snow.map = &materials;
    snow.set_world_extent(8.f, 8.f);
    snow.softness[1] = 1.f;

    // Ride along the edge of a powder strip with the centre over bare
    // ground. Turning the board a quarter turn puts the tip in the strip
    // instead of its rail, without changing the trajectory.
    Trajectory path;
    for (unsigned i = 0; i < 100; ++i) path.points.push_back({3.85f, 0.f, 3.f + .01f * i});
    path.no_contact.assign(path.points.size(), 0);

    const auto ride = [&](glm::mat3 axes, bool along_length) {
        path.orientations.assign(path.points.size(), axes);
        BoardCoatingReplay replay;
        replay.sample(flat, snow, path, path.points.size() - 1, 0.f);
        return sole_halves(replay.map(), along_length);
    };

    const auto edge = ride(glm::mat3(1.f), false);
    const auto tip = ride(glm::mat3{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}, true);
    check(edge.x == 0.f && edge.y > 0.f, "a rail in powder picks up snow without coating the dry rail");
    check(tip.x == 0.f && tip.y > 0.f, "the same world-space powder coats the tip of a rotated board");
}

void replay_landing_on_slope() {
    HeightField slope{8, 8, 1, std::vector<float>(64)};
    for (unsigned z = 0; z < slope.rows; ++z)
        for (unsigned x = 0; x < slope.columns; ++x)
            slope.heights[z * slope.columns + x] = float(x) + 1.f - 4.f;
    SnowCover snow;
    snow.softness.front() = 1.f;

    // Both approaches descend at the same speed to the same pose on y = x - 4.
    // Moving along +X follows the slope; moving along -X approaches its normal.
    constexpr float descent = .03125f, height = -.0625f;
    const auto landing = [&](float advance) {
        Trajectory path;
        path.points = {{4.f - 2.f * advance, height - 2.f * descent, 4.f},
                       {4.f - advance, height - descent, 4.f},
                       {4.f, height, 4.f}};
        path.orientations.assign(path.points.size(), glm::mat3(1.f));
        path.no_contact = {1, 1, 0};
        BoardCoatingReplay replay;
        replay.sample(slope, snow, path, 2, 0.f);
        return replay.map();
    };

    constexpr float vertical_speed = 100.f * descent;
    BoardCoating ordinary;
    ordinary.step({.speed = std::sqrt(2.f * vertical_speed * vertical_speed), .powder_depth = .165f, .touching = true});
    const auto tangent = landing(descent);
    const auto penetrating = landing(-descent);
    check(!clear(tangent) && tangent.cells == ordinary.map().cells,
          "descending parallel to the snow surface leaves ordinary contact snow, not a landing splash");
    check(face_totals(penetrating).y > face_totals(tangent).y,
          "approaching the slope at the same speed along its normal throws more snow onto the sole");
}

void replay_seeks() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 0.f)};
    SnowCover snow;
    snow.softness.front() = 1.f;

    // Land on one sparse checkpoint and cut less than two metres on the next.
    constexpr unsigned landing = 256, cut = 512, last = cut + 5;
    Trajectory path;
    path.points.assign(last + 1, {4.f, 0.f, 4.f});
    path.orientations.assign(last + 1, glm::mat3(1.f));
    path.no_contact.assign(last + 1, 1);
    for (unsigned tick = landing - 3; tick < landing; ++tick)
        path.points[tick].y = -.18f * float(landing - tick);
    for (unsigned tick = landing; tick < cut; ++tick) {
        path.no_contact[tick] = 0;
        if (tick >= landing + 4) {
            path.orientations[tick][0].x = -1.f;
            path.orientations[tick][1].y = -1.f;
        }
    }
    for (unsigned tick = cut; tick <= last; ++tick) {
        path.points[tick].x = 5.5f;
        if (tick < cut + 3) path.points[tick].y = -.18f * float(cut + 3 - tick);
        else path.no_contact[tick] = 0;
    }

    constexpr std::array cursors{landing - 1, landing, landing + 1, cut - 1, cut, cut + 1, cut + 3, last};
    std::array<BoardSnowMap, cursors.size()> forward;
    const auto seek = [&](BoardCoatingReplay& replay, double tick) -> const BoardSnowMap& {
        replay.sample(flat, snow, path, tick, 0.f);
        return replay.map();
    };
    BoardCoatingReplay replay;
    for (unsigned tick = 0, next = 0; tick <= last; ++tick) {
        const auto& map = seek(replay, tick);
        if (tick == cursors[next]) forward[next++] = map;
    }
    check(clear(forward[0]) && !clear(forward[1]), "only the completed landing tick receives the splash");
    const auto before_cut = face_totals(forward[3]);
    check(before_cut.x > 0.f && before_cut.y > 0.f, "both faces retain snow before the cut");
    check(clear(forward[4]) && clear(forward[5]) && !clear(forward[6]),
          "the cut clears both faces until there is new contact");

    for (auto i = cursors.size(); i-- > 0;) {
        const double fractional = cursors[i] + .75;
        check(seek(replay, fractional).cells == forward[i].cells,
              "reverse seeking across checkpoint boundaries restores every texel");
        BoardCoatingReplay direct;
        check(seek(direct, fractional).cells == forward[i].cells,
              "a direct seek reconstructs every texel without intervening presentation");
    }

    check(seek(replay, landing).cells == forward[1].cells, "the landing survives seeking forward again");
    for (const double cursor : {landing + .25, landing + .99, double(landing)})
        check(seek(replay, cursor).cells == forward[1].cells, "paused or interpolated frames never accumulate snow");

    path.no_contact[landing] = 1;
    replay.reset();
    check(clear(seek(replay, landing)), "an airborne record at snow height does not count as a landing after retry");
}

void replay_bare_ground() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 0.f)};
    SnowCover powder, bare;
    powder.softness.front() = 1.f;

    Trajectory path;
    path.points.assign(701, {4.f, 0.f, 4.f});
    path.no_contact.assign(path.points.size(), 0);
    path.orientations.assign(path.points.size(), glm::mat3{{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}});

    BoardCoatingReplay replay;
    replay.sample(flat, powder, path, 700, 0.f);
    check(!clear(replay.map()), "the stationary recording picks up ground powder");
    replay.sample(flat, bare, path, 700, 0.f);
    check(clear(replay.map()), "switching to a dry course drops prior contact accumulation");

    BoardCoating snowfall;
    for (unsigned i = 0; i < path.points.size(); ++i) snowfall.step({.snowfall = 1.f, .up = -1.f});
    replay.sample(flat, bare, path, 700, 1.f);
    check(!clear(snowfall.map()) && replay.map().cells == snowfall.map().cells,
          "a dry course still samples the held orientation for falling snow");
}
} // namespace

int main(int argc, char** argv) try {
    mirrored_contact();
    contact_and_landing();
    racing_contact();
    fresh_snow();
    replay_pickup_at_powder_edge();
    replay_landing_on_slope();
    replay_seeks();
    replay_bare_ground();
    for (int i = 1; i < argc; ++i) live_racing_contact(argv[i]);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
