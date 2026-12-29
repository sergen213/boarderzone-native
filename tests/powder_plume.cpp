#include "powder_plume.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;
using glm::vec3;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool same_launch(const PowderPlume::Launch& a, const PowderPlume::Launch& b) {
    return a.tick == b.tick && a.position == b.position && a.velocity == b.velocity && a.luck == b.luck;
}

template<class Piece>
auto find_launch(std::span<const Piece> pieces, const PowderPlume::Launch& launch) {
    return std::ranges::find_if(pieces, [&](const auto& piece) { return same_launch(piece.launch, launch); });
}

struct Snow {
    float slope = 0;
    bool snowy = true;
    float snow_end = 100;

    PowderGround ground() const {
        return {this,
                [](const void* p, glm::vec2 at) { return static_cast<const Snow*>(p)->slope * at.x; },
                [](const void* p, glm::vec2 at) {
                    const auto& snow = *static_cast<const Snow*>(p);
                    return snow.snowy && at.x <= snow.snow_end ? .165f : 0.f;
                }};
    }

    PowderContact board(float x, vec3 velocity = {}) const {
        const vec3 p(x, slope * x, 0);
        return {.center = p, .edge = p, .velocity = velocity,
                .up = glm::normalize(vec3(slope, -1, 0)), .radius = .3f};
    }
};

void plough_respects_contact_and_surface() {
    const Snow snow{.15f, true, .10f};
    const auto ground = snow.ground();
    PowderPlume powder(0, {0, -1, 0});
    for (unsigned i = 0; i < 20; ++i) {
        auto board = snow.board(-.5f, {3, .45f, 0});
        board.airborne = true;
        powder.step(ground, board);
    }
    require(powder.clumps().empty() && powder.grains().empty(), "airborne rider ploughed snow");
    for (unsigned i = 0; i < 25; ++i)
        powder.step(ground, snow.board(-.5f + .03f * i, {3, .45f, 0}));
    require(!powder.clumps().empty() && !powder.grains().empty(), "grounded board failed to throw snow");
    for (const auto& clump : powder.clumps())
        require(clump.launch.position.x <= snow.snow_end, "snow clump originated off the snow");
    const auto previous = powder.grains().size();
    const auto start = powder.clumps().size();
    for (unsigned i = 0; i < 20; ++i)
        powder.step(ground, snow.board(2 + .03f * i, {3, .45f, 0}));
    require(powder.grains().size() == previous && powder.clumps().size() == start,
            "board emitted new ejecta on a non-snow surface");
}

void impact_makes_crown_then_settles() {
    const Snow snow{.23f};
    const auto ground = snow.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, .6f, 0}, .airborne = true});
    powder.step(ground, snow.board(0));
    require(powder.clumps().empty(), "gentle touchdown made an impact crown");
    const Snow bare{.23f, false};
    powder.step(bare.ground(), {.velocity = {0, 7, 0}, .airborne = true});
    powder.step(bare.ground(), bare.board(0));
    require(powder.clumps().empty(), "a touchdown on bare ground made a snow crown");
    powder.step(ground, {.velocity = {0, 7, 0}, .airborne = true});
    powder.break_contact();
    powder.step(ground, snow.board(0));
    require(powder.clumps().empty(), "a recovery turned the old falling velocity into a landing");
    powder.step(ground, {.velocity = {0, 7, 0}, .airborne = true});
    powder.step(ground, snow.board(0));
    for (unsigned i = 0; i < 15; ++i) powder.step(ground, snow.board(0));
    require(powder.clumps().size() > 100, "landing did not throw a substantial crown");
    const PowderPlume::Clump* flying = nullptr;
    bool left = false, right = false;
    for (const auto& clump : powder.clumps()) {
        const auto p = powder.sample(clump);
        if (!p || p->settled) continue;
        left |= p->center.x < -.2f;
        right |= p->center.x > .2f;
        if (snow.slope * p->center.x - p->center.y > .1f) flying = &clump;
    }
    require(left && right && flying, "landing crown did not open outward and lift off the slope");
    const auto count = powder.clumps().size();
    for (unsigned i = 0; i < 145; ++i) powder.step(ground, snow.board(0));
    const auto landed = powder.sample(*flying);
    require(landed && landed->settled, "ballistic clump did not settle");
    require(std::abs(landed->center.y - .15f * landed->radius - snow.slope * landed->center.x) < .0001f,
            "clump settled above or inside the wrong slope height");
    for (unsigned i = 0; i < 35; ++i) powder.step(ground, snow.board(0));
    const auto resting = powder.sample(*flying);
    require(resting && resting->center == landed->center, "settled clump continued moving");
    require(powder.clumps().size() == count, "stationary board threw more clumps after landing");
}

