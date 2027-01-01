#include "powder_field.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <glm/common.hpp>
#include <limits>
#include <utility>

namespace boarder {
namespace {
constexpr int side = static_cast<int>(PowderField::size);
constexpr float cell_width = PowderField::extent / side;
constexpr float height_limit = .20f;
constexpr double retirement_ticks = 1000.;
constexpr float fade_seconds = static_cast<float>((PowderField::max_age_ticks - retirement_ticks) * .01);

// rise_ has one extra column and row, and room for the last row's vector loads.
constexpr int rise_side = side + 1;
constexpr int rise_cells = rise_side * rise_side + 16;
constexpr int rise_at(int cell) { return cell + cell / side; }

// The eight neighbours, in the order their slump transfers add up. Directions
// 0, 2, 4 and 5 lead to a later cell; opposite[] is the way back.
constexpr int cell_step[8]{1, -1, side, -side, side + 1, side - 1, 1 - side, -side - 1};
constexpr int rise_step[8]{1, -1, rise_side, -rise_side, rise_side + 1, rise_side - 1, 1 - rise_side, -rise_side - 1};
constexpr int opposite[8]{1, 0, 3, 2, 7, 6, 5, 4};

// The kernels' vector helpers are all inlined into their target clones.
#pragma GCC diagnostic ignored "-Wpsabi"
using Lanes = float __attribute__((vector_size(32)));
using Flags = int __attribute__((vector_size(32)));

// Reads eight consecutive floats of a grid, at any alignment.
[[gnu::always_inline]] inline void load(Lanes& lanes, const float* from) { std::memcpy(&lanes, from, sizeof lanes); }

// Marks the neighbour pairs steeper than the loose repose angle, eight cells at
// a time, on the earlier cell of each pair unless that one is level.
[[gnu::target_clones("avx2", "default")]]
void mark_slopes(const float* rise, const std::uint16_t* first, const std::uint16_t* end, const std::uint16_t* slot,
                 std::uint8_t* steep, std::uint64_t* marked) {
    const auto mark = [&](int cell, unsigned bits) {
        const unsigned position = slot[cell];
        steep[position] |= bits;
        marked[position / 64] |= std::uint64_t(1) << (position % 64);
    };
    constexpr float straight = .72f * (cell_width * 1.f), diagonal = .72f * (cell_width * 1.41421356f);
    for (int z = 0; z < side; ++z) {
        for (int x = first[z]; x < end[z]; x += 8) {
            const int at = z * rise_side + x;
            Lanes here, east, south, southeast, southwest;
            std::memcpy(&here, rise + at, sizeof here);
            std::memcpy(&east, rise + at + rise_step[0], sizeof east);
            std::memcpy(&south, rise + at + rise_step[2], sizeof south);
            std::memcpy(&southeast, rise + at + rise_step[4], sizeof southeast);
            std::memcpy(&southwest, rise + at + rise_step[5], sizeof southwest);
            // NaN neighbours never compare as steep.
            const Flags found =
                (((east - here > straight) | (here - east > straight)) & 1) |
                (((south - here > straight) | (here - south > straight)) & (1 << 2)) |
                (((southeast - here > diagonal) | (here - southeast > diagonal)) & (1 << 4)) |
                (((southwest - here > diagonal) | (here - southwest > diagonal)) & (1 << 5));
            std::uint64_t any[4];
            std::memcpy(any, &found, sizeof any);
            if (!(any[0] | any[1] | any[2] | any[3])) continue;
            for (int lane = 0; lane < 8; ++lane) {
                const int cell = at + lane;
                const unsigned bits = found[lane];
                if (!bits) continue;
                if (rise[cell] != 0.f) mark(cell, bits);
                else for (unsigned rest = bits; rest; rest &= rest - 1) {
                    const int direction = std::countr_zero(rest);
                    mark(cell + rise_step[direction], 1u << opposite[direction]);
                }
            }
        }
    }
}

// tracks.mjs samples five linearly filtered heights along the upwind ray.
// On a lattice a sample's column only depends on the cell's column, and its
// row on the cell's row, so both are tabulated for either wind direction.
constexpr int shelter_steps = 5;
constexpr float shelter_full = .09f; // Higher lips shelter no more.
struct Tap { std::uint16_t first, second; float blend; };
using Taps = std::array<std::array<Tap, shelter_steps>, side>;

consteval Taps upwind_taps(float breeze, float wind) {
    const float stride = breeze * (-wind * (.035f / cell_width));
    Taps taps{};
    for (int at = 0; at < side; ++at) {
        for (int step = 1; step <= shelter_steps; ++step) {
            const float from = std::clamp(static_cast<float>(at) + stride * static_cast<float>(step), 0.f,
                                          float(side - 1));
            const int first = static_cast<int>(from);
            taps[at][step - 1] = {static_cast<std::uint16_t>(first),
                                  static_cast<std::uint16_t>(std::min(first + 1, side - 1)), from - first};
        }
    }
    return taps;
}

// Wobble FX wind in the horizontal XZ plane, (.93, .37), for wind +1 and -1.
constexpr std::array<Taps, 2> column_taps{upwind_taps(.93f, 1.f), upwind_taps(.93f, -1.f)};
constexpr std::array<Taps, 2> row_taps{upwind_taps(.37f, 1.f), upwind_taps(.37f, -1.f)};

// How much of a hollow this wind refills. A sheltering lip raises it.
float refilled(float rise, float amount, float shelter, float coarse) {
    const float fill = (.35f + 5.f * shelter) * (1.f + .6f * coarse);
    return std::min(0.f, rise + .085f * amount * fill);
}

float smooth(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

bool finite(glm::vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

float dot(glm::vec2 a, glm::vec2 b) { return a.x * b.x + a.y * b.y; }
float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }

float pile(float t) {
    return t * std::exp(1.f - t) * (1.f - smooth(4.f, 6.f, t));
}

float bed_floor(float depth, float u) {
    // The demo's rounded ball underside, broadened into the board's flatter bed.
    return -depth * std::min(1.f, 1.1f * std::sqrt(std::max(0.f, 1.f - u * u)));
}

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


bool same_point(glm::vec2 a, glm::vec2 b) {
    return std::bit_cast<std::uint32_t>(a.x) == std::bit_cast<std::uint32_t>(b.x) &&
           std::bit_cast<std::uint32_t>(a.y) == std::bit_cast<std::uint32_t>(b.y);
}

// Wobble FX relaxes the height toward a three-texel ring as it buries. The
// diagonal taps use the nearest texel instead of bilinear filtering.
[[gnu::target_clones("avx2", "default")]]
void refill_rows(float* rise, const float* bury, float* gain, const std::uint16_t* first,
                 const std::uint16_t* end) {
    constexpr int offsets[8][2]{{3,0}, {-3,0}, {0,3}, {0,-3}, {2,2}, {-2,2}, {2,-2}, {-2,-2}};
    for (int z = 0; z < side; ++z) {
        for (int x = first[z] & ~7; x < end[z]; x += 8) {
            const int at = z * rise_side + x;
            Lanes here, buried;
            load(here, rise + at);
            load(buried, bury + at);
            const Flags refills = (buried > .002f) & (here != 0.f);
            Lanes around{};
            for (const auto& offset : offsets) {
                const float* row = rise + std::clamp(z + offset[1], 0, side - 1) * rise_side;
                Lanes there;
                if (const int from = x + offset[0]; from >= 0 && from + 8 <= side) load(there, row + from);
                else for (int lane = 0; lane < 8; ++lane) there[lane] = row[std::clamp(from + lane, 0, side - 1)];
                around += there == there ? there : 0.f;
            }
            Lanes rate = buried * 2.4f;
            rate = rate > .6f ? Lanes{} + .6f : rate;
            const Lanes pull = refills ? (around * .125f - here) * rate : Lanes{};
            std::memcpy(gain + at, &pull, sizeof pull);
        }
    }
    for (int z = 0; z < side; ++z) {
        for (int x = first[z] & ~7; x < end[z]; x += 8) {
            const int at = z * rise_side + x;
            Lanes pulled, pull;
            load(pulled, rise + at);
            load(pull, gain + at);
            pulled += pull;
            std::memcpy(rise + at, &pulled, sizeof pulled);
            std::memset(gain + at, 0, sizeof(Lanes));
        }
    }
}

struct Painted { unsigned active; int x0, z0, x1, z1; };

// RGBA8 of every row block holding a touched cell; the rest of a block is
// untouched and comes out neutral, as it was.
[[gnu::target_clones("avx2", "default")]]
Painted pack_rows(const float* rise, const float* pack, const float* loose, const std::uint16_t* first,
                  const std::uint16_t* end, std::uint8_t* rgba) {
    using Words = std::uint32_t __attribute__((vector_size(32)));
    Painted painted{0, side, side, 0, 0};
    for (int z = 0; z < side; ++z) {
        for (int x = first[z] & ~7; x < end[z]; x += 8) {
            const int at = z * rise_side + x;
            Lanes height, packed, powder;
            load(height, rise + at);
            load(packed, pack + at);
            load(powder, loose + at);
            height = height == height ? height / height_limit : 0.f;
            height = height < -1.f ? Lanes{} - 1.f : height;
            height = height > 1.f ? Lanes{} + 1.f : height;
            const auto word = __builtin_convertvector(128.5f + height * (height < 0.f ? Lanes{} + 128.f : Lanes{} + 127.f), Words);
            const Lanes steep = height < 0.f ? -height : height;
            Lanes shown_by = 2.4f * steep;
            shown_by = shown_by < 3.f * packed ? 3.f * packed : shown_by;
            shown_by = shown_by < 2.f * powder ? 2.f * powder : shown_by;
            // No helper takes a vector: Clang rejects such calls outside the AVX2 clone.
            Words texels = word;
            unsigned shift = 8;
            for (Lanes unit : {packed, powder, shown_by}) {
                unit = unit < 0.f ? Lanes{} : unit;
                unit = unit > 1.f ? Lanes{} + 1.f : unit;
                texels |= __builtin_convertvector(255.f * unit + .5f, Words) << shift;
                shift += 8;
            }
            std::memcpy(rgba + (z * side + x) * 4, &texels, sizeof texels);
            const Flags shown = texels != 128u;
            unsigned mask = 0;
            for (int lane = 0; lane < 8; ++lane) mask |= unsigned(shown[lane] & 1) << lane;
            if (!mask) continue;
            painted.active += std::popcount(mask);
            painted.x0 = std::min(painted.x0, x + std::countr_zero(mask));
            painted.x1 = std::max(painted.x1, x + int(std::bit_width(mask)));
            painted.z0 = std::min(painted.z0, z);
            painted.z1 = z + 1;
        }
    }
    return painted;
}

// Squared distance from the cells x0.. of one row to the ground a capsule axis
// sweeps from a0-b0 to a1-b1: the quad between them, zero inside it.
[[gnu::target_clones("avx2", "default")]]
void sweep_distances(float* out, int x0, int x1, float z, glm::vec2 a0, glm::vec2 b0, glm::vec2 a1, glm::vec2 b1) {
    const glm::vec2 corners[4]{a0, b0, b1, a1};
    for (int x = x0; x <= x1; x += 8) {
        const Lanes px = (Lanes{0, 1, 2, 3, 4, 5, 6, 7} + (x + .5f)) * cell_width;
        Lanes best = px - px + std::numeric_limits<float>::max();
        for (int i = 0; i < 4; ++i) {
            const auto from = corners[i], edge = corners[(i + 1) % 4] - from;
            const float length2 = edge.x * edge.x + edge.y * edge.y;
            const float inverse = length2 > 1e-8f ? 1.f / length2 : 0.f;
            const Lanes dx = px - from.x;
            const float dz = z - from.y;
            Lanes t = (dx * edge.x + dz * edge.y) * inverse;
            t = t < 0.f ? Lanes{} : t;
            t = t > 1.f ? Lanes{} + 1.f : t;
            const Lanes ox = dx - t * edge.x, oz = dz - t * edge.y;
            const Lanes d2 = ox * ox + oz * oz;
            best = d2 < best ? d2 : best;
        }
        // A twisting axis makes a bow tie; two triangles still cover it.
        for (const auto& triangle : {std::array{a0, b0, b1}, std::array{a0, b1, a1}}) {
            Flags left = px == px, right = px == px;
            for (int i = 0; i < 3; ++i) {
                const auto from = triangle[i], edge = triangle[(i + 1) % 3] - from;
                const Lanes side_of = edge.x * (z - from.y) - edge.y * (px - from.x);
                left &= side_of > 0.f;
                right &= side_of < 0.f;
            }
            best = (left | right) ? Lanes{} : best;
        }
        std::memcpy(out + (x - x0), &best, sizeof best);
    }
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
    for (auto i : touched_) {
        contacts_[i] = {};
        const int at = rise_at(i);
        rise_[at] = std::numeric_limits<float>::quiet_NaN();
        pack_[at] = loose_[at] = bury_[at] = 0.f;
    }
    row_first_.fill(0);
    row_end_.fill(0);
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
    runs_.clear();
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
    const auto& columns = column_taps[wind_ < 0][cell % side];
    const auto& rows = row_taps[wind_ < 0][cell / side];
    float lip = rise;
    for (int step = 0; step < shelter_steps; ++step) {
        const auto x = columns[step], z = rows[step];
        const float p = contacts_[z.first * side + x.first].snow.rise, q = contacts_[z.first * side + x.second].snow.rise;
        const float r = contacts_[z.second * side + x.first].snow.rise, s = contacts_[z.second * side + x.second].snow.rise;
        if (std::max(std::max(p, q), std::max(r, s)) <= lip) continue; // Filtering stays within its samples.
        lip = std::max(lip, std::lerp(std::lerp(p, q, x.blend), std::lerp(r, s, x.blend), z.blend));
        if (lip - rise >= shelter_full) break;
    }
    return lip - rise;
}

void PowderField::forget_shelter(int x0, int x1, int z0, int z1) {
    // A changed height is seen by cells up to the upwind search's reach away.
    constexpr int reach = 4;
    for (int z = std::max(z0 - reach, 0), last = std::min(z1 + reach, side - 1); z <= last; ++z)
        for (int x = std::max(x0 - reach, 0), end = std::min(x1 + reach, side - 1); x <= end; ++x)
            contacts_[z * side + x].lee = unsheltered;
}

PowderField::Snow PowderField::aged(Snow snow, float seconds, std::uint16_t cell, float* lee) const {
    if (seconds <= 0.f || (snow.rise == 0.f && snow.pack == 0.f && snow.loose == 0.f)) return snow;
    const float amount = rate_ * seconds;
    if (snow.rise < 0.f) {
        float sheltered = lee ? *lee : unsheltered;
        if (sheltered == unsheltered) {
            sheltered = smooth(0.f, shelter_full, shelter(cell, snow.rise));
            if (lee) *lee = sheltered;
        }
        snow.rise = refilled(snow.rise, amount, sheltered, contacts_[cell].coarse);
    } else if (snow.rise > 0.f) {
        // Cells pushed by one stroke share their age, and so their decay.
        if (amount != decayed_) {
            decayed_ = amount;
            decay_ = std::exp(-.55f * amount);
        }
        snow.rise *= decay_;
    }
    snow.pack = std::max(0.f, snow.pack - 1.4f * amount);
    snow.loose = std::max(0.f, snow.loose - 1.5f * amount);
    if (seconds <= fade_seconds) return snow;
    const float life = 1.f - smooth(fade_seconds, static_cast<float>(max_age_ticks * .01), seconds);
    return {snow.rise * life, snow.pack * life, snow.loose * life};
}

bool PowderField::same_stroke(const Stroke& first, const Stroke& second) {
    const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    const auto moment = [](double tick) { return std::bit_cast<std::uint64_t>(tick); };
    if (const auto* a = std::get_if<SnowStroke>(&first)) {
        const auto* b = std::get_if<SnowStroke>(&second);
        return b && same_point(a->from, b->from) && same_point(a->to, b->to) &&
               same_point(a->from_axis, b->from_axis) && same_point(a->to_axis, b->to_axis) &&
               bits(a->half_width) == bits(b->half_width) && bits(a->pressure) == bits(b->pressure) &&
               bits(a->edge) == bits(b->edge) && bits(a->impact) == bits(b->impact) && moment(a->tick) == moment(b->tick);
    }
    const auto& a = std::get<BodyStroke>(first);
    const auto* b = std::get_if<BodyStroke>(&second);
    return b && same_point(a.from_a, b->from_a) && same_point(a.from_b, b->from_b) && same_point(a.to_a, b->to_a) &&
           same_point(a.to_b, b->to_b) && bits(a.half_width) == bits(b->half_width) && bits(a.depth) == bits(b->depth) &&
           bits(a.impact) == bits(b->impact) && moment(a.tick) == moment(b->tick) && a.stream == b->stream;
}

void PowderField::queue(const Stroke& stroke) {
    sorted_ &= strokes_.empty() || tick_of(strokes_.back()) <= tick_of(stroke);
    strokes_.push_back(stroke);
    dirty_ = true;
}

std::optional<BodyStroke> PowderField::merged(const BodyStroke& stroke) {
    // A tumbling rider presses ten capsules every tick. A stream that goes on
    // is pressed again when it sinks further, has travelled its own half width
    // (no sooner than three ticks), or comes to rest away from its last mark.
    // Each press sweeps from that mark, so nothing is skipped. Only the
    // strokes so far decide, so a seek merges them as continuous play did.
    const auto length2 = [](glm::vec2 v) { return dot(v, v); };
    // Strokes come in the same rotation of streams tick after tick.
    if (next_run_ >= runs_.size() || runs_[next_run_].stream != stroke.stream)
        next_run_ = std::ranges::find(runs_, stroke.stream, &Run::stream) - runs_.begin();
    const auto run = runs_.begin() + next_run_++;
    BodyStroke sweep = stroke;
    if (run != runs_.end() && stroke.impact == 0.f && stroke.tick >= run->seen_tick &&
        stroke.tick - run->seen_tick <= 2. && length2(stroke.from_a - run->seen_a) < .09f &&
        length2(stroke.from_b - run->seen_b) < .09f) {
        run->seen_a = stroke.to_a;
        run->seen_b = stroke.to_b;
        run->seen_tick = stroke.tick;
        const float travelled = std::max(length2(stroke.to_a - run->a), length2(stroke.to_b - run->b));
        const float stride = std::max(stroke.half_width, 2.f * cell_width);
        const bool resting =
            std::max(length2(stroke.to_a - stroke.from_a), length2(stroke.to_b - stroke.from_b)) < .01f * .01f;
        if (!(stroke.depth > run->depth + .02f || (stroke.tick - run->tick >= 3. && travelled >= stride * stride) ||
              (resting && travelled >= .25f * cell_width * cell_width)))
            return std::nullopt;
        sweep.from_a = run->a;
        sweep.from_b = run->b;
    }
    const Run pressed{stroke.stream, stroke.to_a, stroke.to_b, stroke.to_a, stroke.to_b, stroke.depth,
                      stroke.tick, stroke.tick};
    if (run == runs_.end()) runs_.push_back(pressed);
    else *run = pressed;
    return sweep;
}

void PowderField::replay(std::span<const Stroke> strokes) {
    for (const auto& stroke : strokes) std::visit([this](const auto& s) { press(s); }, stroke);
}

void PowderField::press(const BodyStroke& stroke) {
    if (noted_) {
        noted_->emplace_back(stroke);
        return;
    }
    // A long fall queues thousands of these each frame: a sum is non-finite if a term is.
    if (!finite(stroke.from_a + stroke.from_b + stroke.to_a + stroke.to_b) || !finite(low_) || !std::isfinite(stroke.tick) || !std::isfinite(tick_) ||
        stroke.tick <= tick_ - max_age_ticks || !(stroke.half_width > 0.f) || !(stroke.depth > 0.f)) return;
    if (stroke.tick > tick_) {
        tick_ = stroke.tick;
        dirty_ |= !strokes_.empty();
    }
    auto sweep = merged(stroke);
    if (!sweep) return;
    const auto length2 = [](glm::vec2 v) { return dot(v, v); };
    if (std::max({length2(sweep->from_b - sweep->from_a), length2(sweep->to_b - sweep->to_a),
                  length2(sweep->to_a - sweep->from_a), length2(sweep->to_b - sweep->from_b)}) > extent * extent)
        return; // A discontinuity must not cut across a tile.
    sweep->from_a -= low_;
    sweep->from_b -= low_;
    sweep->to_a -= low_;
    sweep->to_b -= low_;
    sweep->half_width = bounded(stroke.half_width, cell_width, .75f);
    sweep->depth = std::min(stroke.depth, height_limit);
    sweep->impact = bounded(stroke.impact, 0.f, 4.f);
    const auto low = glm::min(glm::min(sweep->from_a, sweep->from_b), glm::min(sweep->to_a, sweep->to_b));
    const auto high = glm::max(glm::max(sweep->from_a, sweep->from_b), glm::max(sweep->to_a, sweep->to_b));
    const float room = sweep->half_width * 4.3f + .3f;
    if (low.x > extent + room || low.y > extent + room || high.x < -room || high.y < -room) return;
    queue(*sweep);
}

void PowderField::press(const SnowStroke& stroke) {
    if (noted_) {
        noted_->emplace_back(stroke);
        return;
    }
    // A long ride queues thousands of strokes that are nowhere near. One that
    // cannot advance the field's time is dropped here; the widest swing and
    // rim reach less than this from their ends.
    constexpr float farthest = extent + 6.f;
    const glm::vec2 a = stroke.from - low_, b = stroke.to - low_;
    if (stroke.tick <= tick_ &&
        (std::min(a.x, b.x) > extent + farthest || std::min(a.y, b.y) > extent + farthest ||
         std::max(a.x, b.x) < -farthest || std::max(a.y, b.y) < -farthest)) return;
    if (!finite(stroke.from) || !finite(stroke.to) || !finite(low_) || !std::isfinite(stroke.tick) ||
        !std::isfinite(tick_) || stroke.tick <= tick_ - max_age_ticks || !(stroke.half_width > 0.f)) return;
    const glm::vec2 direction = stroke.to - stroke.from;
    const float reach2 = std::max(dot(stroke.from_axis, stroke.from_axis), dot(stroke.to_axis, stroke.to_axis));
    if (!finite(stroke.from_axis) || !finite(stroke.to_axis) || reach2 > extent * extent ||
        dot(direction, direction) > extent * extent)
        return; // A discontinuity must not cut across a tile.
    if (stroke.tick > tick_) {
        tick_ = stroke.tick;
        dirty_ |= !strokes_.empty();
    }
    const float pressure = bounded(stroke.pressure, 0.f, 1.f), impact = bounded(stroke.impact, 0.f, 1.f);
    if (pressure == 0.f && impact == 0.f) return;
    const float width = bounded(stroke.half_width, cell_width, .75f) * (1.f + .45f * impact);
    // A swinging tip may reach the tile even when both centres are outside.
    const float room = std::sqrt(reach2) + width * 1.18f * 4.3f + .3f;
    if (std::min(a.x, b.x) > extent + room || std::min(a.y, b.y) > extent + room ||
        std::max(a.x, b.x) < -room || std::max(a.y, b.y) < -room) return;
    queue(SnowStroke{a, b, width, pressure, bounded(stroke.edge, -1.f, 1.f), impact, stroke.tick,
                     stroke.from_axis, stroke.to_axis});
}

PowderField::Contact& PowderField::touch(std::uint16_t cell) {
    auto& contact = contacts_[cell];
    if (!contact.used) {
        contact.used = true;
        const auto x = world_x_ + cell % side, z = world_z_ + cell / side;
        const float grains = grain(x, z);
        contact.coarse = patch(x, z);
        contact.rough = .028f * (.72f * contact.coarse + .28f * grains);
        contact.ragged = .22f + .98f * smooth(-.5f, .6f, contact.coarse) + .42f * std::max(0.f, grains);
        slot_[rise_at(cell)] = static_cast<std::uint16_t>(touched_.size());
        touched_.push_back(cell);
        const std::uint16_t column = cell % side;
        auto& first = row_first_[cell / side];
        auto& end = row_end_[cell / side];
        if (first == end) first = column, end = column + 1;
        else first = std::min(first, column), end = std::max<std::uint16_t>(end, column + 1);
    }
    return contact;
}

void PowderField::displace(std::uint16_t cell, double tick, float floor, float pushed, bool body) {
    auto& contact = contacts_[cell];
    const float seconds = static_cast<float>((tick - contact.tick) * .01);
    // Most bed samples re-press a trench. Even fully sheltered it cannot have
    // refilled past a shallower floor, which spares the upwind search.
    if (floor < 0.f && contact.snow.rise < 0.f && seconds > 0.f && seconds <= fade_seconds &&
        floor >= refilled(contact.snow.rise, rate_ * seconds, 1.f, contact.coarse)) return;
    // Mid-stroke the surface still moves, so the shelter is searched afresh.
    // A body's ten limbs forgo the search: it only shades how much had
    // refilled where they disturb an old hollow.
    float open = 0;
    const auto old = aged(contact.snow, seconds, cell, body ? &open : nullptr);
    Snow pressed = old;
    if (floor < 0.f) {
        if (floor >= old.rise) return;
        pressed.rise = floor;
        pressed.pack = std::max(old.pack, .35f * smooth(0.f, .06f, old.rise - floor));
        pressed.loose *= .82f;
    } else {
        const float deposit = pushed * contact.ragged;
        pressed.rise = std::min(height_limit, old.rise + deposit);
        pressed.loose = std::min(1.f, old.loose + deposit * 40.f);
    }
    if (pressed.rise != old.rise || pressed.pack != old.pack || pressed.loose != old.loose) {
        contact.snow = pressed;
        contact.tick = tick;
        if (floor < 0.f || old.rise == 0.f) contact.lain = body;
    }
}

void PowderField::sweep_board(const SnowStroke& stroke, float travel) {
    const auto delta = stroke.to - stroke.from;
    const float width = stroke.half_width;
    const float start = std::sqrt(dot(stroke.from_axis, stroke.from_axis));
    const float finish = std::sqrt(dot(stroke.to_axis, stroke.to_axis));
    const auto forward = start > 0.f ? stroke.from_axis / start : stroke.to_axis / finish;
    const auto last = finish > 0.f ? stroke.to_axis / finish : forward;
    const float turn = forward == last ? 0.f : std::atan2(cross(forward, last), dot(forward, last));
    // Rotate the spine, not a quad joining the old and new tips. Even at a
    // fixed centre the tips trace arcs and leave two unswept sectors.
    const float swing = std::abs(turn) * std::max(start, finish) + std::abs(finish - start);
    const float pitch = .5f * width;
    // Overlapping lengths of an axially sliding deck are already continuous.
    const float advance = std::max(std::abs(cross(forward, delta)), travel - std::min(start, finish));
    const int steps = std::max(1, static_cast<int>(std::ceil((swing + advance) / pitch)));
    blades_.clear();
    glm::vec2 low = stroke.from, high = stroke.from;
    for (int step = 0; step <= steps; ++step) {
        const float t = static_cast<float>(step) / steps;
        auto axis = step == steps ? last : forward;
        if (step && step < steps && turn != 0.f) {
            axis = forward * std::cos(t * turn) + glm::vec2(-forward.y, forward.x) * std::sin(t * turn);
        }
        const auto center = step == steps ? stroke.to : stroke.from + delta * t;
        const float reach = std::lerp(start, finish, t);
        blades_.push_back({center, axis, reach});
        const glm::vec2 span(std::abs(axis.x) * reach, std::abs(axis.y) * reach);
        low.x = std::min(low.x, center.x - span.x);
        low.y = std::min(low.y, center.y - span.y);
        high.x = std::max(high.x, center.x + span.x);
        high.y = std::max(high.y, center.y + span.y);
        if (travel == 0.f && swing == 0.f) break;
    }

    const bool sliding = stroke.impact == 0.f && (travel > 0.f || swing > 0.f);
    const float p = stroke.pressure;
    const float load = sliding ? p * (2.f - p) : p;
    const float deep = std::min(height_limit, .13f * load + .095f * stroke.impact);
    const float ploughed = std::lerp(.30f, .17f, p);
    const float room = width * 4.3f + .3f;
    const float bed_limit2 = (width + .028f) * (width + .028f);
    const auto edge_load = [&](float across) { return stroke.edge * std::clamp(across / pitch, -1.f, 1.f); };
    const auto depth_at = [&](float edge) { return std::min(height_limit, deep * (1.f + .45f * edge)); };
    const int x0 = clipped_cell(low.x - room), x1 = clipped_cell(high.x + room);
    const int z0 = clipped_cell(low.y - room), z1 = clipped_cell(high.y + room);
    forget_shelter(x0, x1, z0, z1);
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            const glm::vec2 point((x + .5f) * cell_width, (z + .5f) * cell_width);
            // Clamp to the deepest underside, not necessarily the nearest
            // spine: the loaded edge may have swept through this cell first.
            const auto cell = static_cast<std::uint16_t>(z * side + x);
            float radius2 = room * room, lateral = 0.f, along = 0.f, rough = 0.f, floor = 0.f;
            const Blade* nearest = nullptr;
            for (const auto& blade : blades_) {
                const auto offset = point - blade.center;
                const float across = cross(blade.forward, offset);
                const float axial = dot(blade.forward, offset);
                const float beyond = std::max(0.f, std::abs(axial) - blade.reach);
                const float d2 = across * across + beyond * beyond;
                if (d2 >= room * room) continue;
                if (!nearest) rough = touch(cell).rough;
                if (d2 < bed_limit2) {
                    const float radius = std::sqrt(d2);
                    const float d = std::max(0.f, radius + rough * smooth(.45f, .95f, radius / width));
                    if (d < width) floor = std::min(floor, bed_floor(depth_at(edge_load(across)), d / width));
                }
                if (d2 >= radius2) continue;
                radius2 = d2;
                lateral = across;
                along = axial;
                nearest = &blade;
            }
            if (!nearest) continue;
            if (floor < 0.f) {
                displace(cell, stroke.tick, floor, 0.f, false);
                continue;
            }
            if (!sliding && stroke.impact == 0.f) continue;
            // Outside the union only the nearest boundary rolls a rim.
            const float d = std::sqrt(radius2) + rough;
            const float edge = edge_load(lateral);
            const float depth = depth_at(edge);
            const float outward = (d - width * .96f) / (.012f + width * .54f);
            if (outward >= 6.f || depth <= .002f) continue;
            float pushed = .052f * stroke.impact;
            if (sliding) {
                // Sliding along the deck meters one shoulder over a full
                // board length. Side slip and pivot move each section by
                // a different amount; the advancing flank rolls that snow.
                const auto axis = nearest->forward;
                const float reach = nearest->reach;
                const float a = dot(point - stroke.from, axis), b = dot(point - stroke.to, axis);
                const float span = reach + width;
                const float slide = std::abs(std::clamp(a, -span, span) - std::clamp(b, -span, span));
                const float sideways = cross(axis, delta) + turn * std::clamp(along, -reach, reach);
                const float roll = lateral * sideways >= 0.f || std::abs(along) >= span ? std::abs(sideways) : 0.f;
                const float amount = std::min(1.f, slide / (2.f * span) + roll / (2.f * width));
                pushed = ploughed * depth * (1.f + .55f * edge) * amount;
            }
            if (pushed > 0.f) displace(cell, stroke.tick, 0.f, pushed * pile(outward), false);
        }
    }
}

void PowderField::rasterize(const SnowStroke& stroke) {
    auto a = stroke.from, b = stroke.to;
    if (dot(stroke.from_axis, stroke.from_axis) > 0.f || dot(stroke.to_axis, stroke.to_axis) > 0.f) {
        if (stroke.impact == 0.f || a != b || stroke.from_axis != stroke.to_axis) {
            sweep_board(stroke, std::sqrt(dot(b - a, b - a)));
            return;
        }
        // A planted landing is the original tail-to-nose impact stamp.
        a -= stroke.from_axis;
        b += stroke.to_axis;
    }
    const glm::vec2 direction = b - a;
    const float length2 = direction.x * direction.x + direction.y * direction.y;
    const float inverse_length2 = length2 > 1e-8f ? 1.f / length2 : 0.f;
    const float length = std::sqrt(length2);
    const glm::vec2 left = inverse_length2 != 0.f
        ? glm::vec2(-direction.y, direction.x) / length : glm::vec2(0);
    const float width = stroke.half_width;
    // Soft snow yields readily under a sliding board, then packs down. A
    // landing already includes its vertical impulse and spans the deck, not travel.
    const float travel = stroke.impact > 0.f ? 0.f : length;
    const float p = stroke.pressure;
    const float load = travel > 0.f ? p * (2.f - p) : p;
    const float deep = std::min(height_limit, .13f * load + .095f * stroke.impact);
    // The edge ploughs loose powder sideways; more of a hard press goes into packing.
    const float ploughed = std::lerp(.30f, .17f, p);
    const float dropped = .20f * stroke.impact;
    const float room = width * 1.18f * 4.3f + .3f;
    const int z0 = clipped_cell(std::min(a.y, b.y) - room), z1 = clipped_cell(std::max(a.y, b.y) + room);
    forget_shelter(clipped_cell(std::min(a.x, b.x) - room), clipped_cell(std::max(a.x, b.x) + room), z0, z1);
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
            const float rough = touch(cell).rough;
            const float d = std::max(0.f, radius + rough * smooth(.45f, .95f, radius / mouth));
            const float outward = (d - mouth * .96f) / (.012f + mouth * .54f);
            if (outward >= 6.f) continue;
            if (d < mouth) {
                displace(cell, stroke.tick, bed_floor(local_depth, d / mouth), 0.f, false);
            } else if (local_depth > .002f) {
                // tracks.mjs: each pass pushes loose snow onto the existing
                // surface, including an earlier rut. Integrate the swept length
                // inside one mouth diameter so splitting a pass adds no mass.
                float pushed = dropped > 0.f ? .26f * dropped * pile(outward) : 0.f;
                if (travel > 0.f && std::abs(lateral) + rough >= mouth) {
                    const float along_m = projection * travel;
                    const float moved = std::min(travel, along_m + mouth) - std::max(0.f, along_m - mouth);
                    if (moved > 0.f) {
                        const float side = (std::abs(lateral) + rough - mouth * .96f) / (.012f + mouth * .54f);
                        pushed += ploughed * local_depth * (1.f + .55f * heel_to_toe) * moved / (2.f * mouth) * pile(side);
                    }
                }
                if (pushed != 0.f) displace(cell, stroke.tick, 0.f, pushed, false);
            }
        }
    }
}

