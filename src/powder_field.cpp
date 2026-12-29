#include "powder_field.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace boarder {
namespace {
constexpr int side = static_cast<int>(PowderField::size);
constexpr float cell_width = PowderField::extent / side;
constexpr float height_limit = .20f;
constexpr double retirement_ticks = 1000.;
constexpr glm::vec2 breeze(.93f, .37f); // Wobble FX wind in the horizontal XZ plane.

float smooth(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

bool finite(glm::vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

float bounded(float value, float min, float max) {
    return std::isnan(value) ? 0.f : std::clamp(value, min, max);
}

// Integer terrain-space noise, independent of the camera, tick and game RNG.
std::uint32_t scramble(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

float grain(std::uint32_t x, std::uint32_t z) {
    return static_cast<float>(scramble(x + scramble(z + 0x9e3779b9u)) >> 8) * (1.f / 8388608.f) - 1.f;
}

float patch(std::uint32_t x, std::uint32_t z) {
    const auto ix = x / 4, iz = z / 4;
    const float fx = smooth(0, 4, static_cast<float>(x % 4));
    const float fz = smooth(0, 4, static_cast<float>(z % 4));
    return std::lerp(std::lerp(grain(ix, iz), grain(ix + 1, iz), fx),
                     std::lerp(grain(ix, iz + 1), grain(ix + 1, iz + 1), fx), fz);
}

std::uint32_t world_cell(float origin) {
    return static_cast<std::uint32_t>(std::llround(std::remainder(origin / double(cell_width), 4294967296.))) + 0x80000000u;
}

int clipped_cell(float x) { return static_cast<int>(std::clamp(x / cell_width, 0.f, float(side - 1))); }

std::uint8_t unorm(float x) { return static_cast<std::uint8_t>(255.f * std::clamp(x, 0.f, 1.f) + .5f); }

bool same_point(glm::vec2 a, glm::vec2 b) {
    return std::bit_cast<std::uint32_t>(a.x) == std::bit_cast<std::uint32_t>(b.x) &&
           std::bit_cast<std::uint32_t>(a.y) == std::bit_cast<std::uint32_t>(b.y);
}

bool same_stroke(const SnowStroke& a, const SnowStroke& b) {
    const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    return same_point(a.from, b.from) && same_point(a.to, b.to) &&
           bits(a.half_width) == bits(b.half_width) && bits(a.pressure) == bits(b.pressure) &&
           bits(a.edge) == bits(b.edge) && bits(a.impact) == bits(b.impact) &&
           std::bit_cast<std::uint64_t>(a.tick) == std::bit_cast<std::uint64_t>(b.tick);
}
} // namespace

float powder_refill_rate(float wind, float snowfall) {
    // dxu/wobble-fx (MIT), 23a6b012, snow/docs/lab.mjs, normal refill speed.
    return .004f * (.35f + bounded(snowfall, 0.f, 3.f) + .12f * std::abs(bounded(wind, -40.f, 40.f)));
}

PowderField::PowderField() {
    for (unsigned cell = 0; cell < size * size; ++cell) rgba_[cell * 4] = 128;
}

void PowderField::clear_pixels() {
    if (!active_) return;
    for (auto i : touched_) {
        rgba_[i * 4] = 128;
        rgba_[i * 4 + 1] = rgba_[i * 4 + 2] = rgba_[i * 4 + 3] = 0;
    }
}

void PowderField::discard_raster() {
    clear_pixels();
    for (auto i : touched_) contacts_[i] = {};
    touched_.clear();
    previous_strokes_.clear();
    rasterized_ = 0;
}

void PowderField::clear(glm::vec2 low, double tick, float wind, float snowfall) {
    const float rate = powder_refill_rate(wind, snowfall), direction = wind < 0 ? -1.f : 1.f;
    const bool located = finite(low);
    const auto world_x = located ? world_cell(low.x) : 0, world_z = located ? world_cell(low.y) : 0;
    if (!same_point(low, low_) || world_x != world_x_ || world_z != world_z_ || rate != rate_ || direction != wind_) {
        discard_raster();
        rate_ = rate;
        wind_ = direction;
    } else {
        clear_pixels();
        if (rasterized_ && *rasterized_ != 0) {
            strokes_.resize(*rasterized_);
            previous_strokes_.swap(strokes_);
            rasterized_.reset();
        }
    }
    strokes_.clear();
    sorted_ = true;
    low_ = low;
    world_x_ = world_x;
    world_z_ = world_z;
    tick_ = tick;
    bounds_ = glm::vec4(0);
    active_ = 0;
    dirty_ = false;
}

float PowderField::shelter(std::uint16_t cell, float rise) const {
    // tracks.mjs samples five linearly filtered heights along the upwind ray.
    const glm::vec2 here(cell % side, cell / side);
    const auto upwind = breeze * (-wind_ * (.035f / cell_width));
    float lip = rise;
    for (int step = 1; step <= 5; ++step) {
        const auto from = here + upwind * static_cast<float>(step);
        const float x = std::clamp(from.x, 0.f, float(side - 1));
        const float z = std::clamp(from.y, 0.f, float(side - 1));
        const int x0 = static_cast<int>(x), x1 = std::min(x0 + 1, side - 1);
        const int z0 = static_cast<int>(z), z1 = std::min(z0 + 1, side - 1);
        const float a = std::lerp(contacts_[z0 * side + x0].snow.rise, contacts_[z0 * side + x1].snow.rise, x - x0);
        const float b = std::lerp(contacts_[z1 * side + x0].snow.rise, contacts_[z1 * side + x1].snow.rise, x - x0);
        lip = std::max(lip, std::lerp(a, b, z - z0));
    }
    return lip - rise;
}

PowderField::Snow PowderField::aged(Snow snow, float seconds, std::uint16_t cell) const {
    if (seconds <= 0.f || (snow.rise == 0.f && snow.pack == 0.f && snow.loose == 0.f)) return snow;
    const float amount = rate_ * seconds;
    if (snow.rise < 0.f) {
        const float here = contacts_[cell].coarse;
        const float fill = (.35f + 5.f * smooth(0.f, .09f, shelter(cell, snow.rise))) * (1.f + .6f * here);
        snow.rise = std::min(0.f, snow.rise + .085f * amount * fill);
    } else if (snow.rise > 0.f) {
        snow.rise *= std::exp(-.55f * amount);
    }
    snow.pack = std::max(0.f, snow.pack - 1.4f * amount);
    snow.loose = std::max(0.f, snow.loose - 1.5f * amount);
    const float life = 1.f - smooth(static_cast<float>((max_age_ticks - retirement_ticks) * .01),
                                   static_cast<float>(max_age_ticks * .01), seconds);
    return {snow.rise * life, snow.pack * life, snow.loose * life};
}

void PowderField::press(const SnowStroke& stroke) {
    if (!finite(stroke.from) || !finite(stroke.to) || !finite(low_) || !std::isfinite(stroke.tick) ||
        !std::isfinite(tick_) || stroke.tick <= tick_ - max_age_ticks || !(stroke.half_width > 0.f)) return;
    const glm::vec2 direction = stroke.to - stroke.from;
    if (direction.x * direction.x + direction.y * direction.y > extent * extent)
        return; // A discontinuity must not cut across a tile.
    if (stroke.tick > tick_) {
        tick_ = stroke.tick;
        dirty_ |= !strokes_.empty();
    }
    const float pressure = bounded(stroke.pressure, 0.f, 1.f), impact = bounded(stroke.impact, 0.f, 1.f);
    if (pressure == 0.f && impact == 0.f) return;
    const float width = bounded(stroke.half_width, cell_width, .75f) * (1.f + .45f * impact);
    const glm::vec2 a = stroke.from - low_, b = stroke.to - low_;
    const float room = width * 1.18f * 4.3f + .3f; // Broken rim tail plus a settling halo.
    if (std::min(a.x, b.x) > extent + room || std::min(a.y, b.y) > extent + room ||
        std::max(a.x, b.x) < -room || std::max(a.y, b.y) < -room) return;
    sorted_ &= strokes_.empty() || strokes_.back().tick <= stroke.tick;
    strokes_.push_back({a, b, width, pressure, bounded(stroke.edge, -1.f, 1.f), impact, stroke.tick});
    dirty_ = true;
}

void PowderField::rasterize(const SnowStroke& stroke) {
    const auto a = stroke.from, b = stroke.to;
    const glm::vec2 direction = b - a;
    const float length2 = direction.x * direction.x + direction.y * direction.y;
    const float inverse_length2 = length2 > 1e-8f ? 1.f / length2 : 0.f;
    const float length = std::sqrt(length2);
    const glm::vec2 left = inverse_length2 != 0.f
        ? glm::vec2(-direction.y, direction.x) / length : glm::vec2(0);
    const float width = stroke.half_width;
    const float deep = std::min(height_limit, .13f * stroke.pressure + .095f * stroke.impact);
    // Like the ball's first contact, a landing presses down without travelling
    // through snow. The span is the length of the deck being planted, not travel.
    const float travel = stroke.impact > 0.f ? 0.f : length;
    const float dropped = .20f * stroke.impact;
    const float room = width * 1.18f * 4.3f + .3f;
    const int z0 = clipped_cell(std::min(a.y, b.y) - room), z1 = clipped_cell(std::max(a.y, b.y) + room);
    for (int z = z0; z <= z1; ++z) {
        const float dz = (z + .5f) * cell_width - a.y;
        float begin = 0.f, end = 1.f;
        if (direction.y != 0.f) {
            begin = std::clamp((dz - std::copysign(room, direction.y)) / direction.y, 0.f, 1.f);
            end = std::clamp((dz + std::copysign(room, direction.y)) / direction.y, 0.f, 1.f);
        }
        const float xa = a.x + begin * direction.x, xb = a.x + end * direction.x;
        const int x0 = clipped_cell(std::min(xa, xb) - room), x1 = clipped_cell(std::max(xa, xb) + room);
        for (int x = x0; x <= x1; ++x) {
            const float dx = (x + .5f) * cell_width - a.x;
            const float projection = (dx * direction.x + dz * direction.y) * inverse_length2;
            const float along = std::clamp(projection, 0.f, 1.f);
            const glm::vec2 offset(dx - along * direction.x, dz - along * direction.y);
            const float radius2 = offset.x * offset.x + offset.y * offset.y;
            if (radius2 > room * room) continue;
            const float radius = std::sqrt(radius2);
            const float lateral = dx * left.x + dz * left.y;
            const float heel_to_toe = lateral == 0.f ? 0.f : (lateral > 0.f ? stroke.edge : -stroke.edge);
            const float mouth = width * (1.f + .18f * heel_to_toe);
            const float local_depth = std::min(height_limit, deep * (1.f + .45f * heel_to_toe));
            const auto cell = static_cast<std::uint16_t>(z * side + x);
            auto& contact = contacts_[cell];
            if (!contact.used) {
                contact.used = true;
                contact.coarse = patch(world_x_ + x, world_z_ + z);
                contact.grains = grain(world_x_ + x, world_z_ + z);
                touched_.push_back(cell);
            }
            const float rough = .028f * (.72f * contact.coarse + .28f * contact.grains);
            const float d = std::max(0.f, radius + rough * smooth(.45f, .95f, radius / mouth));
            const float outward = (d - mouth * .96f) / (.012f + mouth * .54f);
            if (outward >= 6.f) continue;
            const auto old = aged(contact.snow, static_cast<float>((stroke.tick - contact.tick) * .01), cell);
            Snow pressed = old;
            if (d < mouth) {
                const float u = d / mouth;
                // The demo's rounded ball underside, broadened into the board's flatter bed.
                const float floor = -local_depth * std::min(1.f, 1.1f * std::sqrt(std::max(0.f, 1.f - u * u)));
                if (floor < old.rise) {
                    pressed.rise = floor;
                    pressed.pack = std::max(old.pack, .35f * smooth(0.f, .06f, old.rise - floor));
                    pressed.loose *= .82f;
                }
            } else if (local_depth > .002f) {
                // tracks.mjs: each pass pushes loose snow onto the existing
                // surface, including an earlier rut. Integrate the swept length
                // inside one mouth diameter so splitting a pass adds no mass.
                const auto pile = [](float t) {
                    return t * std::exp(1.f - t) * (1.f - smooth(4.f, 6.f, t));
                };
                float pushed = dropped > 0.f ? .26f * dropped * pile(outward) : 0.f;
                if (travel > 0.f && std::abs(lateral) + rough >= mouth) {
                    const float along_m = projection * travel;
                    const float moved = std::min(travel, along_m + mouth) - std::max(0.f, along_m - mouth);
                    if (moved > 0.f) {
                        const float side = (std::abs(lateral) + rough - mouth * .96f) / (.012f + mouth * .54f);
                        pushed += .17f * local_depth * (1.f + .55f * heel_to_toe) * moved / (2.f * mouth) * pile(side);
                    }
                }
                if (pushed == 0.f) continue;
                const float ragged = .22f + .98f * smooth(-.5f, .6f, contact.coarse) + .42f * std::max(0.f, contact.grains);
                const float deposit = pushed * ragged;
                pressed.rise = std::min(height_limit, old.rise + deposit);
                pressed.loose = std::min(1.f, old.loose + deposit * 40.f);
            }
            if (pressed.rise != old.rise || pressed.pack != old.pack || pressed.loose != old.loose) {
                contact.snow = pressed;
                contact.tick = stroke.tick;
            }
        }
    }
}

void PowderField::slump() {
    constexpr int offsets[8][2]{{1,0}, {-1,0}, {0,1}, {0,-1}, {1,1}, {-1,1}, {1,-1}, {-1,-1}};
    // Tracks.step does three repose sweeps at 60 Hz for 1.1 s. Run its first
    // sweeps at the same rate and stop once the remaining slip is sub-texel.
    constexpr int max_sweeps = 12;
    for (int pass = 0; pass < max_sweeps; ++pass) {
        bool sliding = false;
        for (auto i : touched_) {
            auto& here = samples_[i];
            if (here.snow.rise == 0.f) continue;
            const int x = i % side, z = i / side;
            for (const auto& offset : offsets) {
                const int nx = x + offset[0], nz = z + offset[1];
                if (nx < 0 || nx >= side || nz < 0 || nz >= side) continue;
                const int j = nz * side + nx;
                if (!contacts_[j].used) continue;
                auto& there = samples_[j];
                if (j < i && there.snow.rise != 0.f) continue;
                const float drop = there.snow.rise - here.snow.rise;
                const float gap = cell_width * (offset[0] && offset[1] ? 1.41421356f : 1.f);
                if (std::abs(drop) <= .72f * gap) continue;
                const float age = std::clamp(std::max(here.settle, there.settle) - pass, 0.f, 1.f);
                if (age == 0.f) continue;
                const float firm = std::max(here.snow.pack, there.snow.pack);
                const float loose = smooth(.15f, .7f, std::max(here.snow.loose, there.snow.loose)) * (1.f - firm);
                const float holds = std::lerp(.8f, 1.35f, smooth(-.4f, .4f,
                    .5f * (contacts_[i].coarse + contacts_[j].coarse)));
                const float limit = std::lerp(holds + 2.2f * firm * firm, .72f, loose) * gap;
                const float transfer = std::copysign(std::max(0.f, std::abs(drop) - limit) * (.12f * age), drop);
                here.gain += transfer;
                there.gain -= transfer;
                sliding |= std::abs(transfer) > .0002f;
            }
        }
        for (auto i : touched_) {
            auto& here = samples_[i];
            here.snow.rise += here.gain;
            here.snow.loose = std::min(1.f, here.snow.loose + std::abs(here.gain) * 90.f);
            here.gain = 0.f;
        }
        if (!sliding) break;
    }
}

void PowderField::spread_refill() {
    // Wobble FX relaxes the height toward a three-texel ring as it buries.
    // The diagonal taps use the nearest texel instead of bilinear filtering.
    constexpr int offsets[8][2]{{3,0}, {-3,0}, {0,3}, {0,-3}, {2,2}, {-2,2}, {2,-2}, {-2,-2}};
    for (auto i : touched_) {
        auto& here = samples_[i];
        here.gain = 0.f;
        if (here.bury <= .002f || here.snow.rise == 0.f) continue;
        const int x = i % side, z = i / side;
        float around = 0.f;
        for (const auto& offset : offsets) {
            const int nx = std::clamp(x + offset[0], 0, side - 1);
            const int nz = std::clamp(z + offset[1], 0, side - 1);
            const int j = nz * side + nx;
            if (contacts_[j].used) around += samples_[j].snow.rise;
        }
        const float target = around * .125f;
        here.gain = (target - here.snow.rise) * std::min(.6f, here.bury * 2.4f);
    }
    for (auto i : touched_) samples_[i].snow.rise += samples_[i].gain;
}

std::span<const std::uint8_t> PowderField::pixels() {
    if (!dirty_) return rgba_;
    if (!sorted_) {
        if (rasterized_ && *rasterized_ != 0) discard_raster();
        std::stable_sort(strokes_.begin(), strokes_.end(), [](const SnowStroke& a, const SnowStroke& b) { return a.tick < b.tick; });
        sorted_ = true;
    }
    const auto first = std::upper_bound(strokes_.begin(), strokes_.end(), tick_ - max_age_ticks,
        [](double cutoff, const SnowStroke& stroke) { return cutoff < stroke.tick; });
    if (first != strokes_.begin()) {
        if (rasterized_ && *rasterized_ != 0) discard_raster();
        strokes_.erase(strokes_.begin(), first);
    }
    if (!rasterized_) {
        if (strokes_.size() >= previous_strokes_.size() &&
            std::equal(previous_strokes_.begin(), previous_strokes_.end(), strokes_.begin(), same_stroke)) {
            rasterized_ = previous_strokes_.size();
            previous_strokes_.clear();
        } else {
            discard_raster();
        }
    }
    if (contacts_.empty() && !strokes_.empty()) {
        contacts_.resize(size * size);
        samples_.resize(size * size);
    }
    for (const auto& stroke : std::span(strokes_).subspan(*rasterized_)) rasterize(stroke);
    rasterized_ = strokes_.size();
    for (auto i : touched_) {
        const auto& contact = contacts_[i];
        const float seconds = static_cast<float>((tick_ - contact.tick) * .01);
        const auto snow = aged(contact.snow, seconds, i);
        const float settle = snow.rise == 0.f ? 0.f : std::clamp(seconds, 0.f, 1.1f) * 180.f;
        samples_[i] = {snow, settle, rate_ * seconds, 0.f};
    }
    slump();
    spread_refill();
    active_ = 0;
    int x0 = side, z0 = side, x1 = 0, z1 = 0;
    for (auto i : touched_) {
        const auto& snow = samples_[i].snow;
        const auto rise = std::clamp(snow.rise / height_limit, -1.f, 1.f);
        auto* rgba = rgba_.data() + i * 4;
        rgba[0] = static_cast<std::uint8_t>(128.5f + rise * (rise < 0 ? 128.f : 127.f));
        rgba[1] = unorm(snow.pack);
        rgba[2] = unorm(snow.loose);
        rgba[3] = unorm(std::max({2.4f * std::abs(rise), 3.f * snow.pack, 2.f * snow.loose}));
        if (rgba[0] == 128 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 0) continue;
        const int x = i % side, z = i / side;
        x0 = std::min(x0, x); x1 = std::max(x1, x + 1);
        z0 = std::min(z0, z); z1 = std::max(z1, z + 1);
        ++active_;
    }
    bounds_ = active_ ? glm::vec4(low_.x + cell_width * x0, low_.y + cell_width * z0,
                                  low_.x + cell_width * x1, low_.y + cell_width * z1) : glm::vec4(0);
    dirty_ = false;
    return rgba_;
}
} // namespace boarder
