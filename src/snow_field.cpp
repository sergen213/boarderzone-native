#include "snow_field.hpp"
#include "career.hpp"
#include "scenery_detail.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
// HTL 100054a0 and the inline light test at G 1000c770 keep the
// coordinate differences and the Z, Y, X sum unrounded until comparison.
double squared_length(glm::dvec3 delta) {
    return delta.z * delta.z + delta.y * delta.y + delta.x * delta.x;
}
} // namespace

// G 100405f1, 10040630, 10040792, 10040988: the flake texture has
// independent extents and an explicit format even when the level omits them.
SnowfallTexture::SnowfallTexture(const Settings& settings)
    : name(text(settings, "texture_name", "testdata/alpha.tga")),
      format(text(settings, "texture_format", "4444")),
      width(authored_texture_extent(settings, "texture_width")),
      height(authored_texture_extent(settings, "texture_height")),
      mipmaps(number(settings, "texture_use_mipmap", 1) != 0) {}

unsigned snowfall_count(float authored, float detail, int percent) {
    constexpr unsigned limit = 16384; // Native particle budget, also enforced by Studio.
    if (!(authored >= 0 && authored <= limit) || std::trunc(authored) != authored)
        throw std::runtime_error("Invalid flake count");
    // G 10041029: multiply before truncation. Promoting the stored float
    // matters: 0.7f * 10 rounds to 7 in binary32, but _ftol returns 6.
    const double count = percent ? double(authored) * percent / 100 : double(authored) * detail;
    return unsigned(std::min(count, double(limit)));
}

std::uint32_t snowflake_color(glm::vec3 color) {
    // The DirectX 6/7 indexed color converters store each scaled channel
    // as a float before FISTP, which rounds ties to even in the normal mode.
    const auto byte = [](float channel) {
        const float scaled = channel * 255.f;
        return std::uint32_t(std::nearbyint(scaled));
    };
    return byte(color.r) | (byte(color.g) << 8) | (byte(color.b) << 16) | 0xff000000u;
}

glm::vec3 clamp_snow_light(glm::vec3 color) {
    // HTL 10005310 compares unsigned encodings, so -0 becomes +0 and a
    // NaN saturates to the endpoint selected by its sign bit.
    const auto clamp = [](float channel) {
        const auto bits = std::bit_cast<std::uint32_t>(channel);
        if (bits >= 0x80000000u) return 0.f;
        return bits >= 0x3f800000u ? 1.f : channel;
    };
    return {clamp(color.r), clamp(color.g), clamp(color.b)};
}

glm::vec3 flake_illumination(glm::vec3 light, glm::vec3 position, glm::vec3 color, float intensity, float radius) {
    const double squared = squared_length(glm::dvec3(light) - glm::dvec3(position));
    if (squared > double(radius) * radius) return glm::vec3(0);
    // G 1000c7ca: store the scaled channels, not the inverse-square gain.
    // The x87 comparison selects the floor for unordered distances too.
    const double gain = intensity / std::max(double(.001f), squared);
    return clamp_snow_light(glm::vec3(glm::dvec3(color) * gain));
}

SnowField::SnowField(const HeightField& terrain, glm::vec3 size, float speed, unsigned count)
    : terrain_(terrain), size_(size), speed_(speed), particles_(count) {
    if (glm::any(glm::lessThanEqual(size_, glm::vec3(0)))) throw std::runtime_error("Invalid snowfall box");
}

std::optional<SnowField> SnowField::race_weather(const Installation& game, std::string_view course,
                                                 std::string_view weather, const HeightField& terrain) {
    const auto level = read_settings(game.require(course_content_directory(course) + std::string(weather) +
                                                  "/level_data.txt"));
    const auto* snow = find_setting(level, "Global_Snowing_Class");
    if (!snow) return std::nullopt;
    const auto& settings = snow->children;
    const auto amount = number(settings, "num_of_snowflakes", 1600);
    if (amount == 0) return std::nullopt;
    const auto count = snowfall_count(amount, original_course_quality(game).snowflake_amount, 0);
    if (count == 0) return std::nullopt;
    return std::optional<SnowField>(std::in_place, terrain, vector3(settings, "box_size", {50, 40, 50}),
                                    number(settings, "speed", .03f), count);
}

