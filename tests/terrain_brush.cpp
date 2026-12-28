#include "terrain_brush.hpp"
#include "asset_recovery.hpp"

#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;

void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void rejects(auto operation, std::string_view reason = {}) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::logic_error("Accepted an invalid terrain operation");
}
void write(const fs::path& file, std::string_view bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}
std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    expect(bool(input), "Missing terrain file");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void put(std::string& bytes, int offset, std::uint32_t bits) {
    for (int byte = 0; byte < 4; ++byte) bytes.at(offset + byte) = static_cast<char>(bits >> (8 * byte));
}
void control(std::string& bytes, int x, int z, float value) {
    put(bytes, 8 + 4 * (x + 5 * z), std::bit_cast<std::uint32_t>(value));
}
std::string grid(float value) {
    std::string result(8 + 4 * 5 * 4, '\0');
    put(result, 0, 5);
    put(result, 4, 4);
    for (int z = 0; z < 4; ++z)
        for (int x = 0; x < 5; ++x) control(result, x, z, value);
    return result;
}

struct Fixture {
    static fs::path directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-brush-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create terrain fixture");
        return pattern;
    }
    fs::path scratch = directory(), root = scratch / "game", project = scratch / "overlay";
    const std::string course = "data/levels/mountain/tracks/easy/resource_config.txt";
    const std::string shared = "data/levels/mountain/tracks/hard/resource_config.txt";
    const std::string delta = "data/levels/mountain/edits.bin";
    const std::string base = "data/levels/mountain/base.bin";
    const std::string config = R"(binary_map_file="data/levels/mountain/base.bin";
        binary_map_scale=0.25; height_map_pixel_size=4;
        // height_map_delta_file="unrelated.bin";
        height_map_delta_file="Data\Levels\Mountain\Edits.BIN";)";
    Fixture() {
        write(root / course, config);
        write(root / shared, "height_map_delta_file=\"" + delta + "\";");
        const auto folder = (root / course).parent_path();
        write(folder / "object_data.txt", "Tree { loc={3,4,5}; };");
        write(folder / "day/level_data.txt", "Light_Class {ambient_intensity=0.5;};");
        write(root / base, grid(32));
        write(root / delta, grid(0));
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(scratch, ignored);
    }
};

void round_trip() {
    Fixture f;
    auto original = grid(0);
    control(original, 0, 1, -0.0f);
    control(original, 4, 2, -132.75f);
    put(original, 8 + 4 * 18, 1); // smallest positive subnormal
    put(original, 8 + 4 * 19, 0x73747474); // original Alpine outlier
    write(f.root / f.delta, original);
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    expect(brush.key() == f.delta && brush.shared_courses() == std::vector{f.shared}, "Missed a shared delta alias");
    brush.save();
    expect(!fs::exists(f.project), "Untouched terrain created an overlay");
    brush.begin(0, 1, TerrainTool::raise, 1, 3);
    brush.drag(4, 1);
    brush.drag(1, 1);
    rejects([&] { brush.save(); });
    brush.end();
    for (int x = 0; x < 5; ++x) expect(brush.height(x, 1) == 29, "Stroke missed, stacked or inverted a control");
    expect(brush.height(1, 0) == 32 && brush.height(1, 2) == 32, "Narrow stroke escaped its row");
    brush.undo();
    expect(!brush.dirty() && !brush.can_undo() && brush.can_redo(), "Undo failed to restore exact initial bytes");
    brush.redo();
    brush.save();
    auto expected = original;
    for (int x = 0; x < 5; ++x) control(expected, x, 1, 0.75f);
    expect(!brush.dirty() && read(f.project / f.delta) == expected, "Wrong scale or unrelated terrain bytes changed");
    brush.begin(0, 0, TerrainTool::lower, 2, 4);
    brush.end();
    expect(brush.height(0, 0) == 36 && brush.height(1, 0) > 32 && brush.height(1, 0) < 36 &&
           brush.height(2, 0) == 32, "Incorrect edge falloff or lowering sign");
    brush.save();
    brush.undo();
    expect(brush.dirty(), "Undo across save did not mark the terrain dirty");
    brush.save();
    expect(read(f.project / f.delta) == expected, "Saving after undo did not restore exact bytes");
    course.reload();
    TerrainBrush reopened(course);
    expect(reopened.height(2, 1) == 29 && reopened.height(4, 2) == 563, "Reopen ignored active overlay or clamped delta");
    reopened.begin(0, 0, TerrainTool::lower, 1, 1);
    reopened.end();
    reopened.save();
    control(expected, 0, 0, -0.25f);
    brush.begin(0, 2, TerrainTool::raise, 1, 1);
    brush.end();
    expect(!brush.can_redo(), "Branch retained stale redo history");
    rejects([&] { brush.save(); });
    expect(brush.dirty() && read(f.project / f.delta) == expected, "Stale editor replaced a concurrent save");
    expect(read(f.root / f.delta) == original && read(f.root / f.base) == grid(32) &&
           read(f.root / f.course) == f.config && !fs::exists(f.project / f.base), "Published outside delta overlay");
}

