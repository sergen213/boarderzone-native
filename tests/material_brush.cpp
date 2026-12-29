#include "material_brush.hpp"
#include "asset_recovery.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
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
    throw std::logic_error("Accepted an unsafe material edit: " + std::string(reason));
}
bool same(MaterialBlend a, MaterialBlend b) {
    return a.first == b.first && a.second == b.second && a.first_weight == b.first_weight &&
           a.second_weight == b.second_weight;
}
void write(const fs::path& file, std::string_view bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}
std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    expect(bool(input), "Missing material resource");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
std::string word(unsigned value) {
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(value >> shift);
    return bytes;
}
std::string tiles() {
    std::string data = word(3) + word(2) + word(0) + word(2) + "\1\2";
    for (int i = 0; i < 256; ++i) data += static_cast<char>(i);
    data += word(3);
    for (int i = 0; i < 256; ++i) data += static_cast<char>(i);
    data.append(256, '\x21');
    data += word(1) + std::string("\x35\xca\2\0", 4);
    data += word(1) + std::string("\x35\x11\0\1", 4); // Independent, not complementary.
    data += word(3) + std::string(256, '\xff') + std::string(256, '\x12'); // Deliberately non-minimal.
    return data;
}

struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "boarder-materials-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create material fixture");
        path = pattern;
    }
    ~Scratch() { std::error_code ignored; fs::remove_all(path, ignored); }
};
struct Fixture {
    Scratch scratch;
    const fs::path root = scratch.path / "game", project = scratch.path / "project";
    const std::string course = "data/levels/hill/tracks/easy/resource_config.txt";
    const std::string shared = "data/levels/hill/tracks/hard/resource_config.txt";
    const std::string map = "data/levels/hill/tiles.bin", layers = "data/levels/hill/layers.txt";
    const std::string terrain = R"(binary_map_file="data/levels/hill/base.bin"; binary_map_scale=1;
        height_map_pixel_size=4; height_map_delta_file="data/levels/hill/delta.bin";
        materials_file="data/levels/hill/layers.txt"; material_map_scale={2,0.5,0};)";
    const std::string config = terrain + R"(material_binary_map="Data\Levels\Hill\Tiles.BIN";)";
    static std::string entry(std::string_view file) {
        return "Material_Entry { Config_Entry { material_file=\"data/levels/" + std::string(file) + ".txt\"; }; };\n";
    }
    Fixture() {
        const auto folder = (root / course).parent_path();
        write(folder / "object_data.txt", "Tree { loc={3,4,5}; };");
        write(folder / "day/level_data.txt", "Light_Class { ambient_intensity=0.5; };");
        write(root / course, config);
        write(root / shared, terrain + "material_binary_map=\"" + map + "\";");
        write(root / layers, entry("snow") + entry("ice") + entry("rock"));
        write(root / "data/levels/snow.txt", "material_name=\"Deep snow\";");
        write(root / "data/levels/ice.txt", "material_name=\"Ice\";");
        write(root / "data/levels/rock.txt", "material_name=\"Rock\";");
        const auto grid = word(24) + word(64) + std::string(24 * 64 * 4, '\0');
        write(root / "data/levels/hill/base.bin", grid);
        write(root / "data/levels/hill/delta.bin", grid);
        write(root / map, tiles());
        write(root / (map + "1"), "lower resolution");
    }
};