glm::vec3 SnowField::random_fractions(std::uint32_t& seed) {
    // G 1004195c: Z, Y, X.
    glm::vec3 fraction;
    for (int axis = 2; axis >= 0; --axis) fraction[axis] = career_random(seed) / 32768.f;
    return fraction;
}

glm::vec3 SnowField::target(glm::vec3 eye, glm::vec3 forward) const {
    // G 10041b85: the first store follows both multiplies and the eye offset.
    const auto extent = glm::dvec3(forward) * glm::dvec3(size_);
    return glm::vec3(glm::dvec3(eye) + extent * glm::dvec3(.5, .33f, .5));
}

float SnowField::surface(glm::vec3 position) const {
    return float(ride_surface_height(terrain_, position.x, position.z));
}

void SnowField::fill(std::uint32_t& seed) {
    for (auto& flake : particles_) {
        const auto offset = random_fractions(seed) * size_;
        flake.position = glm::vec3(glm::dvec3(offset) + glm::dvec3(center_) - glm::dvec3(size_ * .5f));
        flake.ground = surface(flake.position);
    }
}

void SnowField::fill_origin(std::uint32_t& seed) {
    if (initialized_) return;
    seek_phase_.reset();
    // G 10040f29 fills the origin box and caches the terrain before placement.
    center_ = glm::vec3(0);
    fill(seed);
    initialized_ = true;
}

void SnowField::paint(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate) {
    advance(eye, forward, cycles, rate, nullptr);
}

void SnowField::paint_race(glm::vec3 eye, glm::vec3 forward, unsigned cycles, std::uint32_t& seed, float rate) {
    advance(eye, forward, cycles, rate, &seed);
}

void SnowField::advance(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate, std::uint32_t* race_seed) {
    seek_phase_.reset();
    auto& seed = race_seed ? *race_seed : random_state_;
    // G 10041ac1: multiply the Paint cycle count by speed and the latest
    // signed playback rate. Only the translation spills before maintenance.
    const double fall = double(cycles) * speed_ * rate;
    const float displacement = float(fall);
    const double distance = std::abs(fall);
    const double total = accumulated_ + (distance <= 1 ? distance : 0);
    bool maintain = total > 1;
    accumulated_ = maintain ? 0.f : float(total);
    const auto next = target(eye, forward);
    const auto delta = glm::abs(glm::dvec3(next) - glm::dvec3(center_));
    const bool moved = squared_length(delta) > 16;
    // G 10041c08: only Y and Z spill before the box tests. The vertical
    // allowance subtracts the stored fall but is not itself stored.
    const float shift_y = float(delta.y);
    const bool redraw = moved && (delta.x > size_.x || float(delta.z) > size_.z ||
                                  shift_y > size_.y || shift_y > double(size_.y) - displacement);
    if (!initialized_) {
        initialized_ = true;
        // Fields that did not opt into cold load still use their private
        // origin stream. A race redraw spends only the current shared draws.
        if (!redraw) fill(random_state_);
        else if (!race_seed)
            for (std::size_t i = 0; i < particles_.size() * 3; ++i) career_random(random_state_);
    }
    if (moved) {
        center_ = next;
        maintain = true;
        if (redraw) fill(seed);
    }
    if (displacement != 0)
        for (auto& flake : particles_) flake.position.y += displacement;
    if (maintain) recycle(seed);
}

