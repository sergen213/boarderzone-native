#include "board_snow_map.hpp"
#include "board_coating.hpp"
#include "simulation_clock.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace boarder {
namespace {
constexpr float tick_seconds = std::chrono::duration<float>(SimulationClock::tick).count();
constexpr float resting_depth = .165f;
constexpr float resting_coat = .42f;
constexpr float burial_offset = .42f, burial_width = .30f;
constexpr auto width = BoardSnowMap::width, height = BoardSnowMap::height;

template <unsigned Size>
constexpr std::array<float, Size> texel_centers() {
    std::array<float, Size> centers{};
    for (unsigned i = 0; i < Size; ++i) centers[i] = (2.f * (i + .5f)) / Size - 1.f;
    return centers;
}

constexpr auto columns = texel_centers<width>();
constexpr auto rows = texel_centers<height>();
constexpr float maximum_touch = tick_seconds * 60.f * .12f;

float smooth_unit(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Depth and burial are monotone across a row before clamping. A negative
// result means that the original per-texel burial still needs evaluating.
float fixed_burial(float first, float last) {
    if (first <= 0.f && last <= 0.f) return 0.f;
    if (first >= burial_width && last >= burial_width) return 1.f;
    return first == last ? smooth_unit(first / burial_width) : -1.f;
}

// Wobble FX Snow, dxu (MIT), snow/docs/noise.mjs and snow/docs/world/ball.mjs
// at 23a6b012003b0ae1994ba65cafcb7a7c25182bf7. The donor uses Chris Wellons'
// public-domain lowbias32 to select the gradients for Perlin's quintic noise.
std::uint32_t scramble(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

float wave(glm::vec2 p) {
    const glm::vec2 origin = glm::floor(p), f = p - origin;
    const auto blend = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    const auto gradient = [&](int dx, int dy) {
        constexpr std::uint32_t increment = 0x9e3779b9u;
        const auto x = std::uint32_t(int(origin.x) + dx), y = std::uint32_t(int(origin.y) + dy);
        const auto seed = scramble(x + scramble(y + increment));
        const float angle = 6.2831853f * (float(scramble(seed + increment) >> 8) / 16777216.f);
        return std::cos(angle) * (f.x - dx) + std::sin(angle) * (f.y - dy);
    };
    return 1.5f * glm::mix(glm::mix(gradient(0, 0), gradient(1, 0), blend.x),
                           glm::mix(gradient(0, 1), gradient(1, 1), blend.x), blend.y);
}

struct DonorMap {
    std::array<glm::vec2, width * height> cling, flakes, splash, shed;
    std::array<glm::vec3, width * height> deck_direction;
    float empty_coat_shed = 0.f;

    DonorMap() {
        for (unsigned z = 0; z < height; ++z) {
            for (unsigned x = 0; x < width; ++x) {
                const auto i = z * width + x;
                // Unfold the donor sphere onto two normalized cube faces. The
                // material samples stay attached to the board as it rotates.
                auto skin = glm::normalize(glm::vec3(columns[x], 1.f, rows[z]));
                deck_direction[i] = skin;
                for (unsigned face = 0; face < 2; ++face, skin.y = -skin.y) {
                    const glm::vec2 xz(skin.x, skin.z), yx(skin.y, skin.x), zy(skin.z, skin.y), xy(skin.x, skin.y);
                    const float patch = .5f + .45f * (wave(xz * 5.f + skin.y * 3.f) + wave(yx * 4.f + 9.f))
                                            + .3f * wave(zy * 14.f + skin.x * 9.f);
                    cling[i][face] = std::max(0.f, patch - .25f) * .5f;
                    flakes[i][face] = .75f + .5f * patch;
                    splash[i][face] = std::max(0.f, patch + .5f * wave(xy * 11.f + 3.f) - .35f);
                    shed[i][face] = std::max(0.f, .3f + patch);
                    if (cling[i][face] > 0.f) {
                        // Bound pickup from zero at full coverage and maximum
                        // burial, including rounding in the smoothstep polynomial.
                        constexpr float upper_burial = 1.f + 4.f * std::numeric_limits<float>::epsilon();
                        const float pickup = maximum_touch * upper_burial * cling[i][face] * resting_coat;
                        const float required = std::nextafter(pickup / shed[i][face],
                                                              std::numeric_limits<float>::infinity());
                        empty_coat_shed = std::max(empty_coat_shed, required);
                    }
                }
            }
        }
    }
};
} // namespace

void BoardSnowMap::step(const BoardCoatingTick& tick, bool landing) {
    step(tick, landing, nullptr);
}

void BoardSnowMap::step(const BoardCoatingTick& tick, bool landing, const ContactSamples* contact) {
    const glm::vec2 drop = tick.touching ? tick.slope * tick.half_extent / resting_depth : glm::vec2(0.f);
    const float depth = tick.touching && !contact ? tick.powder_depth / resting_depth : 0.f;
    const bool touching = tick.touching && (contact || depth + std::abs(drop.x) * columns.back()
                                                            + std::abs(drop.y) * rows.back() > 0.f);
    const float fall = tick.speed < .3f && std::abs(tick.up) > .25f
        ? tick_seconds * .020f * std::clamp(tick.snowfall, 0.f, 1.f) : 0.f;
    if (peak_ == 0.f && !touching && fall == 0.f) return;

    static const DonorMap donor;
    const float shed = tick_seconds * (.012f + std::max(0.f, tick.speed - 1.5f) * .12f);
    const float smack = touching && landing ? std::clamp((tick.landing_speed - 1.f) * .05f, 0.f, 1.f) : 0.f;
    const bool bare_pickup = peak_ == 0.f && fall == 0.f && smack == 0.f;
    if (bare_pickup && shed >= donor.empty_coat_shed) return;
    glm::vec2 peak(0.f);
    if (!touching && fall == 0.f) {
        for (std::size_t i = 0; i < cells.size(); ++i) {
            cells[i] = glm::max(glm::vec2(0.f), cells[i] - shed * donor.shed[i]);
            peak = glm::max(peak, cells[i]);
        }
    } else {
        // Falling snow sees the flat deck or sole, whereas the impact can
        // wrap around the rails according to the folded donor directions.
        const glm::vec2 falling = fall * glm::vec2(smooth_unit((tick.up - .25f) / .75f),
                                                      smooth_unit((-tick.up - .25f) / .75f));
        const auto put = [&](std::size_t i, glm::vec2 coat) {
            cells[i] = glm::clamp(coat + falling * donor.flakes[i] - shed * donor.shed[i], 0.f, max_amount);
            peak = glm::max(peak, cells[i]);
        };
        if (!touching) {
            for (std::size_t i = 0; i < cells.size(); ++i) put(i, cells[i]);
        } else {
            const float touch = std::min(1.f, .15f + tick.speed) * tick_seconds * 60.f * .12f;
            const float uniform_contact = contact && std::all_of(contact->begin() + 1, contact->end(),
                [&](float value) { return value == contact->front(); }) ? contact->front() : -1.f;
            for (unsigned z = 0; z < height; ++z) {
                const float v = rows[z];
                const float row_drop = drop.y * v;
                const auto low_at = [&](float u) { return row_drop + drop.x * u; };
                const auto deck_depth = [&](float low) { return low - tick.up - burial_offset; };
                const auto sole_depth = [&](float low) { return low + tick.up - burial_offset; };
                std::array<float, 3> row{};
                float uniform_depth = uniform_contact;
                if (contact && uniform_depth < 0.f) {
                    const unsigned start = z < height / 2 ? 0 : 3;
                    const float weight = v + float(z < height / 2);
                    for (unsigned j = 0; j < row.size(); ++j)
                        row[j] = std::lerp((*contact)[start + j], (*contact)[start + 3 + j], weight);
                    if (row[0] == row[1] && row[1] == row[2]) uniform_depth = row[0];
                }
                float deck = 0.f, sole = 0.f;
                if (uniform_depth != 0.f) {
                    const float first = low_at(columns.front()), last = low_at(columns.back());
                    deck = fixed_burial(deck_depth(first), deck_depth(last));
                    sole = fixed_burial(sole_depth(first), sole_depth(last));
                }
                const bool pickup = deck != 0.f || sole != 0.f;
                if (bare_pickup && !pickup) continue;

                for (unsigned x = 0; x < width; ++x) {
                    const auto i = z * width + x;
                    auto coat = cells[i];
                    // Only the part of the board in powder picks up snow.
                    // The donor's landing splash can still reach dry texels.
                    if (pickup) {
                        const float u = columns[x];
                        const float low = low_at(u);
                        const unsigned side = x >= width / 2;
                        const float local_depth = uniform_depth >= 0.f ? uniform_depth
                            : contact ? std::lerp(row[side], row[side + 1], u + float(!side))
                                      : std::clamp(depth + low, 0.f, 1.f);
                        const float loose = touch * local_depth;
                        const glm::vec2 buried(deck >= 0.f ? deck : smooth_unit(deck_depth(low) / burial_width),
                                               sole >= 0.f ? sole : smooth_unit(sole_depth(low) / burial_width));
                        coat += loose * buried * donor.cling[i] * glm::max(glm::vec2(0.f), resting_coat - coat);
                    }
                    if (smack > 0.f) {
                        const auto skin = donor.deck_direction[i];
                        const float across = -(skin.x * tick.slope.x + skin.z * tick.slope.y);
                        const float up = skin.y * tick.up;
                        const glm::vec2 wrap(smooth_unit((.95f - across - up) / 1.35f),
                                             smooth_unit((.95f - across + up) / 1.35f));
                        coat += smack * wrap * donor.splash[i];
                    }
                    put(i, coat);
                }
            }
        }
    }
    peak_ = std::max(peak.x, peak.y);
}
} // namespace boarder
