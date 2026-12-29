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
    out << '{' << x << ',' << design.height(x, z) << ',' << z << '}';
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

void landmark(std::ostream& out, const DownhillDesign& design, float z) {
    // Keep collidable props outside the fences, not on a gate or trick line.
    for (const int side : {-1, 1})
        place(out, design, "Tree_Fir_1", DownhillDesign::center + side * (run_half_width + 10), z, 1.15f);
}

void gate(std::ostream& out, const DownhillDesign& design, std::string_view type, float z) {
    place(out, design, type, DownhillDesign::center, z);
    landmark(out, design, z);
}

void downhill_layout(std::ostream& out, const DownhillDesign& design) {
    // Network uses all eight markers; solo uses the first, and arcade advances
    // past it before assigning the first of its six racers.
    for (int lane = 0; lane < 8; ++lane)
        place(out, design, "Player_Start_Location", DownhillDesign::center + 7 - 2 * lane, DownhillDesign::grid);

    constexpr std::string_view gate_types[]{"Start_Point", "Check_Point_1", "Check_Point_2", "Finish_Point"};
    for (int stage = 0; stage < 4; ++stage) {
        const float z = DownhillDesign::start + static_cast<float>(stage * design.length) / 3;
        gate(out, design, gate_types[stage], z);
    }
}

void trick_layout(std::ostream& out, const DownhillDesign& design) {
    constexpr int center = DownhillDesign::center;
    place(out, design, "Player_Start_Location", center, DownhillDesign::grid);
    gate(out, design, "Start_Point", DownhillDesign::start);
    if (design.mode == CourseMode::Halfpipe) {
        constexpr int half_width = DownhillDesign::pipe_half_width;
        constexpr int begin = DownhillDesign::start + DownhillDesign::pipe_lead_in;
        const int end = design.finish() - DownhillDesign::pipe_runout;
        // The game takes successive pairs, with (end - begin) × world down.
        // As on the original +Z pipes, the resulting normals point inward.
        place(out, design, "Fixplane_Point", center - half_width, end);
        place(out, design, "Fixplane_Point", center - half_width, begin);
        place(out, design, "Fixplane_Point", center + half_width, begin);
        place(out, design, "Fixplane_Point", center + half_width, end);
        landmark(out, design, begin);
        landmark(out, design, end);
    } else {
        landmark(out, design, DownhillDesign::ramp_lip);
    }
    gate(out, design, "Finish_Point", design.finish());
}
} // namespace

void add_downhill_scene(DownhillFiles& files, const DownhillDesign& design) {
    std::ostringstream out;
    out.imbue(std::locale::classic());

    const bool downhill = design.mode == CourseMode::Downhill;
    if (downhill) downhill_layout(out, design);
    else trick_layout(out, design);

    const int finish = design.finish();
    fence(out, design, "Left boundary", DownhillDesign::center - run_half_width, finish + 96, false);
    fence(out, design, "Right boundary", DownhillDesign::center + run_half_width, finish + 96, false);
    // Recovery projects onto the centerline and restarts in the direction of
    // its knots, facing downhill even after a fall near either fence.
    fence(out, design, downhill ? "Downhill recovery" : "Course recovery", DownhillDesign::center, finish + 160, true);

    int side = 1;
    for (int z = DownhillDesign::grid; z <= finish + 96; z += 56) {
        place(out, design, "Tree_Fir_1", DownhillDesign::center + side * (run_half_width + 24), z);
        side = -side;
    }
    files.push_back({"object_data.txt", std::move(out).str()});
}
} // namespace boarder