void control_precision() {
    Fixture f;
    write(f.root / f.course, R"(binary_map_file="data/levels/mountain/base.bin";
        binary_map_scale=0.25; height_map_pixel_size=3;
        height_map_delta_file="data/levels/mountain/edits.bin";)");
    auto base = grid(32);
    control(base, 1, 0, 134217728.0f);
    write(f.root / f.base, base);
    auto original = grid(0);
    put(original, 12, 1);
    write(f.root / f.delta, original);
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(1, 0, TerrainTool::raise, 1, 1);
    brush.end();
    expect(!brush.dirty() && !brush.can_undo(), "Sub-ULP displacement replaced the authored delta");
    brush.begin(0, 0, TerrainTool::raise, 1, 1);
    brush.end();
    brush.save();
    auto expected = original;
    // 8 - 1/3 rounds to 7.666666507720947 before subtraction from the base.
    control(expected, 0, 0, 0.333333492279052734375f);
    expect(read(f.project / f.delta) == expected, "Saved the world shift instead of the rounded control difference");
    course.reload();
    TerrainBrush reopened(course);
    expect(reopened.height(0, 0) == 23 && brush.height(0, 0) == reopened.height(0, 0),
           "Control preview diverged from the reopened delta");
}

void recover_terrain() {
    Fixture f;
    auto original = grid(0);
    control(original, 0, 1, -0.0f);
    write(f.root / f.delta, original);
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(0, 1, TerrainTool::raise, 1, 3);
    brush.drag(4, 1);
    brush.end();
    const auto stale = brush.recovery_data();
    brush.save();
    const auto saved = read(f.project / f.delta);
    brush.undo();
    brush.begin(2, 3, TerrainTool::lower, 1, 6);
    brush.end();
    const auto pending = brush.recovery_data();

    course.reload();
    TerrainBrush restored(course);
    rejects([&] { restored.restore_recovery(stale); });
    expect(!restored.dirty() && !restored.can_undo(), "Accepted recovery from before Save");
    restored.restore_recovery(pending);
    expect(restored.dirty() && restored.height(0, 1) == 32 && restored.height(2, 3) == 38 &&
           read(f.project / f.delta) == saved, "Recovery missed the undo across Save or published it early");
    rejects([&] { restored.restore_recovery(pending); });
    restored.undo();
    expect(!restored.dirty() && !restored.can_undo() && restored.can_redo() &&
           restored.height(4, 1) == 29 && restored.height(2, 3) == 32, "Recovery undo missed saved terrain");
    restored.redo();
    restored.save();
    auto expected = original;
    control(expected, 2, 3, -1.5f);
    expect(!restored.dirty() && read(f.project / f.delta) == expected && read(f.root / f.delta) == original,
           "Recovered landscape did not save exact control bytes to the overlay");
}

void stale_base() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(2, 1, TerrainTool::raise, 1, 3);
    brush.end();
    AssetRecovery journal(course, StudioAsset::terrain);
    journal.store(brush.key(), brush.recovery_data());

    // Another tool added a base override without changing the active delta,
    // the spacing or the sharing set. An old displacement would now apply
    // to a different effective height.
    auto changed_base = grid(32);
    control(changed_base, 2, 1, 48);
    write(f.project / f.base, changed_base);
    rejects([&] { brush.save(); }, "Base terrain changed");
    AssetRecovery pending(course, StudioAsset::terrain);
    TerrainBrush stale(course);
    expect(stale.height(2, 1) == 48, "Landscape ignored the active base override");
    rejects([&] { stale.restore_recovery(pending.data()); }, "Base terrain changed");
    expect(brush.dirty() && !stale.dirty() && !stale.can_undo() && stale.height(2, 1) == 48 &&
           !fs::exists(f.project / f.delta) && read(f.root / f.delta) == grid(0),
           "A stale base consumed or published the pending stroke");

    fs::remove(f.project / f.base);
    TerrainBrush restored(course);
    restored.restore_recovery(pending.data());
    restored.undo();
    expect(!restored.dirty() && restored.height(2, 1) == 32, "Recovered undo missed the restored base");
    restored.redo();
    restored.save();
    auto expected = grid(0);
    control(expected, 2, 1, 0.75f);
    expect(!restored.dirty() && read(f.project / f.delta) == expected && read(f.root / f.delta) == grid(0),
           "Replayed terrain stroke no longer matches its original base");
}

