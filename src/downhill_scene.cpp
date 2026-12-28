#include "new_downhill.hpp"

#include <locale>
#include <sstream>
#include <utility>

namespace boarder {
namespace {
constexpr int run_half_width = 48;
constexpr int boundary_begin = DownhillDesign::grid - 48;
constexpr int knot_spacing = 32;

void position(std::ostream& out, const DownhillDesign& design, float x, float z) {
    out << '{' << x << ',' << design.height(z) << ',' << z << '}';
}

void place(std::ostream& out, const DownhillDesign& design, std::string_view type,
           float x, float z, float scale = 1) {
    out << type << " {\n    loc = ";
    position(out, design, x, z);
    out << ";\n    quat = {1,{0,0,0}};\n    offset = {0,0,0};\n    uniform_scale = " << scale << ";\n};\n";
}

void fence(std::ostream& out, const DownhillDesign& design, std::string_view name,
           int x, int end, bool recovery) {
    out << "Fence {\n    name = \"" << name << "\";\n    safety_spline = " << int(recovery) << ";\n";
    if (!recovery) {
        // Mesh 0 is the shared old-wood panel in both editions.
        out << "    trimesh_idx_list = \"0\";\n    location_offset = {0,0,0};\n"
               "    width = 1;\n    height = 1;\n    depth = 1;\n";
    }
    out << "    control_points = {\n";
    const int span = end - boundary_begin;
    const int segments = (span + knot_spacing - 1) / knot_spacing;
    for (int i = 0; i <= segments; ++i) {
        if (i) out << ",\n";
        out << "        ";
        position(out, design, static_cast<float>(x),
                 static_cast<float>(boundary_begin) + static_cast<float>(span * i) / static_cast<float>(segments));
    }
    out << "\n    };\n};\n";
}
} // namespace

void add_downhill_scene(DownhillFiles& files, const DownhillDesign& design) {
    std::ostringstream out;
    out.imbue(std::locale::classic());

    // Network uses all eight markers; solo uses the first, and arcade advances
    // past it before assigning the first of its six racers.
    for (int lane = 0; lane < 8; ++lane)
        place(out, design, "Player_Start_Location", DownhillDesign::center + 7 - 2 * lane, DownhillDesign::grid);

    constexpr std::string_view gate_types[]{"Start_Point", "Check_Point_1", "Check_Point_2", "Finish_Point"};
    for (int stage = 0; stage < 4; ++stage) {
        const float z = DownhillDesign::start + static_cast<float>(stage * design.length) / 3;
        place(out, design, gate_types[stage], DownhillDesign::center, z);
        // A pair of firs outside the fences marks each timing plane visually.
        for (const int side : {-1, 1})
            place(out, design, "Tree_Fir_1", DownhillDesign::center + side * (run_half_width + 10), z, 1.15f);
    }

    const int finish = design.finish();
    fence(out, design, "Left boundary", DownhillDesign::center - run_half_width, finish + 96, false);
    fence(out, design, "Right boundary", DownhillDesign::center + run_half_width, finish + 96, false);
    // Recovery projects onto the centerline and restarts in the direction of
    // its knots, facing downhill even after a fall near either fence.
    fence(out, design, "Downhill recovery", DownhillDesign::center, finish + 160, true);

    int side = 1;
    for (int z = DownhillDesign::grid; z <= finish + 96; z += 56) {
        place(out, design, "Tree_Fir_1", DownhillDesign::center + side * (run_half_width + 24), z);
        side = -side;
    }
    files.push_back({"object_data.txt", std::move(out).str()});
}
} // namespace boarder
