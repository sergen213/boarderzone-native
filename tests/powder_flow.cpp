#include "powder_flow.hpp"
#include "powder_stretch.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
using boarder::DesktopPowderFlow;
using boarder::PowderFlow;
using Deposit = boarder::PowderPlume::Deposit;
constexpr glm::vec3 sun{.6f, -.8f, 0.f};

static_assert(PowderFlow::width == 64 && PowderFlow::height == 26 && PowderFlow::depth == 64 &&
              PowderFlow::cell == .10f, "The phone-quality wake spans 6.4 x 2.6 x 6.4 metres");

void expect(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

template<class Flow = PowderFlow>
std::size_t pixel(int x, int y, int z) {
    return 4 * (x + Flow::width * (y + Flow::height * z));
}

template<class Flow>
void expect_visible_bounds(const Flow& flow) {
    const auto sheet = flow.pixels();
    if (sheet.empty()) {
        expect(flow.visible_begin() == glm::ivec3(0) && flow.visible_end() == glm::ivec3(0),
               "An invisible cloud exposes no bounds from a previous solve");
        return;
    }

    constexpr glm::ivec3 size{Flow::width, Flow::height, Flow::depth};
    expect(sheet.size() == 4u * size.x * size.y * size.z, "The lighting sheet includes every density cell");
    glm::ivec3 begin = size, end(0);
    for (int z = 0; z < size.z; ++z) {
        for (int y = 0; y < size.y; ++y) {
            for (int x = 0; x < size.x; ++x) {
                if (sheet[pixel<Flow>(x, y, z)] == 0) continue;
                const glm::ivec3 occupied{x, y, z};
                begin = glm::min(begin, occupied);
                end = glm::max(end, occupied + 1);
            }
        }
    }
    expect(end != glm::ivec3(0) && flow.visible_begin() == begin && flow.visible_end() == end,
           "Visibility bounds exactly enclose packed density, with an exclusive end");
}

void deposition_and_light() {
    auto flow = std::make_unique<PowderFlow>();
    expect(!flow->active() && !flow->solve(0.f, sun) && flow->pixels().empty(), "New flow has settled air");
    expect_visible_bounds(*flow);
    const Deposit push{{-3.45f, 1.15f, 7.05f}, {2.f, -1.f, 0.f}, .375f, 1.f, 1.8f};
    flow->push(2, std::span(&push, 1));
    expect(flow->active() && flow->solve(0.f, sun), "An airborne source creates a cloud");
    const auto low = flow->low();
    const glm::vec3 cells = low / PowderFlow::cell;
    expect(glm::all(glm::lessThan(glm::abs(cells - glm::round(cells)), glm::vec3(1e-5f))),
           "The box uses world-aligned cells even at negative coordinates");
    const glm::ivec3 at = glm::ivec3((push.position - low) / PowderFlow::cell);
    const auto center = pixel(at.x, at.y, at.z);
    const auto packed = flow->pixels();
    expect_visible_bounds(*flow);
    expect(packed[center] > 127 && packed[center] < 255 && packed[pixel(0,0,0)] == 0,
           "A centered deposit preserves density above one at its world cell, not a sheet edge");
    expect(packed[center+1] < packed[center+2] && packed[center+2] < 255,
           "The cloud filters sunlight more strongly than skylight");

    const std::vector baseline(packed.begin(), packed.end());
    expect(flow->solve(0.f, glm::vec3(-sun.x, sun.y, sun.z)), "Relighting preserves the cloud");
    int relit = 0;
    for (std::size_t i = 0; i < baseline.size(); i += 4) {
        expect(packed[i] == baseline[i] && packed[i+2] == baseline[i+2] && packed[i+3] == 0,
               "Direct relighting leaves density, sky and padding unchanged");
        relit += packed[i+1] != baseline[i+1];
    }
    expect(relit > 0, "Sun direction changes the pattern of occlusion");
    expect(flow->solve(0.f, sun) && std::ranges::equal(baseline, flow->pixels()),
           "Returning to the same sun gives exactly the original lighting");

    flow->push(25, {});
    expect(flow->solve(0.f, sun) && !std::ranges::equal(baseline, flow->pixels()),
           "After emission stops the cloud keeps moving and thinning");
    flow->push(200, {});
    expect(!flow->active() && !flow->solve(0.f, sun) && flow->pixels().empty(), "Quiet ticks eventually clear the volume");
    expect_visible_bounds(*flow);
}

template<class Flow>
std::size_t world_pixel(const Flow& flow, glm::vec3 position) {
    const glm::vec3 cell = glm::floor((position - flow.low()) / Flow::cell);
    expect(glm::all(glm::greaterThanEqual(cell, glm::vec3(0))) &&
           glm::all(glm::lessThan(cell, glm::vec3(Flow::width, Flow::height, Flow::depth))),
           "The flow box still contains the world probe");
    return pixel<Flow>(int(cell.x), int(cell.y), int(cell.z));
}

template<class Flow = PowderFlow>
int stretch_component(std::span<const std::uint8_t> sheet, std::size_t cell, unsigned component) {
    constexpr std::size_t width = Flow::width;
    const auto texel = (cell / width) * (3 * width) + cell % width + (component / 2) * width;
    const auto low_byte = 4 * texel + 2 * (component % 2);
    return int(sheet[low_byte]) + 256 * int(sheet[low_byte + 1]) - 32768;
}

template<class Flow>
glm::ivec3 stretch_at(const Flow& flow, glm::vec3 position, unsigned field) {
    const auto cell = world_pixel(flow, position) / 4;
    const auto sheet = flow.stretch();
    return {stretch_component<Flow>(sheet, cell, 3 * field),
            stretch_component<Flow>(sheet, cell, 3 * field + 1),
            stretch_component<Flow>(sheet, cell, 3 * field + 2)};
}

bool stretch_is_zero(const PowderFlow& flow, unsigned field) {
    const auto sheet = flow.stretch();
    constexpr auto cells = PowderFlow::width * PowderFlow::height * PowderFlow::depth;
    expect(sheet.size() == 12 * cells, "A visible cloud packs three complete stretch panels");
    for (std::size_t cell = 0; cell < cells; ++cell)
        for (unsigned axis = 0; axis < 3; ++axis)
            if (stretch_component(sheet, cell, 3 * field + axis) != 0) return false;
    return true;
}

void stretch_rounds_half_away_from_zero() {
    std::array<std::uint8_t, 12> bytes{};
    const auto near = std::nextafter(.5f, 0.f);
    boarder::pack_powder_stretch(bytes, 1, 0, glm::vec3(near, .5f, 1.5f) / 4096.f,
                                glm::vec3(-near, -.5f, -1.5f) / 4096.f);
    constexpr std::array expected{0, 1, 2, 0, -1, -2};
    for (unsigned i = 0; i < expected.size(); ++i) {
        const int value = int(bytes[2 * i]) + 256 * int(bytes[2 * i + 1]) - 32768;
        expect(value == expected[i], "Positive and negative stretch ties round away from zero, not adjacent values");
    }
}

void stretch_follows_air() {
    auto flow = std::make_unique<PowderFlow>();
    const Deposit still{{.05f, .05f, .05f}, {0.f, 0.f, 0.f}, .3f, 0.f, 1.4f};
    flow->push(0, std::span(&still, 1));
    expect(flow->solve(0.f, sun) && flow->stretch_ticks() == 1,
           "The first airborne deposit starts the clock at one tick");
    expect(stretch_is_zero(*flow, 0) && stretch_is_zero(*flow, 1),
           "Settling dust cannot move either field when the first air step is still");

    for (int sign : {1, -1}) {
        flow->reset();
        Deposit jet = still;
        jet.velocity = float(sign) * glm::vec3(2.f, -1.4f, 1.f);
        flow->push(0, std::span(&jet, 1));
        expect(flow->solve(-6.f * sign, sun), "The tilted jet emits against the ambient wind");
        const auto near = stretch_at(*flow, jet.position, 0);
        const auto far = stretch_at(*flow, jet.position + glm::vec3(1.f, 0.f, 0.f), 0);
        expect(sign * near.x < 0 && sign * near.y > 0 && sign * near.z < 0,
               "Noise in the jet backtraces along all three signed components, including its tilt");
        expect(sign * far.x > 0 && near == stretch_at(*flow, jet.position, 1),
               "Both fields follow the ambient wind outside the opposing jet and agree before a turn");
    }

    flow->reset();
    Deposit pulse = still;
    pulse.radius = .25f;
    pulse.velocity = {40.f, 0.f, 0.f};
    flow->push(0, std::span(&pulse, 1));
    expect(flow->solve(0.f, sun), "The pressure pulse still emits a visible cloud");
    const glm::vec3 beyond = pulse.position + glm::vec3(5 * PowderFlow::cell, 0.f, 0.f);
    expect(stretch_at(*flow, beyond, 0).x < 0,
           "Air displaced by pressure travels beyond the source's direct kick");
}

void expect_stretch_backtrace(const PowderFlow& flow, std::span<const std::uint8_t> previous, glm::vec3 jet) {
    // One tick after B cleared, its displacement is the single backward
    // step in metres. It gives an independent departure point for A.
    constexpr glm::ivec3 stride{1, PowderFlow::width, PowderFlow::width * PowderFlow::height};
    const auto center = int(world_pixel(flow, jet) / 4);
    const auto sheet = flow.stretch();
    bool sampled_neighbors = false;
    for (int dz = -2; dz <= 2; ++dz)
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                const int at = center + dx + dy * stride.y + dz * stride.z;
                const glm::vec3 move{stretch_component(sheet, at, 3), stretch_component(sheet, at, 4),
                                     stretch_component(sheet, at, 5)};
                const glm::vec3 shift = move / (4096.f * PowderFlow::cell);
                const auto cell = glm::ivec3(glm::floor(shift));
                const auto part = shift - glm::vec3(cell);
                const int base = at + cell.x + cell.y * stride.y + cell.z * stride.z;
                float carried = 0.f;
                for (unsigned corner = 0; corner < 8; ++corner) {
                    const int x = corner & 1, y = (corner >> 1) & 1, z = corner >> 2;
                    const auto weight = (x ? part.x : 1.f - part.x) * (y ? part.y : 1.f - part.y) *
                                        (z ? part.z : 1.f - part.z);
                    carried += weight * stretch_component(previous, base + x + y * stride.y + z * stride.z, 0);
                }
                // Encoding rounds both fields, including the coordinate used for the interpolation.
                expect(std::abs(carried + move.x - stretch_component(sheet, at, 0)) <= 4.f,
                       "A spatially varying field follows the trilinear backtrace of the air");
                sampled_neighbors |= std::abs(carried - stretch_component(previous, at, 0)) > 8.f;
            }
    expect(sampled_neighbors, "The jet has enough shear to distinguish a backtrace from a same-cell offset");
}