void sliding_impact_sweeps_the_deck_without_changing_the_fall() {
    const Snow snow{.25f};
    const auto ground = snow.ground();
    auto still = snow.board(0);
    // Board is moving broadside on the slope: its long axis is across the sweep.
    constexpr float half_width = .13f, half_length = .72f;
    still.radius = std::sqrt(4 * half_width * half_length / std::numbers::pi_v<float>);
    auto moving = still;
    moving.deck_half_length = {0, 0, half_length};
    moving.velocity = {30, 30 * snow.slope, 0};
    auto falling = moving;
    falling.velocity = {.001f, 4, 0};

    struct Dust {
        PowderPlume::Deposit center{};
        float farthest_side = 0, farthest_back = 0;
        static void observe(void* context, std::size_t tick, std::span<const PowderPlume::Deposit> deposits) {
            if (tick != 1) return;
            auto& dust = *static_cast<Dust*>(context);
            for (const auto& deposit : deposits) {
                if (deposit.out > 1.f) dust.center = deposit;
                else {
                    dust.farthest_side = std::max(dust.farthest_side, std::abs(deposit.position.z));
                    dust.farthest_back = std::min(dust.farthest_back, deposit.position.x);
                }
            }
        }
    } still_dust, moving_dust, falling_dust;
    PowderPlume vertical(0, {.6f, -.8f, 0}), sliding(0, {.6f, -.8f, 0}), falling_on_slope(0, {.6f, -.8f, 0});
    const auto touch_down = [&](PowderPlume& powder, Dust& dust, const PowderContact& board, vec3 approach) {
        powder.set_flow_observer(&dust, Dust::observe);
        powder.step(ground, {.velocity = approach, .airborne = true});
        require(powder.clumps().empty() && powder.grains().empty() && powder.mist().empty(),
                "moving approach emitted snow before contact");
        powder.step(ground, board);
    };
    touch_down(vertical, still_dust, still, -4.f * still.up);
    touch_down(sliding, moving_dust, moving, moving.velocity - 4.f * moving.up);
    touch_down(falling_on_slope, falling_dust, falling, {0, -4.f / falling.up.y, 0});

    const auto check_ejecta = [&](auto vertical_pieces, auto sliding_pieces, auto falling_pieces) {
        require(!vertical_pieces.empty() && sliding_pieces.size() >= vertical_pieces.size() &&
                falling_pieces.size() >= vertical_pieces.size(), "slide or fall lost the impact ejecta");
        float front = 0, back = 0, side = 0;
        for (std::size_t i = 0; i < vertical_pieces.size(); ++i) {
            const auto& original = vertical_pieces[i].launch;
            const auto& swept = sliding_pieces[i].launch;
            require(glm::length(swept.velocity - original.velocity) < .00001f,
                    "riding speed changed the vertical impact's ejection angles or energy");
            require(glm::length(falling_pieces[i].launch.position - original.position) < .00002f &&
                    std::abs(original.position.z) < .4f,
                    "near-vertical travel across an inclined surface stretched the donor crown");
            const auto p = swept.position;
            front = std::max(front, p.x);
            back = std::min(back, p.x);
            side = std::max(side, std::abs(p.z));
            const float lift = snow.slope * p.x - p.y;
            require(lift >= 0 && lift <= .03001f, "swept source was not reprojected onto the terrain");
        }
        require(front < .21f && back < -.33f && side > .53f,
                "sliding ejecta did not cover the broadside deck and one trailing contact step");
    };
    // At this impact neither grain nor clump pool wraps. Any new plough pieces
    // follow the crown, so the same donor samples can be compared directly.
    check_ejecta(vertical.grains(), sliding.grains(), falling_on_slope.grains());
    check_ejecta(vertical.clumps(), sliding.clumps(), falling_on_slope.clumps());
    require(moving_dust.farthest_side > .55f && moving_dust.farthest_back < -.25f,
            "rising dust carriers were still anchored to the circular impact");
    const auto& cloud = moving_dust.center;
    require(cloud.amount > 0 && std::abs(cloud.amount - still_dust.center.amount) < .00001f &&
            glm::length(falling_dust.center.position - still_dust.center.position) < .00002f,
            "sliding changed the dust impulse, or vertical fall moved its center");
    require(std::abs(cloud.position.x + .15f) < .00001f &&
            std::abs(cloud.position.y - (snow.slope * cloud.position.x - .02f)) < .00001f &&
            !sliding.mist().empty() && sliding.mist().front().launch.position == cloud.position,
            "center cloud drifted off the swept footprint or disagreed with the mist mesh");
}

