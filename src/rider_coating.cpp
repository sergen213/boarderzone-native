#include "rider_coating.hpp"
#include "installation.hpp"
#include "media_reader.hpp"
#include "render/renderer.h"
#include "ride_surface.hpp"
#include "simulation_clock.hpp"
#include "snow_contact.hpp"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <stdexcept>
#include <string>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

namespace boarder {
namespace {
using glm::vec2;
using glm::vec3;
using glm::vec4;

constexpr float tick_seconds = std::chrono::duration<float>(SimulationClock::tick).count();

constexpr unsigned at(BodyPart part) { return unsigned(part); }

// How much of the board's spray and powder cloud each part runs into: shins
// and knees above all, then thighs and the back.
constexpr std::array<float, body_parts> spray_reach{
    .10f, .50f, .20f, .25f, .20f, .25f, .55f, 1.f, .55f, 1.f,
};

vec3 unit_or(vec3 v, vec3 otherwise) {
    const float length = glm::length(v);
    return length > 1e-6f ? v / length : otherwise;
}

// Carry v, at right angles to from, along the shortest turn onto to. Unlike a
// projected reference it has no blind direction except straight back.
vec3 carried(vec3 from, vec3 to, vec3 v) {
    const vec3 turned = v - (glm::dot(to, v) / std::max(1.f + glm::dot(from, to), 1e-3f)) * (from + to);
    return unit_or(turned - to * glm::dot(to, turned), v);
}

glm::i8vec3 packed(vec3 direction) {
    return glm::i8vec3(glm::round(glm::clamp(direction, -1.f, 1.f) * 127.f));
}

vec3 unpacked(glm::i8vec3 direction) { return vec3(direction) / 127.f; }

std::uint8_t unit_byte(float amount) { return std::uint8_t(std::clamp(amount, 0.f, 1.f) * 255.f + .5f); }

bool over_course(const HeightField& grid, vec3 p) {
    return p.x >= 0 && p.z >= 0 && p.x <= grid.columns * grid.spacing && p.z <= grid.rows * grid.spacing;
}

// The stock riders share one 3ds Max biped. Helpers (Dummy01...) follow the
// bone they are listed after.
std::optional<BodyPart> bone_part(std::string_view name) {
    const std::string key = resource_key(name);
    const auto has = [&](const char* word) { return key.find(word) != std::string::npos; };
    const bool left = has(" l ");
    const auto side = [&](BodyPart l, BodyPart r) { return left ? l : r; };
    if (has("head") || has("neck")) return BodyPart::head;
    if (has("spine") || has("pelvis") || has("clavicle") || key == "bip01") return BodyPart::torso;
    if (has("upperarm")) return side(BodyPart::left_upper_arm, BodyPart::right_upper_arm);
    if (has("forearm") || has("hand") || has("finger")) return side(BodyPart::left_forearm, BodyPart::right_forearm);
    if (has("thigh")) return side(BodyPart::left_thigh, BodyPart::right_thigh);
    if (has("calf") || has("foot") || has("toe")) return side(BodyPart::left_shin, BodyPart::right_shin);
    return {};
}
} // namespace

BodyFrames body_frames(const BodyCapsules& capsules) {
    const auto axis_of = [&](BodyPart part, vec3 otherwise) {
        return unit_or(capsules[at(part)].to - capsules[at(part)].from, otherwise);
    };
    // World +Y is down, so an upright torso points to -Y.
    const vec3 up = axis_of(BodyPart::torso, {0, -1, 0});
    const auto level = [&](vec3 v) { return unit_or(v - up * glm::dot(up, v), unit_or(glm::cross(up, {0, 0, 1}), {1, 0, 0})); };
    const vec3 right = level(capsules[at(BodyPart::right_upper_arm)].from - capsules[at(BodyPart::left_upper_arm)].from);
    const vec3 hips = level(capsules[at(BodyPart::right_thigh)].from - capsules[at(BodyPart::left_thigh)].from);

    BodyFrames frames;
    const auto frame = [&](BodyPart part, vec3 axis, vec3 across) {
        frames[at(part)] = {axis, across, glm::cross(axis, across)};
    };
    const auto limb = [&](BodyPart part, vec3 rest, vec3 across) {
        const vec3 axis = axis_of(part, rest);
        frame(part, axis, carried(rest, axis, across));
    };
    frame(BodyPart::torso, up, right);
    limb(BodyPart::head, up, right);
    // Arms rest down and outward, legs straight down.
    for (const auto& [part, side] : {std::pair{BodyPart::left_upper_arm, -1.f}, {BodyPart::left_forearm, -1.f},
                                     {BodyPart::right_upper_arm, 1.f}, {BodyPart::right_forearm, 1.f}})
        limb(part, unit_or(right * side - up, -up), unit_or(right * side + up, right));
    for (const auto part : {BodyPart::left_thigh, BodyPart::left_shin, BodyPart::right_thigh, BodyPart::right_shin})
        limb(part, -up, hips);
    return frames;
}

RiderCoatingTick RiderSnowSense::observe(const RiderBodyTick& body, std::span<const BodyImprint> imprints,
                                         const HeightField& grid, const SnowCover& cover) {
    RiderCoatingTick tick;
    tick.cut = !body.continuous;
    const auto middle = [](const BodyCapsule& c) { return (c.from + c.to) * .5f; };
    const vec3 velocity = tick.cut ? vec3(0.f)
        : (middle(body.now[at(BodyPart::torso)]) - middle(body.before[at(BodyPart::torso)])) / tick_seconds;
    tick.speed = glm::length(velocity);
    if (tick.speed > .5f) tick.travel = packed(velocity / tick.speed);

    // The ankles stand for the board: they find take-offs, landings and the
    // powder that it throws.
    bool grounded = false;
    float powder = 0;
    vec2 under{};
    for (const auto part : {BodyPart::left_shin, BodyPart::right_shin}) {
        const auto& shin = body.now[at(part)];
        const vec3 ankle = shin.to;
        if (!over_course(grid, ankle) ||
            float(ride_surface_height(grid, ankle.x, ankle.z)) - ankle.y - shin.radius > .25f)
            continue;
        grounded = true;
        const float loose = cover.at(ankle.x, ankle.z);
        if (loose >= powder) {
            powder = loose;
            under = {ankle.x, ankle.z};
        }
    }
    // Untouched course snow already throws a full plume: cover .4 is normal.
    tick.spray = std::clamp(2.5f * powder, 0.f, 1.f) * glm::smoothstep(2.f, 12.f, tick.speed);
    if (!tick.cut && grounded != grounded_) {
        // A take-off shakes a little, a landing by how hard it is.
        float landing = 0;
        if (grounded)
            landing = std::max(0.f, -glm::dot(velocity_, ride_surface_normal(grid, under.x, under.y)));
        tick.shake = grounded ? std::clamp((landing - 1.5f) * .07f, 0.f, .45f) : .05f;
    }
    velocity_ = velocity;
    grounded_ = grounded;

    const auto frames = body_frames(body.now);
    for (unsigned i = 0; i < body_parts; ++i) {
        tick.parts[i].axis = packed(frames[i].axis);
        tick.parts[i].across = packed(frames[i].across);
    }
    for (const auto& imprint : imprints) {
        const vec3 p = imprint.to_a;
        if (!over_course(grid, p)) continue;
        const float loose = std::clamp(2.f * cover.at(p.x, p.z), 0.f, 1.f);
        auto& part = tick.parts[at(imprint.part)];
        part.press = unit_byte(loose * glm::smoothstep(0.f, .04f, imprint.depth));
        part.slam = unit_byte(loose * (imprint.impact - .5f) * .25f);
        tick.snow_up = packed(imprint.up);
        tick.splash = std::max(tick.splash, part.slam / 255.f); // a strike throws a little over the rest
    }
    // Feet kicking while the body lies in the snow shake nothing off.
    if (tick.snow_up != glm::i8vec3(0)) tick.shake = 0;
    return tick;
}

void RiderCoating::apply(const RiderCoatingTick& tick, float snowfall) {
    if (tick.cut) coat_ = {};
    const vec3 travel = unpacked(tick.travel), snow_up = unpacked(tick.snow_up);
    // Flakes settle mostly on a slow rider; wind carries some past a fast one.
    const float fall = tick_seconds * .03f * std::clamp(snowfall, 0.f, 1.f) *
                       (1.f - .5f * glm::smoothstep(1.5f, 8.f, tick.speed));
    // Courses are ridden at 20 to 35 m/s. What is more than a dusting is gone
    // after some seconds of that; the last of it clings much longer.
    const float loose = std::max(0.f, tick.speed - 3.f);
    const float shed_thick = tick_seconds * (.03f + .025f * loose);
    const float shed_thin = tick_seconds * (.008f + .0005f * loose);
    constexpr float dusting = .25f;
    for (unsigned i = 0; i < body_parts; ++i) {
        const auto& part = tick.parts[i];
        const vec3 axis = unpacked(part.axis), across = unpacked(part.across), front = glm::cross(axis, across);
        const std::array<vec3, coat_sides> sides{axis, -axis, across, -across, front, -front};
        const float spray = tick_seconds * .4f * tick.spray * spray_reach[i];
        const float press = tick_seconds * 3.f * (part.press / 255.f);
        const float slam = .5f * (part.slam / 255.f);
        for (unsigned s = 0; s < coat_sides; ++s) {
            const vec3 side = sides[s];
            const float sky = -side.y;
            // What rests on top stays; steep and overhanging cloth lets go.
            float coat = coat_[i][s] * (1.f - tick.shake);
            coat -= (shed_thick * std::max(0.f, coat - dusting) + shed_thin * coat) *
                    (2.f - 1.5f * glm::smoothstep(0.f, .6f, sky));
            coat = std::max(coat, 0.f);
            coat += fall * glm::smoothstep(.2f, .95f, sky) * std::max(0.f, .8f - coat);
            // Spray comes up off the board and into the face of the travel. It
            // only dusts: caking takes lying in the snow.
            coat += spray * (.6f * std::max(0.f, side.y) + std::max(0.f, -glm::dot(side, travel))) *
                    std::max(0.f, .65f - coat);
            coat += tick.splash * std::max(0.f, .18f - coat);
            // Only the side that lies in the snow cakes.
            if (press > 0.f || slam > 0.f)
                coat += std::min((press + slam) * glm::smoothstep(-.1f, .8f, -glm::dot(side, snow_up)), 1.f) *
                        (1.f - coat);
            coat_[i][s] = coat;
        }
    }
}

void RiderCoatingReplay::reset() { *this = {}; }

void RiderCoatingReplay::seek(std::size_t count, const HeightField& grid, const SnowCover& cover, float snowfall) {
    snowfall = std::clamp(snowfall, 0.f, 1.f);
    if (grid_ != &grid || cover_ != &cover || snowfall_ != snowfall) {
        reset();
        grid_ = &grid;
        cover_ = &cover;
        snowfall_ = snowfall;
    }
    constexpr std::size_t stride = 256;
    const auto block = std::min(count / stride, checkpoints_.size());
    const auto start = block * stride;
    if (cursor_ > count || cursor_ < start) {
        coating_.coat_ = block ? checkpoints_[block - 1] : RiderCoat{};
        cursor_ = start;
    }
}

void RiderCoatingReplay::advance() {
    coating_.apply(inputs_[cursor_], snowfall_);
    if (++cursor_ == 256 * (checkpoints_.size() + 1)) checkpoints_.push_back(coating_.coat_);
}

CoatSkin::CoatSkin(std::span<const glm::dvec3> rest, std::span<const glm::dvec3> normals, const media::Skin& skin,
                   std::string_view part_name)
    : vertices_(rest.size()) {
    const auto found = std::ranges::find(skin.parts, part_name, &media::SkinPart::name);
    if (found == skin.parts.end() || found->vertices != rest.size() || normals.size() != rest.size())
        throw std::runtime_error("Rider snow needs the skin that moves the mesh: " + std::string(part_name));
    std::vector<BodyPart> bones;
    bones.reserve(skin.bones.size());
    for (const auto name : skin.bones)
        bones.push_back(bone_part(name).value_or(bones.empty() ? BodyPart::torso : bones.back()));
    std::vector<std::array<float, body_parts>> pull(rest.size(), std::array<float, body_parts>{});
    // A vertex shared between bones sits in a crease: collar, cuff, knee.
    std::vector<float> strongest(rest.size(), 0.f);
    for (std::uint32_t i = 0; i < found->influences; ++i) {
        const auto influence = found->influence(i);
        pull.at(influence.vertex)[at(bones.at(influence.bone))] += influence.weight;
        strongest[influence.vertex] = std::max(strongest[influence.vertex], influence.weight);
    }

    // Capsules of the rest pose, from the middle of the skin that each moves,
    // in the joint order of the posed ones.
    std::array<glm::dvec3, body_parts> middle{};
    std::array<double, body_parts> mass{};
    for (std::size_t v = 0; v < rest.size(); ++v)
        for (unsigned p = 0; p < body_parts; ++p) {
            middle[p] += rest[v] * double(pull[v][p]);
            mass[p] += pull[v][p];
        }
    const auto centre = [&](BodyPart part) { return vec3(middle[at(part)] / std::max(mass[at(part)], 1e-6)); };
    BodyCapsules capsules;
    const auto join = [&](BodyPart part, vec3 from, vec3 to) { capsules[at(part)] = {from, to, 0}; };
    const vec3 torso = centre(BodyPart::torso), head = centre(BodyPart::head);
    join(BodyPart::torso, (centre(BodyPart::left_thigh) + centre(BodyPart::right_thigh)) * .5f, head);
    join(BodyPart::head, torso, head);
    for (const auto& [upper, lower] : {std::pair{BodyPart::left_upper_arm, BodyPart::left_forearm},
                                       {BodyPart::right_upper_arm, BodyPart::right_forearm},
                                       {BodyPart::left_thigh, BodyPart::left_shin},
                                       {BodyPart::right_thigh, BodyPart::right_shin}}) {
        join(upper, centre(upper), centre(lower));
        join(lower, centre(upper), centre(lower));
    }
    const auto frames = body_frames(capsules);

    for (std::size_t v = 0; v < rest.size(); ++v) {
        auto& vertex = vertices_[v];
        vertex.rest = vec3(rest[v]);
        vertex.crease = std::clamp(2.f * (1.f - strongest[v]), 0.f, 1.f);
        const vec3 normal = unit_or(vec3(normals[v]), {0, 0, 1});
        unsigned first = 0, second = 1;
        if (pull[v][second] > pull[v][first]) std::swap(first, second);
        for (unsigned p = 2; p < body_parts; ++p) {
            if (pull[v][p] > pull[v][first]) second = std::exchange(first, p);
            else if (pull[v][p] > pull[v][second]) second = p;
        }
        const float total = std::max(pull[v][first] + pull[v][second], 1e-6f);
        unsigned n = 0;
        for (const unsigned p : {first, second}) {
            const auto& frame = frames[p];
            float share = pull[v][p] / total;
            // Skin, face and goggles stay mostly clear; hats and hoods do not.
            if (p == at(BodyPart::head))
                share *= 1.f - .85f * glm::smoothstep(.1f, .6f, glm::dot(normal, frame.front)) *
                                   (1.f - glm::smoothstep(.4f, .8f, glm::dot(normal, frame.axis)));
            unsigned pair = 0;
            for (const vec3 direction : {frame.axis, frame.across, frame.front}) {
                const float facing = glm::dot(normal, direction);
                vertex.side[n] = std::uint8_t(p * coat_sides + 2 * pair++ + (facing < 0));
                vertex.weight[n++] = share * facing * facing;
            }
        }
    }
}

std::vector<std::uint8_t> CoatSkin::rest_texels() const {
    vec3 low = vertices_.empty() ? vec3(0.f) : vertices_.front().rest, high = low;
    for (const auto& vertex : vertices_) {
        low = glm::min(low, vertex.rest);
        high = glm::max(high, vertex.rest);
    }
    const vec3 middle = (low + high) * .5f;
    std::vector<std::uint8_t> texels(4 * vertices_.size());
    for (std::size_t v = 0; v < vertices_.size(); ++v) {
        const vec3 unit = (vertices_[v].rest - middle) / rest_texel_metres + .5f;
        for (unsigned c = 0; c < 3; ++c) texels[4 * v + c] = unit_byte(unit[c]);
        texels[4 * v + 3] = unit_byte(vertices_[v].crease);
    }
    return texels;
}

float CoatSkin::amount(const RiderCoat& coat, std::size_t index, bool mirrored) const {
    const auto& vertex = vertices_[index];
    float amount = 0;
    for (unsigned i = 0; i < vertex.side.size(); ++i) {
        unsigned side = vertex.side[i] % coat_sides;
        // A reflected skin turns front into back; the axis and across keep.
        if (mirrored && side >= 4) side ^= 1;
        amount += vertex.weight[i] * coat[vertex.side[i] / coat_sides][side];
    }
    return amount;
}

std::optional<hr::render::DeckOccluder> body_occluder(const RiderBodyTick& body, const HeightField& grid) {
    constexpr float reach = .30f; // as far as scene.frag's deckSkyLoss looks
    // Low hips, back, head or knees mean a lying or crouching rider; feet are
    // always low, and the board already shades under them.
    constexpr std::array<std::pair<BodyPart, bool>, 10> ends{{
        {BodyPart::head, true}, {BodyPart::torso, false}, {BodyPart::torso, true},
        {BodyPart::left_thigh, false}, {BodyPart::left_thigh, true},
        {BodyPart::right_thigh, false}, {BodyPart::right_thigh, true},
        {BodyPart::left_shin, true}, {BodyPart::right_shin, true}, {BodyPart::head, false},
    }};
    std::array<vec3, ends.size()> points;
    std::size_t count = 0;
    bool low = false;
    float radius = 0;
    for (const auto [part, far_end] : ends) {
        const auto& capsule = body.now[at(part)];
        vec3 p = far_end ? capsule.to : capsule.from;
        if (!over_course(grid, p)) continue;
        const float ground = float(ride_surface_height(grid, p.x, p.z));
        if (ground - p.y - capsule.radius >= reach) continue;
        // The underside, never below the snow it sinks into: the shader
        // ignores an occluder under the surface.
        p.y = std::min(p.y + capsule.radius, ground);
        points[count++] = p;
        radius = std::max(radius, capsule.radius);
        low |= part != BodyPart::left_shin && part != BodyPart::right_shin;
    }
    if (!low) return {};

    // A rounded rectangle along the points' longest horizontal direction.
    const auto used = std::span(points).first(count);
    vec3 mean(0.f);
    for (const auto p : used) mean += p;
    mean /= float(count);
    float xx = 0, xz = 0, zz = 0;
    for (const auto p : used) {
        const vec3 d = p - mean;
        xx += d.x * d.x;
        xz += d.x * d.z;
        zz += d.z * d.z;
    }
    const float angle = .5f * std::atan2(2.f * xz, xx - zz);
    const vec2 along(std::cos(angle), std::sin(angle)), across(-along.y, along.x);
    vec2 low_corner(0.f), high_corner(0.f);
    float rise = 0, spread = 0;
    for (const auto p : used) {
        const vec3 d = p - mean;
        const vec2 local(d.x * across.x + d.z * across.y, d.x * along.x + d.z * along.y);
        low_corner = glm::min(low_corner, local);
        high_corner = glm::max(high_corner, local);
        rise += local.y * d.y;
        spread += local.y * local.y;
    }
    const vec2 centre = (low_corner + high_corner) * .5f, half = (high_corner - low_corner) * .5f + radius;
    const float slope = spread > 1e-4f ? rise / spread : 0.f;
    const vec3 center = mean + vec3(across.x * centre.x + along.x * centre.y, slope * centre.y,
                                    across.y * centre.x + along.y * centre.y);
    const float influence = glm::length(half) + .5f;
    return hr::render::DeckOccluder{vec4(center, influence * influence), vec4(across.x, 0.f, across.y, half.x),
                                    vec4(glm::normalize(vec3(along.x, slope, along.y)), half.y)};
}
} // namespace boarder