void round_trip() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    expect(brush.key() == f.map && brush.shared_courses() == std::vector{f.shared}, "Shared map alias missed");
    expect(brush.materials() == std::vector<std::string>{"Deep snow", "Ice", "Rock"}, "Wrong material order");
    expect(brush.columns() == 48 && brush.rows() == 32, "Incorrect sample scale");
    brush.save();
    expect(!fs::exists(f.project), "Clean brush published files");
    brush.begin(1, 2, 2, 1);
    brush.drag(47, 2);
    brush.drag(7, 2);
    rejects([&] { brush.save(); });
    expect(brush.painting() && brush.dirty() && !brush.can_undo(), "Unfinished stroke entered history");
    brush.end();
    brush.undo();
    expect(!brush.dirty() && !brush.can_undo() && brush.can_redo(), "Undo did not group a drag");
    brush.begin(0, 0, 0, 1);
    brush.end();
    expect(!brush.dirty() && brush.can_redo(), "No-op discarded redo");
    brush.redo();
    brush.save();
    const auto changed = read(f.project / f.map);
    const auto original = tiles();
    expect(!brush.dirty() && changed.ends_with(original.substr(8 + 4 + 262 + 516)),
           "Repacked untouched or independent-weight tiles");
    const MaterialMap before(f.root / f.map), after(f.project / f.map);
    expect(same(after.sample(16, 0), {2, 1, 255, 0}) && same(after.sample(32, 0), {1, 2, 0, 255}),
           "Tag 2 zero swap confused with tag 3 zero");
    for (int z = 0; z < 32; ++z) {
        for (int x = 0; x < 48; ++x) {
            const unsigned second = x >= 16 && x < 32 ? 1 : 2;
            const auto expected = z == 2 && x >= 1 ? MaterialBlend{2, second, 255, 0} : before.sample(x, z);
            expect(same(brush.sample(x, z), expected) && same(after.sample(x, z), expected),
                   "Paint skipped a seam, changed another sample, or lost a dormant ID");
        }
    }
    brush.undo();
    expect(brush.dirty(), "Undo across save not marked dirty");
    brush.save();
    expect(read(f.project / f.map) == original, "Undo after tile expansion failed to restore exact stream");
    brush.redo();
    brush.save();
    expect(read(f.project / f.map) == changed, "Redo changed encoding");
    MaterialBrush reopened(course);
    expect(same(reopened.sample(26, 2), {2, 1, 255, 0}), "Reopen ignored published overlay");
    reopened.begin(0, 31, 1, 3);
    reopened.end();
    reopened.save();
    const MaterialMap edge(f.project / f.map);
    expect(same(edge.sample(2, 29), {1, 1, 255, 0}) && same(edge.sample(3, 31), {2, 0, 53, 202}),
           "Incorrect clipped disk or tag 1 promotion");
    brush.undo();
    brush.begin(2, 3, 1, 1);
    brush.end();
    expect(!brush.can_redo(), "New branch retained redo");
    const auto concurrent = read(f.project / f.map);
    rejects([&] { brush.save(); });
    expect(brush.dirty() && read(f.project / f.map) == concurrent, "Overwrote a concurrent publication");
    expect(read(f.root / f.map) == original && read(f.root / (f.map + "1")) == "lower resolution" &&
           Installation(f.project).files().size() == 1, "Published outside the existing level-zero map");
}

void shared_pair() {
    Fixture f;
    auto data = tiles();
    // The mixed samples require ID 2 first, even though ID 1 sorts lower.
    data.replace(16, 2, "\2\1");
    write(f.root / f.map, data);
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    brush.begin(16, 0, 1, 1);
    brush.end();
    expect(!brush.dirty(), "Painting an existing reversed solid changed its dormant ID");
    brush.begin(17, 0, 1, 1);
    brush.end();
    expect(same(brush.sample(17, 0), {1, 2, 255, 0}), "Preview missed the shared-pair zero swap");
    brush.save();
    data[19] = 0;
    expect(read(f.project / f.map) == data, "Shared-pair edit did not preserve the other 255 weights and IDs");
    brush.begin(18, 0, 0, 1);
    brush.end();
    brush.save();
    const MaterialTiles expanded(f.project / f.map, 3);
    expect(expanded.tile(1).front() == 3 && same(expanded.sample(256), {1, 2, 255, 0}) &&
           same(expanded.sample(259), {2, 1, 3, 252}), "A third layer damaged the shared-pair samples");
    brush.undo();
    expect(same(brush.sample(17, 0), {1, 2, 255, 0}), "Undo failed to restore shared-pair preview");
    MaterialBrush recovered(course);
    recovered.restore_recovery(brush.recovery_data());
    recovered.save();
    expect(read(f.project / f.map) == data, "Recovery did not repack a restored shared pair");
}