void snowfall_buries_deposited_clumps() {
    const Snow snow{};
    PowderPlume powder(0, {.6f, -.8f, 0});
    const auto board = snow.board(0);
    const auto route = [&](std::size_t tick) {
        if (tick == 99) return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        return board;
    };
    powder.seek(snow.ground(), 300, route); // Two seconds after the landing at one second.
    for (const auto& clump : powder.clumps()) {
        const auto exposed = powder.sample(clump);
        if (!exposed || !exposed->settled) continue;
        const auto dusted = powder.sample(clump, .0015f);
        // 4.5 mm currently fallen minus the launch depth floored to 1 mm.
        require(dusted && dusted->settled && std::abs(dusted->center.y - exposed->center.y - .0035f) < .0001f,
                "fresh snow did not cover the deposited clump from its quantized launch depth");
        require(!powder.sample(clump, 1.1f * exposed->radius), "fully buried clump was still visible");
        return;
    }
    throw std::runtime_error("landing left no deposited clump to bury");
}

void grain_exposure_starts_at_launch() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume powder(2, {0, -1, 0});
    const PowderPlume::Puff grain{{{0, -1, 0}, {5, -7, 2}, 0, 0}, .002f, .35f, 0, true};
    const PowderContact airborne{.airborne = true};
    powder.step(ground, airborne);
    require(!powder.sample(grain, ground), "grain appeared before it had an exposure");
    powder.step(ground, airborne);
    const auto first = powder.sample(grain, ground);
    require(first && glm::length(first->center - first->streak - grain.launch.position) < 1e-6f,
            "first exposure went past the launch point");
    powder.step(ground, airborne);
    const auto second = powder.sample(grain, ground);
    // At 20 ms the first 8.89 ms of flight are no longer exposed. With
    // zero luck the grain has a 0.20 s drag time and 0.73 wind response.
    constexpr double at = .02 - 1. / 90;
    const double travel = .20 * (1 - std::exp(-at / .20));
    const vec3 drift(2 * .93f * .73f, .64f, 2 * .37f * .73f);
    const auto start = grain.launch.position + grain.launch.velocity * float(travel) + drift * float(at - travel);
    require(second && glm::length(second->center - second->streak - start) < 1e-6f,
            "wind and drag did not advance the opening of the grain shutter");
}

struct CrossedSnow {
    glm::vec2 way{};
    float edge = 0, displacement = 0;

    PowderGround surface() const {
        return {this,
                [](const void* context, glm::vec2 at) {
                    const auto& snow = *static_cast<const CrossedSnow*>(context);
                    return glm::dot(snow.way, at) >= snow.edge ? snow.displacement : 0.f;
                },
                [](const void*, glm::vec2) { return .165f; }};
    }
};

void grains_fade_at_the_visible_snow() {
    const Snow snow{};
    const auto flat = snow.ground();
    const auto ridge = CrossedSnow{.displacement = -.04f};
    const auto rut = CrossedSnow{.displacement = .04f};
    PowderPlume powder(0, {0, -1, 0});
    powder.step(flat, {});
    powder.step(flat, {});
    const PowderPlume::Puff near{{{0, -.01f, 0}, {}, 0, 0}, .002f, .35f, 0, true};
    auto below = near;
    below.launch.position.y = .01f;

    const auto level = powder.sample(near, flat);
    const auto in_rut = powder.sample(near, rut.surface());
    require(level && in_rut && level->center == in_rut->center && level->opacity > 0 &&
                in_rut->opacity > level->opacity,
            "lower snow did not move grain fade without moving its flight");
    require(!powder.sample(near, ridge.surface()), "the raised rim did not clip a grain above the ride surface");
    require(!powder.sample(below, flat) && powder.sample(below, rut.surface()),
            "the rut clipped a grain still above its visible floor");
}

