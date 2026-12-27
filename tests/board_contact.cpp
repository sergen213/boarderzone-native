#include "board_contact.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float actual, float expected) {
    return std::abs(actual - expected) < 1e-6f;
}

constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr RideBasis quarter_turn{1, 0, 0, 0, 0, -1, 0, 1, 0};

void offsets() {
    RideBody body{};
    body.position = {1, 2, 3};
    body.rotation = identity;
    const glm::vec3 attachment{1, 2.5f, 3};
    const auto initial = board_probe_heights(body, attachment, quarter_turn);
    check(close(initial[0], .5f) && close(initial[1], .08f) && close(initial[2], .92f), "board-local probe order");
    // Z² + Y² + X² reaches epsilon exactly; adding X first falls one double
    // step short and incorrectly substitutes the published body position.
    const glm::vec3 near_origin{0x1.0000e8p-12f, 0x1.fffe2cp-13f, 0x1.ff95ecp-24f};
    const auto attached = board_probe_heights(body, near_origin, identity);
    check(close(attached[0], near_origin.y + .1f - body.position.y), "attachment at epsilon must not reset");
    body.rotation = quarter_turn;
    const auto filtered = board_probe_heights(body, attachment, quarter_turn, &initial);
    check(close(filtered[0], .4f) && close(filtered[1], .085f) && close(filtered[2], .715f), "body projection and history");
    const auto reset = board_probe_heights(body, {}, quarter_turn);
    check(close(reset[0], .1f) && close(reset[2], .1f), "missing attachment uses published position on reset");
}

void flat_surface() {
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{};
    body.position = {4, -.5f, 4};
    body.rotation = identity;
    const glm::vec3 down{0, 4, 0};
    const auto airborne = evaluate_board_contact(terrain, body, {.49f, .48f, .48f}, down);
    check(airborne.no_contact && airborne.maximum_clearance == 1, "airborne and capped clearance");
    const auto touching = evaluate_board_contact(terrain, body, {.5f, .49f, .48f}, -down);
    check(!touching.no_contact && !touching.probes[0].corrected && touching.probes[0].source == ContactSource::terrain,
          "equality counts as contact even when separating");
    // 5/3 stored in the map and scaled by three is just above 5. A
    // binary32 world-height store would turn the gap into a false contact.
    const HeightField scaled{8, 8, 3, std::vector<float>(64, 5)};
    auto over = body;
    over.position = {12, 5, 12};
    const auto gap = evaluate_board_contact(scaled, over, {}, down);
    check(gap.probes[0].source == ContactSource::none && gap.probes[0].terrain_clearance == 0x1p-22f,
          "World height rounded before the probe clearance subtraction");
    const auto impact = evaluate_board_contact(terrain, body, {.55f, .49f, .8f}, down);
    check(close(impact.probes[0].corrected_position.y, .03f), "shallow penetration uses closing speed");
    check(impact.probes[1].source == ContactSource::none && close(impact.probes[1].position.z, 4.42f), "positive end clear");
    check(close(impact.probes[2].corrected_position.y, .2f) && close(impact.probes[2].position.z, 3.58f),
          "negative end capped penetration");
    body.rotation = {1, 0, 0, 0, -1, 0, 0, 0, -1};
    const auto inverted = evaluate_board_contact(terrain, body, {.5f, .5f, .5f}, -down);
    check(!inverted.no_contact && inverted.probes[3].source == ContactSource::terrain &&
          inverted.probes[0].source == ContactSource::none, "upper body alone can set the flag");
}

void curved_surface() {
    HeightField terrain{8, 8, 1, {}};
    for (int row = 0; row < 8; ++row)
        for (int x = 0; x < 8; ++x) terrain.heights.push_back(float((x - 3) * (x - 3)));
    RideBody body{};
    body.position = {4.5f, 7.f / 12 + .15f, 4};
    body.rotation = identity;
    // In this region h = (x - 4)^2 + 1/3. Initial slope 1 projects x to
    // 4.575; slope there is 1.15. The original .15 penetration is retained.
    const auto impact = evaluate_board_contact(terrain, body, {}, {});
    const auto& probe = impact.probes[0];
    check(close(probe.normal.x / -probe.normal.y, 1.15f) && close(probe.depth, .15f / std::sqrt(1 + 1.15f * 1.15f)),
          "projected normal uses displaced X, not initial slope or displaced height");
}

void scenery() {
    check(!overlaps_board_query({}, {1.3f, 0, 0}, 0) && overlaps_board_query({}, {0, 1.3f, 0}, .01f),
          "sphere tangency is excluded");
    // The two transverse squares together round the distance up to the
    // squared reach. Adding them one at a time to X² would report overlap.
    constexpr float transverse = 0x1.2p-26f;
    check(!overlaps_board_query({0x1p-52f, 0, 0}, {1.375f, transverse, transverse}, 1.375f - 1.3f),
          "near-tangent sphere must accumulate transverse distance first");
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{};
    body.rotation = identity;
    std::array<SceneryContact, 4> hits{};
    hits[0] = {.125f, {2, 0, 0}};
    hits[1] = {.0625f, {0, 0, 3}};
    hits[2] = {.15f, {-2, 0, 0}};
    const auto contact = evaluate_board_contact(terrain, body, {.125f, .125f, -.5f}, {}, hits);
    check(contact.scenery_contact && contact.probes[0].source == ContactSource::scenery &&
          close(contact.probes[0].corrected_position.x, .025f), "equal depth prefers normalized scenery normal");
    check(contact.probes[1].source == ContactSource::terrain, "deeper terrain wins");
    check(contact.probes[2].source == ContactSource::scenery && close(contact.probes[2].corrected_position.x, -.05f),
          "scenery contact above terrain");
    hits[0] = {.15f, {2, -1, 1}};
    const auto oblique = evaluate_board_contact(terrain, body, {}, {}, hits);
    check(oblique.probes[0].normal.x == 0x1.a20bd6p-1f, "Scenery used a different inverse-root approximation");
}
} // namespace

int main() try {
    offsets();
    flat_surface();
    curved_surface();
    scenery();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