void independent_weights() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    brush.begin(17, 17, 2, 1);
    brush.end();
    rejects([&] { brush.save(); }, "independent weights");
    expect(brush.dirty() && brush.can_undo() && !fs::exists(f.project) && same(brush.sample(17, 18), {0, 1, 53, 17}),
           "Partial repaint silently normalized an independent weight or published output");
    MaterialBrush partial(course);
    partial.restore_recovery(brush.recovery_data());
    rejects([&] { partial.save(); }, "independent weights");
    expect(partial.dirty() && !fs::exists(f.project) && same(partial.sample(17, 18), {0, 1, 53, 17}),
           "Recovery bypassed the independent-weight save guard");
    brush.undo();
    expect(!brush.dirty() && same(brush.sample(17, 17), {0, 1, 53, 17}), "Undo changed independent weights");
    brush.begin(24, 24, 1, 12);
    brush.end();
    brush.save();
    const MaterialMap after(f.project / f.map);
    for (unsigned z = 16; z < 32; ++z)
        for (unsigned x = 16; x < 32; ++x)
            expect(same(after.sample(x, z), {1, 0, 255, 0}) && same(brush.sample(x, z), after.sample(x, z)),
                   "A uniform nonzero tile did not clear its secondary ID");
    brush.undo();
    MaterialBrush recovered(course);
    recovered.restore_recovery(brush.recovery_data());
    expect(same(recovered.sample(17, 17), {0, 1, 53, 17}), "Recovery normalized independent weights");
    recovered.undo();
    expect(!recovered.dirty() && same(recovered.sample(17, 17), {1, 0, 255, 0}), "Lost saved tile on undo");
    recovered.redo();
    recovered.save();
    expect(read(f.project / f.map) == tiles(), "Recovery changed the authored stream");
    recovered.undo();
    recovered.save();
    brush.save();
    expect(read(f.project / f.map) == tiles(), "Complete repaint was not reversible");
}

void recover_paint() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush first(course);
    first.begin(16, 0, 1, 1);
    first.drag(33, 0);
    first.end();
    AssetRecovery journal(course, StudioAsset::materials);
    journal.store(first.key(), first.recovery_data());
    // On the first edit the journal is the only file in the project.
    MaterialBrush brush(course);
    brush.restore_recovery(journal.data());
    brush.save();
    journal.discard();
    const auto published = read(f.project / f.map);
    brush.undo();
    brush.begin(1, 1, 2, 1);
    brush.end();
    const auto data = brush.recovery_data();

    MaterialBrush reopened(course);
    rejects([&] { reopened.restore_recovery(std::string_view(data).substr(0, data.size() - 1)); });
    rejects([&] { reopened.restore_recovery(data + "x"); });
    auto invalid = data;
    invalid.back() = 3; // Missing palette entry, late in the last run.
    rejects([&] { reopened.restore_recovery(invalid); });
    expect(!reopened.dirty() && !reopened.can_undo() && same(reopened.sample(1, 1), {0, 0, 255, 0}),
           "Malformed recovery applied a partial stroke");

    reopened.restore_recovery(data);
    expect(reopened.dirty() && reopened.can_undo() && same(reopened.sample(1, 1), {2, 2, 255, 0}) &&
           same(reopened.sample(16, 0), {2, 1, 255, 0}) && same(reopened.sample(32, 0), {1, 2, 0, 255}) &&
           read(f.project / f.map) == published, "Recovery lost a blend or published before Save");
    rejects([&] { reopened.restore_recovery(data); });
    reopened.undo();
    expect(!reopened.dirty() && !reopened.can_undo() && reopened.can_redo() &&
           same(reopened.sample(16, 0), {1, 2, 255, 0}) && same(reopened.sample(1, 1), {0, 0, 255, 0}),
           "Recovery did not undo to the saved overlay as one stroke");
    reopened.redo();
    MaterialBrush again(course);
    again.restore_recovery(reopened.recovery_data());
    again.save();
    const MaterialMap restored(f.project / f.map);
    expect(!again.dirty() && same(restored.sample(1, 1), {2, 2, 255, 0}) &&
           read(f.project / f.map).ends_with(tiles().substr(12)), "Re-recovery repacked restored blends");
    MaterialBrush newer(course);
    rejects([&] { newer.restore_recovery(data); });
    expect(!newer.dirty() && !newer.can_undo(), "Stale map recovery changed the brush");
}

void stale_palette() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    brush.begin(0, 0, 1, 1);
    brush.end();
    const auto data = brush.recovery_data();

    const std::string alternate = "data/levels/hill/alternate-layers.txt";
    auto shared_config = f.config;
    shared_config.replace(shared_config.find(f.layers), f.layers.size(), alternate);
    write(f.root / f.shared, shared_config);
    write(f.root / alternate, f.entry("ice") + f.entry("snow") + f.entry("rock"));
    rejects([&] { brush.save(); }, "Incompatible palette or terrain for shared material map");
    rejects([&] { MaterialBrush incompatible(course); }, "Incompatible palette or terrain for shared material map");
    write(f.root / alternate, f.entry("snow") + f.entry("ice") + f.entry("rock"));
    MaterialBrush compatible(course);
    compatible.restore_recovery(data);
    expect(compatible.shared_courses() == std::vector{f.shared} && compatible.dirty() &&
           same(compatible.sample(0, 0), {1, 1, 255, 0}),
           "An equivalent explicit palette lost its shared-map warning or the pending paint");

    write(f.root / f.shared, f.config);
    write(f.root / f.layers, f.entry("ice") + f.entry("snow") + f.entry("rock"));
    MaterialBrush reordered(course);
    rejects([&] { reordered.restore_recovery(data); });
    write(f.root / f.layers, f.entry("snow") + f.entry("ice") + f.entry("rock"));
    write(f.root / f.shared, f.terrain);
    MaterialBrush unshared(course);
    rejects([&] { unshared.restore_recovery(data); });
    expect(!reordered.dirty() && !unshared.dirty() && !fs::exists(f.project),
           "Recovery painted a changed palette or shared course set");
}

