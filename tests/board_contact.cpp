#include "board_config.hpp"
#include "board_contact.hpp"
#include "installation.hpp"
#include "mesh_materials.hpp"
#include "model_axes.hpp"
#include "pose.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float actual, float expected) {
    return std::abs(actual - expected) < 1e-6f;
}

constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr RideBasis quarter_turn{1, 0, 0, 0, 0, -1, 0, 1, 0};

void offsets() {
    RideBody body{};
    body.position = {1, 2, 3};
    body.rotation = identity;
    const glm::vec3 attachment{1, 2.5f, 3};
    const auto initial = board_probe_heights(body, attachment, quarter_turn);
    check(close(initial[0], .5f) && close(initial[1], .08f) && close(initial[2], .92f), "board-local probe order");
    // Z² + Y² + X² reaches epsilon exactly; adding X first falls one double
    // step short and incorrectly substitutes the published body position.
    const glm::vec3 near_origin{0x1.0000e8p-12f, 0x1.fffe2cp-13f, 0x1.ff95ecp-24f};
    const auto attached = board_probe_heights(body, near_origin, identity);
    check(close(attached[0], near_origin.y + .1f - body.position.y), "attachment at epsilon must not reset");
    body.rotation = quarter_turn;
    const auto filtered = board_probe_heights(body, attachment, quarter_turn, &initial);
    check(close(filtered[0], .4f) && close(filtered[1], .085f) && close(filtered[2], .715f), "body projection and history");
    const auto reset = board_probe_heights(body, {}, quarter_turn);
    check(close(reset[0], .1f) && close(reset[2], .1f), "missing attachment uses published position on reset");
}

void flat_surface() {
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{};
    body.position = {4, -.5f, 4};
    body.rotation = identity;
    const glm::vec3 down{0, 4, 0};
    const auto airborne = evaluate_board_contact(terrain, body, {.49f, .48f, .48f}, down);
    check(airborne.no_contact && airborne.maximum_clearance == 1, "airborne and capped clearance");
    const auto touching = evaluate_board_contact(terrain, body, {.5f, .49f, .48f}, -down);
    check(!touching.no_contact && !touching.probes[0].corrected && touching.probes[0].source == ContactSource::terrain,
          "equality counts as contact even when separating");
    // 5/3 stored in the map and scaled by three is just above 5. A
    // binary32 world-height store would turn the gap into a false contact.
    const HeightField scaled{8, 8, 3, std::vector<float>(64, 5)};
    auto over = body;
    over.position = {12, 5, 12};
    const auto gap = evaluate_board_contact(scaled, over, {}, down);
    check(gap.probes[0].source == ContactSource::none && gap.probes[0].terrain_clearance == 0x1p-22f,
          "World height rounded before the probe clearance subtraction");
    const auto impact = evaluate_board_contact(terrain, body, {.55f, .49f, .8f}, down);
    check(close(impact.probes[0].corrected_position.y, .03f), "shallow penetration uses closing speed");
    check(impact.probes[1].source == ContactSource::none && close(impact.probes[1].position.z, 4.42f), "positive end clear");
    check(close(impact.probes[2].corrected_position.y, .2f) && close(impact.probes[2].position.z, 3.58f),
          "negative end capped penetration");
    body.rotation = {1, 0, 0, 0, -1, 0, 0, 0, -1};
    const auto inverted = evaluate_board_contact(terrain, body, {.5f, .5f, .5f}, -down);
    check(!inverted.no_contact && inverted.probes[3].source == ContactSource::terrain &&
          inverted.probes[0].source == ContactSource::none, "upper body alone can set the flag");
}

