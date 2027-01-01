// Powder emission and flight formulas adapted from Wobble FX (MIT),
// snow/docs/powder/grains.mjs and world/ball.mjs at 23a6b012003b0ae1994ba65cafcb7a7c25182bf7.
// Copyright (c) 2026 dxu
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#include "powder_plume.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace boarder {
namespace {
constexpr float dispatch = .01f, gravity = 8.6f;
constexpr float emission_turn = 6.283f;
constexpr float fresh_depth = .165f;

glm::vec2 horizontal(glm::vec3 position) { return {position.x, position.z}; }
float height(const PowderGround& ground, glm::vec3 place) { return ground.height(ground.context, horizontal(place)); }
float depth(const PowderGround& ground, glm::vec3 place) { return ground.depth(ground.context, horizontal(place)); }

glm::vec3 on_slope(glm::vec3 along, glm::vec3 normal) {
    return glm::normalize(along - glm::dot(along, normal) * normal);
}

template<class T>
void admit(std::vector<T>& pieces, unsigned& next, unsigned limit, const T& piece) {
    if (pieces.size() == limit) pieces[next] = piece;
    else pieces.push_back(piece);
    if (++next == limit) next = 0;
}

// The slide along the surface that throws snow. A board or a body can travel
// much faster than the ball: keep the ejecta in the demo's 8 m/s drive range
// rather than outpacing the rider.
struct Drive {
    glm::vec3 speed;
    float flat;
};
Drive drive(glm::vec3 velocity, glm::vec3 up) {
    Drive result{velocity - glm::dot(velocity, up) * up, 0};
    result.flat = glm::length(horizontal(result.speed));
    if (result.flat > 8.f) {
        result.speed *= 8.f / result.flat;
        result.flat = glm::length(horizontal(result.speed));
    }
    return result;
}

// The donor's ball is .30 m. grains.mjs: a finger moves far less snow than it.
float finger_share(float radius) { return std::min(1.f, 3 * radius * radius / (.30f * .30f)); }
// A body has ten parts that hit and drag together; by area they make one ball.
float part_share(float half_width) { return std::min(1.f, half_width * half_width / (.30f * .30f)); }
} // namespace

PowderPlume::PowderPlume(float wind, glm::vec3 toward_sun, Detail detail)
    : wind_(.93f * wind, 0, .37f * wind), sun_angle_(std::atan2(toward_sun.z, toward_sun.x)),
      grain_capacity_(detail == Detail::rider ? 140000 : 3072), clump_capacity_(detail == Detail::rider ? rider_clumps : 1024) {
    clumps_.reserve(clump_capacity_);
    grains_.reserve(grain_capacity_);
    mist_.reserve(max_mist);
    carriers_.reserve(max_carriers);
    body_carriers_.reserve(max_carriers);
}

float PowderPlume::grain_share() const {
    return std::min(1.f, grain_capacity_ / 47000.f);
}

void PowderPlume::reset() {
    break_contact();
    clumps_.clear();
    grains_.clear();
    mist_.clear();
    carriers_.clear();
    body_carriers_.clear();
    deposited_ = next_tick_ = next_clump_ = next_grain_ = next_mist_ = 0;
    grains_launched_ = clumps_launched_ = 0;
    ++resets_;
    seed_ = 3;
    body_seed_ = 5;
    if (flow_observer_) flow_observer_(flow_context_, flow_reset, {}, nullptr);
}

void PowderPlume::set_flow_observer(void* context, FlowObserver observer) {
    flow_context_ = context;
    flow_observer_ = observer;
    if (flow_observer_) flow_observer_(flow_context_, flow_reset, {}, nullptr);
}

void PowderPlume::break_contact() {
    airborne_ = false;
    last_plough_.reset();
}

float PowderPlume::random() {
    // Upstream's independent Mulberry32 stream; never touch the race RNG.
    seed_ += 0x6d2b79f5u;
    auto value = (seed_ ^ (seed_ >> 15)) * (1u | seed_);
    value ^= value + (value ^ (value >> 7)) * (61u | value);
    return float((value ^ (value >> 14)) >> 8) * (1.f / 16777216.f);
}