void stretch_turns() {
    auto flow = std::make_unique<PowderFlow>();
    auto sought = std::make_unique<PowderFlow>();
    const Deposit stream{{.05f, .05f, .05f}, {2.f, -.9f, .75f}, .3f, 0.f, .8f};
    constexpr unsigned first = 12;
    unsigned fed = 0;
    const auto present = [&](unsigned age) {
        while (fed < age) {
            const auto deposits = fed % 5 == 0 ? std::span(&stream, 1) : std::span<const Deposit>{};
            flow->push(first + fed, deposits);
            if (fed < 75) sought->push(first + fed, deposits);
            ++fed;
        }
        expect(flow->solve(0.f, sun) && flow->stretch_ticks() == age,
               "Turn timing counts simulation ticks from the first deposit, not world time or draw count");
    };

    present(37);
    expect(!stretch_is_zero(*flow, 0) && !stretch_is_zero(*flow, 1),
           "Both fields still travel just before the half-turn");
    present(38);
    expect(!stretch_is_zero(*flow, 0) && stretch_is_zero(*flow, 1),
           "Only the half-offset field clears on crossing the half-turn");
    const auto half_turn = flow->stretch();
    const std::vector before_backtrace(half_turn.begin(), half_turn.end());
    const auto backtrace_low = flow->low();
    present(39);
    expect(!stretch_is_zero(*flow, 1), "The half-offset field resumes transport the very next tick");
    expect(flow->low() == backtrace_low, "The one-step backtrace uses an unchanged grid origin");
    expect_stretch_backtrace(*flow, before_backtrace, stream.position);

    present(74);
    expect(!stretch_is_zero(*flow, 0) && !stretch_is_zero(*flow, 1),
           "Both fields still travel just before the full turn");
    present(75);
    expect(stretch_is_zero(*flow, 0) && !stretch_is_zero(*flow, 1),
           "Only the unshifted field clears on crossing the full turn");
    expect(sought->solve(0.f, sun) && sought->stretch_ticks() == 75 && sought->low() == flow->low() &&
               std::ranges::equal(sought->stretch(), flow->stretch()),
           "Reusing an editable airborne prefix across a turn agrees with seeking directly to it");
    present(76);
    expect(!stretch_is_zero(*flow, 0), "The unshifted field resumes transport the very next tick");
}