void unsafe_edits() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    rejects([&] { brush.begin(48, 0, 0, 1); });
    rejects([&] { brush.begin(0, -1, 0, 1); });
    rejects([&] { brush.begin(0, 0, 3, 1); });
    rejects([&] { brush.begin(0, 0, 1, 0); });
    rejects([&] { brush.begin(0, 0, 1, MaterialBrush::max_radius + 1); });
    rejects([&] { brush.drag(1, 1); });
    expect(!brush.dirty() && !brush.painting(), "Invalid start changed the brush");
    brush.begin(3, 2, 1, 1);
    brush.end();
    write(f.root / f.shared, f.terrain);
    rejects([&] { brush.save(); }, "sharing");
    write(f.root / f.shared, f.config);
    write(f.root / f.layers, f.entry("ice") + f.entry("snow") + f.entry("rock"));
    rejects([&] { brush.save(); }, "palette");
    expect(brush.dirty() && !fs::exists(f.project), "Saved with stale sharing or palette");
    auto bad_map = [&] { rejects([&] { MaterialBrush invalid(course); }); };
    write(f.root / f.shared, "height_map_delta_file=\"" + f.map + "\";");
    bad_map();
    write(f.root / f.shared, f.terrain);
    write(f.root / f.course, f.terrain);
    bad_map();
    write(f.root / f.course, f.config + "Material_Binary_Map=\"other.bin\";");
    bad_map();
    write(f.root / f.course, f.config);
    auto data = tiles();
    write(f.root / f.map, word(2) + word(3) + data.substr(8));
    bad_map();
    write(f.root / f.map, data + "x");
    bad_map();
    write(f.root / f.map, data.substr(0, data.size() - 1));
    bad_map();
    data.back() = static_cast<char>(0xf2); // Out-of-range second ID has zero weight.
    write(f.root / f.map, data);
    bad_map();
    expect(!fs::exists(f.project), "Load failure wrote a project");
}

void mask_source() {
    Fixture f;
    CourseProject course(f.root, f.course, f.project);
    MaterialBrush brush(course);
    brush.begin(0, 0, 1, 1);
    brush.end();
    expect(brush.dirty(), "Mask change must invalidate a pending brush stroke");
    write(f.root / f.layers, Fixture::entry("snow") + R"(
        Material_Entry { Config_Entry { material_file="data/levels/ice.txt"; blend_map="ice.tga"; }; };
    )" + Fixture::entry("rock"));
    write(f.root / "ice.tga", "authored mask");
    rejects([&] { brush.save(); }, "outdated binary map");
    rejects([&] { MaterialBrush stale(course); }, "outdated binary map");
    expect(!fs::exists(f.project), "Published stale binary paint over a mask-driven course");
}

void installed(const fs::path& root) {
    Scratch scratch;
    CourseProject village(root, "data/levels/village/tracks/easy/resource_config.txt", scratch.path / "overlay");
    MaterialBrush brush(village);
    expect(brush.columns() == 896 && brush.rows() == 3072 && same(brush.sample(448, 1536), {0, 3, 162, 93}) &&
           same(brush.sample(384, 192), {1, 0, 135, 120}), "Village Easy material samples differ");
    brush.begin(448, 1536, 2, 1);
    brush.end();
    brush.undo();
    expect(!brush.dirty() && same(brush.sample(448, 1536), {0, 3, 162, 93}), "Village sample not restored");
    CourseProject alpine(root, "data/levels/alpine/tracks/easy/resource_config.txt", scratch.path / "overlay");
    expect(MaterialBrush(alpine).shared_courses().size() == 2, "Missed shared Alpine map");
}
} // namespace

int main(int argc, char** argv) try {
    round_trip();
    shared_pair();
    independent_weights();
    recover_paint();
    stale_palette();
    unsafe_edits();
    mask_source();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