void clumps_land_on_the_current_snow() {
    const Snow snow{};
    const auto ground = snow.ground();
    const auto route = [&](std::size_t tick) {
        return tick == 0 ? PowderContact{.velocity = {0, 7, 0}, .airborne = true} : snow.board(0);
    };
    constexpr auto detail = PowderPlume::Detail::background;
    PowderPlume watched(0, {0, -1, 0}, detail), sought(0, {0, -1, 0}, detail);
    watched.step(ground, route(0));
    watched.step(ground, route(1));
    const auto clumps = watched.clumps();
    const auto first = std::ranges::find_if(clumps, [](const auto& p) {
        return p.touchdown > .35f && p.touchdown < .85f &&
               glm::length(glm::vec2(p.launch.velocity.x, p.launch.velocity.z)) > .3f;
    });
    require(first != clumps.end(), "the touchdown crown threw no clump across the test edge");
    const auto index = static_cast<std::size_t>(first - clumps.begin());
    const auto tick = first->launch.tick + static_cast<std::size_t>(std::ceil(first->touchdown * 100.f)) + 1;
    const glm::vec2 way(first->launch.velocity.x, first->launch.velocity.z);
    const float edge = glm::dot(way, glm::vec2(first->launch.position.x, first->launch.position.z) +
                                         way * (.94f * first->touchdown * .35f));
    const CrossedSnow ridge{way, edge, -.09f}, rut{way, edge, .09f}, level{};
    const auto raised = ridge.surface(), lowered = rut.surface(), unchanged = level.surface();
    const auto draw = [&](const PowderPlume& plume, const PowderGround* surface) {
        return plume.sample(plume.clumps()[index], 0, std::nullopt, surface);
    };
    const auto same_pose = [](const auto& a, const auto& b) {
        return a && b && a->center == b->center && a->radius == b->radius &&
               a->settled == b->settled && a->spin == b->spin && a->flying == b->flying;
    };
    for (std::size_t t = 2; t <= tick; ++t) {
        watched.step(ground, route(t));
        draw(watched, &raised);
    }
    const auto baseline = draw(watched, nullptr);
    const auto raised_pose = draw(watched, &raised), lowered_pose = draw(watched, &lowered);
    require(baseline && baseline->settled && same_pose(baseline, draw(watched, &unchanged)),
            "zero displacement changed the cached clump landing or its settle blend");
    require(raised_pose && raised_pose->settled && raised_pose->flying < baseline->flying &&
                std::abs(raised_pose->center.y - .15f * raised_pose->radius - ridge.displacement) < 1e-6f &&
                glm::dot(way, glm::vec2(raised_pose->center.x, raised_pose->center.z)) <
                    glm::dot(way, glm::vec2(baseline->center.x, baseline->center.z)),
            "a raised edge did not catch the clump earlier, directly on the raised snow");
    require(lowered_pose && !lowered_pose->settled && lowered_pose->flying == 1.f &&
                lowered_pose->center.y > 0,
            "a clump stopped at the undeformed ride height above a rut");

    sought.seek(ground, tick, route);
    require(same_launch(watched.clumps()[index].launch, sought.clumps()[index].launch) &&
                same_pose(raised_pose, draw(sought, &raised)) && same_pose(lowered_pose, draw(sought, &lowered)) &&
                same_pose(raised_pose, draw(watched, &raised)) && same_pose(baseline, draw(watched, nullptr)),
            "direct seek, repeated draw, or changing the visual surface altered the clump");
    sought.seek(ground, tick + 30, route);
    const auto at_floor = draw(sought, &lowered);
    require(at_floor && at_floor->settled &&
                std::abs(at_floor->center.y - .15f * at_floor->radius - rut.displacement) < 1e-6f,
            "a clump did not come to rest directly on the rut floor");
}

void continuing_wake_leaves_both_sheets_of_the_crown() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume stopped(0, {.6f, -.8f, 0}), moving(0, {.6f, -.8f, 0});
    PowderPlume background(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    constexpr float half_length = .72f, half_width = .13f, speed = 27.f;
    const auto deck = [&](float x, float travel) {
        auto board = snow.board(x, {travel, 0, 0});
        board.radius = std::sqrt(4 * half_width * half_length / std::numbers::pi_v<float>);
        board.deck_half_length = {0, 0, half_length};
        return board;
    };
    background.step(ground, deck(0, speed));
    require(background.grains().size() >= 18 && background.grains().size() <= 23,
            "background wake no longer emits its reduced spray");

    stopped.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    moving.step(ground, {.velocity = {speed, 8, 0}, .airborne = true});
    for (unsigned tick = 0; tick <= 30; ++tick) {
        stopped.step(ground, deck(0, 0));
        moving.step(ground, deck(.01f * speed * tick, speed));
    }

    const auto crown = stopped.grains();
    require(crown.size() > 46500 && crown.size() < 47700,
            "hard landing did not throw both full rings after sun-side thinning");
    const auto high = [&](const PowderPlume& powder, auto grains) {
        return std::ranges::count_if(grains, [&](const PowderPlume::Puff& grain) {
            // Only the first ring can launch upward faster than 5.2 m/s.
            if (grain.launch.tick != 1 || grain.launch.velocity.y > -5.2f) return false;
            const auto pose = powder.sample(grain, ground);
            return pose && pose->center.y < -.55f;
        });
    };
    const auto tall = high(stopped, crown.first(30000));
    const auto lower = std::ranges::count_if(crown.last(12000), [&](const auto& grain) {
        const auto pose = stopped.sample(grain, ground);
        return pose && pose->center.y < -.07f && pose->center.y > -.30f;
    });
    require(tall > 200 && high(stopped, crown.last(12000)) == 0 && lower > 2500,
            "the tall tongues did not rise ahead of a substantial lower sheet");
    const auto wake = std::ranges::count_if(moving.grains(), [](const auto& grain) {
        return grain.launch.tick > 1;
    });
    require(wake > 8500, "fast board did not sustain the full plough spray");
    require(high(moving, moving.grains()) >= tall && moving.grains().size() > crown.size() + 8500,
            "continuing contact erased the still-airborne crown before its wake developed");
}

