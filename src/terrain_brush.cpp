#include "terrain_brush.hpp"
#include "overlay_file.hpp"
#include "recovery_codec.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr std::size_t max_recovery = 32 * 1024 * 1024;
constexpr std::string_view recovery_format = "terrain2";

std::string_view height_bytes(const HeightField& base) {
    return {reinterpret_cast<const char*>(base.heights.data()), base.heights.size() * sizeof(float)};
}

bool same_base(const HeightField& first, const HeightField& second) {
    return first.columns == second.columns && first.rows == second.rows &&
           first.spacing == second.spacing && height_bytes(first) == height_bytes(second);
}

std::uint32_t little(std::uint32_t word) {
    if constexpr (std::endian::native == std::endian::big) return std::byteswap(word);
    return word;
}
std::uint32_t word(const char* bytes) {
    std::uint32_t bits;
    std::memcpy(&bits, bytes, sizeof(bits));
    return little(bits);
}
float sample(const std::string& map, std::uint32_t index) {
    return std::bit_cast<float>(word(map.data() + 8 + 4 * index));
}
void store(std::string& map, std::uint32_t index, float value) {
    const auto bits = little(std::bit_cast<std::uint32_t>(value));
    std::memcpy(map.data() + 8 + 4 * index, &bits, sizeof(bits));
}

std::string delta_key(const Settings& settings) {
    constexpr auto name = "height_map_delta_file";
    const auto* entry = find_setting(settings, name);
    if (!entry || entry->name != name || std::ranges::count(settings, name, &Setting::name) != 1)
        throw std::runtime_error("Expected one height_map_delta_file in the course configuration");
    return resource_key(text(settings, name));
}

std::vector<std::string> dependencies(const Installation& game, const std::string& course,
                                      const std::string& delta) {
    std::vector<std::string> others;
    for (const auto& [key, file] : game.files()) {
        if (!key.starts_with("data/levels/") || !key.ends_with("/resource_config.txt")) continue;
        const auto settings = read_settings(file);
        for (const auto* field : {"binary_map_file", "material_binary_map"}) {
            const auto alias = text(settings, field, "");
            if (!alias.empty() && resource_key(alias) == delta)
                throw std::runtime_error("Terrain delta is also a base or material map: " + key);
        }
        if (key == course) {
            if (delta_key(settings) != delta) throw std::runtime_error("Course delta changed. Reopen Landscape.");
        } else if (find_setting(settings, "height_map_delta_file") && delta_key(settings) == delta) {
            others.push_back(key);
        }
    }
    return others;
}
} // namespace

TerrainBrush::TerrainBrush(const CourseProject& course) : course_(course) {
    const auto game = course.current_installation();
    key_ = delta_key(read_settings(game.require(course.course())));
    if (!key_.starts_with("data/levels/") || !key_.ends_with(".bin"))
        throw std::runtime_error("Landscape requires a binary delta under Data/Levels");
    shared_ = dependencies(game, course.course(), key_);
    // Keep the scaled base in grid units. Reconstructing it from the world
    // heights would lose bits at both the delta and spacing operations.
    field_ = read_terrain_base(game, course.course());
    base_checksum_ = recovery::checksum(height_bytes(field_));
    const auto& path = game.require(key_);
    std::ifstream input(path, std::ios::binary);
    original_.resize(8 + 4 * field_.heights.size());
    if (!input.read(original_.data(), static_cast<std::streamsize>(original_.size())) ||
        fs::file_size(path) != original_.size() || word(original_.data()) != field_.columns ||
        word(original_.data() + 4) != field_.rows)
        throw std::runtime_error("Terrain delta does not match the loaded grid: " + key_);
    for (std::uint32_t i = 0; i < field_.heights.size(); ++i)
        if (!valid_delta(i, sample(original_, i))) throw std::runtime_error("Non-finite terrain height: " + key_);
    edited_ = original_;
    touched_.resize(field_.heights.size());
}

std::uint32_t TerrainBrush::index(int x, int z) const {
    if (x < 0 || x >= columns() || z < 0 || z >= rows())
        throw std::runtime_error("Brush is outside the terrain grid");
    return static_cast<std::uint32_t>(z * columns() + x);
}

double TerrainBrush::control(std::uint32_t i, float delta) const {
    return (field_.heights[i] - delta) * spacing();
}

bool TerrainBrush::valid_delta(std::uint32_t i, float delta) const {
    return std::isfinite(delta) && std::isfinite(control(i, delta));
}

double TerrainBrush::height(int x, int z) const {
    const auto i = index(x, z);
    return control(i, sample(edited_, i));
}