void stretch_restarts_after_idle() {
    auto flow = std::make_unique<PowderFlow>();
    const Deposit dust{{.05f, .05f, .05f}, {1.f, -.5f, .4f}, .3f, 0.f, 1.f};
    const auto deposit = std::span(&dust, 1);
    flow->push(5, deposit);
    flow->push(10, deposit);
    flow->push(800, {});
    expect(!flow->solve(0.f, sun) && flow->stretch().empty(),
           "An expired cloud does not expose its old displacement texture");

    flow->push(909, deposit);
    expect(flow->solve(0.f, sun) && flow->stretch_ticks() == 905,
           "An emission after 899 quiet ticks keeps the original clock even if no cloud was visible");
    flow->push(1809, deposit);
    expect(flow->solve(0.f, sun) && flow->stretch_ticks() == 1,
           "Exactly 900 ticks after the last emission starts a new turn");
    auto fresh = std::make_unique<PowderFlow>();
    fresh->push(1809, deposit);
    expect(fresh->solve(0.f, sun) && fresh->low() == flow->low() &&
               std::ranges::equal(fresh->stretch(), flow->stretch()),
           "A restarted cloud carries no displacement from the expired cloud");
    flow->reset();
    expect(!flow->solve(0.f, sun) && flow->stretch().empty() && flow->stretch_ticks() == 0,
           "Reset clears both the visible stretch sheet and its phase clock");
}