void check_visible_grain_ranges(const PowderPlume& powder, std::size_t tick) {
    auto ranges = powder.visible_grain_ranges();
    for (auto range : ranges) {
        require(std::ranges::is_sorted(range, std::ranges::less{}, [](const auto& grain) { return grain.launch.tick; }),
                "a wrapped grain range was not in chronological order");
    }
    auto expected = powder.grains() | std::views::filter([tick](const auto& grain) {
        return grain.launch.tick < tick && tick - grain.launch.tick < 450;
    });
    require(std::ranges::equal(ranges | std::views::join, expected, [](const auto& a, const auto& b) {
        return same_launch(a.launch, b.launch);
    }), "grain draw ranges changed storage order or included the wrong exposure ages");
}

void consecutive_crowns_survive_a_full_grain_wake() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    constexpr std::size_t first = 1, second = 21, third = 41, wake_end = 56;
    const auto route = [&](std::size_t tick) {
        if (tick + 1 == first || tick + 1 == second || tick + 1 == third)
            return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        if (tick > third && tick <= wake_end)
            return snow.board(8 + .08f * (tick - third), {8, 0, 0});
        return snow.board(tick < second ? 0.f : tick < third ? 4.f : 8.f);
    };
    const auto born_at = [&](std::size_t tick) {
        return std::ranges::count_if(powder.grains(), [tick](const auto& grain) { return grain.launch.tick == tick; });
    };

    powder.seek(ground, first, route);
    check_visible_grain_ranges(powder, first);
    const auto first_count = born_at(first);
    const auto opening = powder.grains().first(powder.grains().size() / 64);
    const auto early = std::ranges::find_if(opening, [](const auto& grain) { return grain.launch.velocity.y < -4.5f; });
    require(early != opening.end(), "first crown had no rising grain near its leading edge");
    const auto overwritten = *early;

    powder.seek(ground, second, route);
    const auto second_count = born_at(second);
    require(born_at(first) == first_count && second_count >= first_count * 95 / 100,
            "the second touchdown truncated the still-airborne first crown");

    powder.seek(ground, wake_end, route);
    const auto grains = powder.grains();
    check_visible_grain_ranges(powder, wake_end);
    require(grains.size() == powder.grain_capacity() && born_at(first) < first_count &&
            born_at(second) == second_count && born_at(third) >= second_count * 95 / 100,
            "the full wake did not replace the oldest part of the first crown before touching newer crowns");
    require(find_launch(grains, overwritten.launch) == grains.end() && powder.sample(overwritten, ground),
            "the grain wrap did not replace the oldest still-live launches");
    for (std::size_t birth : {first, second, third}) {
        require(std::ranges::any_of(grains, [&](const auto& grain) {
            if (grain.launch.tick != birth || grain.launch.velocity.y > -5.2f) return false;
            const auto pose = powder.sample(grain, ground);
            return pose && pose->center.y < -.25f;
        }), "a consecutive crown left no tall visible spray after the grain ring wrapped");
    }

    powder.seek(ground, first + 110, route);
    const auto expiring = std::ranges::find_if(powder.grains(), [&](const auto& grain) {
        if (grain.launch.tick != first || grain.launch.luck >= .05f) return false;
        const auto pose = powder.sample(grain, ground);
        return pose && pose->center.y < -.25f;
    });
    require(expiring != powder.grains().end(), "the oldest crown had no visible grain just before expiry");
    const auto launch = expiring->launch;
    powder.seek(ground, first + 111, route);
    const auto expired = find_launch(powder.grains(), launch);
    require(expired == powder.grains().end() || !powder.sample(*expired, ground),
            "an old grain stayed visible past its exposure lifetime");

    powder.seek(ground, first + 449, route);
    check_visible_grain_ranges(powder, first + 449);
    powder.seek(ground, first + 450, route);
    check_visible_grain_ranges(powder, first + 450);
}