void curved_surface() {
    HeightField terrain{8, 8, 1, {}};
    for (int row = 0; row < 8; ++row)
        for (int x = 0; x < 8; ++x) terrain.heights.push_back(float((x - 3) * (x - 3)));
    RideBody body{};
    body.position = {4.5f, 7.f / 12 + .15f, 4};
    body.rotation = identity;
    // In this region h = (x - 4)^2 + 1/3. Initial slope 1 projects x to
    // 4.575; slope there is 1.15. The original .15 penetration is retained.
    const auto impact = evaluate_board_contact(terrain, body, {}, {});
    const auto& probe = impact.probes[0];
    check(close(probe.normal.x / -probe.normal.y, 1.15f) && close(probe.depth, .15f / std::sqrt(1 + 1.15f * 1.15f)),
          "projected normal uses displaced X, not initial slope or displaced height");
}

void scenery() {
    check(!overlaps_board_query({}, {1.3f, 0, 0}, 0) && overlaps_board_query({}, {0, 1.3f, 0}, .01f),
          "sphere tangency is excluded");
    // The two transverse squares together round the distance up to the
    // squared reach. Adding them one at a time to X² would report overlap.
    constexpr float transverse = 0x1.2p-26f;
    check(!overlaps_board_query({0x1p-52f, 0, 0}, {1.375f, transverse, transverse}, 1.375f - 1.3f),
          "near-tangent sphere must accumulate transverse distance first");
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{};
    body.rotation = identity;
    std::array<SceneryContact, 4> hits{};
    hits[0] = {.125f, {2, 0, 0}};
    hits[1] = {.0625f, {0, 0, 3}};
    hits[2] = {.15f, {-2, 0, 0}};
    const auto contact = evaluate_board_contact(terrain, body, {.125f, .125f, -.5f}, {}, hits);
    check(contact.scenery_contact && contact.probes[0].source == ContactSource::scenery &&
          close(contact.probes[0].corrected_position.x, .025f), "equal depth prefers normalized scenery normal");
    check(contact.probes[1].source == ContactSource::terrain, "deeper terrain wins");
    check(contact.probes[2].source == ContactSource::scenery && close(contact.probes[2].corrected_position.x, -.05f),
          "scenery contact above terrain");
    hits[0] = {.15f, {2, -1, 1}};
    const auto oblique = evaluate_board_contact(terrain, body, {}, {}, hits);
    check(oblique.probes[0].normal.x == 0x1.a20bd6p-1f, "Scenery used a different inverse-root approximation");
}
void authored_overrides() {
    auto pattern = (fs::temp_directory_path() / "boarder-deck-XXXXXX").string();
    check(mkdtemp(pattern.data()), "Cannot create deck fixture");
    struct Directory {
        fs::path root;
        ~Directory() { std::error_code error; fs::remove_all(root, error); }
    } fixture{pattern};
    const auto& root = fixture.root;
    fs::create_directories(root / "Data/Boards");
    std::ofstream(root / "Data/Boards/board_types.txt") << R"(board {board_config_file="deck.txt";};)";
    std::ofstream(root / "Deck.txt") << R"(
        mat_file="mat.txt"; tri_file="tri.txt"; TRI_FILE="ignored.txt";
        rotate_x=1; rotate_y=2; rotate_z=3; y_offset=4; y_offset=-.25;
        norm_friction_scale=.5; dir_friction_scale=2; speed_compesation_scale=3;
    )";
    std::ofstream(root / "Mat.txt");
    std::ofstream(root / "Selected.hx");
    std::ofstream(root / "Tri.txt") << R"(
        HX_FILE="ignored.hx"; hx_file="superseded.hx"; hx_file="Selected.hx";
        SCALE={99,99,99}; scale={1,1,1}; scale={2,3,4};
        hx_mesh_name_lod0="superseded"; hx_mesh_name_lod0="not_defined";
        hx_mesh_name_lod7="distant"; hx_mesh_name_lod3="deck";
    )";
    const Installation game(root);
    const BoardConfig deck(game, "Deck.txt");
    check(deck.triangle_file == "tri.txt" && deck.material_file == "mat.txt" &&
          deck.placement.rotation == glm::vec3(1, 2, 3) && deck.placement.y_offset == -.25f &&
          deck.friction.normal_scale == .5f && deck.friction.direction_scale == 2 && deck.speed_scale == 3,
          "Board registration ignored an independent placement or force setting");
    const auto triangle = read_settings(game.require(deck.triangle_file));
    check(board_triangle_scale(triangle) == glm::vec3(2, 3, 4), "Scale did not take the last exact assignment");
    const auto lod = first_board_mesh(triangle);
    check(lod.index == 3 && lod.name == "deck", "Leading empty slots did not inherit the first authored mesh");

    const auto active = inspect_installation(game, CatalogChecks::ActiveConfigs);
    check(!active.invalid_configs.contains("tri.txt") &&
          !std::ranges::contains(active.missing, std::string_view("ignored.hx")) &&
          !std::ranges::contains(active.missing, std::string_view("superseded.hx")),
          "Installation checked a superseded or unregistered board HX reference");
    std::ofstream(root / "Tri.txt") << R"(
        HX_FILE="Selected.hx"; SCALE={2,3,4}; hx_mesh_name_lod0="deck";
    )";
    const auto missing = inspect_installation(game, CatalogChecks::ActiveConfigs);
    check(missing.invalid_configs.at("tri.txt") == "Missing board setting: hx_file",
          "An unregistered HX_FILE variant hid the missing exact source");
    check(board_triangle_scale(read_settings(game.require(deck.triangle_file))) == glm::vec3(.01f),
          "An unregistered SCALE variant displaced the original scale default");
}

