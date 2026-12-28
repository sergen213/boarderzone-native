#include "config.hpp"
#include "installation.hpp"
#include "mesh_materials.hpp"
#include "surface.hpp"
#include "surrender/hx.hpp"
#include "trajectory.hpp"
#include "replay_clock.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using Bytes = std::vector<std::uint8_t>;
void expect(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}
void rejects(auto operation) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Malformed data was accepted");
}
void store(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    std::memcpy(&bytes.at(offset), &value, 4);
}
void save(const fs::path& file, const Bytes& bytes) {
    std::ofstream output(file, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    expect(bool(output), "Cannot create fixture");
}
void database() {
    constexpr unsigned table = 428 + 5 * 28, data = table + 4 * 8;
    Bytes bytes(data + 114);
    std::memcpy(bytes.data(), "SurRender database file\x1a", 24);
    std::memcpy(bytes.data() + 64, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    store(bytes, 92, 428);
    store(bytes, 96, 5);
    store(bytes, 100, table);
    store(bytes, 104, 4);
    store(bytes, 432, 0xffffffff);
    store(bytes, 444, 456);
    unsigned cursor = data;
    constexpr unsigned kinds[]{1, 2, 4, 6}, lengths[]{12, 36, 2, 64};
    unsigned starts[4];
    for (unsigned index = 0; index < 4; ++index) {
        const auto node = 456 + index * 28;
        store(bytes, node, kinds[index]);
        store(bytes, node + 4, index);
        if (index < 3) store(bytes, node + 12, node + 28);
        starts[index] = cursor;
        store(bytes, table + index * 8, cursor);
        store(bytes, table + index * 8 + 4, lengths[index]);
        cursor += lengths[index];
    }
    store(bytes, data + 4, 1);
    store(bytes, data + 8, 2);
    store(bytes, data + 24, std::bit_cast<unsigned>(1.f));
    store(bytes, data + 40, std::bit_cast<unsigned>(1.f));
    bytes[data + 48] = 'x';
    store(bytes, starts[3] + 12 * 4, std::bit_cast<unsigned>(-3.5f));
    const auto decoded = surrender::decode_hx(bytes);
    const auto& mesh = decoded.meshes.at(0);
    expect(mesh.name == "x" && mesh.triangles.at(0)[2] == 2 && mesh.positions.at(2)[1] == 1 &&
           mesh.transform[12] == -3.5f, "Incorrect HX geometry");
    expect(mesh.smoothing_masks.empty(), "Absent HX smoothing stream acquired explicit masks");

    // Keep the directory indices but reverse physical order, with padding before and between fields.
    Bytes sparse(bytes.begin(), bytes.begin() + data);
    sparse.resize(data + 8, 0xcc);
    for (const auto index : {3u, 2u, 1u, 0u}) {
        if (index == 1) sparse.insert(sparse.end(), 3, 0xcc);
        store(sparse, table + index * 8, sparse.size());
        const auto first = bytes.begin() + starts[index];
        sparse.insert(sparse.end(), first, first + lengths[index]);
    }
    const auto expect_mesh = [&] {
        const auto result = surrender::decode_hx(sparse);
        const auto& moved = result.meshes.at(0);
        expect(moved.name == mesh.name && moved.triangles == mesh.triangles &&
               moved.positions == mesh.positions && moved.transform == mesh.transform,
               "HX payload offsets changed mesh content");
    };
    expect_mesh();
    store(sparse, 432, 2); // Root and name chunk share one directory entry.
    expect_mesh();

    // Use the leading padding for a fifth entry. The root does not interpret its
    // payload, so no malformed field can mask a missed span check.
    store(sparse, 104, 5);
    store(sparse, 432, 4);
    const auto root_span = [&](unsigned offset, unsigned length) {
        store(sparse, data, offset);
        store(sparse, data + 4, length);
    };
    constexpr unsigned transform = data + 8;
    root_span(transform + 1, 0);
    expect_mesh();
    root_span(sparse.size(), 0);
    expect_mesh();
    const auto reject_span = [&](unsigned offset, unsigned length) {
        root_span(offset, length);
        rejects([&] { surrender::decode_hx(sparse); });
    };
    reject_span(transform, lengths[3]); // Exact alias, unlike a shared reference.
    reject_span(transform + lengths[3] + lengths[2] - 1, 2); // Last name byte and first padding byte.
    reject_span(transform - 1, 1);
    reject_span(transform - 1, 0);
    reject_span(sparse.size() + 1, 0);
    sparse.push_back(0xcc);
    root_span(sparse.size() - 1, 1);
    expect_mesh();
    reject_span(sparse.size() - 1, 2);
    reject_span(sparse.size() - 1, 0xffffffff);
    reject_span(sparse.size(), 0); // Empty entry at EOF cannot account for the extra byte.

    for (const auto offset : {96u, 104u, 444u, 460u, table, table + 4, data + 8, data + 24}) {
        auto damaged = bytes;
        store(damaged, offset, 0xffffffff);
        rejects([&] { surrender::decode_hx(damaged); });
    }
    store(bytes, 456 + 12, 456);
    rejects([&] { surrender::decode_hx(bytes); });

    // A named object with two faces. Its material ID is not its ordinal, and
    // the auxiliary texture precedes the base texture in the sibling list.
    struct Chunk {
        unsigned kind, sibling, child;
        Bytes payload;
    };
    const Chunk chunks[]{
        {17, 8, 1, {}},
        {0, 7, 2, {}},
        {1, 3, 0, {0,0,0,0, 1,0,0,0, 2,0,0,0, 0,0,0,0, 2,0,0,0, 1,0,0,0}},
        {2, 4, 0, Bytes(36)},
        {4, 5, 0, {'m','e','s','h',0}},
        {6, 6, 0, Bytes(64)},
        {10, 18, 0, {37,0,0,0, 37,0,0,0}},
        {3, 0, 0, {'P','i','n','e',0}},
        {11, 16, 9, {}},
        {13, 12, 10, {}},
        {15, 11, 0, {'c',':','\\','E','n','v','.','T','G','A',0}},
        {14, 0, 0, {1,0,0,0,0,0,0,0}},
        {13, 15, 13, {}},
        {15, 14, 0, {'c',':','\\','M','a','p','.','T','G','A',0}},
        {14, 0, 0, Bytes(8)},
        {12, 0, 0, {37,0,0,0}},
        {11, 0, 17, {}},
        {12, 0, 0, {41,0,0,0}},
        {21, 0, 0, {0,0,0,0, 5,0,0,0x80}},
    };
    constexpr auto node = [](unsigned index) { return 428 + index * 28; };
    constexpr unsigned directory = node(std::size(chunks));
    const unsigned count = std::ranges::count_if(chunks, [](const Chunk& c) { return !c.payload.empty(); });
    Bytes named(bytes.begin(), bytes.begin() + 428);
    named.resize(directory + count * 8);
    store(named, 96, std::size(chunks));
    store(named, 100, directory);
    store(named, 104, count);
    unsigned payload = 0;
    for (unsigned index = 0; index < std::size(chunks); ++index) {
        const auto& chunk = chunks[index];
        store(named, node(index), chunk.kind);
        store(named, node(index) + 4, chunk.payload.empty() ? 0xffffffff : payload);
        if (chunk.sibling) store(named, node(index) + 12, node(chunk.sibling));
        if (chunk.child) store(named, node(index) + 16, node(chunk.child));
        if (chunk.payload.empty()) continue;
        store(named, directory + payload * 8, named.size());
        store(named, directory + payload * 8 + 4, chunk.payload.size());
        named.insert(named.end(), chunk.payload.begin(), chunk.payload.end());
        ++payload;
    }
    const auto object = surrender::decode_hx(named);
    const auto& pine = object.meshes.at(0);
    expect(pine.name == "Pine" && pine.material_ids.at(0) == 37 &&
           object.material_names.at(37) == "env.tga" && object.material_names.at(41) == "not_defined",
           "Incorrect HX object or texture binding");
    expect(pine.smoothing_masks == std::vector<std::uint32_t>{0, 0x80000005u},
           "HX smoothing masks lost face order, hard edges or high bits");
    const auto list = parse_settings("materials", R"(
        material { material_name = "Env.TGA"; texture = "first.tga"; };
        material { material_name = "env.tga"; texture = "second.tga"; };
        material { material_name = "other"; texture = "last.tga"; };
    )");
    surrender::Mesh mixed;
    mixed.material_ids = {37, 41, 0xfdfdfdfd, 0xfefefefe};
    const MeshMaterials resolved(object, mixed, list, 3);
    expect(resolved.find(37) == &list.front().children && resolved.find(41) == &list.back().children &&
           !resolved.find(0xfdfdfdfd) && !resolved.find(0xfefefefe),
           "Extra undeclared HX IDs must share the untextured default without consuming configured slots");
    const auto single = parse_settings("single", R"(material { texture = "board.tga"; };)");
    const MeshMaterials unassigned(object, mixed, single, 1);
    expect(!unassigned.find(37) && !unassigned.find(41), "Mixed IDs took the model-wide binding");
    expect(MeshMaterials(object, pine, single, 1).find(37) == &single.front().children,
           "Single renamed board material did not bind");
    const auto overrides = parse_settings("overrides", R"(
        Material { material_name = "env.tga"; };
        material { Material_Name = "env.tga"; };
        material {
            material_name = "old"; material_name = "Env.TGA"; MATERIAL_NAME = "ignored";
            envmap_texture = "not_defined"; envmap_texture = "Mirror.TGA"; ENVMAP_TEXTURE = "ignored";
        };
        material { material_name = "other"; envmap_texture = "old"; envmap_texture = "not_defined"; };
    )");
    const MeshMaterials ordered(object, mixed, overrides, 3);
    expect(ordered.find(37) == &overrides[2].children && ordered.find(41) == &overrides[1].children,
           "Mesh material identifiers must match exactly and later assignments must replace earlier ones");
    expect(environment_texture(*ordered.find(37)) == "Mirror.TGA" &&
           environment_texture(overrides.back().children).empty(),
           "Environment map assignments must preserve path case and allow disabling a previous map");
    rejects([&] {
        const auto invalid = parse_settings("invalid", R"(material { material_name = 1; material_name = "ok"; };)");
        MeshMaterials(object, pine, invalid, 1);
    });
    rejects([] { environment_texture(parse_settings("invalid", R"(envmap_texture = 1; envmap_texture = "ok";)")); });
    // Point at one word, six words, an unaligned string, then no payload.
    for (const auto reference : {count - 2, 0u, 2u, 0xffffffffu}) {
        store(named, node(18) + 4, reference);
        rejects([&] { surrender::decode_hx(named); });
    }
    store(named, node(18) + 4, count - 1);
    store(named, node(17) + 4, count - 3); // Two declarations of 37.
    rejects([&] { surrender::decode_hx(named); });
    store(named, node(17) + 4, count - 2);
    store(named, node(6) + 4, 0); // Six words instead of two face IDs.
    rejects([&] { surrender::decode_hx(named); });
}

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-resources.XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create fixture directory");
        root = pattern;
    }
    ~Directory() { fs::remove_all(root); }
};
void texture_variants(const fs::path& directory) {
    using enum TextureResolution;
    using enum TextureDepth;
    const auto base = directory / "stock", overlay = directory / "replacement";
    const auto add = [](const fs::path& path) {
        fs::create_directories(path.parent_path());
        save(path, {});
    };
    for (auto name : {"Board.tga", "hires/24bit/Board.tga", "lores/256/Board.tga",
                      "medres/24bit/Board.tga", "vlores/24bit/Board.tga",
                      "lores/256/Fence.tga", "medres/24bit/Fence.jpg", "lores/256/Sign.jpg",
                      "hires/24bit/Snow.tga", "medres/256/Snow.tga",
                      "lores/24bit/Rock.tga", "medres/24bit/Rock.tga", "hires/256/Rock.tga",
                      "lores/256/Tree.tga", "medres/256/Tree.tga", "medres/24bit/Tree.tga",
                      "lores/compressed/Drift.tga", "medres/compressed/Drift.tga", "medres/24bit/Drift.tga",
                      "lores/16bit/Ice.tga", "other/hires/24bit/Ice.tga"})
        add(base / "Data" / name);
    const auto replacement = overlay / "data/LoRes/256/BOARD.TGA";
    add(replacement);
    const Installation game(base, {overlay});
    expect(texture_file(game, "Data/Board.tga").first == "data/hires/24bit/board.tga",
           "Bare board displaced the selected texture");
    const auto& board = texture_file(game, "DATA\\BOARD.TGA", {low, indexed});
    expect(board.second == replacement && &board == &texture_file(game, "data/lores/256/board.tga"),
           "Logical and explicit texture paths must share the overlaid entry");
    expect(texture_file(game, "data/board.tga", {low, true_color}).first == "data/board.tga",
           "Bare board must precede other resolutions");
    expect(texture_file(game, "data/board.tga", {very_low, high_color}).first == "data/vlores/24bit/board.tga",
           "16-bit mode must load the requested 24-bit source");
    expect(texture_file(game, "Data/Fence.JPG", {low, indexed}).first == "data/lores/256/fence.tga",
           "Palette variant of a JPEG has a TGA suffix");
    expect(texture_file(game, "data/lores/256/sign.jpg").first == "data/lores/256/sign.jpg",
           "Explicit JPEG path lost when its palette substitute was missing");
    expect(texture_file(game, "data/snow.tga", {high, indexed}).first == "data/hires/24bit/snow.tga",
           "Same-size color art must precede medium palette art");
    expect(texture_file(game, "data/rock.tga", {very_low, true_color}).first == "data/lores/24bit/rock.tga",
           "Missing very-low art must try low before medium");
    expect(texture_file(game, "data/tree.tga", {very_low, indexed}).first == "data/lores/256/tree.tga",
           "Very-low palette art must fall back to low palette art first");
    expect(texture_file(game, "data/tree.tga", {high, indexed}).first == "data/medres/256/tree.tga",
           "High palette art must prefer medium palette before common fallbacks");
    expect(texture_file(game, "data/rock.tga", {high, true_color}).first == "data/medres/24bit/rock.tga",
           "Common fallback must prefer medium color over low color and high palette");
    expect(texture_file(game, "data/rock.tga", {low, compressed}).first == "data/medres/24bit/rock.tga",
           "Without compressed files the common fallback starts at medium color");
    expect(texture_file(game, "data/drift.tga", {very_low, compressed}).first == "data/lores/compressed/drift.tga",
           "Very-low compressed art must try low compressed before medium compressed or medium color");
    expect(texture_file(game, "data/drift.tga", {high, compressed}).first == "data/medres/compressed/drift.tga",
           "High compressed art must try medium compressed before any differently encoded art");
    rejects([&] { texture_file(game, "data/ice.tga", {low, high_color}); });
    rejects([&] { texture_file(game, "data/other/../Board.tga"); });
}