void bare_edge_clips_launches_without_rerolling_the_crown() {
    const Snow full{.1f}, edge{.1f, true, .16f};
    const auto route = [&](std::size_t tick) {
        if (tick == 0) return PowderContact{.velocity = {8, 8.8f, 0}, .airborne = true};
        return full.board(0, {8, .8f, 0});
    };
    PowderPlume whole(0, {.6f, -.8f, 0}), clipped(0, {.6f, -.8f, 0});
    whole.seek(full.ground(), 1, route);
    const auto check_survivors = [&](auto original, auto on_snow) {
        std::size_t next = 0;
        for (const auto& piece : original) {
            const auto& launch = piece.launch;
            if (launch.position.x > edge.snow_end) continue;
            require(next < on_snow.size(), "edge clipping lost a launch on snow");
            const auto& survivor = on_snow[next++].launch;
            require(survivor.position == launch.position && survivor.velocity == launch.velocity &&
                    survivor.luck == launch.luck && survivor.tick == launch.tick,
                    "a rejected launch changed the next grain or clump in the crown");
        }
        require(next == on_snow.size() && next > 0 && next < original.size(),
                "edge clipping did not keep only launches starting on snow");
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        clipped.seek(edge.ground(), 1, route);
        check_survivors(whole.grains(), clipped.grains());
        check_survivors(whole.clumps(), clipped.clumps());
        clipped.seek(edge.ground(), 0, route);
    }
}

void clumps_can_land_on_an_upslope_bank() {
    const PowderGround bank{
        nullptr,
        [](const void*, glm::vec2 at) { return -6.f * std::max(0.f, glm::length(at) - .30f); },
        [](const void*, glm::vec2) { return .165f; }};
    PowderPlume powder(0, {.6f, -.8f, 0});
    const auto board = Snow{}.board(0);
    powder.step(bank, {.velocity = {0, 8, 0}, .airborne = true});
    powder.step(bank, board);
    for (unsigned i = 0; i < 20; ++i) powder.step(bank, board);
    require(std::ranges::any_of(powder.clumps(), [&](const PowderPlume::Clump& clump) {
        const auto pose = powder.sample(clump);
        return pose && pose->settled && clump.launch.velocity.y + 8.6f * clump.touchdown < -1.f;
    }), "upslope bank did not catch clumps before their vertical apex");
}

void compare_plume_history(const PowderPlume& a, const PowderPlume& b) {
    const auto same_puff = [](const auto& x, const auto& y) {
        return same_launch(x.launch, y.launch) && x.radius == y.radius &&
               x.opacity == y.opacity && x.out == y.out && x.grain == y.grain;
    };
    require(std::ranges::equal(a.grains(), b.grains(), same_puff) &&
            std::ranges::equal(a.mist(), b.mist(), same_puff),
            "rebuilding the wake changed its spray, mist, or retained launch order");
    require(std::ranges::equal(a.clumps(), b.clumps(), [](const auto& x, const auto& y) {
        return same_launch(x.launch, y.launch) && x.touchdown == y.touchdown &&
               x.settled == y.settled && x.stays_on_snow == y.stays_on_snow;
    }), "rebuilding the wake changed the settled fragments or their ring order");
}

