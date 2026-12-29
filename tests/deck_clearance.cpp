#include "deck_clearance.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::DeckTerrainSlab;
using boarder::deck_clearance_lift;
using hr::render::Vertex;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool close(float actual, float expected) { return std::abs(actual - expected) < .000002f; }

struct Patch {
    // A two-metre cell with the same triangle diagonal as GroundDraw. Offset
    // world coordinates catch accidentally sampling the untransformed deck.
    std::array<Vertex, 4> vertices{};
    static constexpr std::array<std::uint32_t, 6> indices{2, 0, 3, 3, 0, 1};
    DeckTerrainSlab slab{{10, 20}, {12, 22}, {}};

    explicit Patch(float raised_corner = 0) {
        vertices[0].position = {10, 0, 20};
        vertices[1].position = {12, -raised_corner, 20};
        vertices[2].position = {10, 0, 22};
        vertices[3].position = {12, 0, 22};
        slab.indices[5] = indices;
    }

    float lift(std::span<const Vertex> deck, const glm::mat4& transform = glm::mat4(1),
               glm::vec3 eye = {0, -2, -3}) const {
        return deck_clearance_lift(deck, transform, vertices, std::span(&slab, 1), eye);
    }
};

void village_contact_envelope() {
    // Synthetic geometry within the Village Ramp 2573 measured envelope:
    // clear attachment, 40 deck vertices, eight sunk edges, then safe at 2574.
    // This is not a captured frame or a reconstruction of the original board.
    const Patch ground(.08f);
    std::array<Vertex, 40> deck{};
    const glm::mat4 turn{{0, 0, -1, 0}, {0, 1, 0, 0}, {1, 0, 0, 0}, {11, -.04865f, 21, 1}};
    for (unsigned i = 0; i < deck.size(); ++i) {
        const float along = .3f + .02f * float(i % 8);
        if (i < 8) {
            // These world points lie in the rising triangle, above a hypothetical
            // spline but 30 mm under the submitted triangle. Bilinear or origin
            // sampling would give a different answer.
            deck[i].position = {1.f - along, .03865f, along};
        } else {
            deck[i].position = {-along, .04359f, along};
        }
    }
    const glm::vec3 eye{11, -2, 17};
    const auto lift = ground.lift(deck, turn, eye);
    check(close(lift, .03f), "Transformed penetrating edges were not lifted to the submitted triangle");
    auto placed = turn;
    placed[3].y -= lift;
    check(close(ground.lift(deck, placed, eye), 0), "Deck clearance left the adjusted vertices buried");
    placed[3].y = turn[3].y - .03307f;
    check(ground.lift(deck, placed, eye) == 0, "A safe next pose inherited an earlier lift");
    check(ground.lift(deck, turn, eye) == lift, "The same pose changed after viewing a different frame");
}

void eligibility_and_fades() {
    Patch ground;
    Vertex point{};
    point.position = {11.5f, .02f, 20.5f};
    const auto deck = std::span(&point, 1);
    const glm::mat4 identity(1);
    check(close(ground.lift(deck), .02f), "A shallow intersection did not get its full correction");
    const auto mid = ground.lift(deck, identity, {0, 0, 19});
    check(mid > 0 && mid < .02f && ground.lift(deck, identity, {0, 0, 23}) > 0,
          "Clearance dropped abruptly instead of fading near the observer limit");
    check(ground.lift(deck, identity, {0, 0, 24}) == 0, "A distant deck was lifted");
    point.position.y = .06f;
    check(close(ground.lift(deck), .02f), "A deeper intersection was not tapered");
    point.position.y = .079f;
    check(ground.lift(deck) > 0 && ground.lift(deck) < .001f, "The severe-intersection boundary can pop");
    point.position.y = .08f;
    check(ground.lift(deck) == 0, "A severely buried deck was lifted");
    point.position.y = -.01f;
    check(ground.lift(deck) == 0, "A separated deck was lifted");
    check(ground.lift({}) == 0, "An absent deck received a lift");

    point.position.y = .02f;
    ground.slab.indices[5] = std::span(Patch::indices).first(3);
    check(ground.lift(deck) == 0, "An unsent triangle (the other half of a visible cell) lifted a deck");
    ground.slab.indices[5] = Patch::indices;
    std::array<Vertex, 2> partly_outside{point, point};
    partly_outside[1].position.x = 13.f;
    check(ground.lift(partly_outside) == 0, "An unsupported portion of the deck was lifted");
    ground.vertices[1].position = {11, -.5f, 21}; // second triangle projects to a line
    point.position = {11, .02f, 21};
    check(close(ground.lift(deck), .02f), "A degenerate projection displaced the valid triangle on a shared edge");
}

void larger_authored_deck() {
    const Patch ground;
    std::array<Vertex, 81> deck{};
    for (auto& vertex : deck) vertex.position = {11, -.01f, 21};
    deck.back().position.y = .021f;
    check(close(ground.lift(deck), .021f), "Later vertices of a larger deck were ignored");
}
} // namespace

int main() try {
    village_contact_envelope();
    eligibility_and_fades();
    larger_authored_deck();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