void dust_shadows_clear_air() {
    boarder::HeightField flat{16, 16, 1.f, std::vector<float>(16 * 16, .4f)};
    auto flow = std::make_unique<PowderFlow>();
    const Deposit dust{{6.05f, .05f, 6.05f}, {0.f, 0.f, 0.f}, .14f, 0.f, 2.f};
    flow->push(0, std::span(&dust, 1));
    expect(flow->solve(0.f, {0.f, -1.f, 0.f}, &flat), "The dust hovers over the floor");
    const auto shaded = world_pixel(*flow, dust.position + glm::vec3(0.f, .4f, 0.f));
    const auto clear = world_pixel(*flow, dust.position + glm::vec3(.8f, .4f, 0.f));
    const auto atlas = flow->pixels();
    expect(atlas[shaded] == 0 && atlas[shaded + 1] < 240,
           "The shadow reaches a solid receiver below the occupied dust cells");
    expect(atlas[clear] == 0 && atlas[clear + 1] == 255,
           "A nearby receiver with a clear path to the sun has full transmission");
    expect_visible_bounds(*flow);

    std::ranges::fill(flat.heights, -10.f);
    flow->push(1, {});
    expect(flow->active() && !flow->solve(0.f, {0.f, -1.f, 0.f}, &flat) && flow->pixels().empty(),
           "A buried source is invisible even while its inputs remain active");
    expect_visible_bounds(*flow);
}

void floor_through_voxel_center() {
    auto flow = std::make_unique<PowderFlow>();
    boarder::HeightField flat{16, 16, 1.f, std::vector<float>(16 * 16, .05f)};
    const Deposit dust{{6.05f, 0.f, 6.05f}, {0.f, 0.f, 0.f}, .2f, 0.f, 1.f};
    flow->push(0, std::span(&dust, 1));
    expect(flow->solve(0.f, sun, &flat), "A flat floor leaves the upper half of a burst airborne");
    expect(flow->pixels()[world_pixel(*flow, {6.05f, -.05f, 6.05f})] > 0 &&
           flow->pixels()[world_pixel(*flow, {6.05f, .05f, 6.05f})] == 0,
           "A grid centre exactly on the floor is solid even at a nonbinary pitch");
}

float center_x(const PowderFlow& flow) {
    std::uint64_t mass = 0, moment = 0;
    const auto sheet = flow.pixels();
    for (int z = 0; z < PowderFlow::depth; ++z) {
        for (int y = 0; y < PowderFlow::height; ++y) {
            for (int x = 0; x < PowderFlow::width; ++x) {
                const unsigned encoded = sheet[pixel(x, y, z)];
                const unsigned density = encoded * encoded;
                mass += density;
                moment += x * density;
            }
        }
    }
    expect(mass > 0, "The cloud remains measurable");
    return flow.low().x + PowderFlow::cell * (.5f + float(moment) / mass);
}