void damaged_recovery() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(0, 0, TerrainTool::raise, 1, 4);
    brush.drag(1, 0);
    brush.end();
    const auto data = brush.recovery_data();
    TerrainBrush restored(course);
    const auto reject = [&](std::string_view damaged) {
        rejects([&] { restored.restore_recovery(damaged); });
        expect(!restored.dirty() && !restored.can_undo() && !restored.can_redo() && restored.height(0, 0) == 32,
               "Invalid recovery partially changed the landscape");
    };
    reject(std::string_view(data).substr(0, data.size() - 1));
    reject(data + "x");
    // Damage the second control after a valid first edit, keeping the record count intact.
    const int last = static_cast<int>(data.size()) - 16;
    for (float value : {0.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::max()}) {
        auto damaged = data;
        put(damaged, last, std::bit_cast<std::uint32_t>(value));
        reject(damaged);
    }
    for (auto index : {0u, 20u}) {
        auto damaged = data;
        put(damaged, last + 4, index);
        reject(damaged);
    }
    write(f.root / f.shared, "height_map_delta_file=\"data/levels/mountain/another.bin\";");
    TerrainBrush unshared(course);
    rejects([&] { unshared.restore_recovery(data); });
    restored.restore_recovery(data);
    rejects([&] { restored.save(); });
    expect(restored.dirty() && !fs::exists(f.project), "Recovery bypassed landscape sharing checks");
}

void smoothing() {
    Fixture f;
    auto data = grid(0);
    control(data, 2, 1, 2.25f);
    write(f.root / f.delta, data);
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(0, 1, TerrainTool::smooth, 1, 12);
    brush.drag(4, 1);
    brush.end();
    // A single interior impulse has a separable response, even at the edges.
    double axis = 1;
    for (int d = 1; d <= 5; ++d) axis += 2 * std::exp(-d * d / 12.0);
    for (int x = 0; x < 5; ++x) {
        const int dx = x - 2;
        const double expected = 32 - 9 * std::exp(-dx * dx / 12.0) / (axis * axis);
        expect(std::abs(brush.height(x, 1) - expected) < 1e-5,
               "Gaussian filter missed distant controls or sampled an earlier dab");
    }
    brush.undo();
    brush.begin(0, 3, TerrainTool::smooth, 1, 1e-6);
    brush.end();
    expect(!brush.dirty() && brush.can_redo(), "An unchanged filter dab discarded redo history");
    brush.redo();
    write(f.root / f.shared, "height_map_delta_file=\"data/levels/mountain/another.bin\";");
    rejects([&] { brush.save(); });
    expect(!fs::exists(f.project), "Published after sharing changed");
}

void smoothing_corner() {
    Fixture f;
    auto data = grid(0);
    control(data, 0, 0, 2.25f);
    write(f.root / f.delta, data);
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    brush.begin(0, 0, TerrainTool::smooth, 1, 1);
    brush.end();
    // Every tap in the nonpositive quadrant repeats the corner. The other
    // taps pull by at most one world unit, not the full nine-unit difference.
    double side = 0;
    for (int d = 1; d <= 5; ++d) side += std::exp(-d * d);
    const double corner = (1 + side) / (1 + 2 * side);
    expect(std::abs(brush.height(0, 0) - (24 - corner * corner)) < 1e-5,
           "Smoothing truncated edge taps or lost the per-neighbour safety cap");
    brush.undo();
    expect(!brush.dirty() && brush.height(0, 0) == 23, "Filter undo lost the pre-stroke corner");
}

void malformed() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    TerrainBrush brush(course);
    rejects([&] { brush.begin(-1, 0, TerrainTool::raise, 1, 1); });
    rejects([&] { brush.begin(0, 0, TerrainTool::raise, 0, 1); });
    rejects([&] { brush.begin(0, 0, TerrainTool::raise, 1, std::numeric_limits<double>::quiet_NaN()); });
    expect(!brush.painting() && !brush.dirty(), "Invalid brush affected terrain");
    auto reject_load = [&] { rejects([&] { TerrainBrush invalid(course); }); };
    fs::remove(f.root / f.delta);
    reject_load();
    auto data = grid(0);
    write(f.root / f.delta, data.substr(0, data.size() - 1));
    reject_load();
    write(f.root / f.delta, data + "x");
    reject_load();
    put(data, 0, 4);
    put(data, 4, 5);
    write(f.root / f.delta, data);
    reject_load();
    data = grid(0);
    control(data, 4, 3, std::numeric_limits<float>::infinity());
    write(f.root / f.delta, data);
    reject_load();
    control(data, 4, 3, std::numeric_limits<float>::max());
    write(f.root / f.delta, data);
    reject_load();
    write(f.root / f.delta, grid(0));
    write(f.root / f.course, f.config.substr(0, f.config.rfind("height_map_delta_file")));
    reject_load();
    write(f.root / f.course, f.config + "height_map_delta_file=\"data/levels/mountain/base.bin\";");
    reject_load();
    write(f.root / f.shared, "binary_map_file=\"data/levels/mountain/edits.bin\";");
    write(f.root / f.course, f.config);
    reject_load();
    expect(!fs::exists(f.project), "Malformed terrain created project files");
}
} // namespace

int main() try {
    round_trip();
    control_precision();
    recover_terrain();
    stale_base();
    damaged_recovery();
    smoothing();
    smoothing_corner();
    malformed();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
