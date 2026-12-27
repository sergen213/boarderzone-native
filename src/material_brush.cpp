#include "material_brush.hpp"
#include "overlay_file.hpp"
#include "recovery_codec.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
bool solid(MaterialBlend blend, unsigned id) {
    return blend.first == id && blend.first_weight == 255 && blend.second_weight == 0;
}

void unambiguous(const Settings& settings, std::string_view field) {
    if (std::ranges::count_if(settings, [&](const Setting& s) { return resource_key(s.name) == field; }) > 1)
        throw std::runtime_error("Ambiguous material setting: " + std::string(field));
}

std::string map_key(const Settings& settings) {
    unambiguous(settings, "material_binary_map");
    const auto value = text(settings, "material_binary_map", "");
    return value.empty() ? std::string{} : resource_key(value);
}

std::vector<std::string> palette(const Installation& game, const Settings& settings) {
    unambiguous(settings, "materials_file");
    std::vector<std::string> files;
    for (const auto& entry : read_settings(game.require(text(settings, "materials_file")))) {
        if (resource_key(entry.name) != "material_entry") continue;
        unambiguous(entry.children, "config_entry");
        const auto& config = block(entry.children, "Config_Entry");
        unambiguous(config, "material_file");
        files.push_back(resource_key(ground_material_file(config)));
        if (files.size() > 16) throw std::runtime_error("A material map supports at most 16 materials");
    }
    if (files.empty()) throw std::runtime_error("Empty ground material palette");
    return files;
}

// Match the renderer and contact sampler, including fractional scales on
// halfpipes. The heightfield can be authored with either images or floats.
std::pair<float, float> dimensions(const Installation& game, const std::string& key, const Settings& settings) {
    unambiguous(settings, "material_map_scale");
    const auto scale = vector3(settings, "material_map_scale");
    const auto terrain = read_terrain(game, key);
    return {terrain.columns * scale.x, terrain.rows * scale.y};
}
} // namespace

MaterialBrush::Inputs MaterialBrush::read_inputs(const CourseProject& course, const Installation& game) {
    const auto config = read_settings(game.require(course.course()));
    Inputs inputs;
    inputs.key = map_key(config);
    if (!inputs.key.starts_with("data/levels/") || !inputs.key.ends_with(".bin"))
        throw std::runtime_error("Painting requires an existing material_binary_map under Data/Levels");
    inputs.files = palette(game, config);
    for (const auto& file : inputs.files) {
        const auto settings = read_settings(game.require(file));
        unambiguous(settings, "material_name");
        inputs.names.push_back(ground_material_name(settings));
    }
    const auto size = dimensions(game, course.course(), config);
    inputs.columns = size.first;
    inputs.rows = size.second;
    for (const auto& [key, file] : game.files()) {
        if (!key.starts_with("data/levels/") || !key.ends_with("/resource_config.txt")) continue;
        const auto settings = read_settings(file);
        for (const auto* field : {"binary_map_file", "height_map_delta_file", "height_map_file", "profile_map_file"}) {
            const auto alias = text(settings, field, "");
            if (!alias.empty() && resource_key(alias) == inputs.key)
                throw std::runtime_error("Material map is also a terrain resource: " + key);
        }
        if (key == course.course() || map_key(settings) != inputs.key) continue;
        if (palette(game, settings) != inputs.files || dimensions(game, key, settings) != size)
            throw std::runtime_error("Incompatible palette or terrain for shared material map: " + key);
        inputs.shared.push_back(key);
    }
    return inputs;
}

MaterialBrush::MaterialBrush(const CourseProject& course) : MaterialBrush(course, course.current_installation()) {}

MaterialBrush::MaterialBrush(const CourseProject& course, const Installation& game)
    : course_(course), inputs_(read_inputs(course, game)), map_(game.require(key()), materials().size()) {
    if (map_.columns() != inputs_.columns || map_.rows() != inputs_.rows)
        throw std::runtime_error("Material map dimensions do not match terrain: " + key());
    paint_.resize(map_.columns() * map_.rows(), original);
    tiles_.resize(paint_.size() / 256);
}