void recordings(const fs::path& directory) {
    using namespace std::chrono;
    for (int fps : {30, 60, 90, 120, 144, 165, 240}) {
        int sample = 0;
        for (int frame = 0; frame <= fps; ++frame) {
            const auto time = nanoseconds(1'000'000'000LL * frame / fps);
            const auto current = replay_sample(0, 1000, time, 1.0);
            expect(current >= sample && current == time / 10ms, "Frame-dependent replay position");
            sample = current;
        }
        expect(sample == 100, "Replay did not advance one second");
    }
    expect(replay_sample(41, 1000, 9999999ns, 1.0) == 41, "Early uncapped frame advanced the route");
    expect(replay_sample(41, 1000, 400ms, 0.25) == 51, "Slow replay sampling");
    expect(replay_sample(41, 45, 1s, 4.0) == 45, "Replay passed its declared end");
    const auto file = directory / "Run.dat";
    Bytes route(32);
    store(route, 4, std::bit_cast<unsigned>(2.5f));
    store(route, 12, std::bit_cast<unsigned>(.75f));
    store(route, 16, 3);
    for (unsigned tag : {2u, 3u}) {
        store(route, 0, tag);
        save(file, route);
        const auto path = read_ai_path(file);
        expect(path.tags.at(0) == tag && path.parameters.at(0) == .75f && path.points.at(0).x == 2.5f &&
               path.path_tags[0] == 0 && path.path_tags[2] == (tag == 3 ? 2u : 1u),
               "Leading AI control was treated as a replay header");
        rejects([&] { read_trajectory_data(file); });
        rejects([&] { read_replay_motion(file); });
    }
    for (unsigned tag : {0u, 4u}) {
        store(route, 0, tag);
        save(file, route);
        rejects([&] { read_ai_path(file); });
    }
    constexpr auto start = 30;
    Bytes bytes(start + 3 * 109);
    store(bytes, 0, 5);
    store(bytes, 4, 2);
    store(bytes, 8, 2);
    store(bytes, 12, 1);
    store(bytes, 16, 1);
    store(bytes, 20, 4);
    bytes[24] = 'R';
    store(bytes, 26, 1);
    store(bytes, start + 44, std::bit_cast<unsigned>(2.5f));
    store(bytes, start + 109 + 52, std::bit_cast<unsigned>(-7.f));
    // A +90-degree rotation about +Y takes a local forward vector to +X.
    for (const auto offset : {start + 56, start + 109 + 56}) {
        store(bytes, offset + 8, std::bit_cast<unsigned>(1.f));
        store(bytes, offset + 16, std::bit_cast<unsigned>(1.f));
        store(bytes, offset + 24, std::bit_cast<unsigned>(-1.f));
    }
    bytes.back() = 97;
    save(file, bytes);
    const auto replay = read_trajectory(file);
    expect(replay.size() == 2 && replay.front().x == 2.5f && replay.back().z == -7, "Incorrect trajectory samples");
    const auto motion = read_trajectory_data(file, true);
    expect(motion.orientations.size() == 2 && motion.orientations[1][2].x == 1 &&
           motion.orientations[1][0].z == -1, "Wrong board axes or trailing slot used");
    store(bytes, start + 56 + 24, std::bit_cast<unsigned>(1.f));
    save(file, bytes);
    rejects([&] { read_trajectory_data(file, true); });
    bytes.pop_back();
    save(file, bytes);
    rejects([&] { read_trajectory(file); });
    store(bytes, 8, 0xffffffff);
    save(file, bytes);
    rejects([&] { read_trajectory(file); });
    const Installation installation(directory);
    expect(installation.require("run.DAT") == file, "Case-sensitive game path");
    rejects([&] { installation.require("..\\Run.dat"); });
    std::ofstream(directory / "RUN.DAT") << "conflict";
    rejects([&] { Installation duplicate(directory); });
}
void surface(const fs::path& directory) {
    HeightField grid{4, 4, 2, {0,1,2,3, 10,11,12,13, 20,21,22,23, 30,31,32,33}};
    expect(std::abs(surface_height(grid, 5, 4) - 11.5) < 1e-6, "Spline phase or spacing error");
    expect(std::abs(surface_height(grid, 0, 0)) < 1e-6, "Incorrect edge clamp");
    const auto file = directory / "Material_Map.bin";
    Bytes bytes(12 + 258);
    store(bytes, 0, 1);
    store(bytes, 4, 1);
    store(bytes, 8, 2);
    bytes[12] = 2;
    bytes[13] = 7;
    bytes[14 + 8 * 16 + 8] = 30;
    save(file, bytes);
    const auto sample = inspect_material_map(file).center;
    expect(sample.first == 2 && sample.second == 7 && sample.second_weight == 225, "Wrong material blend");
    bytes.pop_back();
    save(file, bytes);
    rejects([&] { inspect_material_map(file); });
    const auto config = directory / "matlist.txt";
    std::ofstream(config) << "material { texture=\"data/a;b.tga\"; }; // sample\nmaterial{ scale={1,2,3}; };";
    const auto entries = read_settings(config);
    expect(entries.at(0).children.at(0).value == "\"data/a;b.tga\"" && entries.at(1).children.at(0).value == "{1,2,3}", "Lost ordered config values");
    std::ofstream(config) << "material { texture=\"missing; };";
    rejects([&] { read_settings(config); });
}
} // namespace

int main() {
    try {
        Directory directory;
        database();
        recordings(directory.root);
        surface(directory.root);
        texture_variants(directory.root);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