void PowderField::rasterize(const BodyStroke& sweep) {
    const auto a0 = sweep.from_a, b0 = sweep.from_b, a1 = sweep.to_a, b1 = sweep.to_b;
    const float mouth = sweep.half_width, depth = sweep.depth;
    // The capsule's round underside, as tracks.mjs presses its ball: the
    // circle through the deepest point and the mouth, or the whole half once
    // the axis is under the surface. Where that would stand steeper than
    // pressed snow holds, the wall lies back at repose instead of slumping.
    constexpr float repose = 1.2f;
    const float radius = depth < mouth ? (mouth * mouth + depth * depth) / (2.f * depth) : mouth;
    const float steep = radius * (repose / std::sqrt(1.f + repose * repose));
    const auto underside = [&](float d) { return radius - depth - std::sqrt(std::max(0.f, radius * radius - d * d)); };
    const float foot = underside(steep);
    const float lip = steep < mouth && foot < 0.f ? steep - foot / repose : mouth;
    const glm::vec2 motion = (a1 - a0 + b1 - b0) * .5f;
    const float travel = std::sqrt(dot(motion, motion));
    const glm::vec2 heading = travel > 1e-4f ? motion / travel : glm::vec2(0);
    const glm::vec2 centre = (a0 + b0) * .5f, axis = b1 - a1;
    const float along_extent = mouth + .5f * std::abs(dot(b0 - a0, heading));
    const float axis_inverse = dot(axis, axis) > 1e-8f ? 1.f / dot(axis, axis) : 0.f;
    // A landing throws snow all round; sliding rolls it aside and ahead.
    const float splash = sweep.impact > 0.f ? .26f * (1.f + .25f * sweep.impact) : 0.f;
    const bool rimmed = depth > .002f && (travel > 1e-4f || splash > 0.f);
    const float rim_scale = .012f + mouth * .54f;
    // A body's rim is the board's pile drawn in by a third: ten limbs at once
    // cover little more snow, and it has faded out by four rim widths.
    constexpr float narrowed = 1.5f, rim_end = 6.f / narrowed;
    const float reach = rimmed ? lip * .96f + rim_end * rim_scale + .028f : lip + .028f;
    const auto low = glm::min(glm::min(a0, b0), glm::min(a1, b1));
    const auto high = glm::max(glm::max(a0, b0), glm::max(a1, b1));
    const int x0 = clipped_cell(low.x - reach), x1 = clipped_cell(high.x + reach);
    const int z0 = clipped_cell(low.y - reach), z1 = clipped_cell(high.y + reach);
    forget_shelter(x0, x1, z0, z1);
    std::array<float, side + 8> distance2;
    for (int z = z0; z <= z1; ++z) {
        const float pz = (z + .5f) * cell_width;
        sweep_distances(distance2.data(), x0, x1, pz, a0, b0, a1, b1);
        for (int x = x0; x <= x1; ++x) {
            const float d2 = distance2[x - x0];
            if (d2 >= reach * reach) continue;
            const float distance = std::sqrt(d2);
            const auto cell = static_cast<std::uint16_t>(z * side + x);
            float amount = 0.f;
            if (rimmed && distance > lip - .028f) {
                const glm::vec2 point((x + .5f) * cell_width, pz);
                const float along = dot(point - centre, heading);
                const float moved = std::min(travel, along + along_extent) - std::max(0.f, along - along_extent);
                const auto ahead = point - (a1 + axis * std::clamp(dot(point - a1, axis) * axis_inverse, 0.f, 1.f));
                const float away = std::sqrt(dot(ahead, ahead));
                const float front = away > 0.f ? std::max(0.f, dot(ahead, heading) / away) : 0.f;
                amount = splash + .17f * (std::max(0.f, moved) / (2.f * along_extent) +
                                          front * std::min(1.f, travel / (2.f * mouth)));
            }
            if (amount == 0.f && distance >= lip + .028f) continue;
            const float d = std::max(0.f, distance + touch(cell).rough * smooth(.45f, .95f, distance / lip));
            if (d < lip) {
                const float floor = d < steep || lip == mouth ? underside(d) : foot + repose * (d - steep);
                if (floor < 0.f) displace(cell, sweep.tick, floor, 0.f, true);
                continue;
            }
            const float outward = (d - lip * .96f) / rim_scale;
            if (amount > 0.f && outward < rim_end)
                displace(cell, sweep.tick, 0.f, depth * amount * pile(outward * narrowed), true);
        }
    }
}