std::uint32_t MaterialBrush::index(int x, int z) const {
    if (x < 0 || x >= columns() || z < 0 || z >= rows())
        throw std::runtime_error("Brush is outside the material map");
    const int tile = z / 16 * (columns() / 16) + x / 16;
    return tile * 256 + z % 16 * 16 + x % 16;
}

MaterialBrush::Tile MaterialBrush::choose_tile(unsigned start) const {
    const auto begin = paint_.begin() + start;
    const auto painted = std::find_if(begin, begin + 256, [](auto id) { return id != original; });
    if (painted == begin + 256) return {Packing::untouched};

    const auto id = *painted;
    unsigned i = start;
    for (; i < start + 256; ++i) {
        if (paint_[i] == id) continue;
        if (paint_[i] != original) break;
        const auto pixel = map_.sample(i);
        if (!solid(pixel, id) || pixel.second != 0) break;
    }
    if (i == start + 256) return {Packing::uniform, id};

    // Tag 2 reverses the IDs when its stored weight is zero. A mixed
    // authored sample therefore fixes the order; a solid permits either.
    // Never discard a dormant ID or normalize independent weights to fit.
    std::uint8_t other = original, primary = original;
    for (i = start; i < start + 256; ++i) {
        auto candidate = paint_[i];
        if (candidate == id) continue;
        if (candidate == original) {
            const auto pixel = map_.sample(i);
            if (pixel.first == pixel.second || (pixel.first != id && pixel.second != id) ||
                !pixel.first_weight || pixel.first_weight + pixel.second_weight != 255)
                return {Packing::individual};
            candidate = static_cast<std::uint8_t>(pixel.first == id ? pixel.second : pixel.first);
            if (pixel.second_weight) {
                if (primary != original && primary != pixel.first) return {Packing::individual};
                primary = static_cast<std::uint8_t>(pixel.first);
            }
        }
        if (other != original && other != candidate) return {Packing::individual};
        other = candidate;
    }
    if (primary == original) primary = std::min(id, other);
    return {Packing::shared, primary, primary == id ? other : id};
}

MaterialBrush::Tile MaterialBrush::tile(unsigned number) const {
    auto& result = tiles_[number];
    if (result.packing == Packing::pending) result = choose_tile(number * 256);
    return result;
}

MaterialBlend MaterialBrush::blend(std::uint32_t i) const {
    const auto id = paint_[i];
    if (id == original) return map_.sample(i);
    const auto layout = tile(i / 256);
    if (layout.packing == Packing::uniform) return {id, 0, 255, 0};
    if (layout.packing == Packing::shared)
        return {id, layout.first == id ? layout.second : layout.first, 255, 0};
    return {id, id, 255, 0};
}

MaterialBlend MaterialBrush::sample(int x, int z) const {
    return blend(index(x, z));
}

void MaterialBrush::set(std::uint32_t i, std::uint8_t value) {
    const auto saved = saved_.empty() ? original : saved_[i];
    if (paint_[i] != saved) --changed_;
    paint_[i] = value;
    tiles_[i / 256].packing = Packing::pending;
    if (value != saved) ++changed_;
}

void MaterialBrush::dab(int x, int z) {
    const int r2 = radius_ * radius_;
    for (int row = std::max(0, z - radius_ + 1); row <= std::min(rows() - 1, z + radius_ - 1); ++row) {
        const int reach = static_cast<int>(std::sqrt(r2 - 1 - (z - row) * (z - row)));
        for (int col = std::max(0, x - reach); col <= std::min(columns() - 1, x + reach); ++col) {
            const auto i = index(col, row);
            if (paint_[i] == material_) continue;
            const auto after = solid(map_.sample(i), material_) ? original : material_;
            if (paint_[i] == after) continue;
            stroke_.push_back({i, paint_[i], after});
            set(i, after);
        }
    }
}

void MaterialBrush::begin(int x, int z, unsigned material, int radius) {
    if (painting() || material >= materials().size() || radius < 1 || radius > max_radius)
        throw std::runtime_error("Invalid material brush settings or unfinished stroke");
    index(x, z);
    material_ = static_cast<std::uint8_t>(material);
    radius_ = radius;
    last_x_ = x;
    last_z_ = z;
    dab(x, z);
}

