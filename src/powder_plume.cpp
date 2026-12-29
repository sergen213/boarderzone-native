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
constexpr float turn = 2 * std::numbers::pi_v<float>;
constexpr float emission_turn = 6.283f;
constexpr float fresh_depth = .165f;
constexpr float clump_step = .085f;
constexpr int clump_steps = 18;

glm::vec2 horizontal(glm::vec3 position) { return {position.x, position.z}; }
float height(const PowderGround& ground, glm::vec3 place) { return ground.height(ground.context, horizontal(place)); }
float depth(const PowderGround& ground, glm::vec3 place) { return ground.depth(ground.context, horizontal(place)); }

glm::vec3 on_slope(glm::vec3 along, glm::vec3 normal) {
    return glm::normalize(along - glm::dot(along, normal) * normal);
}

glm::vec3 clump_at(const PowderPlume::Launch& launch, float flight) {
    auto p = launch.position + .94f * flight * launch.velocity;
    p.y += .5f * gravity * flight * flight;
    return p;
}
float clump_radius(const PowderPlume::Launch& launch) {
    const float size = .0018f + .020f * std::pow(glm::fract(launch.luck * 17.3f), 6.f);
    return launch.velocity.y > 0 ? 1.9f * size : size;
}

struct ClumpLanding {
    float time = -1.f;
    glm::vec3 place{};
    bool stays_on_snow = false;
};

ClumpLanding clump_landing(const PowderGround& ground, const PowderPlume::Launch& launch, float elapsed) {
    float low = 0;
    for (int i = 1; i <= clump_steps; ++i) {
        float high = i * clump_step;
        auto place = clump_at(launch, high);
        // On uneven ground a rising piece can still hit an upslope bank.
        if (place.y > height(ground, place)) {
            for (int j = 0; j < 5; ++j) {
                const float mid = (low + high) * .5f;
                const auto p = clump_at(launch, mid);
                if (p.y > height(ground, p)) high = mid;
                else low = mid;
            }
            if (high > elapsed) return {.time = high};
            place = clump_at(launch, high);
            place.y = height(ground, place);
            return {high, place, depth(ground, place) > .004f};
        }
        // Probe the bracket containing the draw age, but not later ones.
        if (high >= elapsed) break;
        low = high;
    }
    return {};
}

bool clump_path_may_displace(const PowderGround& ground, const PowderPlume::Launch& launch) {
    return !ground.may_displace ||
           ground.may_displace(ground.context, horizontal(launch.position),
                               horizontal(clump_at(launch, clump_steps * clump_step)));
}

std::uint32_t scramble(std::uint32_t x) {
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return x ^ (x >> 16);
}

const std::array<glm::vec2, 1024>& wave_directions() {
    // Upstream gradient noise. Quantize the directions into a small table
    // instead of running eight trigonometric functions per CPU noise sample.
    static const auto gradients = [] {
        std::array<glm::vec2, 1024> table{};
        for (unsigned i = 0; i < table.size(); ++i) {
            const float angle = i * (turn / table.size());
            table[i] = {std::cos(angle), std::sin(angle)};
        }
        return table;
    }();
    return gradients;
}

struct WaveCell {
    std::uint64_t key;
    std::array<glm::vec2, 4> gradients;
    bool occupied;
};
using WaveCache = std::array<WaveCell, 512>;

float wave(WaveCache& cache, glm::vec2 p) {
    // This lattice already uses integer cells. Convert once, correcting
    // truncation on the negative side before recovering the fraction.
    const glm::ivec2 truncated(p);
    const auto lattice = truncated - glm::ivec2(glm::greaterThan(glm::vec2(truncated), p));
    const auto base = glm::uvec2(lattice);
    const std::uint64_t key = (std::uint64_t(base.y) << 32) | base.x;
    auto& cell = cache[(base.x + 13u * base.y) % cache.size()];
    if (!cell.occupied || cell.key != key) {
        constexpr std::uint32_t salt = 0x9e3779b9u;
        const auto& directions = wave_directions();
        for (unsigned y = 0; y < 2; ++y) {
            const auto row = scramble(base.y + y + salt);
            for (unsigned x = 0; x < 2; ++x) {
                const auto seed = scramble(base.x + x + row);
                cell.gradients[y * 2 + x] = directions[scramble(seed + salt) >> 22];
            }
        }
        cell.key = key;
        cell.occupied = true;
    }
    const auto f = p - glm::vec2(lattice);
    const auto fade = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    float corner[4];
    for (int i = 0; i < 4; ++i)
        corner[i] = glm::dot(cell.gradients[i], f - glm::vec2(i & 1, i >> 1));
    return 1.5f * glm::mix(glm::mix(corner[0], corner[1], fade.x), glm::mix(corner[2], corner[3], fade.x), fade.y);
}

