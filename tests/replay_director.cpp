#include "replay_director.hpp"
#include "live_ride.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

LiveFrame stationary(glm::vec3 position) {
    LiveFrame rider;
    rider.position = rider.previous_display_position = position;
    rider.display_y = position.y;
    return rider;
}

void check_selection() {
    const auto stock = camera_order(parse_settings("head first", R"(
        in_game_camera { parent_bone="fps"; camera_unsafe=1; };
        in_game_camera { camera_safe=1; };
        in_game_camera { camera_safe=1; };
        in_game_camera { camera_unsafe=1; };
    )")).views;
    check(stock[0].nearer == 3 && stock[3].nearer == 3 && stock[3].farther == 0 &&
          stock[0].farther == 1 && stock[2].farther == 2,
          "Near/far controls skipped first person or wrapped past an endpoint");
    check(stock[3].on_fall == 0 && stock[2].on_fall == 0 && stock[1].on_fall == 1,
          "Fall did not redirect only unsafe views to the first safe camera");

    auto custom = parse_settings("head between chase views", R"(
        in_game_camera { camera_unsafe=1; };
        in_game_camera { parent_bone="fps"; camera_safe=1; };
        in_game_camera { camera_safe=1; };
    )");
    const auto ordered = camera_order(custom);
    const auto& mixed = ordered.views;
    check(find_setting(ordered.entries[2].children, "parent_bone") &&
          find_setting(ordered.entries[1].children, "camera_safe"),
          "Authored switch order changed stable camera numbers");
    const auto without_rider = camera_order(std::move(custom), false);
    check(without_rider.entries.size() == 2 && without_rider.views.size() == 2 &&
          without_rider.views[0].farther == 1 && without_rider.views[1].nearer == 0 &&
          without_rider.views[0].on_fall == 1 && without_rider.views[1].farther == 1,
          "A recording without a model retained a link to the unavailable head");
    check(mixed[0].nearer == 0 && mixed[0].farther == 2 && mixed[2].nearer == 0 &&
          mixed[2].farther == 1 && mixed[1].nearer == 2 && mixed[1].farther == 1,
          "Stable camera numbers displaced the head from its authored switch order");
    check(mixed[0].on_fall == 2 && mixed[2].on_fall == 2,
          "Earlier safe head camera lost priority to a later chase camera");

    const auto chase = camera_order(parse_settings("no fallback", R"(
        in_game_camera { camera_unsafe=1; };
        in_game_camera { camera_unsafe=1; };
    )")).views;
    check(chase[0].nearer == 0 && chase[1].nearer == 0 && chase[1].on_fall == 1,
          "A chase-only camera list invented a head view or fall fallback");
    ReplayDirector director(flat, parse_settings("cameras", R"(
        Camera { loc={9,0,5}; offset={0,-5,0}; view_distance={0,0,0}; };
        Camera { loc={5,0,5}; camera_type=4; offset={0,-5,0}; view_distance={0,0,0}; };
        Camera { loc={4,70,5}; offset={0,-5,0}; view_distance={0,0,0}; camera_range_start=2; };
        Camera { loc={5,0,5}; camera_type=5; offset={0,-5,0}; view_distance={0,0,0}; };
    )"));
    check(director.step(stationary({6,-5,5})).eye.x == 4, "Range boundary or live start/finish exclusion changed");
    check(director.step(stationary({6,-5,6})).eye.x == 9, "Out-of-range camera retained the shot");
}

void check_course_shots() {
    ReplayDirector director(flat, parse_settings("course shots", R"(
        Camera { loc={3,0,3}; offset={0,-5,0}; view_distance={0,0,0}; };
        Camera { loc={10,0,1}; offset={0,-5,0}; camera_type=4; camera_target={-12.5,0,0}; time=0.125;
                 view_distance={0,0,0}; camera_range_start=2; };
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=5; camera_target={12.5,0,0}; time=0.125;
                 view_distance={0,0,0}; camera_range_start=2; };
        Camera { loc={3,0,4}; offset={0,-5,0}; camera_type=5; view_distance={0,0,0}; };
    )"));
    const auto rider = stationary({3,-5,6});
    check(director.step(rider, CourseShot::Countdown).eye == glm::vec3(9,-5,1) &&
          director.step(rider, CourseShot::Countdown).eye.x == 8, "Countdown rail ignored or restarted");
    check(director.step(rider).eye == glm::vec3(3,-5,3), "Spectator inherited a live override");
    check(director.step(rider, CourseShot::Finish).eye == glm::vec3(3,-5,1) &&
          director.step(rider, CourseShot::Finish).eye.x == 4, "Finish did not advance the first type 5 rail");
    for (int i = 2; i < 12; ++i) director.step(rider, CourseShot::Finish);
    check(director.step(rider, CourseShot::Finish).eye.x == 14, "Finish rail failed to hold at its last tick");
    director.reset();
    check(director.step(rider, CourseShot::Finish).eye.x == 3, "Restart resumed an old finish rail");

    ReplayDirector fallback(flat, parse_settings("no special shots", R"(
        Camera { loc={9,0,5}; offset={0,-5,0}; view_distance={0,0,0}; };
        Camera { loc={4,0,5}; offset={0,-5,0}; view_distance={0,0,0}; camera_range_start=2; };
    )"));
    check(fallback.step(stationary({6,-5,5}), CourseShot::Finish).eye.x == 4 &&
          fallback.step(stationary({6,-5,5}), CourseShot::Countdown).eye.x == 4 &&
          fallback.step(stationary({6,-5,6}), CourseShot::Finish).eye.x == 9,
          "Missing live shot bypassed nearest selection");
}

void check_transition() {
    ReplayDirector director(flat, parse_settings("countdown", R"(
        Camera { loc={3,0,1}; offset={0,-5,0}; camera_type=4; view_distance={0,0,0}; view_roll={45,45,0}; };
    )"));
    const auto start = stationary({3,-5,6});
    const glm::vec3 moved(7,-5,9);
    const ChasePose chase{moved + glm::vec3(-4,0,0), {1,0,0}, 0};
    const auto shot = director.step(start, CourseShot::Countdown, .04f);
    const auto halfway = director.transition(moved, chase);
    check(halfway.eye == moved + glm::vec3(-2,0,-2.5f) &&
          glm::distance(halfway.forward, glm::normalize(glm::vec3(1,0,1))) < 1e-5f &&
          std::abs(halfway.roll - shot.roll * .5f) < 1e-6f, "Fade lost its first tick or rider-relative origin");
    check(director.transition(moved, chase).eye == moved + glm::vec3(-3,0,-1.25f) &&
          director.transition(moved, chase).eye == chase.eye, "Chase fade fed back the blended pose");
    director.step(start, CourseShot::Countdown);
    director.reset();
    check(director.transition(moved, chase).roll == 0, "Restart retained the previous countdown fade");
}

void check_interrupted_switch() {
    ReplayDirector director(flat, {});
    const glm::vec3 position(2,-5,3);
    const ChasePose near{position + glm::vec3(0,0,-2), {0,0,1}, .25f};
    const ChasePose far{position + glm::vec3(0,0,-6), {0,0,1}, -.25f};
    director.begin_transition(position, near, .04f);
    const auto partial = director.transition(position, far);
    check(partial.eye.z == 0 && partial.roll == .125f, "Switch skipped its first fade step");

    // Change again before the far view is reached, then move the rider.
    director.begin_transition(position, partial, .02f);
    const glm::vec3 moved(4,-5,6);
    const ChasePose side{moved + glm::vec3(-4,0,0), {1,0,0}, 0};
    const auto halfway = director.transition(moved, side);
    check(halfway.eye == moved + glm::vec3(-2,0,-1.5f) && halfway.roll == .0625f &&
          glm::distance(halfway.forward, glm::normalize(glm::vec3(1,0,1))) < 1e-5f,
          "Interrupted switch did not start from the visible rider-relative pose");
    director.begin_transition(moved, halfway, 0);
    check(director.transition(moved, side).eye == side.eye, "Instant cut retained an interrupted fade");
}

void check_installed_switch(const Installation& game) {
    constexpr auto directory = "data/levels/village/tracks/easy/";
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt",
                  "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    for (int i = 0; i < 320; ++i) ride.step({});
    LiveCamera camera(game, ride, directory, 1);
    LiveCamera far(game, ride, directory, 3);
    const auto start = camera.pose.eye;
    camera.change_view(2);
    camera.follow(ride);
    const auto step = glm::distance(camera.pose.eye, start);
    const auto distance = glm::distance(far.pose.eye, start);
    check(step > 0 && step < distance && std::abs(step - distance * (.01f / camera.fade)) < .0001f,
          "Changing chase views cut directly to the new camera or used the wrong fade duration");
    camera.change_view(camera.cameras.size());
    camera.follow(ride);
    check(camera.first_person(), "Switch into the head camera did not bypass the chase fade");
    camera.change_view(2);
    camera.follow(ride);
    check(camera.pose.eye == far.pose.eye && camera.pose.forward == far.pose.forward,
          "Leaving first person resumed a chase fade instead of cutting");

    // Same camera filters and native IDs, but author the head second.
    camera.views = camera_order(parse_settings("chase first", R"(
        in_game_camera { camera_safe=1; };
        in_game_camera { parent_bone="fps"; camera_unsafe=1; };
        in_game_camera { camera_safe=1; };
        in_game_camera { camera_safe=1; };
    )")).views;
    camera.change_view(0);
    camera.reset(ride, false);
    check(camera.step_view(true) == 0 && camera.step_view(false) == camera.cameras.size(),
          "F1/F2 still treated first person as the first authored entry");
    camera.change_view(2);
    camera.follow(ride);
    check(camera.pose.eye == far.pose.eye && camera.pose.forward == far.pose.forward,
          "Leaving the first authored chase view armed a fade");
    camera.change_view(camera.cameras.size());
    camera.follow(ride);
    const auto head = camera.pose.eye;
    camera.change_view(2);
    camera.follow(ride);
    check(glm::distance(camera.pose.eye, head) < glm::distance(camera.pose.eye, far.pose.eye),
          "Leaving a later head camera cut instead of fading from its displayed pose");
}

void check_rail() {
    ReplayDirector director(flat, parse_settings("rail", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={12.5,0,0}; time=0.125;
                 view_distance={0,0,0}; view_roll={0,25,0.125}; camera_speed={75,100,0.125}; };
        Camera { loc={12,0,1}; offset={0,-5,0}; view_distance={0,0,0}; camera_speed={1,1,0}; };
    )"));
    const auto rider = stationary({3,-5,6});
    const auto start = director.step(rider);
    check(start.eye == glm::vec3(3,-5,1) && std::abs(start.roll + .0349066f) < 1e-6f &&
          std::abs(director.speed() - .77f) < 1e-6f, "First shot tick did not advance all curves");
    for (int i = 1; i < 12; ++i) director.step(rider);
    const auto held = director.step(rider);
    check(held.eye.x == 14 && std::abs(held.roll + .418879f) < 1e-6f,
          "Moving rail changed selection or rounded the fractional duration");
    check(director.step(stationary({11,-5,6})).eye.x == 12 && director.speed() == 1, "Cut retained the old rail or speed");
    check(director.step(rider).eye == start.eye, "Returning to a camera resumed an old shot");
    director.reset();
    check(director.speed() == 1 && director.step(rider).eye == start.eye, "Replay rewind retained shot history");
}

void check_rider_at_zoomed_eye() {
    ReplayDirector director(flat, parse_settings("camera crossing", R"(
        Camera { loc={1,70,2}; offset={1,-5,0}; view_distance={50,50,0}; };
        Camera { loc={1,70,4}; offset={1,-5,0}; camera_type=5; view_distance={50,50,0}; };
    )"));
    for (const auto shot : {CourseShot::Spectator, CourseShot::Finish}) {
        const float z = shot == CourseShot::Spectator ? 2.f : 4.f;
        auto rider = stationary({10,-5,z});
        const auto approach = director.step(rider, shot, 0);
        check(approach.eye == glm::vec3(6,-5,z) && approach.forward.x > .99f,
              "Placed camera did not zoom from the terrain-adjusted anchor");

        // G 10011e27 and 10013c77: compare the current rider to the zoomed
        // eye, not the parent anchor. Unlike Basic_Camera (1000b890), the
        // displayed view resets to +Z rather than keeping its previous aim.
        rider.position.x = 6;
        const auto crossing = director.step(rider, shot, 0);
        check(crossing.eye == rider.display_position() && crossing.forward == glm::vec3(0,0,1),
              "Rider crossing the zoomed eye did not reset the displayed aim");
    }
}

void check_obstructed_rail() {
    HeightField ridge{20, 10, 1, std::vector<float>(200, 0)};
    // A ridge parallel to the rail peaks at x=11, y=-4 after spline filtering.
    for (unsigned row = 0; row < ridge.rows; ++row) ridge.heights[row * ridge.columns + 10] = -6;
    const auto shots = parse_settings("ridge", R"(
        Camera { loc={1,0,2}; offset={0,-1,0}; camera_type=2; camera_target={0,0,2}; time=0.125;
                 view_distance={25,25,0}; view_roll={15,30,1}; camera_speed={75,100,1}; };
    )");
    ReplayDirector classic(ridge, shots), enhanced(ridge, shots, true);
    const glm::vec3 rider(17,-1,2);
    const auto original = classic.step(stationary(rider));
    const auto lifted = enhanced.step(stationary(rider));
    check(original.eye.x == 5 && original.eye.y == -1 && original.forward.y == 0,
          "Classic replay lifted an unobstructed eye over intervening terrain");
    check((lifted.eye.y + rider.y) * .5f < -4 && lifted.eye.x == original.eye.x &&
          lifted.eye.z == original.eye.z && lifted.roll == original.roll && enhanced.speed() == classic.speed(),
          "Enhanced replay did not clear the ridge while preserving the shot");
    check(glm::distance(lifted.forward, glm::normalize(rider - lifted.eye)) < 1e-5f,
          "Raised replay camera did not track the rider");

    const auto clear = stationary({1,-1,8});
    const auto next = classic.step(clear);
    const auto recovered = enhanced.step(clear);
    check(recovered.eye == next.eye && recovered.forward == next.forward && recovered.roll == next.roll,
          "Terrain lift leaked into the next clear rail sample");
}

void check_zoom() {
    check_rider_at_zoomed_eye();
    ReplayDirector director(flat, parse_settings("zoom", R"(
        Camera { loc={0,6,0}; view_distance={0,200,1}; };
    )"));
    const auto rider = stationary({10,0,0});
    const auto first = director.step(rider);
    check(std::abs(first.eye.x - .2f) < 1e-6f && first.eye.y == -.5f && first.forward.y > 0,
          "Zoom, terrain clamp and look direction were applied out of order");
    for (int i = 1; i < 54; ++i) director.step(rider);
    const auto close = director.step(rider);
    check(std::abs(close.eye.x - 8) < 1e-5f && close.eye.y == -.5f,
          "Zoom beyond the rider reversed the two-unit separation ray");

    // X = 1 + 2^-12 and Z = 2^-12: rounding X² before adding Z²
    // puts the projected eye exactly at X = 2 rather than one ULP below.
    ReplayDirector near(flat, parse_settings("close rail", R"(
        Camera { loc={1.000244140625,0,0.000244140625}; offset={0,-5,0}; view_distance={0,0,0}; };
    )"));
    check(near.step(stationary({0,-5,0})).eye.x == 2.f, "Close camera lost the exclusion ray's X square rounding");

    ReplayDirector moving(flat, parse_settings("moving target", R"(
        Camera { loc={0,0,0}; offset={0,-5,0}; view_distance={50,100,0.04}; };
    )"));
    auto target = stationary({10,-4,2});
    target.previous_display_position = {10,-5,0};
    target.display_y = -5;
    const auto zoomed = moving.step(target);
    moving.step(target);
    const auto excluded = moving.step(target);
    check(zoomed.eye == glm::vec3(6.25f,-5,0) && excluded.eye == glm::vec3(8,-5,0) &&
          glm::distance(excluded.forward, glm::normalize(glm::vec3(2,0,2))) < 1e-5f,
          "Rail did not zoom and exclude at the previous pose while aiming at the current one");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check_selection(); check_course_shots(); check_transition(); check_interrupted_switch();
        check_rail(); check_zoom(); check_obstructed_rail();
        for (int i = 1; i < argc; ++i) check_installed_switch(Installation(argv[i]));
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