void MaterialBrush::drag(int x, int z) {
    if (!painting()) throw std::runtime_error("Start a material stroke first");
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

void MaterialBrush::end() {
    radius_ = 0;
    if (stroke_.empty()) return;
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

void MaterialBrush::undo() {
    if (!can_undo()) return;
    for (const auto& edit : history_[--cursor_]) set(edit.index, edit.before);
}

void MaterialBrush::redo() {
    if (!can_redo()) return;
    for (const auto& edit : history_[cursor_++]) set(edit.index, edit.after);
}

std::string MaterialBrush::encode() const {
    std::string bytes(map_.bytes(), 0, 8);
    bytes.reserve(map_.bytes().size());
    for (unsigned start = 0; start < paint_.size(); start += 256) {
        const auto layout = tile(start / 256);
        if (layout.packing == Packing::untouched) {
            bytes.append(map_.tile(start / 256));
            continue;
        }
        if (layout.packing == Packing::uniform) {
            if (layout.first == 0) bytes.append(4, '\0');
            else {
                bytes.append("\1\0\0\0\xff\0", 6);
                bytes += static_cast<char>(layout.first);
                bytes += '\0';
            }
            continue;
        }
        if (layout.packing == Packing::shared) {
            bytes.append("\2\0\0\0", 4);
            bytes += static_cast<char>(layout.first);
            bytes += static_cast<char>(layout.second);
            for (unsigned k = 0; k < 256; ++k) {
                const auto pixel = blend(start + k);
                bytes += static_cast<char>(pixel.first == layout.first ? pixel.first_weight : pixel.second_weight);
            }
            continue;
        }
        // Tag 3 stores a weight and two independent nibbles per sample.
        // Preserve tag 2's zero-weight ID swap. A partially overwritten tag 1
        // with independent weights has no lossless representation here.
        bytes.append("\3\0\0\0", 4);
        const auto payload = bytes.size();
        bytes.resize(payload + 512);
        for (unsigned k = 0; k < 256; ++k) {
            const auto pixel = blend(start + k);
            if (pixel.first_weight + pixel.second_weight != 255) {
                const auto tile = start / 256, across = map_.columns() / 16;
                throw std::runtime_error("Cannot preserve independent weights. Undo or completely repaint the "
                    "16×16 tile starting at (" + std::to_string(tile % across * 16) + ", " +
                    std::to_string(tile / across * 16) + ").");
            }
            bytes[payload + k] = static_cast<char>(pixel.first_weight);
            bytes[payload + 256 + k] = static_cast<char>(pixel.first | (pixel.second << 4));
        }
    }
    return bytes;
}

void MaterialBrush::save() {
    if (painting()) throw std::runtime_error("Finish the material stroke before saving");
    if (!dirty()) return;
    auto bytes = encode();
    if (read_inputs(course_, course_.current_installation()) != inputs_)
        throw std::runtime_error("Material palette, map or sharing changed. Reopen the material editor.");
    save_material_overlay(course_, key(), saved_bytes(), bytes);
    published_ = std::move(bytes);
    saved_ = paint_;
    changed_ = 0;
}

std::uint64_t MaterialBrush::recovery_base() const {
    using namespace recovery;
    std::string identity = "material1";
    put_text(identity, course_.course());
    put_text(identity, key());
    put_number(identity, materials().size());
    for (std::size_t i = 0; i < materials().size(); ++i) {
        put_text(identity, inputs_.files[i]);
        put_text(identity, materials()[i]);
    }
    for (const auto& shared : shared_courses()) put_text(identity, shared);
    put_number(identity, checksum(saved_bytes()));
    return checksum(identity);
}

std::string MaterialBrush::recovery_data() const {
    using namespace recovery;
    check_recovery(dirty());
    std::string data, runs;
    put_number(data, recovery_base());
    put_number(data, changed_);
    for (unsigned start = 0; start < paint_.size(); start += 256) {
        const auto first = paint_.begin() + start;
        if (saved_.empty() ? std::all_of(first, first + 256, [](auto id) { return id == original; })
                           : std::equal(first, first + 256, saved_.begin() + start)) continue;

        // A save may have flattened a blend that Undo now exposes again.
        // Keep its exact authored tile, but only for changed, previously painted tiles.
        const bool repacked = !saved_.empty() && std::any_of(saved_.begin() + start, saved_.begin() + start + 256,
                                                            [](auto id) { return id != original; });
        put_number(data, start / 256);
        put_text(data, repacked ? map_.tile(start / 256) : std::string_view{});
        runs.clear();
        for (unsigned k = 0; k < 256; ++k) {
            if (k < 255 && first[k] == first[k + 1]) continue;
            runs += static_cast<char>(k); // Inclusive end within the tile.
            runs += static_cast<char>(first[k]);
        }
        put_text(data, runs);
    }
    return data;
}

void MaterialBrush::restore_recovery(std::string_view data) {
    using namespace recovery;
    check_recovery(!painting() && !dirty() && history_.empty() && published_.empty());
    check_recovery(take_number(data) == recovery_base());
    const auto count = take_number(data);
    check_recovery(count && count <= paint_.size());

    struct Patch { unsigned tile; std::string_view authored, runs; };
    std::vector<Patch> patches;
    std::string bytes;
    std::size_t offset = 0;
    while (!data.empty()) {
        const auto tile = take_number(data);
        check_recovery(tile < paint_.size() / 256 && (patches.empty() || tile > patches.back().tile));
        const auto authored = take_text(data);
        const auto runs = take_text(data);
        check_recovery(!runs.empty() && runs.size() <= 512 && runs.size() % 2 == 0);
        if (!authored.empty()) {
            check_recovery(authored.size() <= 516);
            const auto current = map_.tile(tile);
            const std::size_t start = current.data() - map_.bytes().data();
            bytes.append(map_.bytes(), offset, start - offset);
            bytes.append(authored);
            offset = start + current.size();
        }
        patches.push_back({static_cast<unsigned>(tile), authored, runs});
    }

    // Decode restored source tiles through the same palette and stream checks
    // as a file. The usual case (paint since opening) needs no second map.
    std::optional<MaterialTiles> source;
    std::vector<std::uint8_t> saved;
    if (offset) {
        bytes.append(map_.bytes(), offset);
        source = MaterialTiles::from_bytes(std::move(bytes), materials().size());
        saved.resize(paint_.size(), original);
    }
    Stroke edits;
    for (const auto& [tile, authored, runs] : patches) {
        if (!authored.empty()) check_recovery(source->tile(tile) == authored);
        const auto previous = edits.size();
        unsigned k = 0;
        bool repacked = false;
        for (std::size_t r = 0; r < runs.size(); r += 2) {
            const auto last = static_cast<std::uint8_t>(runs[r]);
            const auto after = static_cast<std::uint8_t>(runs[r + 1]);
            check_recovery(last >= k && (after == original || after < materials().size()));
            for (; k <= last; ++k) {
                const unsigned i = tile * 256 + k;
                const auto base = (source ? *source : map_).sample(i);
                check_recovery(after == original || !solid(base, after));
                auto before = original;
                if (!authored.empty()) {
                    const auto current = map_.sample(i);
                    if (current.first != base.first || current.second != base.second ||
                        current.first_weight != base.first_weight || current.second_weight != base.second_weight) {
                        check_recovery(solid(current, current.first));
                        saved[i] = before = static_cast<std::uint8_t>(current.first);
                        repacked = true;
                    }
                }
                if (after != before) edits.push_back({i, before, after});
            }
        }
        check_recovery(k == 256 && edits.size() > previous && repacked == !authored.empty());
    }
    check_recovery(edits.size() == count);

    history_.push_back(std::move(edits));
    history_samples_ = count;
    if (source) {
        published_ = std::move(map_).bytes();
        map_ = std::move(*source);
        paint_ = saved;
        saved_ = std::move(saved);
    }
    redo();
}
} // namespace boarder