glm::vec3 swirl(WaveCache& cache, glm::vec3 p, float age) {
    return {wave(cache, glm::vec2(p.z, -p.y) * .9f + glm::vec2(age * .23f, 7)),
            -.6f * wave(cache, glm::vec2(p.x, p.z) * .8f + glm::vec2(age * .19f, 31)),
            wave(cache, glm::vec2(p.x, -p.y) * .9f + glm::vec2(age * .21f, 57))};
}

template<class T>
void admit(std::vector<T>& pieces, unsigned& next, unsigned limit, const T& piece) {
    if (pieces.size() == limit) pieces[next] = piece;
    else pieces.push_back(piece);
    if (++next == limit) next = 0;
}

void throw_grain(std::vector<PowderPlume::Puff>& grains, unsigned& next, unsigned capacity,
                 const PowderPlume::Launch& launch) {
    const float radius = .0009f + .0022f * std::pow(glm::fract(launch.luck * 91.7f), 5.f);
    admit(grains, next, capacity, PowderPlume::Puff{launch, radius, .35f, 0, true});
}
} // namespace

PowderPlume::PowderPlume(float wind, glm::vec3 toward_sun, Detail detail)
    : wind_(.93f * wind, 0, .37f * wind), sun_angle_(std::atan2(toward_sun.z, toward_sun.x)),
      grain_capacity_(detail == Detail::rider ? 140000 : 3072), clump_capacity_(detail == Detail::rider ? 6000 : 1024) {
    clumps_.reserve(clump_capacity_);
    grains_.reserve(grain_capacity_);
    mist_.reserve(max_mist);
    carriers_.reserve(max_carriers);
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
    deposited_ = next_tick_ = next_clump_ = next_grain_ = next_mist_ = 0;
    seed_ = 3;
    if (flow_observer_) flow_observer_(flow_context_, flow_reset, {});
}

void PowderPlume::set_flow_observer(void* context, FlowObserver observer) {
    flow_context_ = context;
    flow_observer_ = observer;
    if (flow_observer_) flow_observer_(flow_context_, flow_reset, {});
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

void PowderPlume::step(const PowderGround& ground, const PowderContact& contact) {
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
                if (impact > 1.2f) splash(ground, contact, impact, snow);
            }
            const auto delta = last_plough_ ? horizontal(contact.edge - *last_plough_) : glm::vec2(0);
            if (!last_plough_ || glm::dot(delta, delta) > .004f * .004f) {
                auto speed = contact.velocity - glm::dot(contact.velocity, contact.up) * contact.up;
                // A board can travel much faster than the ball. Keep the
                // ejecta in the demo's 8 m/s drive range rather than outpacing the rider.
                float flat = glm::length(horizontal(speed));
                if (flat > 8.f) {
                    speed *= 8.f / flat;
                    flat = glm::length(horizontal(speed));
                }
                plough(ground, contact, speed, flat, std::min(snow, depth(ground, contact.edge)));
                last_plough_ = contact.edge;
            }
        } else last_plough_.reset();
        airborne_ = false;
    }
    drag(ground);
    if (flow_observer_) flow_observer_(flow_context_, next_tick_, std::span(deposits_).first(deposited_));
    deposited_ = 0;
    ++next_tick_;
}

