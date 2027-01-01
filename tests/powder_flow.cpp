// The powder volume's kernels on both backends. Run under tests/mesa-display.sh.
#include "powder_flow.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

#include "offscreen_renderer.hpp"

namespace {
using boarder::DesktopPowderFlow;
using boarder::PowderFlow;
using Deposit = boarder::PowderPlume::Deposit;
namespace render = hr::render;
constexpr glm::vec3 sun{.6f, -.8f, 0.f};
render::Compute* compute = nullptr;

static_assert(PowderFlow::width == 64 && PowderFlow::height == 26 && PowderFlow::depth == 64 &&
              PowderFlow::cell == .10f, "The phone-quality wake spans 6.4 x 2.6 x 6.4 metres");

void expect(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

std::vector<std::uint8_t> read(render::BufferHandle buffer, std::size_t bytes) {
    std::vector<std::uint8_t> data(bytes);
    expect(compute->readBuffer(buffer, 0, std::as_writable_bytes(std::span(data))), "The atlas cannot be read back");
    return data;
}

// What a solve shows.
struct Picture {
    glm::vec3 low;
    unsigned ticks;
    std::vector<std::uint8_t> pixels, stretch;
    bool operator==(const Picture&) const = default;
};

// A flow and the atlases of its last solve. Empty when nothing is airborne.
template<class Flow>
struct Cloud {
    static constexpr std::size_t cells = std::size_t(Flow::width) * Flow::height * Flow::depth;
    Flow flow;
    std::vector<std::uint8_t> pixels, stretch;

    void push(unsigned tick, std::span<const Deposit> deposits, const boarder::RiderBodyTick* body = nullptr) {
        flow.push(tick, deposits, body);
    }
    // One frame as the game records it, without reading the atlases back.
    bool frame(float wind, glm::vec3 toward_sun, const boarder::HeightField* terrain = nullptr, unsigned batches = ~0u) {
        flow.advance(*compute, wind, terrain, batches);
        if (!flow.place()) return false;
        flow.solve(toward_sun);
        return true;
    }
    bool solve(float wind, glm::vec3 toward_sun, const boarder::HeightField* terrain = nullptr, unsigned batches = ~0u) {
        pixels.clear();
        stretch.clear();
        if (!frame(wind, toward_sun, terrain, batches)) return false;
        pixels = read(flow.density_atlas(), 4 * cells);
        stretch = read(flow.stretch_atlas(), 12 * cells);
        return true;
    }
    Picture picture() const { return {flow.low(), flow.stretch_ticks(), pixels, stretch}; }
    bool same_picture(const Cloud& other) const { return picture() == other.picture(); }
    // Continuous play against a rebuild, which lacks only what is older than the
    // lifetime. The flow is chaotic, so eddies land elsewhere; how much dust
    // there is, how far it reaches and where its middle is stay the same.
    bool close_to(const Cloud& other) const {
        if (flow.low() != other.flow.low() || flow.stretch_ticks() != other.flow.stretch_ticks() ||
            pixels.size() != other.pixels.size())
            return false;
        const auto measure = [](const std::vector<std::uint8_t>& atlas) {
            double mass = 0, visible = 0;
            glm::dvec3 middle{0.};
            for (std::size_t i = 0; i < atlas.size() / 4; ++i) {
                const double density = double(atlas[4 * i]) * atlas[4 * i];
                if (atlas[4 * i] >= 18) ++visible; // The shader's density threshold.
                mass += density;
                middle += density * glm::dvec3(i % Flow::width, i / Flow::width % Flow::height,
                                               i / Flow::width / Flow::height);
            }
            return std::array{glm::dvec4(middle / mass * double(Flow::cell), mass), glm::dvec4(visible)};
        };
        const auto a = measure(pixels), b = measure(other.pixels);
        const double mass = std::abs(a[0].w / b[0].w - 1.), size = std::abs(a[1].x / b[1].x - 1.);
        const double middle = glm::length(glm::dvec3(a[0]) - glm::dvec3(b[0]));
        return mass <= .05 && size <= .1 && middle <= .15;
    }
};

using Small = Cloud<PowderFlow>;
using Fine = Cloud<DesktopPowderFlow>;

template<class Flow = PowderFlow>
std::size_t pixel(int x, int y, int z) {
    return 4 * (x + Flow::width * (y + Flow::height * z));
}

template<class Flow>
void expect_visible_bounds(const Cloud<Flow>& cloud) {
    const auto begin = cloud.flow.visible_begin(), end = cloud.flow.visible_end();
    if (cloud.pixels.empty()) {
        expect(begin == glm::ivec3(0) && end == glm::ivec3(0), "An invisible cloud exposes no bounds");
        return;
    }
    for (int z = 0; z < Flow::depth; ++z)
        for (int y = 0; y < Flow::height; ++y)
            for (int x = 0; x < Flow::width; ++x) {
                if (!cloud.pixels[pixel<Flow>(x, y, z)]) continue;
                const glm::ivec3 occupied{x, y, z};
                expect(glm::all(glm::greaterThanEqual(occupied, begin)) && glm::all(glm::lessThan(occupied, end)),
                       "Dust lies outside the bounds the slices are cut from");
            }
}

void deposition_and_light() {
    auto cloud = std::make_unique<Small>();
    expect(!cloud->flow.active() && !cloud->solve(0.f, sun), "New flow has settled air");
    expect_visible_bounds(*cloud);
    const Deposit push{{-3.45f, 1.15f, 7.05f}, {2.f, -1.f, 0.f}, .375f, 1.f, 1.8f};
    cloud->push(2, std::span(&push, 1));
    expect(cloud->flow.active() && cloud->solve(0.f, sun), "An airborne source creates a cloud");
    const auto low = cloud->flow.low();
    const glm::vec3 cells = low / PowderFlow::cell;
    expect(glm::all(glm::lessThan(glm::abs(cells - glm::round(cells)), glm::vec3(1e-5f))),
           "The box uses world-aligned cells even at negative coordinates");
    const glm::ivec3 at = glm::ivec3((push.position - low) / PowderFlow::cell);
    const auto center = pixel(at.x, at.y, at.z);
    const auto packed = cloud->pixels;
    expect_visible_bounds(*cloud);
    expect(packed[center] > 127 && packed[center] < 255 && packed[pixel(0,0,0)] == 0,
           "A centered deposit preserves density above one at its world cell, not a sheet edge");
    expect(packed[center+1] < packed[center+2] && packed[center+2] < 255,
           "The cloud filters sunlight more strongly than skylight");

    const auto steps = cloud->flow.steps();
    expect(cloud->solve(0.f, glm::vec3(-sun.x, sun.y, sun.z)), "Relighting preserves the cloud");
    expect(cloud->flow.steps() == steps, "Relighting does not advance the air");
    int relit = 0;
    for (std::size_t i = 0; i < packed.size(); i += 4) {
        expect(cloud->pixels[i] == packed[i] && cloud->pixels[i+2] == packed[i+2] && cloud->pixels[i+3] == 0,
               "Direct relighting leaves density, sky and padding unchanged");
        relit += cloud->pixels[i+1] != packed[i+1];
    }
    expect(relit > 0, "Sun direction changes the pattern of occlusion");
    expect(cloud->solve(0.f, sun) && cloud->pixels == packed, "Returning to the same sun gives exactly the original lighting");

    cloud->push(25, {});
    expect(cloud->solve(0.f, sun) && cloud->pixels != packed, "After emission stops the cloud keeps moving and thinning");
    cloud->push(150, {});
    expect(cloud->solve(0.f, sun) && std::ranges::any_of(cloud->pixels, [](auto b) { return b != 0; }),
           "Dust hangs until it has thinned, not just for a second");
    cloud->push(902, {});
    expect(!cloud->flow.active() && !cloud->solve(0.f, sun), "Nine quiet seconds clear the volume");
    expect_visible_bounds(*cloud);
}

template<class Flow = PowderFlow>
int stretch_component(std::span<const std::uint8_t> sheet, std::size_t cell, unsigned component) {
    constexpr std::size_t width = Flow::width;
    const auto texel = (cell / width) * (3 * width) + cell % width + (component / 2) * width;
    const auto low_byte = 4 * texel + 2 * (component % 2);
    return int(sheet[low_byte]) + 256 * int(sheet[low_byte + 1]) - 32768;
}

template<class Flow>
std::size_t world_pixel(const Cloud<Flow>& cloud, glm::vec3 position) {
    const glm::vec3 cell = glm::floor((position - cloud.flow.low()) / Flow::cell);
    expect(glm::all(glm::greaterThanEqual(cell, glm::vec3(0))) &&
           glm::all(glm::lessThan(cell, glm::vec3(Flow::width, Flow::height, Flow::depth))),
           "The flow box still contains the world probe");
    return pixel<Flow>(int(cell.x), int(cell.y), int(cell.z));
}

template<class Flow>
glm::ivec3 stretch_at(const Cloud<Flow>& cloud, glm::vec3 position, unsigned field) {
    const auto cell = world_pixel(cloud, position) / 4;
    return {stretch_component<Flow>(cloud.stretch, cell, 3 * field),
            stretch_component<Flow>(cloud.stretch, cell, 3 * field + 1),
            stretch_component<Flow>(cloud.stretch, cell, 3 * field + 2)};
}

bool stretch_is_zero(const Small& cloud, unsigned field) {
    constexpr auto cells = Small::cells;
    expect(cloud.stretch.size() == 12 * cells, "A visible cloud packs three complete stretch panels");
    for (std::size_t cell = 0; cell < cells; ++cell)
        for (unsigned axis = 0; axis < 3; ++axis)
            if (stretch_component(cloud.stretch, cell, 3 * field + axis) != 0) return false;
    return true;
}

void stretch_sheet_rounds_half_away_from_zero() {
    constexpr int side = 4, cells = side * side * side;
    const auto near = std::nextafter(.5f, 0.f);
    std::vector<glm::vec4> offsets(2 * cells, glm::vec4(0.f));
    offsets[0] = glm::vec4(glm::vec3(near, .5f, 1.5f) / 4096.f, 0.f);
    offsets[1] = glm::vec4(glm::vec3(-near, -.5f, -1.5f) / 4096.f, 0.f);
    struct {
        glm::ivec4 lo{0, 0, 0, side}, hi{side, side, side, side}, sun_lo{0}, sun_hi{0}, sky_lo{0}, sky_hi{0}, from{0};
        glm::vec4 sun{0.f};
    } constants;
    const auto stretch = compute->createBuffer({.bytes = offsets.size() * sizeof(glm::vec4),
                                                .data = std::as_bytes(std::span(offsets)), .debugName = "offsets"});
    const auto sheet = compute->createBuffer({.bytes = 3 * cells * 4, .data = {}, .debugName = "sheet"});
    const std::array buffers{stretch, sheet};
    compute->dispatch(compute->kernel("powder_show:SHEET"), buffers, {}, std::as_bytes(std::span(&constants, 1)),
                      {1, 1, 1});
    compute->barrier();
    const auto bytes = read(sheet, 3 * cells * 4);
    compute->destroyBuffer(stretch);
    compute->destroyBuffer(sheet);
    constexpr std::array expected{0, 1, 2, 0, -1, -2};
    for (unsigned i = 0; i < expected.size(); ++i) {
        const auto texel = 4 * ((i / 2) * side) + 2 * (i % 2);
        const int value = int(bytes[texel]) + 256 * int(bytes[texel + 1]) - 32768;
        expect(value == expected[i], "Positive and negative stretch ties round away from zero, not adjacent values");
    }
}

void stretch_follows_air() {
    auto cloud = std::make_unique<Small>();
    const Deposit still{{.05f, .05f, .05f}, {0.f, 0.f, 0.f}, .3f, 0.f, 1.4f};
    cloud->push(0, std::span(&still, 1));
    expect(cloud->solve(0.f, sun) && cloud->flow.stretch_ticks() == 1,
           "The first airborne deposit starts the clock at one tick");
    expect(stretch_is_zero(*cloud, 0) && stretch_is_zero(*cloud, 1),
           "Settling dust cannot move either field when the first air step is still");

    for (int sign : {1, -1}) {
        cloud->flow.reset();
        Deposit jet = still;
        jet.velocity = float(sign) * glm::vec3(2.f, -1.4f, 1.f);
        cloud->push(0, std::span(&jet, 1));
        expect(cloud->solve(-6.f * sign, sun), "The tilted jet emits against the ambient wind");
        const auto near = stretch_at(*cloud, jet.position, 0);
        const auto far = stretch_at(*cloud, jet.position + glm::vec3(1.f, 0.f, 0.f), 0);
        expect(sign * near.x < 0 && sign * near.y > 0 && sign * near.z < 0,
               "Noise in the jet backtraces along all three signed components, including its tilt");
        expect(near == stretch_at(*cloud, jet.position, 1), "Both fields agree before a turn");
        expect(far == glm::ivec3(0) || sign * far.x > 0, "Outside the jet the noise follows the ambient wind");
    }

    cloud->flow.reset();
    Deposit pulse = still;
    pulse.radius = .25f;
    pulse.velocity = {40.f, 0.f, 0.f};
    cloud->push(0, std::span(&pulse, 1));
    expect(cloud->solve(0.f, sun), "The pressure pulse still emits a visible cloud");
    const glm::vec3 beyond = pulse.position + glm::vec3(5 * PowderFlow::cell, 0.f, 0.f);
    expect(stretch_at(*cloud, beyond, 0).x < 0,
           "Air displaced by pressure travels beyond the source's direct kick");
}

void expect_stretch_backtrace(const Small& cloud, std::span<const std::uint8_t> previous, glm::vec3 jet) {
    // One tick after B cleared, its displacement is the single backward
    // step in metres. It gives an independent departure point for A.
    constexpr glm::ivec3 stride{1, PowderFlow::width, PowderFlow::width * PowderFlow::height};
    const auto center = int(world_pixel(cloud, jet) / 4);
    const auto& sheet = cloud.stretch;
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
    auto cloud = std::make_unique<Small>();
    auto sought = std::make_unique<Small>();
    const Deposit stream{{.05f, .05f, .05f}, {2.f, -.9f, .75f}, .3f, 0.f, .8f};
    constexpr unsigned first = 12;
    unsigned fed = 0;
    const auto present = [&](unsigned age) {
        while (fed < age) {
            const auto deposits = fed % 5 == 0 ? std::span(&stream, 1) : std::span<const Deposit>{};
            cloud->push(first + fed, deposits);
            if (fed < 75) sought->push(first + fed, deposits);
            ++fed;
        }
        expect(cloud->solve(0.f, sun) && cloud->flow.stretch_ticks() == age,
               "Turn timing counts simulation ticks from the first deposit, not world time or draw count");
    };

    present(37);
    expect(!stretch_is_zero(*cloud, 0) && !stretch_is_zero(*cloud, 1),
           "Both fields still travel just before the half-turn");
    present(38);
    expect(!stretch_is_zero(*cloud, 0) && stretch_is_zero(*cloud, 1),
           "Only the half-offset field clears on crossing the half-turn");
    const auto before_backtrace = cloud->stretch;
    const auto backtrace_low = cloud->flow.low();
    present(39);
    expect(!stretch_is_zero(*cloud, 1), "The half-offset field resumes transport the very next tick");
    expect(cloud->flow.low() == backtrace_low, "The one-step backtrace uses an unchanged grid origin");
    expect_stretch_backtrace(*cloud, before_backtrace, stream.position);

    present(74);
    expect(!stretch_is_zero(*cloud, 0) && !stretch_is_zero(*cloud, 1),
           "Both fields still travel just before the full turn");
    present(75);
    expect(stretch_is_zero(*cloud, 0) && !stretch_is_zero(*cloud, 1),
           "Only the unshifted field clears on crossing the full turn");
    expect(sought->solve(0.f, sun) && stretch_is_zero(*sought, 0) && !stretch_is_zero(*sought, 1) &&
               sought->close_to(*cloud),
           "A seek lands in the same turn as continuous play");
    present(76);
    expect(!stretch_is_zero(*cloud, 0), "The unshifted field resumes transport the very next tick");
}

void stretch_restarts_after_idle() {
    auto cloud = std::make_unique<Small>();
    const Deposit dust{{.05f, .05f, .05f}, {1.f, -.5f, .4f}, .3f, 0.f, 1.f};
    const auto deposit = std::span(&dust, 1);
    cloud->push(5, deposit);
    cloud->push(10, deposit);
    cloud->push(910, {});
    expect(!cloud->solve(0.f, sun), "An expired cloud is not presented");

    cloud->flow.reset();
    cloud->push(5, deposit);
    cloud->push(10, deposit);
    expect(cloud->solve(0.f, sun), "The first wake is drawn");
    cloud->push(909, deposit);
    expect(cloud->flow.stretch_ticks() == 905,
           "An emission after 899 quiet ticks keeps the original clock even if no cloud was visible");
    cloud->push(1809, deposit);
    expect(cloud->solve(0.f, sun) && cloud->flow.stretch_ticks() == 1,
           "Exactly 900 ticks after the last emission starts a new turn");
    auto fresh = std::make_unique<Small>();
    fresh->push(1809, deposit);
    expect(fresh->solve(0.f, sun) && fresh->same_picture(*cloud),
           "A restarted cloud carries nothing from the expired cloud");
    cloud->flow.reset();
    expect(!cloud->solve(0.f, sun) && cloud->flow.stretch_ticks() == 0, "Reset clears the cloud and its phase clock");
}

void dust_shadows_clear_air() {
    const boarder::HeightField flat{16, 16, 1.f, std::vector<float>(16 * 16, .4f)};
    const boarder::HeightField buried{16, 16, 1.f, std::vector<float>(16 * 16, -10.f)};
    auto cloud = std::make_unique<Small>();
    const Deposit dust{{6.05f, .05f, 6.05f}, {0.f, 0.f, 0.f}, .14f, 0.f, 2.f};
    cloud->push(0, std::span(&dust, 1));
    expect(cloud->solve(0.f, {0.f, -1.f, 0.f}, &flat), "The dust hovers over the floor");
    const auto shaded = world_pixel(*cloud, dust.position + glm::vec3(0.f, .4f, 0.f));
    const auto clear = world_pixel(*cloud, dust.position + glm::vec3(.8f, .4f, 0.f));
    const auto& atlas = cloud->pixels;
    expect(atlas[shaded] == 0 && atlas[shaded + 1] < 240,
           "The shadow reaches a solid receiver below the occupied dust cells");
    expect(atlas[clear] == 0 && atlas[clear + 1] == 255,
           "A nearby receiver with a clear path to the sun has full transmission");
    expect_visible_bounds(*cloud);

    cloud->push(1, {});
    expect(cloud->flow.active() && !cloud->solve(0.f, {0.f, -1.f, 0.f}, &buried),
           "A buried source is invisible even while its inputs remain active");
    expect_visible_bounds(*cloud);
}

void floor_through_voxel_center() {
    auto cloud = std::make_unique<Small>();
    const boarder::HeightField flat{16, 16, 1.f, std::vector<float>(16 * 16, .05f)};
    const Deposit dust{{6.05f, 0.f, 6.05f}, {0.f, 0.f, 0.f}, .2f, 0.f, 1.f};
    cloud->push(0, std::span(&dust, 1));
    expect(cloud->solve(0.f, sun, &flat), "A flat floor leaves the upper half of a burst airborne");
    expect(cloud->pixels[world_pixel(*cloud, {6.05f, -.05f, 6.05f})] > 0 &&
           cloud->pixels[world_pixel(*cloud, {6.05f, .05f, 6.05f})] == 0,
           "A grid centre exactly on the floor is solid even at a nonbinary pitch");
}

float center_x(const Small& cloud) {
    std::uint64_t mass = 0, moment = 0;
    for (int z = 0; z < PowderFlow::depth; ++z) {
        for (int y = 0; y < PowderFlow::height; ++y) {
            for (int x = 0; x < PowderFlow::width; ++x) {
                const unsigned encoded = cloud.pixels[pixel(x, y, z)];
                const unsigned density = encoded * encoded;
                mass += density;
                moment += x * density;
            }
        }
    }
    expect(mass > 0, "The cloud remains measurable");
    return cloud.flow.low().x + PowderFlow::cell * (.5f + float(moment) / mass);
}

void subcell_carriers_and_source_age() {
    auto cloud = std::make_unique<Small>();
    const Deposit carrier{{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, .04f, 0.f, .8f};
    cloud->push(0, std::span(&carrier, 1));
    expect(cloud->solve(0.f, sun) && cloud->pixels[world_pixel(*cloud, carrier.position)] > 0,
           "A narrow carrier on a vertex contributes to the adjoining voxels");

    cloud->flow.reset();
    const Deposit fine{{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, .035f, 0.f, .21f};
    cloud->push(4, std::span(&fine, 1));
    expect(cloud->solve(0.f, sun), "A fine carrier at a voxel corner survives thinning");
    for (unsigned corner = 0; corner < 8; ++corner) {
        const glm::vec3 offset = glm::vec3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1) - .5f;
        expect(cloud->pixels[world_pixel(*cloud, fine.position + offset * PowderFlow::cell)] > 0,
               "The dust reaches all cells that share the corner");
    }

    cloud->flow.reset();
    const Deposit drifting{{.0625f, .0625f, .0625f}, {5.f, -.3f, 0.f}, .25f, 0.f, 1.4f};
    cloud->push(0, std::span(&drifting, 1));
    expect(cloud->solve(0.f, sun), "A fresh moving source is still at its physical location");
    const float fresh_x = center_x(*cloud);
    cloud->push(4, {});
    expect(cloud->solve(0.f, sun) && center_x(*cloud) > fresh_x + .1f,
           "Source age affects movement even before the integration interval ends");
}

void overlapping_carriers_keep_pushing() {
    auto cloud = std::make_unique<Small>();
    const Deposit touch{{.0625f, .0625f, .0625f}, {6.f, 0.f, 0.f}, .1f, 0.f, .14f};
    Deposit single = touch;
    single.amount *= 4.f;
    cloud->push(0, std::span(&single, 1));
    cloud->push(4, {});
    expect(cloud->solve(0.f, sun), "A single push creates dust within the first batch");
    const float partial_one = center_x(*cloud);
    cloud->push(9, {});
    expect(cloud->solve(0.f, sun), "A single push leaves dust to carry forward");
    const float one = center_x(*cloud);

    cloud->flow.reset();
    const std::array touches{touch, touch, touch, touch};
    cloud->push(0, touches);
    cloud->push(4, {});
    expect(cloud->solve(0.f, sun) && center_x(*cloud) > partial_one + .01f,
           "Overlapping carriers already move their dust farther within the emission batch");
    cloud->push(9, {});
    expect(cloud->solve(0.f, sun) && center_x(*cloud) > one + .015f,
           "Overlapping carriers move a cloud farther than one push with the same dust mass");
}

void fast_trail_and_contact() {
    auto cloud = std::make_unique<Small>();
    auto sought = std::make_unique<Small>();
    const Deposit impact{{.05f, .05f, .05f}, {0.f, 0.f, 0.f}, .375f, 0.f, .55f};
    cloud->push(0, std::span(&impact, 1));
    sought->push(0, std::span(&impact, 1));
    expect(cloud->solve(0.f, sun), "The first impact is visible before the rider advances");

    // These carriers trail 2.4–2.92 metres behind the first impact.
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
    cloud->push(29, wake);
    expect(cloud->flow.visible_end() == glm::ivec3(0), "New deposits hide the old bounds until placed again");
    expect(cloud->solve(0.f, sun), "Dense carriers compete with a new contact while the rider advances");
    expect(cloud->pixels[world_pixel(*cloud, impact.position)] > 20,
           "The volume shifts only as far as needed and retains the impact behind the rider");
    expect(cloud->pixels[world_pixel(*cloud, next_contact.position)] > 20,
           "The source budget retains a broad contact under a busy carrier cap");
    for (const auto& donor : donors)
        expect(cloud->pixels[world_pixel(*cloud, donor.position)] > 20,
               "Carriers behind the box's centre still contribute density in the world-space wake");
    expect_visible_bounds(*cloud);

    sought->push(29, wake);
    expect(sought->solve(0.f, sun) && sought->close_to(*cloud) &&
               sought->flow.visible_begin() == cloud->flow.visible_begin() &&
               sought->flow.visible_end() == cloud->flow.visible_end(),
           "Seeking directly into the extended wake reproduces its density and visible bounds");

    // A new wake after nine quiet seconds starts from empty fields.
    cloud->push(950, std::span(&impact, 1));
    expect(cloud->solve(0.f, sun) && cloud->pixels[world_pixel(*cloud, impact.position)] > 20,
           "A fresh impact is visible after the old wake expires");
    expect(cloud->pixels[world_pixel(*cloud, next_contact.position)] == 0,
           "The expired contact clears from the still-visible volume");
    for (const auto& donor : donors)
        expect(cloud->pixels[world_pixel(*cloud, donor.position)] == 0, "The expired donor wake leaves no density");
    expect_visible_bounds(*cloud);
}

void signed_wind() {
    auto cloud = std::make_unique<Small>();
    const Deposit deposit{{.0625f, .0625f, .0625f}, {0.f, 0.f, 0.f}, .3f, 0.f, 1.4f};
    cloud->push(0, std::span(&deposit, 1));
    cloud->push(49, {});
    expect(cloud->solve(6.f, sun), "The forward breeze carries a cloud");
    const float forward = center_x(*cloud);
    expect(cloud->solve(-6.f, sun), "The reverse breeze carries a cloud");
    const float reverse = center_x(*cloud);
    expect(forward > deposit.position.x + .05f && reverse < deposit.position.x - .05f,
           "Changing wind sign moves the same cloud to opposite sides of the source");
}

void sloping_floor() {
    boarder::HeightField slope{16, 16, 1.f, std::vector<float>(16 * 16)};
    for (unsigned z = 0; z < slope.rows; ++z)
        for (unsigned x = 0; x < slope.columns; ++x)
            slope.heights[z * slope.columns + x] = .5f * (float(x) + 1.f - 6.f);

    auto cloud = std::make_unique<Small>();
    const Deposit deposit{{6.05f, -.05f, 6.05f}, {2.f, 1.f, 0.f}, .375f, 1.f, 1.5f};
    cloud->push(0, std::span(&deposit, 1));
    expect(cloud->solve(0.f, sun), "The source spans both sides without terrain");
    const auto uphill = world_pixel(*cloud, deposit.position - glm::vec3(.4f, 0.f, 0.f));
    const auto downhill = world_pixel(*cloud, deposit.position + glm::vec3(.4f, 0.f, 0.f));
    expect(cloud->pixels[uphill] > 0 && cloud->pixels[downhill] > 0, "The unoccluded source fills both probes");
    expect(cloud->solve(0.f, sun, &slope), "The terrain still leaves part of the burst airborne");
    expect(cloud->pixels[uphill] == 0 && cloud->pixels[downhill] > 0,
           "A slope blocks the uphill injection without blocking air at the same downhill height");

    cloud->push(25, {});
    expect(cloud->solve(0.f, sun, &slope), "The cloud continues to flow above the slope");
    const glm::vec3 low = cloud->flow.low();
    for (int z = 0; z < PowderFlow::depth; ++z) {
        for (int x = 0; x < PowderFlow::width; ++x) {
            const auto ground = boarder::ride_surface_height(slope, low.x + (x + .5f) * PowderFlow::cell,
                                                            low.z + (z + .5f) * PowderFlow::cell);
            for (int y = 0; y < PowderFlow::height; ++y)
                if (low.y + (y + .5f) * PowderFlow::cell > ground + 1e-5)
                    expect(cloud->pixels[pixel(x, y, z)] == 0, "Transport never carries density into the slope");
        }
    }
}

// A single limb along Y at `middle`, moving at `velocity` m/s over the last tick.
boarder::RiderBodyTick limb(glm::vec3 middle, glm::vec3 velocity, float radius) {
    boarder::RiderBodyTick body;
    const glm::vec3 half{0.f, .6f, 0.f}, step = velocity * .01f;
    body.now[0] = {middle - half, middle + half, radius};
    body.before[0] = {middle - half - step, middle + half - step, radius};
    body.continuous = true;
    return body;
}

// The ride the playback tests share, skimming a floor. A first deposit buried
// well below it starts the box low, so the ride then holds it just above the
// floor: few rows are solved, which keeps long rides cheap.
const boarder::HeightField skimmed{48, 16, 1.f, std::vector<float>(48 * 16, .05f)};

Deposit skim(unsigned tick) {
    const auto t = float(tick);
    return {{3.f + .03f * t, -.05f + .04f * std::sin(t), 7.f - .09f * std::cos(t)},
            {4.f, -2.f, (tick % 2 == 0 ? -3.f : 3.f)}, .23f, 1.4f, .7f};
}

// A limb swinging through the newest dust of the ride.
boarder::RiderBodyTick swinging_limb(unsigned tick) {
    const float phase = .05f * float(tick);
    return limb(skim(tick).position + glm::vec3(.5f * std::sin(phase), -.1f, 0.f),
                {2.5f * std::cos(phase), 0.f, 0.f}, .15f);
}

void feed_ride(Small& cloud, unsigned tick, const boarder::RiderBodyTick* body = nullptr) {
    const Deposit buried{{3.f, 1.85f, 7.f}, glm::vec3(0.f), .1f, 0.f, 1.f};
    const Deposit push = skim(tick);
    cloud.push(tick, tick == 0 ? std::span(&buried, 1)
                               : tick % 4 == 0 ? std::span(&push, 1) : std::span<const Deposit>{}, body);
}

// One ride with a limb in it for a while, drawn every tick, irregularly, once
// (a cold seek), after a reset and by a live frame that had to be spread out:
// the same bytes, and a draw runs no more than the batches it lacks.
void draws_do_not_change_the_picture() {
    auto every = std::make_unique<Small>(), irregular = std::make_unique<Small>();
    auto cold = std::make_unique<Small>(), live = std::make_unique<Small>();
    constexpr unsigned stall = 29, end = 101;
    const auto feed = [](Small& cloud, unsigned tick) {
        const auto body = swinging_limb(tick);
        feed_ride(cloud, tick, tick >= 20 && tick < 80 ? &body : nullptr);
    };
    Picture at_stall;
    glm::vec3 start{};
    unsigned drawn = 0, next = 0, seed = 7;
    for (unsigned tick = 0; tick <= end; ++tick) {
        for (auto* cloud : {every.get(), irregular.get(), cold.get()}) feed(*cloud, tick);
        const auto before = every->flow.steps();
        const bool airborne = tick >= 4; // Only the buried deposit before that.
        if (tick == stall) {
            expect(every->solve(0.f, sun, &skimmed), "The ride is airborne");
            at_stall = every->picture();
            start = at_stall.low;
        } else {
            expect(every->frame(0.f, sun, &skimmed) == airborne, "The ride is airborne from its first deposit");
        }
        expect(every->flow.steps() - before <= 1, "A draw every tick runs one step");
        if (tick == next || tick == end) {
            const auto steps = irregular->flow.steps();
            expect(irregular->frame(0.f, sun, &skimmed) == airborne, "The irregular ride shows the same");
            expect(irregular->flow.steps() - steps <= (tick / 5 - drawn / 5) + 1,
                   "A late draw runs only the new whole batches and one partial step");
            drawn = tick;
            seed = seed * 75u % 65537u;
            next = tick + 1 + seed % 23;
        }
    }
    expect(every->solve(0.f, sun, &skimmed) && irregular->solve(0.f, sun, &skimmed) &&
               cold->solve(0.f, sun, &skimmed) && every->same_picture(*irregular) && every->same_picture(*cold),
           "The picture depends on ticks, not on the draws between them");
    expect(cold->flow.low().x > start.x, "The box followed the ride");
    const auto steps = cold->flow.steps();
    expect(cold->frame(0.f, sun, &skimmed) && cold->flow.steps() == steps, "Repeated draws advance nothing");

    // A live frame runs four batches and shows the air of that moment.
    for (unsigned tick = 0; tick < 10; ++tick) feed(*live, tick);
    expect(live->frame(0.f, sun, &skimmed, 4), "The ride is airborne before the stall");
    for (unsigned tick = 10; tick <= end; ++tick) feed(*live, tick);
    auto before = live->flow.steps();
    expect(live->solve(0.f, sun, &skimmed, 4) && live->flow.steps() - before == 4,
           "A long live frame runs four batches");
    expect(live->picture() == at_stall, "A frame still catching up shows the newest solved batch");
    for (unsigned frame = 0; live->flow.stretch_ticks() != every->flow.stretch_ticks(); ++frame) {
        expect(frame < 8, "Catching up ends");
        before = live->flow.steps();
        expect(live->frame(0.f, sun, &skimmed, 4) && live->flow.steps() - before <= 5,
               "A catching-up frame runs four batches and at most the unfinished one");
    }
    expect(live->solve(0.f, sun, &skimmed) && live->same_picture(*every),
           "Once caught up, live play shows the exact picture");

    irregular->flow.reset();
    expect(!irregular->flow.active() && !irregular->solve(0.f, sun, &skimmed), "Reset drops pending and shown dust");
    expect_visible_bounds(*irregular);
    for (unsigned tick = 0; tick <= stall; ++tick) feed(*irregular, tick);
    expect(irregular->solve(0.f, sun, &skimmed) && irregular->picture() == at_stall,
           "Nothing survives a reset: the rewound ride is the same bytes");
}

// Over nine and a half seconds, longer than the lifetime and the ring of batches: a seek replays
// at most the lifetime and differs from continuous play only by what had decayed.
void a_seek_past_the_lifetime_stays_close() {
    auto played = std::make_unique<Small>(), sought = std::make_unique<Small>();
    for (unsigned tick = 0; tick < 960; ++tick) {
        const auto body = swinging_limb(tick);
        feed_ride(*played, tick, &body);
        feed_ride(*sought, tick, &body);
        if (tick % 5 == 4) played->flow.advance(*compute, 1.f, &skimmed);
    }
    expect(played->solve(1.f, sun, &skimmed) && sought->solve(1.f, sun, &skimmed) && sought->close_to(*played),
           "A seek into a long ride differs from playing it only by the decayed remainder");
    expect(sought->flow.steps() <= 181, "A cold solve replays at most the nine second lifetime");
}

void editable_batch_reuses_only_unchanged_history() {
    const boarder::HeightField floor{16, 16, 1.f, std::vector<float>(16 * 16, .05f)};
    const boarder::HeightField raised{16, 16, 1.f, std::vector<float>(16 * 16, -.15f)};
    auto warm = std::make_unique<Small>();
    auto cold = std::make_unique<Small>();
    const Deposit held{{6.0625f, -.125f, 6.0625f}, {.5f, 0.f, -.5f}, .3f, .2f, 1.f};
    const auto feed_prefix = [&](Small& cloud) {
        for (unsigned tick : {0u, 5u, 10u}) cloud.push(tick, std::span(&held, 1));
    };
    feed_prefix(*warm);
    for (unsigned tick : {15u, 17u, 18u, 19u, 20u}) {
        const bool emit = tick >= 17 && tick < 19;
        const auto deposits = emit ? std::span(&held, 1) : std::span<const Deposit>{};
        const auto& terrain = tick < 18 ? floor : raised;
        const float wind = tick < 19 ? 2.f : -2.f;
        warm->push(tick, deposits);
        cold->flow.reset();
        feed_prefix(*cold);
        if (tick > 17) cold->push(17, std::span(&held, 1));
        if (tick > 18) cold->push(18, std::span(&held, 1));
        cold->push(tick, deposits);
        expect(warm->solve(wind, sun, &terrain) && cold->solve(wind, sun, &terrain) && warm->close_to(*cold),
               "Reusing complete batches must not reuse the latest deposits, old terrain or old wind");
    }
}

void completed_batches_match_a_fresh_solve() {
    auto continuous = std::make_unique<Small>();
    auto direct = std::make_unique<Small>();
    const Deposit held{{.05f, .05f, .05f}, {.5f, -.45f, .35f}, .24f, .2f, .9f};
    const Deposit extra{held.position, {-2.f, -.6f, .1f}, .24f, .5f, 1.3f};
    const auto initial = std::span(&held, 1), edit = std::span(&extra, 1);
    continuous->push(0, initial);
    continuous->push(4, {});
    expect(continuous->solve(.7f, sun), "The unedited batch is visible before its final tick is amended");
    const auto before = continuous->pixels;
    continuous->push(4, edit);
    expect(continuous->solve(.7f, sun) && before != continuous->pixels,
           "A same-tick deposit following a completed batch is not ignored");

    for (unsigned tick : {4u, 5u, 38u}) {
        continuous->push(tick, {});
        direct->flow.reset();
        direct->push(0, initial);
        direct->push(4, edit);
        direct->push(tick, {});
        expect(continuous->solve(.7f, sun) && direct->solve(.7f, sun) && continuous->close_to(*direct),
               "A completed, skipped or amended batch matches a fresh solve through the noise reset");
    }
}

// flow.mjs `center`: the box follows the contact by whole cells, only as far as it must.
void box_moves_only_as_far_as_the_contact() {
    auto cloud = std::make_unique<Small>();
    const Deposit dust{{.05f, .05f, .05f}, {0.f, 0.f, 0.f}, .2f, 0.f, 1.f};
    cloud->push(0, std::span(&dust, 1));
    const auto first = cloud->flow.low();
    Deposit near = dust, far = dust;
    near.position.x += 1.f;
    far.position.x += 3.f;
    cloud->push(5, std::span(&near, 1));
    expect(cloud->flow.low() == first, "A contact well inside the box leaves it where it is");
    cloud->push(10, std::span(&far, 1));
    const float shift = (cloud->flow.low().x - first.x) / PowderFlow::cell;
    expect(std::abs(shift - std::round(shift)) < 1e-4f && shift > 0.f &&
               std::abs(far.position.x - cloud->flow.low().x - (6.4f - 1.1f)) <= PowderFlow::cell,
           "The box moves by whole cells to keep the contact inside its margin");
    expect(cloud->solve(0.f, sun) && cloud->pixels[world_pixel(*cloud, dust.position)] > 0,
           "Dust behind the box's shift stays where it was in the world");
}

template<class Flow>
float density_mass(const Cloud<Flow>& cloud) {
    float sum = 0.f;
    for (std::size_t i = 0; i < cloud.pixels.size(); i += 4) {
        const float root = cloud.pixels[i] / 255.f;
        sum += 4.f * root * root;
    }
    return sum * Flow::cell * Flow::cell * Flow::cell;
}

template<class Flow>
glm::vec3 occupied_extent(const Cloud<Flow>& cloud) {
    glm::ivec3 low{Flow::width, Flow::height, Flow::depth}, high{0};
    for (int z = 0; z < Flow::depth; ++z)
        for (int y = 0; y < Flow::height; ++y)
            for (int x = 0; x < Flow::width; ++x)
                if (cloud.pixels[pixel<Flow>(x, y, z)]) {
                    low = glm::min(low, glm::ivec3(x, y, z));
                    high = glm::max(high, glm::ivec3(x, y, z) + 1);
                }
    return glm::vec3(high - low) * Flow::cell;
}

void desktop_sampling_and_units() {
    auto desktop = std::make_unique<Fine>();
    auto mobile = std::make_unique<Small>();
    const Deposit burst{{-3.4375f, 1.1825f, 7.0125f}, {2.f, 0.f, 0.f}, .15f, 0.f, 1.25f};
    constexpr glm::vec3 overhead{0.f, -1.f, 0.f};
    desktop->push(0, std::span(&burst, 1));
    mobile->push(0, std::span(&burst, 1));
    expect(desktop->solve(0.f, overhead) && mobile->solve(0.f, overhead), "Both pitches show the same small burst");
    expect_visible_bounds(*desktop);

    expect(glm::all(glm::lessThan(glm::abs(occupied_extent(*desktop) - occupied_extent(*mobile)),
                                  glm::vec3(1.5f * PowderFlow::cell))),
           "Both pitches cover the same physical burst");
    const float mobile_mass = density_mass(*mobile);
    expect(std::abs(density_mass(*desktop) - mobile_mass) < .1f * mobile_mass,
           "Finer cells preserve the emitted density in cubic metres");
    const auto origin_cells = desktop->flow.low() / DesktopPowderFlow::cell;
    expect(glm::all(glm::lessThan(glm::abs(origin_cells - glm::round(origin_cells)), glm::vec3(1e-4f))),
           "The desktop atlas origin snaps to world cells even at negative coordinates");
    const float backtrack = stretch_at(*desktop, burst.position, 0).x / 4096.f;
    expect(backtrack > -.03f && backtrack < -.005f,
           "One tick of jet backtracking is packed in metres, not in desktop cells");

    const auto& sheet = desktop->pixels;
    const auto receiver = world_pixel(*desktop, burst.position + glm::vec3(0.f, .38f, 0.f));
    const auto outside = world_pixel(*desktop, burst.position + glm::vec3(.5f, .38f, 0.f));
    expect(sheet[receiver] == 0 && sheet[receiver + 1] < sheet[receiver + 2] && sheet[receiver + 2] < 255,
           "The fine atlas lights clear receiver cells beyond the visible dust bounds");
    expect(sheet[outside] == 0 && sheet[outside + 1] == 255 && sheet[outside + 2] == 255,
           "Texels outside the projected desktop cloud retain full light");
}

void desktop_window_replay_and_expiry() {
    auto cloud = std::make_unique<Fine>();
    const Deposit burst{{1.1f, -.27f, -3.54f}, {.8f, -.2f, 0.f}, .15f, .2f, 1.25f};
    constexpr glm::vec3 slanted{-1.f, -1.f, 0.f};
    cloud->push(4, std::span(&burst, 1));
    cloud->push(6, {});
    expect(cloud->solve(0.f, slanted), "The desktop burst stays visible after emission stops");
    const auto low = cloud->flow.low();
    const auto old_center = world_pixel(*cloud, burst.position);
    const auto old_receiver = world_pixel(*cloud, burst.position + glm::vec3(.36f, .36f, 0.f));
    expect(cloud->pixels[old_center] > 0 && cloud->pixels[old_receiver + 1] < 255,
           "The original window contains density and a projected shadow");
    {
        const auto age = cloud->flow.stretch_ticks();
        const auto pixels = cloud->pixels, stretch = cloud->stretch;
        cloud->flow.release();
        expect(cloud->flow.active() && cloud->flow.low() == low && cloud->flow.stretch_ticks() == age,
               "Releasing desktop storage keeps the replay inputs");
        expect(cloud->solve(0.f, slanted) && cloud->pixels == pixels && cloud->stretch == stretch,
               "Rebuilding after release reproduces the lit cloud and stretch byte for byte");
    }

    Deposit moved = burst;
    moved.position.x += 12.f;
    cloud->push(7, std::span(&moved, 1));
    expect(cloud->solve(0.f, slanted) && cloud->flow.low() != low &&
               cloud->pixels[world_pixel(*cloud, moved.position)] > 0,
           "A discontinuous deposit recenters the desktop cloud at the new contact");
    expect_visible_bounds(*cloud);
    expect(cloud->pixels[old_center] == 0 && cloud->pixels[old_receiver + 1] == 255,
           "A moved box clears both stale density and stale projected light");

    cloud->push(907, {});
    expect(!cloud->flow.active() && !cloud->solve(0.f, slanted), "Expiry publishes no dust from the previous wake");
    expect_visible_bounds(*cloud);
}

// Still dust around the origin, and a limb crossing it along X from tick 10 on.
struct Crossing {
    float speed, radius, from;

    float at(unsigned tick) const { return from + speed * .01f * float(tick - 9); }
};

void feed_crossing(Small& cloud, unsigned from, unsigned to, const Crossing* crossing) {
    std::array<Deposit, 27> dust;
    for (int i = 0; i < 27; ++i)
        dust[i] = {glm::vec3(i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1) * glm::vec3(.35f, .2f, .35f), glm::vec3(0.f),
                   .3f, 0.f, 1.f};
    for (unsigned tick = from; tick <= to; ++tick) {
        std::optional<boarder::RiderBodyTick> body;
        if (crossing && tick >= 10)
            body = limb({crossing->at(tick), 0.f, 0.f}, {crossing->speed, 0.f, 0.f}, crossing->radius);
        cloud.push(tick, tick == 0 ? std::span<const Deposit>(dust) : std::span<const Deposit>{},
                   body ? &*body : nullptr);
    }
}

float density_at(const Small& cloud, glm::vec3 position) {
    const float root = cloud.pixels[world_pixel(cloud, position)] / 255.f;
    return 4.f * root * root;
}

// Density-weighted mean X in metres.
float dust_middle(const Small& cloud) {
    double mass = 0, sum = 0;
    for (std::size_t i = 0; i < cloud.pixels.size(); i += 4) {
        const double density = double(cloud.pixels[i]) * cloud.pixels[i];
        mass += density;
        sum += density * (double(i / 4 % PowderFlow::width) + .5);
    }
    return cloud.flow.low().x + float(sum / mass) * PowderFlow::cell;
}

// One cloud without a body is the reference for both crossings.
void limbs_crossing_still_dust() {
    constexpr float cell = PowderFlow::cell;
    auto still = std::make_unique<Small>(), thin = std::make_unique<Small>(), thick = std::make_unique<Small>();

    // A limb thinner than the cells clears some dust from every point of its
    // path, and neither pumps nor scatters the cloud. The batch of ticks 15 to
    // 19 takes it from x = -.4 to .6, pushing some of what it clears ahead.
    const Crossing fast{20.f, .07f, -1.4f};
    feed_crossing(*still, 0, 19, nullptr);
    feed_crossing(*thin, 0, 19, &fast);
    expect(still->solve(0.f, sun) && thin->solve(0.f, sun), "The dust outlasts the thin limb");
    for (float x = -.3f; x <= .4f; x += .25f * cell)
        expect(density_at(*thin, {x, 0.f, 0.f}) <= density_at(*still, {x, 0.f, 0.f}) - .02f,
               "A fast limb skipped part of its path");
    feed_crossing(*still, 20, 29, nullptr); // Gone past x = 2.6.
    feed_crossing(*thin, 20, 29, &fast);
    expect(still->solve(0.f, sun) && thin->solve(0.f, sun), "The dust is still airborne");
    expect_visible_bounds(*thin);
    const float kept = density_mass(*thin) / density_mass(*still);
    expect(kept > .7f && kept < 1.02f &&
               glm::all(glm::lessThan(occupied_extent(*thin) - occupied_extent(*still), glm::vec3(.6f))),
           "A fast limb pumped dust or blew the cloud apart");

    // A slow limb keeps its inside clear and drags dust out of the cloud.
    const Crossing slow{3.f, .3f, -1.2f};
    constexpr unsigned end = 109; // It has reached x = 1.8.
    feed_crossing(*still, 30, end, nullptr);
    feed_crossing(*thick, 0, end, &slow);
    expect(still->solve(0.f, sun) && thick->solve(0.f, sun), "The still dust is airborne");
    expect_visible_bounds(*thick);
    // Cells the limb covered for the whole last batch: inside 94 % of the radius
    // at both of its ends, less half a cell of soft edge.
    const float x = slow.at(end), core = .94f * slow.radius - .5f * cell;
    const glm::vec3 low = thick->flow.low();
    unsigned inside = 0, dusty = 0;
    for (int cz = 0; cz < PowderFlow::depth; ++cz)
        for (int cy = 0; cy < PowderFlow::height; ++cy)
            for (int cx = 0; cx < PowderFlow::width; ++cx) {
                const glm::vec3 p = low + (glm::vec3(cx, cy, cz) + .5f) * cell;
                const float ahead = std::hypot(p.x - x, p.z), behind = std::hypot(p.x - slow.at(end - 5), p.z);
                if (std::abs(p.y) > .5f || std::max(ahead, behind) >= core) continue;
                ++inside;
                dusty += thick->pixels[pixel(cx, cy, cz)] != 0;
            }
    expect(inside > 10 && dusty == 0, "Dust got inside the limb");

    // Share of the dust beyond the cloud's own reach, back along the limb's way.
    const auto trailing = [&](const Small& cloud) {
        double beyond = 0, all = 0;
        for (std::size_t i = 0; i < cloud.pixels.size(); i += 4) {
            const double density = double(cloud.pixels[i]) * cloud.pixels[i];
            const float at = low.x + (float(i / 4 % PowderFlow::width) + .5f) * cell;
            all += density;
            if (at > .95f && at < x - slow.radius) beyond += density;
        }
        return beyond / all;
    };
    expect(dust_middle(*thick) - dust_middle(*still) > .05f && trailing(*thick) > 3. * trailing(*still) + .01,
           "No dust trails behind the moving limb");
}

// A crosswind meets a standing limb: dust stays on the windward side and the
// lee side is sheltered.
void a_crosswind_leaves_the_sides_of_a_limb_different() {
    auto with = std::make_unique<Small>(), without = std::make_unique<Small>();
    const glm::vec3 breeze{.93f, 0.f, .37f};
    const auto feed = [&](Small& cloud, unsigned tick, bool standing) {
        const Deposit dust{-.45f * breeze, glm::vec3(0.f), .35f, 0.f, 2.f};
        const auto body = limb({0.f, 0.f, 0.f}, glm::vec3(0.f), .2f);
        cloud.push(tick, tick < 30 ? std::span(&dust, 1) : std::span<const Deposit>{}, standing ? &body : nullptr);
    };
    for (unsigned tick = 0; tick < 60; ++tick) {
        feed(*with, tick, true);
        feed(*without, tick, false);
    }
    expect(with->solve(3.f, sun) && without->solve(3.f, sun), "The drifting dust is airborne");
    const float windward = density_at(*with, -.27f * breeze), lee = density_at(*with, .27f * breeze);
    expect(density_at(*with, glm::vec3(0.f)) == 0.f && lee < .5f * density_at(*without, .27f * breeze) &&
               windward > lee + .1f,
           "A standing limb does not shelter its lee side from a crosswind");
}

// The body passes at the desktop pitch, with its own brick masks.
void a_limb_stays_clear_on_the_desktop_grid() {
    auto cloud = std::make_unique<Fine>();
    const Deposit burst{{.05f, .05f, .05f}, glm::vec3(0.f), .3f, 0.f, 2.f};
    const auto body = limb(burst.position, glm::vec3(0.f), .15f);
    for (unsigned tick = 0; tick < 5; ++tick)
        cloud->push(tick, tick == 0 ? std::span(&burst, 1) : std::span<const Deposit>{}, &body);
    expect(cloud->solve(0.f, sun), "The burst is airborne around the limb");
    for (const float y : {-.2f, 0.f, .2f})
        expect(cloud->pixels[world_pixel(*cloud, burst.position + glm::vec3(.05f, y, 0.f))] == 0,
               "Dust got inside the limb");
    expect(cloud->pixels[world_pixel(*cloud, burst.position + glm::vec3(.25f, 0.f, 0.f))] > 0,
           "The dust beside the limb remains");
}

void a_limb_outside_the_box_changes_nothing() {
    auto with = std::make_unique<Small>(), without = std::make_unique<Small>();
    const auto away = limb({40.f, 0.f, 0.f}, {3.f, 0.f, 0.f}, .2f);
    for (unsigned tick = 0; tick <= 43; ++tick) {
        feed_ride(*with, tick, &away);
        feed_ride(*without, tick);
    }
    expect(with->solve(1.f, sun) && without->solve(1.f, sun) && with->same_picture(*without),
           "A body outside the box changed the dust");
}

void run_all() {
    deposition_and_light();
    limbs_crossing_still_dust();
    a_crosswind_leaves_the_sides_of_a_limb_different();
    a_limb_stays_clear_on_the_desktop_grid();
    a_limb_outside_the_box_changes_nothing();
    stretch_sheet_rounds_half_away_from_zero();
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
    draws_do_not_change_the_picture();
    box_moves_only_as_far_as_the_contact();
    desktop_sampling_and_units();
    desktop_window_replay_and_expiry();
}

} // namespace

// Which batches the CPU replays is the same code on either backend, so those
// cases are shared out between the two.
int test(render::Backend backend) {
    const auto renderer = offscreen_renderer(backend);
    if (!renderer) return 77;
    compute = renderer->compute();
    try {
        run_all();
        if (backend == render::Backend::Vulkan) {
            a_seek_past_the_lifetime_stays_close();
        } else {
            editable_batch_reuses_only_unchanged_history();
            completed_batches_match_a_fresh_solve();
        }
    } catch (const std::exception& error) {
        std::cerr << render::backendName(backend) << ": " << error.what() << '\n';
        return 1;
    }
    return 0;
}

int main() {
    // llvmpipe and lavapipe split every small dispatch over all the machine's
    // threads and wait for each; on a busy machine the waiting is most of the run.
    setenv("LP_NUM_THREADS", "0", 0);
    // One process per backend, side by side, before either has opened a display.
    const pid_t vulkan = fork();
    if (vulkan < 0) return 1;
    if (vulkan == 0) return test(render::Backend::Vulkan);
    const int opengl = test(render::Backend::OpenGL);
    int status = 0;
    if (waitpid(vulkan, &status, 0) != vulkan || !WIFEXITED(status)) return 1;
    const int other = WEXITSTATUS(status);
    if (opengl == 1 || other == 1) return 1;
    return opengl ? opengl : other;
}