void subcell_carriers_and_source_age() {
    auto flow = std::make_unique<PowderFlow>();
    const Deposit carrier{{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, .04f, 0.f, .8f};
    flow->push(0, std::span(&carrier, 1));
    expect(flow->solve(0.f, sun) && flow->pixels()[world_pixel(*flow, carrier.position)] > 0,
           "A narrow carrier on a vertex contributes to the adjoining voxels");

    flow->reset();
    const Deposit fine{{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, .035f, 0.f, .21f};
    flow->push(4, std::span(&fine, 1));
    expect(flow->solve(0.f, sun), "A fine carrier at a voxel corner survives thinning");
    for (unsigned corner = 0; corner < 8; ++corner) {
        const glm::vec3 offset = glm::vec3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1) - .5f;
        expect(flow->pixels()[world_pixel(*flow, fine.position + offset * PowderFlow::cell)] > 0,
               "The dust reaches all cells that share the corner");
    }

    flow->reset();
    const Deposit drifting{{.0625f, .0625f, .0625f}, {5.f, -.3f, 0.f}, .25f, 0.f, 1.4f};
    flow->push(0, std::span(&drifting, 1));
    expect(flow->solve(0.f, sun), "A fresh moving source is still at its physical location");
    const float fresh_x = center_x(*flow);
    flow->push(4, {});
    expect(flow->solve(0.f, sun) && center_x(*flow) > fresh_x + .1f,
           "Source age affects movement even before the integration interval ends");
}

void overlapping_carriers_keep_pushing() {
    auto flow = std::make_unique<PowderFlow>();
    const Deposit touch{{.0625f, .0625f, .0625f}, {6.f, 0.f, 0.f}, .1f, 0.f, .14f};
    Deposit single = touch;
    single.amount *= 4.f;
    flow->push(0, std::span(&single, 1));
    flow->push(4, {});
    expect(flow->solve(0.f, sun), "A single push creates dust within the first batch");
    const float partial_one = center_x(*flow);
    flow->push(9, {});
    expect(flow->solve(0.f, sun), "A single push leaves dust to carry forward");
    const float one = center_x(*flow);

    flow->reset();
    const std::array touches{touch, touch, touch, touch};
    flow->push(0, touches);
    flow->push(4, {});
    expect(flow->solve(0.f, sun) && center_x(*flow) > partial_one + .01f,
           "Overlapping carriers already move their dust farther within the emission batch");
    flow->push(9, {});
    expect(flow->solve(0.f, sun) && center_x(*flow) > one + .015f,
           "Overlapping carriers move a cloud farther than one push with the same dust mass");
}

void fast_trail_and_contact() {
    auto flow = std::make_unique<PowderFlow>();
    auto sought = std::make_unique<PowderFlow>();
    const Deposit impact{{.05f, .05f, .05f}, {0.f, 0.f, 0.f}, .375f, 0.f, .55f};
    flow->push(0, std::span(&impact, 1));
    sought->push(0, std::span(&impact, 1));
    expect(flow->solve(0.f, sun), "The first impact is visible before the rider advances");

    // These carriers trail 2.4–2.92 metres behind the first impact. The old
    // four-metre volume clipped them when it recentered on the next contact.
    const std::array donors{
        Deposit{{-2.35f, .05f, .05f}, {0.f, 0.f, 0.f}, .035f, 0.f, 1.6f},
        Deposit{{-2.65f, .05f, .35f}, {0.f, 0.f, 0.f}, .035f, 0.f, 1.6f},
        Deposit{{-2.85f, .05f, -.25f}, {0.f, 0.f, 0.f}, .035f, 0.f, 1.6f},
    };
    std::array<Deposit, 81> wake;
    std::ranges::copy(donors, wake.begin());
    for (unsigned i = 0; i < wake.size() - donors.size() - 1; ++i)
        wake[donors.size() + i] = {{2.25f + .1f * (i % 10), .05f, .85f + .1f * (i / 10)},
                                  {0.f, 0.f, 0.f}, .035f, 0.f, .8f};
    const Deposit next_contact{{2.25f, .05f, .05f}, {0.f, 0.f, 0.f}, .375f, 0.f, .15f};
    wake.back() = next_contact;
    flow->push(29, wake);
    expect(flow->pixels().empty(), "A pending recenter hides the old density sheet");
    expect_visible_bounds(*flow);
    expect(flow->solve(0.f, sun), "Dense carriers compete with a new contact while the rider advances");
    expect(flow->pixels()[world_pixel(*flow, impact.position)] > 20,
           "The volume shifts only as far as needed and retains the impact behind the rider");
    expect(flow->pixels()[world_pixel(*flow, next_contact.position)] > 20,
           "The source budget retains a broad contact under a busy carrier cap");
    for (const auto& donor : donors)
        expect(flow->pixels()[world_pixel(*flow, donor.position)] > 20,
               "Previously clipped carriers still contribute density in the world-space wake");
    expect_visible_bounds(*flow);

    sought->push(29, wake);
    expect(sought->solve(0.f, sun) && sought->low() == flow->low() &&
               std::ranges::equal(sought->pixels(), flow->pixels()) &&
               std::ranges::equal(sought->stretch(), flow->stretch()) &&
               sought->visible_begin() == flow->visible_begin() && sought->visible_end() == flow->visible_end(),
           "Seeking directly into the extended wake reproduces its density, stretch and visible bounds");

    // One new contact keeps the box visible after the old wake's last batch
    // expires, so stale atlas cells cannot hide behind an empty result.
    flow->push(150, std::span(&impact, 1));
    expect(flow->solve(0.f, sun) && flow->pixels()[world_pixel(*flow, impact.position)] > 20,
           "A fresh impact stays visible after the old wake expires");
    expect(flow->pixels()[world_pixel(*flow, next_contact.position)] == 0,
           "The expired contact clears from the still-visible volume");
    for (const auto& donor : donors)
        expect(flow->pixels()[world_pixel(*flow, donor.position)] == 0,
               "The expired donor wake leaves no packed density");
    expect_visible_bounds(*flow);
}

void signed_wind() {
    auto flow = std::make_unique<PowderFlow>();
    const Deposit deposit{{.0625f, .0625f, .0625f}, {0.f, 0.f, 0.f}, .3f, 0.f, 1.4f};
    flow->push(0, std::span(&deposit, 1));
    flow->push(49, {});
    expect(flow->solve(6.f, sun), "The forward breeze carries a cloud");
    const float forward = center_x(*flow);
    expect(flow->solve(-6.f, sun), "The reverse breeze carries a cloud");
    const float reverse = center_x(*flow);
    expect(forward > deposit.position.x + .05f && reverse < deposit.position.x - .05f,
           "Changing wind sign moves the same cloud to opposite sides of the source");
}

void sloping_floor() {
    boarder::HeightField slope{16, 16, 1.f, std::vector<float>(16 * 16)};
    for (unsigned z = 0; z < slope.rows; ++z)
        for (unsigned x = 0; x < slope.columns; ++x)
            slope.heights[z * slope.columns + x] = .5f * (float(x) + 1.f - 6.f);

    auto flow = std::make_unique<PowderFlow>();
    const Deposit deposit{{6.05f, -.05f, 6.05f}, {2.f, 1.f, 0.f}, .375f, 1.f, 1.5f};
    flow->push(0, std::span(&deposit, 1));
    expect(flow->solve(0.f, sun), "The source spans both sides without terrain");
    const auto uphill = world_pixel(*flow, deposit.position - glm::vec3(.4f, 0.f, 0.f));
    const auto downhill = world_pixel(*flow, deposit.position + glm::vec3(.4f, 0.f, 0.f));
    expect(flow->pixels()[uphill] > 0 && flow->pixels()[downhill] > 0, "The unoccluded source fills both probes");
    expect(flow->solve(0.f, sun, &slope), "The terrain still leaves part of the burst airborne");
    expect(flow->pixels()[uphill] == 0 && flow->pixels()[downhill] > 0,
           "A slope blocks the uphill injection without blocking air at the same downhill height");

    flow->push(25, {});
    expect(flow->solve(0.f, sun, &slope), "The cloud continues to flow above the slope");
    const glm::vec3 low = flow->low();
    const auto sheet = flow->pixels();
    for (int z = 0; z < PowderFlow::depth; ++z) {
        for (int x = 0; x < PowderFlow::width; ++x) {
            const auto ground = boarder::ride_surface_height(slope, low.x + (x + .5f) * PowderFlow::cell,
                                                            low.z + (z + .5f) * PowderFlow::cell);
            for (int y = 0; y < PowderFlow::height; ++y)
                if (low.y + (y + .5f) * PowderFlow::cell > ground + 1e-5)
                    expect(sheet[pixel(x, y, z)] == 0, "Transport never carries density into the slope");
        }
    }
}

void replay_and_reset() {
    auto sequential = std::make_unique<PowderFlow>();
    auto sought = std::make_unique<PowderFlow>();
    const auto feed = [](PowderFlow& flow, unsigned tick) {
        const auto t = float(tick);
        const Deposit push{{3.f + .014f * t, -2.f + .04f * std::sin(t), -.09f * std::cos(t)},
                           {4.f, -2.f, (tick % 2 == 0 ? -3.f : 3.f)}, .23f, 1.4f, .7f};
        flow.push(tick, tick % 4 == 0 ? std::span(&push, 1) : std::span<const Deposit>{});
    };
    constexpr unsigned rewind_to = 132, end = 153;
    glm::vec3 saved_low{};
    std::vector<std::uint8_t> saved, saved_stretch;
    for (unsigned tick = 0; tick <= end; ++tick) {
        feed(*sequential, tick);
        feed(*sought, tick);
        // A sparse presentation stream runs the same field as a direct seek.
        if (tick % 11 == 0 || tick == rewind_to || tick == end) {
            expect(sequential->solve(1.5f, sun), "Continuous bursts keep a nonempty cloud");
            if (tick == rewind_to) {
                saved_low = sequential->low();
                const auto pixels = sequential->pixels();
                const auto stretch = sequential->stretch();
                saved.assign(pixels.begin(), pixels.end());
                saved_stretch.assign(stretch.begin(), stretch.end());
            }
        }
    }
    const auto matches_end = [&] {
        return sought->low() == sequential->low() && sought->stretch_ticks() == end + 1 &&
               std::ranges::equal(sought->pixels(), sequential->pixels()) &&
               std::ranges::equal(sought->stretch(), sequential->stretch());
    };
    expect(sought->solve(1.5f, sun) && matches_end(),
           "A direct seek matches sequential presentations byte for byte");
    expect(sought->solve(1.5f, sun) && matches_end(), "Repeated draws cannot advance the simulation");

    sought->reset();
    expect(!sought->active() && !sought->solve(1.5f, sun) && sought->pixels().empty(), "Reset drops pending and presented dust");
    expect_visible_bounds(*sought);
    for (unsigned tick = 0; tick <= rewind_to; ++tick) feed(*sought, tick);
    expect(sought->solve(1.5f, sun) && sought->low() == saved_low && sought->stretch_ticks() == rewind_to + 1 &&
               std::ranges::equal(sought->pixels(), saved) && std::ranges::equal(sought->stretch(), saved_stretch),
           "A rewind after the history wrapped reproduces the previous cloud exactly");
    for (unsigned tick = rewind_to + 1; tick <= end; ++tick) feed(*sought, tick);
    expect(sought->solve(1.5f, sun) && matches_end(),
           "Returning forward after a rewind restores the same trail");
    for (int axis = 0; axis < 3; ++axis)
        expect(std::isfinite(sought->low()[axis]), "Sustained moving plumes keep a finite box");
}

void editable_batch_reuses_only_unchanged_history() {
    boarder::HeightField floor{16, 16, 1.f, std::vector<float>(16 * 16, .05f)};
    auto warm = std::make_unique<PowderFlow>();
    auto cold = std::make_unique<PowderFlow>();
    const Deposit held{{6.0625f, -.125f, 6.0625f}, {.5f, 0.f, -.5f}, .3f, .2f, 1.f};
    const auto feed_prefix = [&](PowderFlow& flow) {
        for (unsigned tick : {0u, 5u, 10u}) flow.push(tick, std::span(&held, 1));
    };
    feed_prefix(*warm);
    for (unsigned tick : {15u, 17u, 18u, 19u, 20u}) {
        const bool emit = tick >= 17 && tick < 19;
        const auto deposits = emit ? std::span(&held, 1) : std::span<const Deposit>{};
        if (tick == 18) std::ranges::fill(floor.heights, -.15f);
        const float wind = tick < 19 ? 2.f : -2.f;
        warm->push(tick, deposits);
        cold->reset();
        feed_prefix(*cold);
        if (tick > 17) cold->push(17, std::span(&held, 1));
        if (tick > 18) cold->push(18, std::span(&held, 1));
        cold->push(tick, deposits);
        expect(warm->solve(wind, sun, &floor) && cold->solve(wind, sun, &floor) &&
               warm->low() == cold->low() && std::ranges::equal(warm->pixels(), cold->pixels()),
               "Reusing complete batches must not reuse the latest deposits, old terrain or old wind");
    }
}

template<class Flow>
void completed_batches_match_a_fresh_solve() {
    auto continuous = std::make_unique<Flow>();
    auto direct = std::make_unique<Flow>();
    const Deposit held{{.05f, .05f, .05f}, {.5f, -.45f, .35f}, .24f, .2f, .9f};
    const Deposit extra{held.position, {-2.f, -.6f, .1f}, .24f, .5f, 1.3f};
    const auto initial = std::span(&held, 1), edit = std::span(&extra, 1);
    continuous->push(0, initial);
    continuous->push(4, {});
    expect(continuous->solve(.7f, sun), "The unedited batch is visible before its final tick is amended");
    const auto pixels = continuous->pixels();
    const std::vector before(pixels.begin(), pixels.end());
    continuous->push(4, edit);
    expect(continuous->solve(.7f, sun) && !std::ranges::equal(before, continuous->pixels()),
           "A same-tick deposit following a completed batch is not ignored");

    for (unsigned tick : {4u, 5u, 14u, 35u, 37u, 38u, 40u}) {
        continuous->push(tick, {});
        direct->reset();
        direct->push(0, initial);
        direct->push(4, edit);
        direct->push(tick, {});
        expect(continuous->solve(.7f, sun) && direct->solve(.7f, sun) &&
                   continuous->low() == direct->low() &&
                   std::ranges::equal(continuous->pixels(), direct->pixels()) &&
                   std::ranges::equal(continuous->stretch(), direct->stretch()),
               "A completed, skipped or amended batch matches a fresh solve through the noise reset");
    }
}

void retained_history_sets_origin() {
    auto full = std::make_unique<PowderFlow>();
    auto window = std::make_unique<PowderFlow>();
    // Enter the window already to the right of the old box's centre. The
    // earlier approach must have no influence once its deposits have expired.
    const Deposit approach{{-.9375f, .0625f, .0625f}, {0.f, 0.f, 0.f}, .2f, 0.f, 1.f};
    const Deposit dust{{.0625f, .0625f, .0625f}, {0.f, 0.f, 0.f}, .2f, 0.f, 1.f};
    full->push(0, std::span(&approach, 1));
    full->push(25, std::span(&dust, 1));
    for (unsigned tick = 100; tick <= 300; tick += 5) {
        full->push(tick, std::span(&dust, 1));
        window->push(tick, std::span(&dust, 1));
    }
    expect(full->solve(0.f, sun) && window->solve(0.f, sun) && full->low() == window->low() &&
           std::ranges::equal(full->pixels(), window->pixels()),
           "Starting from just the retained trail reproduces both alignment and density");
}

template<class Flow>
float density_mass(const Flow& flow) {
    const auto sheet = flow.pixels();
    const auto begin = flow.visible_begin(), end = flow.visible_end();
    float sum = 0.f;
    for (int z = begin.z; z < end.z; ++z)
        for (int y = begin.y; y < end.y; ++y)
            for (int x = begin.x; x < end.x; ++x) {
                const float root = sheet[pixel<Flow>(x, y, z)] / 255.f;
                sum += 4.f * root * root;
            }
    return sum * Flow::cell * Flow::cell * Flow::cell;
}

void desktop_sampling_and_units() {
    auto desktop = std::make_unique<DesktopPowderFlow>();
    auto mobile = std::make_unique<PowderFlow>();
    const Deposit burst{{-3.4375f, 1.1825f, 7.0125f}, {2.f, 0.f, 0.f}, .15f, 0.f, 1.25f};
    constexpr glm::vec3 overhead{0.f, -1.f, 0.f};
    desktop->push(0, std::span(&burst, 1));
    mobile->push(0, std::span(&burst, 1));
    expect(desktop->solve(0.f, overhead) && mobile->solve(0.f, overhead), "Both pitches show the same small burst");
    expect_visible_bounds(*desktop);

    const auto fine = desktop->visible_end() - desktop->visible_begin();
    const auto coarse = mobile->visible_end() - mobile->visible_begin();
    expect(glm::all(glm::greaterThan(fine, coarse)) &&
           glm::all(glm::lessThan(glm::abs(glm::vec3(fine) * DesktopPowderFlow::cell -
                                           glm::vec3(coarse) * PowderFlow::cell), glm::vec3(PowderFlow::cell))),
           "Desktop resolves more cloud samples across the same physical burst");
    const float mobile_mass = density_mass(*mobile);
    expect(std::abs(density_mass(*desktop) - mobile_mass) < .1f * mobile_mass,
           "Finer cells preserve the emitted density in cubic metres");
    const auto origin_cells = desktop->low() / DesktopPowderFlow::cell;
    expect(glm::all(glm::lessThan(glm::abs(origin_cells - glm::round(origin_cells)), glm::vec3(1e-4f))),
           "The desktop atlas origin snaps to world cells even at negative coordinates");
    const float backtrack = stretch_at(*desktop, burst.position, 0).x / 4096.f;
    expect(backtrack > -.03f && backtrack < -.005f,
           "One tick of jet backtracking is packed in metres, not in desktop cells");

    const auto sheet = desktop->pixels();
    const auto receiver = world_pixel(*desktop, burst.position + glm::vec3(0.f, .38f, 0.f));
    const auto outside = world_pixel(*desktop, burst.position + glm::vec3(.5f, .38f, 0.f));
    expect(sheet[receiver] == 0 && sheet[receiver + 1] < sheet[receiver + 2] && sheet[receiver + 2] < 255,
           "The fine atlas lights clear receiver cells beyond the visible dust bounds");
    expect(sheet[outside] == 0 && sheet[outside + 1] == 255 && sheet[outside + 2] == 255,
           "Texels outside the projected desktop cloud retain full light");
}

void desktop_window_replay_and_expiry() {
    auto flow = std::make_unique<DesktopPowderFlow>();
    const Deposit burst{{1.1f, -.27f, -3.54f}, {.8f, -.2f, 0.f}, .15f, .2f, 1.25f};
    constexpr glm::vec3 slanted{-1.f, -1.f, 0.f};
    flow->push(4, std::span(&burst, 1));
    flow->push(6, {});
    expect(flow->solve(0.f, slanted), "The desktop burst stays visible after emission stops");
    const auto low = flow->low();
    const auto old_center = world_pixel(*flow, burst.position);
    const auto old_receiver = world_pixel(*flow, burst.position + glm::vec3(.36f, .36f, 0.f));
    expect(flow->pixels()[old_center] > 0 && flow->pixels()[old_receiver + 1] < 255,
           "The original window contains density and a projected shadow");
    {
        const auto age = flow->stretch_ticks();
        const auto pixels = flow->pixels();
        const auto stretch = flow->stretch();
        const std::vector saved_pixels(pixels.begin(), pixels.end()), saved_stretch(stretch.begin(), stretch.end());
        flow->release();
        expect(flow->active() && flow->low() == low && flow->stretch_ticks() == age &&
               flow->pixels().empty() && flow->stretch().empty(),
               "Releasing desktop storage hides the atlas without dropping replay inputs");
        expect_visible_bounds(*flow);
        expect(flow->solve(0.f, slanted) &&
               std::ranges::equal(saved_pixels, flow->pixels()) && std::ranges::equal(saved_stretch, flow->stretch()),
               "Reseeking after release reproduces the lit cloud and stretch byte for byte");
    }

    Deposit moved = burst;
    moved.position.x += 12.f;
    flow->push(7, std::span(&moved, 1));
    expect(flow->solve(0.f, slanted) && flow->low() != low && flow->pixels()[world_pixel(*flow, moved.position)] > 0,
           "A discontinuous deposit recenters the desktop cloud at the new contact");
    expect_visible_bounds(*flow);
    expect(flow->pixels()[old_center] == 0 && flow->pixels()[old_receiver + 1] == 255,
           "Refolding a disjoint window clears both stale density and stale projected light");

    flow->push(207, {});
    expect(!flow->active() && !flow->solve(0.f, slanted) && flow->pixels().empty() && flow->stretch().empty(),
           "Expiry publishes neither desktop density nor stretch from the previous wake");
    expect_visible_bounds(*flow);
}

} // namespace

int main() try {
    deposition_and_light();
    stretch_rounds_half_away_from_zero();
    stretch_follows_air();
    stretch_turns();
    stretch_restarts_after_idle();
    dust_shadows_clear_air();
    floor_through_voxel_center();
    subcell_carriers_and_source_age();
    overlapping_carriers_keep_pushing();
    fast_trail_and_contact();
    signed_wind();
    sloping_floor();
    replay_and_reset();
    editable_batch_reuses_only_unchanged_history();
    completed_batches_match_a_fresh_solve<PowderFlow>();
    completed_batches_match_a_fresh_solve<DesktopPowderFlow>();
    retained_history_sets_origin();
    desktop_sampling_and_units();
    desktop_window_replay_and_expiry();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