void PowderField::age_surface() {
    lain_.clear();
    // Cells age independently: walk them in memory order.
    for (int z = 0; z < side; ++z) {
        for (int x = row_first_[z]; x < row_end_[z]; ++x) {
            const auto i = static_cast<std::uint16_t>(z * side + x);
            auto& contact = contacts_[i];
            if (!contact.used) continue;
            const float seconds = static_cast<float>((tick_ - contact.tick) * .01);
            const auto snow = aged(contact.snow, seconds, i, &contact.lee);
            const int at = rise_at(i);
            rise_[at] = snow.rise;
            pack_[at] = snow.pack;
            loose_[at] = snow.loose;
            settle_[at] = snow.rise == 0.f ? 0.f : std::clamp(seconds, 0.f, 1.1f) * 180.f;
            bury_[at] = rate_ * seconds;
            if (contact.lain) lain_.emplace_back(i, snow.rise);
        }
    }
}

void PowderField::slump() {
    // Tracks.step does three repose sweeps at 60 Hz for 1.1 s. Run its first
    // sweeps at the same rate and stop once the remaining slip is sub-texel.
    constexpr int max_sweeps = 12;
    // A NaN height takes part in no transfer.
    for (const auto& [i, rise] : lain_) rise_[rise_at(i)] = std::numeric_limits<float>::quiet_NaN();
    for (int pass = 0; pass < max_sweeps; ++pass) {
        mark_slopes(rise_.data(), row_first_.data(), row_end_.data(), slot_.data(), steep_.data(), marked_.data());
        bool sliding = false;
        for (std::size_t word = 0; word * 64 < touched_.size(); ++word)
        for (auto cells = std::exchange(marked_[word], 0); cells; cells &= cells - 1) {
            const auto position = word * 64 + std::countr_zero(cells);
            const auto i = touched_[position];
            const int at = rise_at(i);
            for (unsigned rest = std::exchange(steep_[position], 0); rest; rest &= rest - 1) {
                const int direction = std::countr_zero(rest);
                const int j = i + cell_step[direction];
                const int to = at + rise_step[direction];
                const float age = std::clamp(std::max(settle_[at], settle_[to]) - pass, 0.f, 1.f);
                if (age == 0.f) continue;
                const float drop = rise_[to] - rise_[at];
                const float gap = cell_width * (direction >= 4 ? 1.41421356f : 1.f);
                const float firm = std::max(pack_[at], pack_[to]);
                const float loose = smooth(.15f, .7f, std::max(loose_[at], loose_[to])) * (1.f - firm);
                const float holds = std::lerp(.8f, 1.35f, smooth(-.4f, .4f,
                    .5f * (contacts_[i].coarse + contacts_[j].coarse)));
                const float limit = std::lerp(holds + 2.2f * firm * firm, .72f, loose) * gap;
                const float transfer = std::copysign(std::max(0.f, std::abs(drop) - limit) * (.12f * age), drop);
                if (transfer == 0.f) continue;
                gain_[at] += transfer;
                gain_[to] -= transfer;
                slid_.insert(slid_.end(), {i, static_cast<std::uint16_t>(j)});
                sliding |= std::abs(transfer) > .0002f;
            }
        }
        for (auto i : slid_) {
            const int at = rise_at(i);
            const float gained = gain_[at];
            if (gained == 0.f) continue; // Listed by an earlier transfer.
            rise_[at] += gained;
            loose_[at] = std::min(1.f, loose_[at] + std::abs(gained) * 90.f);
            gain_[at] = 0.f;
        }
        slid_.clear();
        if (!sliding) break;
    }
    for (const auto& [i, rise] : lain_) rise_[rise_at(i)] = rise;
}