void PowderPlume::step(const PowderGround& ground, const PowderContact& contact, const RiderBodyTick* body,
                       std::span<const BodyImprint> imprints) {
    if (contact.airborne) {
        airborne_ = true;
        approach_ = contact.velocity;
        last_plough_.reset();
    } else {
        const float snow = contact.radius > 0 ? depth(ground, contact.center) : 0.f;
        if (snow > .015f) {
            // The last airborne velocity is still pre-impact. Removing its
            // tangential component prevents a descent along the slope from
            // turning into a crown. Native vertical coordinates point down.
            if (airborne_) {
                const float impact = -glm::dot(approach_, contact.up);
                if (impact > 1.2f) splash(ground, contact, impact, snow, 1, false);
            }
            const auto delta = last_plough_ ? horizontal(contact.edge - *last_plough_) : glm::vec2(0);
            if (!last_plough_ || glm::dot(delta, delta) > .004f * .004f) {
                const auto [speed, flat] = drive(contact.velocity, contact.up);
                plough(ground, contact, speed, flat, std::min(snow, depth(ground, contact.edge)),
                       finger_share(contact.radius));
                last_plough_ = contact.edge;
            }
        } else last_plough_.reset();
        airborne_ = false;
    }
    drag(ground);
    if (!imprints.empty() || !body_carriers_.empty()) {
        // The body sprays into the board's rings, but from its own stream and
        // its own lumps.
        std::swap(seed_, body_seed_);
        carriers_.swap(body_carriers_);
        for (const auto& part : imprints) strike(ground, part);
        drag(ground);
        carriers_.swap(body_carriers_);
        std::swap(seed_, body_seed_);
    }
    if (flow_observer_) flow_observer_(flow_context_, next_tick_, std::span(deposits_).first(deposited_), body);
    deposited_ = 0;
    ++next_tick_;
}

// A part of the body meets the snow as the donor's ball does (world/ball.mjs):
// a splash on the first touch, then a plough while it drags.
void PowderPlume::strike(const PowderGround& ground, const BodyImprint& part) {
    const auto middle = .5f * (part.to_a + part.to_b);
    const float snow = depth(ground, middle);
    if (snow <= .015f) return;
    if (part.impact > 1.2f) {
        auto along = part.to_b - part.to_a;
        along -= glm::dot(along, part.up) * part.up;
        const float length = glm::length(along);
        // The rounded ends reach half a width beyond the axis; the disc has
        // the footprint's area, as splash expects.
        const float half_length = .5f * length + part.half_width;
        PowderContact lying{.center = middle, .velocity = part.velocity, .up = part.up,
                            .radius = std::sqrt(4 * part.half_width * half_length / std::numbers::pi_v<float>)};
        if (length > 0) lying.deck_half_length = along * (half_length / length);
        splash(ground, lying, part.impact, snow, part_share(part.half_width), true);
    }
    const auto [speed, flat] = drive(part.velocity, part.up);
    const PowderContact dragging{.edge = middle, .up = part.up, .radius = part.half_width};
    plough(ground, dragging, speed, flat, std::min(part.depth, snow), part_share(part.half_width));
}