float TerrainBrush::before(std::uint32_t i) const {
    return touched_[i] ? stroke_[touched_[i] - 1].before : sample(edited_, i);
}

double TerrainBrush::smoothing(int x, int z, double y) const {
    // The filter replicates edge controls, including corners. Accumulate
    // differences so flat patches stay flat and cap each outlier as in Studio.
    float sum = 0;
    for (int dz = -filter_radius; dz <= filter_radius; ++dz) {
        const int row = std::clamp(z + dz, 0, rows() - 1);
        for (int dx = -filter_radius; dx <= filter_radius; ++dx) {
            const int col = std::clamp(x + dx, 0, columns() - 1);
            const auto i = index(col, row);
            const double difference = std::clamp(y - control(i, before(i)), -strength_, strength_);
            const float weight = weights_[dz + filter_radius][dx + filter_radius];
            sum = static_cast<float>(sum + weight * difference);
        }
    }
    return double(sum) / weight_sum_;
}

void TerrainBrush::dab(int x, int z) {
    const int r2 = radius_ * radius_;
    for (int row = std::max(0, z - radius_ + 1); row <= std::min(rows() - 1, z + radius_ - 1); ++row) {
        for (int col = std::max(0, x - radius_ + 1); col <= std::min(columns() - 1, x + radius_ - 1); ++col) {
            const int d2 = (x - col) * (x - col) + (z - row) * (z - row);
            if (d2 >= r2) continue;
            const auto i = index(col, row);
            if (touched_[i] && stroke_[touched_[i] - 1].distance2 <= d2) continue;
            const double falloff = 1.0 - double(d2) / r2;
            const float mask = static_cast<float>(falloff * falloff);
            const float old = before(i);
            const float base = field_.heights[i];
            const float active = base - old;
            double target;
            if (tool_ == TerrainTool::smooth) {
                const double y = active * spacing();
                const float filtered = static_cast<float>(y - mask * smoothing(col, row, y));
                if (filtered == y) continue;
                target = double(filtered) / spacing();
            } else {
                // Y points down. The command rounds the world displacement
                // before dividing by spacing and adding to the grid control.
                const float shift = static_cast<float>(strength_) * mask;
                target = active + (tool_ == TerrainTool::raise ? -double(shift) : double(shift)) / spacing();
            }
            if (std::abs(target) > std::numeric_limits<float>::max()) continue;
            const float updated = static_cast<float>(target);
            if (updated == active) continue;
            // Serialize base minus the rounded control, not old delta plus
            // shift. Leave all untouched floats (even subnormals) verbatim.
            const float value = base - updated;
            if (value == old || !valid_delta(i, value)) continue;
            // Keep the strongest coverage in a stroke. Holding still, backtracking
            // or receiving more mouse events cannot pile up accidental spikes.
            if (touched_[i]) {
                auto& edit = stroke_[touched_[i] - 1];
                edit.distance2 = d2;
                edit.after = value;
            } else {
                stroke_.push_back({i, old, value, d2});
                touched_[i] = static_cast<std::uint32_t>(stroke_.size());
            }
            store(edited_, i, value);
        }
    }
}

void TerrainBrush::begin(int x, int z, TerrainTool tool, int radius, double strength) {
    if (painting() || radius < 1 || radius > max_radius || !(strength > 0 && strength <= max_strength))
        throw std::runtime_error("Invalid terrain brush settings or unfinished stroke");
    index(x, z);
    tool_ = tool;
    radius_ = radius;
    strength_ = strength;
    if (tool == TerrainTool::smooth) {
        const float spread = std::max(static_cast<float>(strength), 1e-5f);
        weight_sum_ = 0;
        for (int dz = -filter_radius; dz <= filter_radius; ++dz) {
            for (int dx = -filter_radius; dx <= filter_radius; ++dx) {
                const float weight = static_cast<float>(std::exp(-double(dx * dx + dz * dz) / spread));
                weights_[dz + filter_radius][dx + filter_radius] = weight;
                weight_sum_ += weight;
            }
        }
    }
    last_x_ = x;
    last_z_ = z;
    dab(x, z);
}

void TerrainBrush::drag(int x, int z) {
    if (!painting()) throw std::runtime_error("Start a terrain stroke first");
    index(x, z);
    const int dx = x - last_x_, dz = z - last_z_;
    const int steps = std::max(std::abs(dx), std::abs(dz));
    for (int step = 1; step <= steps; ++step) {
        const double t = double(step) / steps;
        dab(static_cast<int>(std::lround(last_x_ + dx * t)), static_cast<int>(std::lround(last_z_ + dz * t)));
    }
    last_x_ = x;
    last_z_ = z;
}