void PowderPlume::splash(const PowderGround& ground, const PowderContact& contact, float impact, float snow) {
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

    const float board_share = glm::smoothstep(0.f, contact.radius, travel);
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
            const Launch launch{position, fast * way, next_tick_, luck};
            if (clump) throw_clump(ground, launch);
            else throw_grain(grains_, next_grain_, grain_capacity_, launch);
        }
    };
    // After sun-side thinning, the rider ring buffer has room for both
    // sheets in donor order and the plough wake that follows the landing.
    const float share = grain_share();
    ring(std::lround(46000 * amount * share), false, 6.4f, .42f, 1.17f, .16f, .12f, .55f);
    ring(std::lround(22000 * amount * share), false, 3.6f, .8f, .95f, .5f, .30f, .75f);
    ring(std::lround(640 * amount), true, 4.4f, .55f, 1.12f, .30f, .2f, 0);
    auto center = contact.center - .5f * sweep;
    if (travel > 0) center.y = height(ground, center);
    center.y -= .02f;
    const auto velocity = contact.up * (1.2f * power);
    deposit(center, velocity, radius * 1.4f, 3.4f * power, .15f * amount);
    cloud_mesh(center, velocity, radius * 1.4f, 3.4f * power, .15f * amount);
    unsigned replaced = 0;
    const int count = std::lround(20 + 76 * amount);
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
                         float snow) {
    const float radius = contact.radius;
    if (fast < .15f || snow <= .004f) return;
    const float small = std::min(1.f, 3 * radius * radius / (.30f * .30f));
    const float much = std::min(1.6f, snow / radius * 1.8f) * dispatch;
    const auto forward = horizontal(speed) / fast;
    const auto outside = [&](float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        return glm::vec3(forward.x * c - forward.y * s, 0, forward.y * c + forward.x * s);
    };
    const auto spray = [&](float rate, bool clump, float lift) {
        const float expected = rate * much * small * std::min(2.4f, fast);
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
            const auto way = .42f * speed + lateral * on_slope(out, contact.up) + (.25f * small + up) * contact.up;
            const Launch launch{place, way, next_tick_, luck};
            if (clump) throw_clump(ground, launch);
            else throw_grain(grains_, next_grain_, grain_capacity_, launch);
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

void PowderPlume::throw_clump(const PowderGround& ground, const Launch& launch) {
    const auto landing = clump_landing(ground, launch, clump_steps * clump_step);
    admit(clumps_, next_clump_, clump_capacity_, Clump{launch, landing.time, landing.place, landing.stays_on_snow});
}

void PowderPlume::deposit(glm::vec3 position, glm::vec3 velocity, float radius, float out, float amount) {
    if (flow_observer_) deposits_[deposited_++] = {position, velocity, radius, out, amount};
}

void PowderPlume::cloud_mesh(glm::vec3 position, glm::vec3 velocity, float radius, float out, float amount) {
    // The native mesh fallback uses the existing soft particle image; it is
    // not the demo's volumetric fluid. Integrate carrier density before splatting.
    const Launch launch{position, velocity, next_tick_, 0};
    admit(mist_, next_mist_, max_mist, Puff{launch, radius, amount, out, false});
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

std::array<std::span<const PowderPlume::Puff>, 2> PowderPlume::visible_grain_ranges() const {
    if (grains_.empty()) return {};
    // Grain life is less than 4.5 seconds. At age zero it has no exposure yet.
    constexpr std::size_t oldest_age = 449;
    const std::size_t now = next_tick_ - 1, first = now > oldest_age ? now - oldest_age : 0;
    const auto tick = [](const Puff& puff) { return puff.launch.tick; };
    const auto trim = [&](std::span<const Puff> range) -> std::span<const Puff> {
        const auto start = std::ranges::lower_bound(range, first, {}, tick);
        return {start, std::ranges::lower_bound(start, range.end(), now, {}, tick)};
    };
    // Only the write cursor can split the launch ticks into two sorted ranges.
    const std::span<const Puff> grains = grains_;
    const auto split = grains.size() == grain_capacity_ && next_grain_ ? next_grain_ : grains.size();
    return {trim(grains.first(split)), trim(grains.subspan(split))};
}

float PowderPlume::age(const Launch& launch) const { return float(next_tick_ - 1 - launch.tick) * dispatch; }

std::optional<PowderPlume::Shape> PowderPlume::sample(const Clump& clump, float refill_rate,
                                                     std::optional<glm::vec3> eye,
                                                     const PowderGround* visible_surface) const {
    const float elapsed = age(clump.launch);
    if (elapsed <= 0 || elapsed > 240.f) return {};
    // Wobble stores the fallen snow at launch in whole millimetres. The
    // run's constant weather lets us recover that baseline from its tick.
    const double refill_per_tick = refill_rate / 100.;
    const double fallen_at_launch = clump.launch.tick * refill_per_tick;
    const double fallen_now = (next_tick_ - 1) * refill_per_tick;
    const float buried = static_cast<float>(fallen_now - std::floor(1000. * fallen_at_launch) / 1000.);
    float radius = clump_radius(clump.launch);
    if (buried > 2 * radius) return {};
    // Like the donor's clump vertex shader, sample the current snow surface
    // where it differs. Do not change the cached ride-terrain intersection.
    const auto landing = visible_surface && clump_path_may_displace(*visible_surface, clump.launch)
        ? clump_landing(*visible_surface, clump.launch, elapsed)
        : ClumpLanding{clump.touchdown, clump.settled, clump.stays_on_snow};
    const bool settled = landing.time > 0 && elapsed >= landing.time;
    if ((landing.time < 0 && elapsed > 1.5f) || (settled && !landing.stays_on_snow)) return {};

    const float fly = settled ? landing.time : elapsed;
    auto p = !settled || eye ? clump_at(clump.launch, fly) : landing.place;
    if (eye) {
        radius *= glm::smoothstep(.2f, 2.f, glm::distance(*eye, p));
        if (buried > 2 * radius) return {};
    }
    if (settled) {
        p = landing.place;
        p.y += .15f * radius + buried;
    }
    const float luck = clump.launch.luck;
    const float spin = fly * (6 + 16 * glm::fract(luck * 3.1f)) + luck * 40;
    const float flying = settled ? 1.f - glm::smoothstep(0.f, .1f, elapsed - landing.time) : 1.f;
    return Shape{.center = p, .radius = radius, .opacity = 1, .spin = spin, .settled = settled, .flying = flying};
}

std::optional<PowderPlume::Shape> PowderPlume::sample(const Puff& puff, const PowderGround& visible_surface) const {
    const float elapsed = age(puff.launch), luck = puff.launch.luck;
    if (elapsed <= 0) return {};
    const float life = puff.grain ? 1.1f + 3.4f * luck * luck : 2.8f;
    if (elapsed >= life) return {};
    const float heavy = puff.grain ? .20f + .42f * std::pow(glm::fract(luck * 7.31f), 2.f) : .35f;
    const float fall = puff.grain ? .30f + 1.7f * heavy : .16f;
    const float sail = puff.grain ? .95f - 1.1f * heavy : 1.f;
    const float slowed = -heavy * std::expm1(-elapsed / heavy);
    const float drift = elapsed - slowed;
    auto p = puff.launch.position + puff.launch.velocity * slowed + wind_ * (sail * drift);
    p.y += fall * drift;
    if (puff.grain && elapsed > .05f) {
        // Nearby grains reuse the same lattice corners. Cache only their
        // gradients; the full fractional coordinates still drive each pose.
        // Per-thread storage also leaves concurrent const sampling independent.
        static thread_local WaveCache cache{};
        const float loose = glm::smoothstep(.05f, 1.4f, elapsed);
        p += loose * (.24f * swirl(cache, puff.launch.position * 1.3f + puff.launch.velocity * .35f +
                                  glm::vec3(luck * 2, -luck * 2, luck * 2), elapsed) +
                      .05f * swirl(cache, puff.launch.position * 5.f + puff.launch.velocity * 1.6f +
                                  glm::vec3(luck * 9, -luck * 9, luck * 9), elapsed * 2));
    }
    const float above = height(visible_surface, p) - p.y;
    const float radius = puff.grain ? puff.radius : puff.radius * (1 + 1.5f * elapsed) + puff.out * slowed;
    if (above < (puff.grain ? 0.f : -.25f * radius)) return {};
    const float fade = 1 - glm::smoothstep(life * .55f, life, elapsed);
    const float alpha = puff.grain ? puff.opacity * fade * glm::smoothstep(0.f, .02f, above) *
                                        (.16f + 1.9f * std::pow(glm::fract(luck * 57.31f), 4.f)) :
                                   std::min(.3f, 1.3f * puff.opacity) * fade * std::exp(-elapsed * 1.6f);
    Shape shape{p, radius, alpha};
    if (puff.grain) {
        // Wobble projects both ends of the exposure. Integrate drag over
        // that interval; the shader uses the same swirl at both ends.
        constexpr float shutter = 1.f / 90.f;
        const float duration = std::min(elapsed, shutter);
        const float previous = elapsed > shutter ? -heavy * std::expm1((shutter - elapsed) / heavy) : 0.f;
        const float travel = slowed - previous;
        const glm::vec3 flow = wind_ * sail + glm::vec3(0, fall, 0);
        shape.streak = puff.launch.velocity * travel + flow * (duration - travel);
        if (glm::fract(luck * 13.7f) >= .72f) {
            const float clock = float(next_tick_ - 1) * dispatch;
            const float sparkle = std::abs(std::sin(clock * (4 + 9 * luck) + luck * 60));
            shape.light_gain += 9 * std::pow(sparkle, 24.f);
        }
    }
    return shape;
}
} // namespace boarder