void PowderPlume::splash(const PowderGround& ground, const PowderContact& contact, float impact, float snow,
                         float size, bool lying) {
    const float radius = .95f * contact.radius;
    const float power = std::min(1.1f, .34f + impact * .13f);
    const float amount = std::min(1.f, .2f + impact * .15f) * std::min(1.f, snow / fresh_depth);
    // Cover the deck's last 100 Hz step, ending at the grounded contact.
    // Lift actual horizontal displacement onto the slope: a vertical fall
    // must not create downhill travel simply because the slope has an angle.
    glm::vec3 sweep(contact.velocity.x * dispatch, 0, contact.velocity.z * dispatch);
    sweep.y = -(contact.up.x * sweep.x + contact.up.z * sweep.z) / contact.up.y;
    const float travel = glm::length(sweep);
    if (travel > 2 * contact.radius) sweep *= (2 * contact.radius) / travel;

    const float board_share = lying ? 1.f : glm::smoothstep(0.f, contact.radius, travel);
    const float half_length = board_share > 0 ? glm::length(contact.deck_half_length) : 0;
    const auto along_deck = half_length > 0 ? contact.deck_half_length / half_length : glm::vec3(0);
    const auto across_deck = glm::cross(contact.up, along_deck);
    // The contact disc and the deck rectangle have the same area.
    const float width_scale = half_length > 0 ? std::numbers::pi_v<float> * contact.radius / (4 * half_length) : 0;
    const auto position_at = [&](glm::vec3 outward, glm::vec3 tangent, float reach, float back) {
        auto radial = outward;
        if (board_share > 0) {
            const auto footprint = half_length > 0 ?
                contact.deck_half_length * (glm::dot(tangent, along_deck) / contact.radius) +
                across_deck * (width_scale * glm::dot(tangent, across_deck)) : tangent;
            radial = glm::mix(outward, footprint, board_share);
        }
        return contact.center + radial * reach - sweep * back;
    };
    const float phase = random() * emission_turn;
    const auto tongue = [phase](float a) {
        return std::max(.12f, .60f + .26f * std::sin(a * 5 + phase) + .20f * std::sin(a * 9 + phase * 3.1f) +
                              .15f * std::sin(a * 17 + phase * 1.7f) + .10f * std::sin(a * 31 + phase * 5.3f));
    };
    const auto ring = [&](int count, bool clump, float speed, float gather, float rise, float spread,
                          float room, float apart) {
        const float driven_speed = speed * power;
        for (int i = 0; i < count; ++i) {
            const float angle = random() * emission_turn;
            const float shade_roll = random(); // The unthinned clump ring still consumes the roll.
            if (apart != 0 && shade_roll < apart * (.5f - .5f * std::cos(angle - sun_angle_))) continue;
            const float kick = random(), rise_a = random(), rise_b = random();
            const glm::vec3 outward(std::cos(angle), 0, std::sin(angle));
            const float from = radius * (.82f + room * (random() + random() - 1));
            const float above = .03f * random();
            // The donor thins the shaded side before drawing a launch, then
            // clips the launch against snow at draw time. Keep both random
            // paths here, but skip flight and terrain height work on bare ground.
            const float luck = .999f * random();
            const auto tangent = on_slope(outward, contact.up);
            auto position = position_at(outward, tangent, from, (i + .5f) / count);
            if (depth(ground, position) <= .004f) continue;
            position.y = height(ground, position) - above;
            const float fast = driven_speed * tongue(angle) * std::pow(kick, gather);
            const float up = rise + spread * (rise_a + rise_b - 1);
            const auto way = tangent * std::cos(up) + contact.up * std::sin(up);
            const Launch launch{position, fast * way, std::uint32_t(next_tick_), luck};
            if (clump) throw_clump(launch);
            else throw_grain(launch);
        }
    };
    // After sun-side thinning, the rider ring buffer has room for both
    // sheets in donor order and the plough wake that follows the landing.
    const float share = grain_share();
    ring(std::lround(46000 * amount * share * size), false, 6.4f, .42f, 1.17f, .16f, .12f, .55f);
    ring(std::lround(22000 * amount * share * size), false, 3.6f, .8f, .95f, .5f, .30f, .75f);
    ring(std::lround(640 * amount * size), true, 4.4f, .55f, 1.12f, .30f, .2f, 0);
    auto center = contact.center - .5f * sweep;
    if (travel > 0) center.y = height(ground, center);
    center.y -= .02f;
    const auto velocity = contact.up * (1.2f * power);
    deposit(center, velocity, radius * 1.4f, 3.4f * power, .15f * amount * size);
    cloud_mesh(center, velocity, radius * 1.4f, 3.4f * power, .15f * amount * size);
    unsigned replaced = 0;
    const int count = std::lround((20 + 76 * amount) * size);
    for (int i = 0; i < count; ++i) {
        const float jitter = random();
        const float angle = phase + (i + .8f * jitter) / count * emission_turn;
        const float up = .62f + .62f * random();
        const float fast = std::min(power * (1.8f + 2.9f * std::pow(random(), 1.3f)), 2.7f / std::cos(up));
        if (std::cos(angle - sun_angle_) < -.35f - .5f * random()) continue;
        const glm::vec3 outside(std::cos(angle), 0, std::sin(angle));
        const auto tangent = on_slope(outside, contact.up);
        auto position = position_at(outside, tangent, radius, jitter);
        position.y = height(ground, position) - .04f;
        const auto way = tangent * std::cos(up) + contact.up * std::sin(up);
        lump(ground, position, way * fast, radius * (.12f + .20f * std::pow(random(), 1.6f)), &replaced);
    }
    // A fast board can fill the carrier list with its wake before touchdown.
    // Keep the new tongues, reclaiming only as many oldest carriers as needed.
    if (replaced) std::rotate(carriers_.begin(), carriers_.begin() + replaced, carriers_.end());
}