struct DeckMeasures {
    glm::vec3 akiko_tip;
    glm::vec2 akiko_extent, mike_extent;
};

// From the authored HX corner indices and transforms, resource axes,
// board placement and each rider's scale. Both discs have identical data.
constexpr DeckMeasures stylus{{.00141805f, -.02693762f, .68145153f},
                              {.16385309f, .68145153f}, {.15054290f, .60870398f}};
constexpr DeckMeasures twister{{.00000039f, -.02732713f, .68145153f},
                               {.15618766f, .68145153f}, {.14350015f, .60870398f}};
constexpr DeckMeasures pro{{.00141805f, -.02732714f, .68145153f},
                           {.16385309f, .68145153f}, {.15054290f, .60870398f}};
constexpr DeckMeasures frs{{.00000041f, -.03165252f, .67350119f},
                           {.15618766f, .67350119f}, {.14350015f, .60160237f}};

struct StockDeck {
    unsigned id;
    std::string_view mesh_base, texture_base;
    DeckMeasures measures;
};
constexpr StockDeck selectable[] = {
    {1, "rossignol_stylus162", "rossignol_stylus162", stylus},
    {2, "rossignol_twister", "rossignol_twister", twister},
    {3, "rossignol_pro154", "rossignol_pro154", pro},
    {4, "salomon_frs160", "salomon_frs160", frs},
    {5, "salomon_franck153", "salomon_franck153", frs},
    {8, "nidecker_babspro159", "nidecker_babspro159", frs},
    {10, "nidecker_summit162", "nidecker_summit162", frs},
    {11, "asboard_axelp161", "asnowboard_axelp161", twister},
    {12, "asnowboard_feline150", "asnowboard_feline150", frs},
    {13, "arbor_d62koa", "arbord62", frs},
};

void deck_contact_boundary(const HeightField& terrain, const BoardGeometry& geometry) {
    // The pitched graphic nose penetrates the flat snow. The shorter
    // physical front probe is exactly at the surface, not at the nose.
    constexpr RideBasis nose_down{1, 0, 0, 0, 0, 1, 0, -1, 0};
    constexpr glm::vec3 attachment{4, -.42f, 4};
    RideBody body{};
    body.position = {4, -.5f, 4};
    body.rotation = identity;
    const auto heights = board_probe_heights(body, attachment, nose_down);
    check(attachment.y + geometry.vertices.front().z > .2, "Deck nose did not reach beyond the front probe");
    const glm::vec3 separating{0, -1, 0};
    const auto touch = evaluate_board_contact(terrain, body, heights, separating);
    check(!touch.no_contact && touch.probes[1].source == ContactSource::terrain &&
          touch.probes[1].position.y == 0 && touch.probes[1].position.z == 4.f + .42f &&
          !touch.probes[1].corrected && touch.probes[0].source == ContactSource::none &&
          touch.probes[2].source == ContactSource::none && touch.probes[3].source == ContactSource::none,
          "Pitched front probe did not make its fixed, separating boundary contact");
    body.position.y = std::nextafter(body.position.y, -1.f);
    check(evaluate_board_contact(terrain, body, heights, separating).no_contact,
          "The fixed front probe must clear when the body moves one float above the boundary");
}