void a_long_carve_keeps_impact_and_carve_fragments() {
    const Snow snow{};
    const auto ground = snow.ground();
    const vec3 sun(.6f, -.8f, 0);
    PowderPlume rider(0, sun), background(0, sun, PowderPlume::Detail::background);
    constexpr std::size_t first_impact = 1, first_carve = 2, second_impact = 161;
    const auto route = [&](std::size_t tick) {
        if (tick + 1 == first_impact || tick + 1 == second_impact)
            return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        const float x = .08f * tick;
        if (tick == first_impact || tick == second_impact) return snow.board(x);
        auto board = snow.board(x, {8, 0, 0});
        board.radius = .15f;
        return board;
    };
    std::size_t next_tick = 0;
    const auto advance = [&] {
        const auto board = route(next_tick++);
        rider.step(ground, board);
        background.step(ground, board);
    };
    while (next_tick <= 180) advance();

    std::array<PowderPlume::Clump, 32> opening;
    require(rider.clumps().size() >= opening.size() && rider.clumps().front().launch.tick == first_impact,
            "a long carve and another impact erased the first deposited crown");
    std::ranges::copy(rider.clumps().first(opening.size()), opening.begin());
    const auto is_settled = [&](const auto& clump) {
        const auto pose = rider.sample(clump);
        return pose && pose->settled;
    };
    require(is_settled(opening.front()), "the retained first impact fragment did not settle");
    const auto carved = std::ranges::find_if(rider.clumps(), [&](const auto& clump) {
        return clump.launch.tick == first_carve && is_settled(clump);
    });
    require(carved != rider.clumps().end(), "the long wake lost its earliest settled carve fragments");
    const auto carve_launch = carved->launch;

    std::size_t overwritten = 0;
    while (!overwritten && next_tick <= 300) {
        const auto before = rider.clumps().size();
        const auto tick = next_tick;
        advance();
        if (rider.clumps().size() != rider.clump_capacity()) continue;
        const auto emitted = std::size_t(std::ranges::count_if(rider.clumps(), [tick](const auto& clump) {
            return clump.launch.tick == tick;
        }));
        overwritten = before + emitted - rider.clumps().size();
    }
    require(overwritten > 0 && overwritten < opening.size(), "the advancing carve did not cross the fragment ring boundary");
    const auto& discarded = opening[overwritten - 1];
    const auto impact_launch = opening[overwritten].launch;
    require(find_launch(rider.clumps(), discarded.launch) == rider.clumps().end() && is_settled(discarded),
            "wrapping the fragment ring did not replace a still-settled oldest piece");
    const auto visible = [&](const auto& launch) -> std::optional<PowderPlume::Shape> {
        const auto clumps = rider.clumps();
        const auto piece = find_launch(clumps, launch);
        return piece == clumps.end() ? std::nullopt : rider.sample(*piece);
    };
    const auto impact = visible(impact_launch);
    const auto carve = visible(carve_launch);
    require(impact && impact->settled && carve && carve->settled,
            "wrapping the fragment ring removed settled pieces beyond the overwrite boundary");
    require(std::ranges::none_of(background.clumps(), [](const auto& clump) {
        return clump.launch.tick <= first_carve;
    }), "a background rider kept the full rider's older impact and carve fragments");

    PowderPlume replay(0, sun), background_only(0, sun, PowderPlume::Detail::background);
    replay.seek(ground, next_tick - 1, route);
    background_only.seek(ground, next_tick - 1, route);
    compare_plume_history(rider, replay);
    compare_plume_history(background, background_only);
    replay.reset();
    require(replay.grains().empty() && replay.clumps().empty() && replay.mist().empty(),
            "reset left part of the full wake behind");
    check_visible_grain_ranges(replay, 0);
    replay.seek(ground, next_tick - 1, route);
    compare_plume_history(rider, replay);

    constexpr std::size_t settled_life = 24000; // 240 seconds at 100 Hz.
    const auto idle = [&](std::size_t) { return snow.board(0); };
    rider.seek(ground, first_impact + settled_life, idle);
    const auto at_limit = visible(impact_launch);
    require(at_limit && at_limit->settled && at_limit->center == impact->center,
            "old fragments moved or vanished while still within their settled lifetime");
    rider.seek(ground, first_impact + settled_life + 1, idle);
    const auto younger = visible(carve_launch);
    require(!visible(impact_launch) && younger && younger->center == carve->center,
            "settled pieces did not expire according to their individual launch times");
    rider.seek(ground, first_carve + settled_life + 1, idle);
    require(!visible(carve_launch), "the oldest settled carve piece stayed visible past expiry");
}

void a_full_carrier_wake_makes_room_for_impact_tails() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume soft(0, {.6f, -.8f, 0}), hard(0, {.6f, -.8f, 0});
    constexpr float landing = 8.f;
    const auto rising_near_landing = [](void* value, std::size_t, std::span<const PowderPlume::Deposit> deposits) {
        *static_cast<std::size_t*>(value) = std::ranges::count_if(deposits, [](const auto& deposit) {
            const glm::vec2 offset(deposit.position.x - landing, deposit.position.z);
            return deposit.velocity.y < -.8f && glm::dot(offset, offset) < .5f * .5f;
        });
    };
    std::size_t soft_rising, hard_rising;
    soft.set_flow_observer(&soft_rising, rising_near_landing);
    hard.set_flow_observer(&hard_rising, rising_near_landing);
    for (unsigned tick = 0; tick < 99; ++tick) {
        const auto board = snow.board(.08f * tick, {8, 0, 0});
        soft.step(ground, board);
        hard.step(ground, board);
    }
    soft.step(ground, {.velocity = {8, 0, 0}, .airborne = true});
    hard.step(ground, {.velocity = {8, 8, 0}, .airborne = true});
    soft.step(ground, snow.board(landing, {8, 0, 0}));
    hard.step(ground, snow.board(landing, {8, 0, 0}));
    require(hard_rising > soft_rising + 25, "rolling wake crowded out the impact's rising dust tails");
}

struct FlowLog {
    unsigned resets = 0, ticks = 0;
    unsigned first_push = 0, last_push = 0;
    bool empty_after_push = false;
    float total_amount = 0;

