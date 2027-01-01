#include "rider_body.hpp"

#include "installation.hpp"
#include "ride_surface.hpp"
#include "snow_contact.hpp"
#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <optional>
#include <utility>

namespace boarder {
namespace {
struct Axis {
    glm::vec3 from, to;
    glm::vec3 at(float t) const { return glm::mix(from, to, t); }
};

bool shin(BodyPart part) { return part == BodyPart::left_shin || part == BodyPart::right_shin; }

// Shins are strapped to the deck: what lies over it rests on the board, whose
// own track records that weight. Only the stretch from the knee to where the
// shin comes over the deck can meet the snow by itself. The result is that
// stretch's share of the axis.
float free_of_deck(const BodyCapsule& shin, const DeckOutline& deck) {
    const float width = glm::dot(deck.across, deck.across), length = glm::dot(deck.along, deck.along);
    if (!(width > 0 && length > 0)) return 1;
    float enter = 0, leave = 1;
    for (const auto& [side, squared] : {std::pair{deck.across, width}, std::pair{deck.along, length}}) {
        // Position between the two edges, -1..1, at the knee and its change.
        const float knee = glm::dot(shin.from - deck.center, side) / squared;
        const float change = glm::dot(shin.to - shin.from, side) / squared;
        if (change == 0) {
            if (std::abs(knee) > 1) return 1;
            continue;
        }
        const float a = (-1 - knee) / change, b = (1 - knee) / change;
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    return enter < leave ? enter : 1.f;
}

struct SnowAt {
    float surface, softness; // world Y of the loose snow's top
};

std::optional<SnowAt> snow_at(const HeightField& grid, const SnowCover& cover, glm::vec3 p) {
    if (p.x < 0 || p.z < 0 || p.x > grid.columns * grid.spacing || p.z > grid.rows * grid.spacing) return {};
    const float softness = cover.trail_at(p.x, p.z).softness;
    return SnowAt{float(ride_surface_height(grid, p.x, p.z)) - loose_snow_depth * softness, softness};
}

// The snow under the two ends of an axis, taken as a plane between them.
struct Snow {
    float from, to; // surface Y
    float at(float t) const { return glm::mix(from, to, t); }
};
} // namespace

BodyImprints body_imprints(const RiderBodyTick& body, const HeightField& grid, const SnowCover& cover) {
    BodyImprints result;
    for (unsigned i = 0; i < body_parts; ++i) {
        const auto part = BodyPart(i);
        const float radius = body.now[i].radius;
        if (!(radius > 0)) continue;
        const float kept = shin(part) ? free_of_deck(body.now[i], body.deck) : 1.f;
        if (kept <= 0) continue;
        const Axis now{body.now[i].from, glm::mix(body.now[i].from, body.now[i].to, kept)};
        const auto a = snow_at(grid, cover, now.from), b = snow_at(grid, cover, now.to);
        if (!a || !b || (a->softness <= 0 && b->softness <= 0)) continue;
        // Vertical clearance first: no slope a rider can stand on brings a
        // capsule three radii up into the snow along its normal.
        const float gap_a = a->surface - now.from.y, gap_b = b->surface - now.to.y;
        if (std::min(gap_a, gap_b) >= 3 * radius) continue;

        const auto middle = now.at(.5f);
        const auto up = ride_surface_normal(grid, middle.x, middle.z);
        // Heights of the axis ends above the snow, along its normal.
        const float ha = gap_a * -up.y, hb = gap_b * -up.y;
        if (std::min(ha, hb) >= radius) continue;
        float t0 = 0, t1 = 1;
        if (ha >= radius) t0 = (radius - ha) / (hb - ha);
        else if (hb >= radius) t1 = (radius - ha) / (hb - ha);
        const float tm = .5f * (t0 + t1);
        if (cover.trail_at(now.at(tm).x, now.at(tm).z).softness <= 0) continue; // bare rock or road

        const Snow surface{a->surface, b->surface};
        auto before = now;
        auto before_surface = surface;
        bool was_touching = false;
        if (body.continuous) {
            const Axis axis{body.before[i].from, glm::mix(body.before[i].from, body.before[i].to, kept)};
            const auto from = snow_at(grid, cover, axis.from), to = snow_at(grid, cover, axis.to);
            if (from && to) {
                before = axis;
                before_surface = {from->surface, to->surface};
                was_touching = std::min(from->surface - axis.from.y, to->surface - axis.to.y) * -up.y < radius;
            }
        }
        const auto on_snow = [](const Axis& axis, const Snow& snow, float t) {
            auto p = axis.at(t);
            p.y = snow.at(t);
            return p;
        };
        const auto velocity = (now.at(tm) - before.at(tm)) * 100.f;
        const float lowest = std::min(ha, hb);
        result.add({
            .part = part,
            .from_a = on_snow(before, before_surface, t0), .from_b = on_snow(before, before_surface, t1),
            .to_a = on_snow(now, surface, t0), .to_b = on_snow(now, surface, t1),
            .velocity = velocity,
            .up = up,
            .half_width = lowest > 0 ? std::sqrt(radius * radius - lowest * lowest) : radius,
            .depth = radius - lowest,
            .impact = body.continuous && !was_touching ? std::max(0.f, -glm::dot(velocity, up)) : 0.f,
        });
    }
    return result;
}
} // namespace boarder