void TerrainBrush::end() {
    radius_ = 0;
    if (stroke_.empty()) return;
    for (const auto& edit : stroke_) touched_[edit.index] = 0;
    while (history_.size() > cursor_) {
        history_samples_ -= history_.back().size();
        history_.pop_back();
    }
    history_samples_ += stroke_.size();
    history_.push_back(std::exchange(stroke_, {}));
    while (history_.size() > 1 && (history_.size() > 128 || history_samples_ > 1024 * 1024)) {
        history_samples_ -= history_.front().size();
        history_.pop_front();
    }
    cursor_ = history_.size();
}

void TerrainBrush::undo() {
    if (!can_undo()) return;
    for (const auto& edit : history_[--cursor_]) store(edited_, edit.index, edit.before);
}
void TerrainBrush::redo() {
    if (!can_redo()) return;
    for (const auto& edit : history_[cursor_++]) store(edited_, edit.index, edit.after);
}
void TerrainBrush::save() {
    if (painting()) throw std::runtime_error("Finish the terrain stroke before saving");
    if (!dirty()) return;
    const auto game = course_.current_installation();
    if (dependencies(game, course_.course(), key_) != shared_)
        throw std::runtime_error("Courses sharing this delta changed. Reopen Landscape.");
    if (!same_base(field_, read_terrain_base(game, course_.course())))
        throw std::runtime_error("Base terrain changed on disk. Reopen Landscape.");
    save_overlay_file(course_, key_, saved(), edited_);
    published_ = edited_;
}

std::string TerrainBrush::recovery_data() const {
    using namespace recovery;
    const auto& base = saved();
    std::string out;
    put_text(out, recovery_format);
    put_text(out, course_.course());
    put_text(out, key_);
    put_number(out, shared_.size());
    for (const auto& course : shared_) put_text(out, course);
    put_number(out, std::bit_cast<std::uint32_t>(spacing()));
    put_number(out, base_checksum_);
    put_number(out, checksum(base));

    // History may have rolled over or crossed Save. Record the net changes
    // as ordered (index, float bits) pairs, including changes of signed zero.
    std::size_t count = 0;
    for (std::uint32_t i = 0; i < field_.heights.size(); ++i) {
        const auto offset = 8 + 4 * i;
        const auto bits = word(edited_.data() + offset);
        if (bits == word(base.data() + offset)) continue;
        if (out.size() > max_recovery - 2 * sizeof(std::uint64_t))
            throw std::runtime_error("Terrain recovery too large. Save the landscape before continuing.");
        put_number(out, (std::uint64_t{i} << 32) | bits);
        ++count;
    }
    put_number(out, count);
    return out;
}

void TerrainBrush::restore_recovery(std::string_view data) {
    using namespace recovery;
    check_recovery(data.size() <= max_recovery && !painting() && history_.empty() && !dirty());
    if (take_text(data) != recovery_format)
        throw std::runtime_error("Terrain recovery does not identify the original base terrain and cannot be restored safely.");
    check_recovery(take_text(data) == course_.course() && take_text(data) == key_);
    check_recovery(take_number(data) == shared_.size());
    for (const auto& course : shared_) check_recovery(take_text(data) == course);
    if (take_number(data) != std::bit_cast<std::uint32_t>(spacing()) || take_number(data) != base_checksum_)
        throw std::runtime_error("Base terrain changed. Restore the previous base before recovering Landscape edits.");
    check_recovery(take_number(data) == checksum(saved()));

    constexpr auto width = sizeof(std::uint64_t);
    check_recovery(data.size() >= 2 * width && data.size() % width == 0);
    const auto count = data.size() / width - 1;
    check_recovery(count <= field_.heights.size());
    auto trailer = data.substr(count * width);
    check_recovery(take_number(trailer) == count);

    Stroke recovered;
    recovered.reserve(count);
    for (std::size_t n = 0; n < count; ++n) {
        const auto pair = take_number(data);
        const auto i = static_cast<std::uint32_t>(pair >> 32);
        const auto bits = static_cast<std::uint32_t>(pair);
        check_recovery(i < field_.heights.size() && (recovered.empty() || i > recovered.back().index));
        const float old = sample(saved(), i);
        const float value = std::bit_cast<float>(bits);
        check_recovery(bits != std::bit_cast<std::uint32_t>(old) && valid_delta(i, value));
        recovered.push_back({i, old, value, 0});
    }
    history_.push_back(std::move(recovered));
    history_samples_ = count;
    redo();
}
} // namespace boarder