void PowderPlume::plough(const PowderGround& ground, const PowderContact& contact, glm::vec3 speed, float fast,
                         float snow, float size) {
    const float radius = contact.radius;
    if (fast < .15f || snow <= .004f) return;
    const float much = std::min(1.6f, snow / radius * 1.8f) * dispatch;
    const auto forward = horizontal(speed) / fast;
    const auto outside = [&](float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        return glm::vec3(forward.x * c - forward.y * s, 0, forward.y * c + forward.x * s);
    };
    const auto spray = [&](float rate, bool clump, float lift) {
        const float expected = rate * much * size * std::min(2.4f, fast);
        const int count = int(expected) + (random() < glm::fract(expected));
        for (int i = 0; i < count; ++i) {
            const auto out = outside((random() - .5f) * 2.7f);
            const float kick = random(), lift_a = random(), lift_b = random();
            const float width = radius * (.72f + .30f * random());
            const float above = .03f * random();
            const float luck = .999f * random();
            auto place = contact.edge + out * width;
            if (depth(ground, place) <= .004f) continue;
            place.y = height(ground, place) - above;
            const float lateral = fast * (.25f + .62f * std::pow(kick, 1.6f));
            const float up = fast * lift * lift_a * (.6f + .8f * lift_b);
            const auto way = .42f * speed + lateral * on_slope(out, contact.up) + (.25f * size + up) * contact.up;
            const Launch launch{place, way, std::uint32_t(next_tick_), luck};
            if (clump) throw_clump(launch);
            else throw_grain(launch);
        }
    };
    spray(15000 * grain_share(), false, .72f);
    spray(radius > .15f ? 260.f : 700.f, true, .55f);
    if (radius <= .15f) return;
    for (float chance = fast * much * 56; chance > 0; --chance) {
        if (random() > chance) continue;
        const float side = random() < .5f ? -1.f : 1.f;
        const auto outside_edge = outside(side * (.55f + .75f * random()));
        const float out = fast * (.18f + .42f * random());
        auto place = contact.edge + outside_edge * radius;
        place.y = height(ground, place) - .03f;
        const auto way = .4f * speed + out * on_slope(outside_edge, contact.up) +
                         fast * (.14f + .66f * std::pow(random(), 1.6f)) * contact.up;
        lump(ground, place, way, radius * (.18f + .24f * random()));
    }
}

void PowderPlume::throw_grain(const Launch& launch) {
    admit(grains_, next_grain_, grain_capacity_, launch);
    ++grains_launched_;
}

void PowderPlume::throw_clump(const Launch& launch) {
    admit(clumps_, next_clump_, clump_capacity_, launch);
    ++clumps_launched_;
}

void PowderPlume::deposit(glm::vec3 position, glm::vec3 velocity, float radius, float out, float amount) {
    if (flow_observer_) deposits_[deposited_++] = {position, velocity, radius, out, amount};
}