void PowderField::rasterize_queued() {
    if (!sorted_) {
        if (rasterized_ && *rasterized_ != 0) discard_raster();
        std::stable_sort(strokes_.begin(), strokes_.end(), [&](const Stroke& a, const Stroke& b) { return tick_of(a) < tick_of(b); });
        sorted_ = true;
    }
    const auto first = std::upper_bound(strokes_.begin(), strokes_.end(), tick_ - max_age_ticks,
        [&](double cutoff, const Stroke& stroke) { return cutoff < tick_of(stroke); });
    if (first != strokes_.begin()) {
        if (rasterized_ && *rasterized_ != 0) discard_raster();
        strokes_.erase(strokes_.begin(), first);
    }
    if (!rasterized_) {
        if (strokes_.size() >= previous_strokes_.size() &&
            std::equal(previous_strokes_.begin(), previous_strokes_.end(), strokes_.begin(), &PowderField::same_stroke)) {
            rasterized_ = previous_strokes_.size();
            previous_strokes_.clear();
        } else {
            discard_raster();
        }
    }
    if (contacts_.empty() && !strokes_.empty()) {
        contacts_.resize(size * size);
        rise_.assign(rise_cells, std::numeric_limits<float>::quiet_NaN());
        for (auto* grid : {&pack_, &loose_, &settle_, &bury_, &gain_}) grid->assign(rise_cells, 0.f);
        slot_.resize(rise_cells);
        steep_.assign(size * size, 0);
        marked_.assign(size * size / 64, 0);
    }
    for (const auto& stroke : std::span(strokes_).subspan(*rasterized_))
        std::visit([this](const auto& s) { rasterize(s); }, stroke);
    rasterized_ = strokes_.size();
}

std::span<const std::uint8_t> PowderField::pixels() {
    if (!dirty_) return rgba_;
    rasterize_queued();
    age_surface();
    slump();
    refill_rows(rise_.data(), bury_.data(), gain_.data(), row_first_.data(), row_end_.data());
    const auto [active, x0, z0, x1, z1] =
        pack_rows(rise_.data(), pack_.data(), loose_.data(), row_first_.data(), row_end_.data(), rgba_.data());
    active_ = active;
    bounds_ = active_ ? glm::vec4(low_.x + cell_width * x0, low_.y + cell_width * z0,
                                  low_.x + cell_width * x1, low_.y + cell_width * z1) : glm::vec4(0);
    dirty_ = false;
    return rgba_;
}
} // namespace boarder