void SnowField::recycle(std::uint32_t& seed) {
    const auto low = center_ - size_ * .5f;
    const auto high = center_ + size_ * .5f;
    // G 100420b0: random replacements run backwards within each 256-flake
    // batch. Wrapped flakes skip the ground test until the next pass.
    std::array<unsigned, 256> replace;
    for (unsigned first = 0; first < particles_.size(); first += 256) {
        unsigned pending = 0;
        const auto end = std::min(first + 256, unsigned(particles_.size()));
        for (unsigned i = first; i < end; ++i) {
            auto& flake = particles_[i];
            auto& p = flake.position;
            if (p.y < low.y) {
                replace[pending++] = i;
                continue;
            }
            bool wrapped = false;
            for (int axis : {0, 2}) {
                if (p[axis] < low[axis]) p[axis] += size_[axis];
                else if (p[axis] >= high[axis]) p[axis] -= size_[axis];
                else continue;
                wrapped = true;
            }
            if (wrapped) flake.ground = surface(p);
            else if (p.y >= flake.ground) p.y = low.y;
        }
        while (pending) {
            auto& flake = particles_[replace[--pending]];
            const auto fraction = random_fractions(seed);
            auto& p = flake.position;
            p.x = float(low.x + double(fraction.x) * size_.x);
            p.z = float(low.z + double(fraction.z) * size_.z);
            flake.ground = surface(p);
            p.y = float(low.y + double(fraction.y) * (double(std::min(high.y, flake.ground)) - low.y));
        }
    }
}

void SnowField::seek(glm::vec3 eye, glm::vec3 forward, double tick, float wind) {
    // Native DAT/video and crosswind mode: a sample must be reproducible
    // without visiting the previous camera locations or consuming live RNG.
    const auto half = size_ * .5f;
    if (starts_.empty()) {
        random_state_ = 1;
        starts_.reserve(particles_.size());
        for (std::size_t i = 0; i < particles_.size(); ++i)
            starts_.push_back(random_fractions(random_state_) * size_ - half);
    }
    center_ = target(eye, forward);
    const auto low = center_ - half;
    const glm::vec3 drift(float(std::fmod(tick * .01 * wind, size_.x)), float(std::fmod(tick * speed_, size_.y)), 0);
    const auto same = [](float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); };
    if (seek_phase_ && same(low.x, seek_phase_->low.x) && same(low.y, seek_phase_->low.y) &&
        same(low.z, seek_phase_->low.z) && same(drift.x, seek_phase_->drift.x) && same(drift.y, seek_phase_->drift.y))
        return;

    const bool first = !seek_phase_;
    const bool cached_rows = !first && !seek_rows_.empty();
    const auto update = [&]<bool Wind>() {
        const RideHeightSampler sampler(terrain_);
        for (std::size_t i = 0; i < particles_.size(); ++i) {
            auto& flake = particles_[i];
            auto p = starts_[i] + drift;
            p -= size_ * glm::floor((p - low) / size_);
            if constexpr (Wind) {
                // Crosswind changes X each frame, but only flakes wrapping
                // across the Z edge need different downhill spline rows.
                auto& rows = seek_rows_[i];
                const bool new_rows = !cached_rows || p.z != flake.position.z;
                if (new_rows) rows = sampler.prepare_rows(p.z);
                if (new_rows || p.x != flake.position.x) flake.ground = float(sampler.height(p.x, rows));
            } else if (first || p.x != flake.position.x || p.z != flake.position.z) {
                flake.ground = surface(p);
            }
            if (p.y >= flake.ground && flake.ground > low.y)
                p.y = low.y + std::fmod(p.y - flake.ground, flake.ground - low.y);
            flake.position = p;
        }
    };
    if (wind != 0) {
        if (seek_rows_.empty()) seek_rows_.resize(particles_.size());
        update.template operator()<true>();
    } else {
        seek_rows_.clear();
        update.template operator()<false>();
    }
    seek_phase_ = SeekPhase{low, drift};
}
} // namespace boarder