void PowderPlume::cloud_mesh(glm::vec3 position, glm::vec3 velocity, float radius, float out, float amount) {
    // The native mesh fallback uses the existing soft particle image; it is
    // not the demo's volumetric fluid. Integrate carrier density before splatting.
    const Launch launch{position, velocity, std::uint32_t(next_tick_), 0};
    admit(mist_, next_mist_, max_mist, Puff{launch, radius, amount, out});
}

void PowderPlume::lump(const PowderGround& ground, glm::vec3 position, glm::vec3 velocity, float size,
                       unsigned* replaced) {
    const bool full = carriers_.size() == max_carriers;
    if ((full && !replaced) || depth(ground, position) <= .004f) return;
    const Carrier carrier{position, velocity, size, 1, 0};
    if (full) carriers_[(*replaced)++] = carrier;
    else carriers_.push_back(carrier);
}

void PowderPlume::drag(const PowderGround& ground) {
    auto keep = carriers_.begin();
    for (auto next = carriers_.begin(); next != carriers_.end(); ++next) {
        auto& lump = *next;
        const float fast = glm::length(lump.velocity);
        lump.velocity *= std::exp(-dispatch * (.5f + .12f * fast));
        lump.velocity.y += gravity * dispatch;
        lump.position += lump.velocity * dispatch;
        lump.left -= dispatch * (1.f + 1.2f * random());
        if (lump.position.y > height(ground, lump.position) + .02f) lump.left = 0;
        if (lump.left <= 0) continue;
        const float density = dispatch * 21 * std::pow(lump.left, 1.4f) * std::min(1.f, .2f + fast * .22f);
        const float size = lump.size * (1.7f - .8f * lump.left);
        const auto velocity = lump.velocity * .62f;
        deposit(lump.position, velocity, size, .35f, density);
        lump.gathered += density;
        if (next_tick_ % 5 == 0) {
            cloud_mesh(lump.position, velocity, size, .35f, lump.gathered);
            lump.gathered = 0;
        }
        if (keep != next) *keep = lump;
        ++keep;
    }
    carriers_.erase(keep, carriers_.end());
}

std::array<std::span<const PowderPlume::Launch>, 2> PowderPlume::visible_grain_ranges() const {
    if (grains_.empty()) return {};
    // Grain life is less than 4.5 seconds. At age zero it has no exposure yet.
    constexpr std::size_t oldest_age = 449;
    const std::size_t newest = now(), first = newest > oldest_age ? newest - oldest_age : 0;
    const auto trim = [&](std::span<const Launch> range) -> std::span<const Launch> {
        const auto start = std::ranges::lower_bound(range, first, {}, &Launch::tick);
        return {start, std::ranges::lower_bound(start, range.end(), newest, {}, &Launch::tick)};
    };
    // Only the write cursor can split the launch ticks into two sorted ranges.
    const std::span<const Launch> grains = grains_;
    const auto split = grains.size() == grain_capacity_ && next_grain_ ? next_grain_ : grains.size();
    return {trim(grains.first(split)), trim(grains.subspan(split))};
}

std::optional<PowderPlume::Shape> PowderPlume::sample(const Puff& puff, const PowderGround& visible_surface) const {
    constexpr float life = 2.8f, heavy = .35f, fall = .16f;
    const float elapsed = float(next_tick_ - 1 - puff.launch.tick) * dispatch;
    if (elapsed <= 0 || elapsed >= life) return {};
    const float slowed = -heavy * std::expm1(-elapsed / heavy);
    const float drift = elapsed - slowed;
    auto p = puff.launch.position + puff.launch.velocity * slowed + wind_ * drift;
    p.y += fall * drift;
    const float above = height(visible_surface, p) - p.y;
    const float radius = puff.radius * (1 + 1.5f * elapsed) + puff.out * slowed;
    if (above < -.25f * radius) return {};
    const float fade = 1 - glm::smoothstep(life * .55f, life, elapsed);
    return Shape{p, radius, std::min(.3f, 1.3f * puff.opacity) * fade * std::exp(-elapsed * 1.6f)};
}
} // namespace boarder