void stock_decks(const Installation& game) {
    const auto catalog = inspect_installation(game);
    check(catalog.boards.size() == std::size(selectable), "Unexpected number of selectable retail decks");
    const ModelAxes axes(game);
    const PoseSampler akiko(game, "data/characters/akiko/plrcnf.txt", "data/characters/bone_player_1/turn_base.skl");
    const PoseSampler mike(game, "data/characters/mike/plrcnf.txt", "data/characters/bone_player_2/turn_base.skl");
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    for (std::size_t i = 0; i < std::size(selectable); ++i) {
        const auto& expected = selectable[i];
        const auto directory = "data/boards/board_" + std::to_string(expected.id) + '/';
        try {
            check(catalog.boards[i] == directory + "boardcnf.txt", "Unexpected selectable retail deck ID");
            const BoardConfig config(game, catalog.boards[i]);
            check(resource_key(config.material_file) == directory + "board_mat.txt" &&
                  resource_key(config.triangle_file) == directory + "board_tri.txt" &&
                  config.placement.rotation == glm::vec3(0, -1.570796f, 0) && config.placement.y_offset == 0 &&
                  config.friction.normal_scale == 1 && config.friction.direction_scale == 1 && config.speed_scale == 1,
                  "Board config did not retain its authored paths, placement and multipliers");
            const BoardAsset asset(game, config);
            check(resource_key(board_triangle_hx_file(asset.triangle)) ==
                      directory + std::string(expected.mesh_base) + ".hx" &&
                  asset.slot.index == 0 && asset.slot.name == std::string(expected.mesh_base) + "_lod0",
                  "Wrong deck database or model");
            const auto& mesh = asset.mesh();
            check(mesh.positions.size() == 40 && mesh.triangles.size() == 76 &&
                  std::ranges::all_of(mesh.material_ids, [](auto id) { return id == 0; }) &&
                  asset.database.material_names.at(0) == "envi.tga",
                  "The HX deck or its embedded material key changed");
            const MeshMaterials materials(asset.database, mesh, asset.materials, 16);
            const auto* selected = materials.find(0);
            check(selected && resource_key(text(*selected, "texture")) ==
                      directory + std::string(expected.texture_base) + ".tga" &&
                  resource_key(environment_texture(*selected)) == "testdata/envi_soft.tga",
                  "The authored material override did not replace the embedded HX key");
            texture_file(game, text(*selected, "texture"));
            texture_file(game, environment_texture(*selected));

            const auto deck = akiko.board_geometry(mesh, asset.triangle, config.placement, axes);
            const auto& tip = deck.vertices.front();
            check(close(tip.x, expected.measures.akiko_tip.x) && close(tip.y, expected.measures.akiko_tip.y) &&
                  close(tip.z, expected.measures.akiko_tip.z) &&
                  close(deck.half_extent.x, expected.measures.akiko_extent.x) &&
                  close(deck.half_extent.y, expected.measures.akiko_extent.y),
                  "Authored deck orientation or positive X/Z maximum changed");
            const auto extents = mike.board_half_extent(game, config);
            check(close(extents.x, expected.measures.mike_extent.x) && close(extents.y, expected.measures.mike_extent.y),
                  "Deck did not inherit the second rider's distinct scale");
            deck_contact_boundary(terrain, deck);
        } catch (const std::exception& error) {
            throw std::runtime_error(directory + ": " + error.what());
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    offsets();
    flat_surface();
    curved_surface();
    scenery();
    authored_overrides();
    for (int i = 1; i < argc; ++i) stock_decks(Installation(argv[i]));
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