    static void observe(void* data, std::size_t tick, std::span<const PowderPlume::Deposit> deposit) {
        auto& log = *static_cast<FlowLog*>(data);
        if (tick == PowderPlume::flow_reset) {
            ++log.resets;
            log.ticks = log.first_push = log.last_push = 0;
            log.total_amount = 0;
            log.empty_after_push = false;
            return;
        }
        require(tick == log.ticks++, "dust advection missed a simulation tick");
        if (deposit.empty()) {
            log.empty_after_push |= log.total_amount > 0;
        } else {
            if (log.total_amount == 0) log.first_push = unsigned(tick);
            log.last_push = unsigned(tick);
            for (const auto& push : deposit) log.total_amount += push.amount;
        }
    }
};

void dust_trails_and_replay_seeks(PowderPlume::Detail detail) {
    const Snow snow{};
    const auto ground = snow.ground();
    const auto route = [&](std::size_t tick) {
        if (tick < 10) return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        return snow.board(0);
    };
    PowderPlume watched(0, {.6f, -.8f, 0}, detail),
                skipped(0, {.6f, -.8f, 0}, detail),
                windy(2, {.6f, -.8f, 0}, detail);
    FlowLog flow;
    skipped.set_flow_observer(&flow, FlowLog::observe);
    for (unsigned tick = 0; tick <= 45; ++tick) {
        watched.step(ground, route(tick));
        // Drawing samples particle tracks but must not advance the effect clock.
        if (tick % 3 == 0 && !watched.grains().empty()) watched.sample(watched.grains().front(), ground);
    }
    std::vector<std::optional<PowderPlume::Shape>> poses;
    poses.reserve(watched.grains().size());
    for (const auto& grain : watched.grains()) poses.push_back(watched.sample(grain, ground));

    skipped.seek(ground, 45, route);
    windy.seek(ground, 45, route);
    const auto eq = [&] {
        require(watched.clumps().size() == skipped.clumps().size(), "seeking changed the number of clumps");
        require(watched.grains().size() == skipped.grains().size(), "seeking changed the number of grains");
        bool saw_wind = false;
        // Traverse the same crown in reverse so neighbouring noise cells are
        // visited in a different order than in the sequential reference.
        for (std::size_t i = poses.size(); i-- > 0;) {
            const auto& grain = watched.grains()[i];
            const auto& sought = skipped.grains()[i];
            require(grain.launch.position == sought.launch.position && grain.launch.velocity == sought.launch.velocity &&
                    grain.launch.luck == sought.launch.luck && grain.launch.tick == sought.launch.tick &&
                    grain.radius == sought.radius, "seek changed grain launches or ring order");
            const auto& a = poses[i];
            const auto b = skipped.sample(sought, ground);
            const auto w = windy.sample(windy.grains()[i], ground);
            require(bool(a) == bool(b), "seek changed airborne-grain lifetime");
            if (!a || !b) continue;
            require(a->center == b->center && a->radius == b->radius && a->opacity == b->opacity &&
                    a->streak == b->streak && a->light_gain == b->light_gain, "seek changed grain pose or lighting");
            if (w) saw_wind |= w->center.x > a->center.x + .03f && w->center.z > a->center.z;
        }
        require(saw_wind, "fine particles did not advect with the wind");
    };
    eq();
    require(flow.first_push == 10 && flow.last_push > 30, "clumps did not leave a dust tail after the crown");
    const float density = flow.total_amount;
    skipped.seek(ground, 45, route);
    eq();
    require(flow.total_amount == density, "holding a replay frame emitted the landing twice");
    skipped.seek(ground, 100, route);
    require(flow.empty_after_push, "dust model did not step after its last carrier settled");
    skipped.seek(ground, 5, route);
    require(skipped.clumps().empty() && flow.resets == 2, "rewind kept particles or dust from the future");
    skipped.seek(ground, 45, route);
    eq();
    require(flow.total_amount == density, "rewind changed the amount of dust injected into the volume");
    skipped.reset();
    require(flow.resets == 3 && flow.ticks == 0, "restart did not clear airborne dust immediately");
    skipped.seek(ground, 45, route);
    eq();
}
} // namespace

int main() {
    try {
        plough_respects_contact_and_surface();
        impact_makes_crown_then_settles();
        sliding_impact_sweeps_the_deck_without_changing_the_fall();
        snowfall_buries_deposited_clumps();
        grain_exposure_starts_at_launch();
        grains_fade_at_the_visible_snow();
        clumps_land_on_the_current_snow();
        continuing_wake_leaves_both_sheets_of_the_crown();
        consecutive_crowns_survive_a_full_grain_wake();
        bare_edge_clips_launches_without_rerolling_the_crown();
        clumps_can_land_on_an_upslope_bank();
        a_long_carve_keeps_impact_and_carve_fragments();
        a_full_carrier_wake_makes_room_for_impact_tails();
        dust_trails_and_replay_seeks(PowderPlume::Detail::background);
        dust_trails_and_replay_seeks(PowderPlume::Detail::rider);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
