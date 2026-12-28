#include "replay_director.hpp"
#include "live_ride.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "workspace.hpp"
#include <cmath>
#include <fstream>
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

void check_initial_view() {
    const auto mixed = parse_settings("two defaults", R"(
        in_game_camera { camera_safe=1; camera_default=0; };
        in_game_camera { parent_bone="fps"; camera_default=1; camera_unsafe=1; };
        in_game_camera { camera_default=1; };
    )");
    check(camera_order(mixed).initial_view == 2,
          "Automatic start did not pick the first flagged camera in authored order");
    check(camera_order(mixed, true, 1).initial_view == 0 && camera_order(mixed, true, 3).initial_view == 2,
          "Explicit camera numbers did not override the authored default");
    check(camera_order(mixed, false, 2).initial_view == 1,
          "Removing the head changed explicit chase selection");

    const auto no_default = parse_settings("no default", R"(
        in_game_camera { parent_bone="fps"; camera_unsafe=1; };
        in_game_camera { camera_safe=1; camera_default=0; };
    )");
    check(camera_order(no_default).initial_view == 1,
          "Unmarked list did not start at the first authored entry");
    for (const auto number : {0, 4, 3}) {
        const auto reject = [&] {
            try { camera_order(mixed, false, number); }
            catch (const std::runtime_error&) { return true; }
            return false;
        };
        check(reject(), "Camera number outside the available views was accepted");
    }
}

void check_sparse_placement() {
    const HeightField raised{8, 8, 1, std::vector<float>(64, 10)};
    ReplayDirector director(raised, parse_settings("sparse camera", R"(
        Camera { offset={1,-5,2}; view_distance={0,0,0}; };
    )"));
    check(glm::distance(director.step(stationary({5,5,5})).eye, glm::vec3(1,5,2)) < 1e-6f,
          "Missing camera loc did not start at the terrain-projected origin before applying offset");

    try { ReplayDirector invalid(raised, parse_settings("invalid camera", "Camera { loc={1,2}; };")); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Malformed camera loc fell back to zero");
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

void check_installed_switch(const char* root) {
    const Installation game(root);
    constexpr auto directory = "data/levels/village/tracks/easy/";
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt",
                  "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    for (int i = 0; i < 320; ++i) ride.step({});
    LiveCamera camera(game, ride, directory, 1);
    LiveCamera far(game, ride, directory, 3);
    const auto start = camera.pose.eye;
    const auto position = ride.frame().display_position();
    Trajectory track;
    track.points.push_back({position.x, position.y, position.z});
    PoseSampler sampler(game, ride.sampler().player_config(), std::vector{ride.foot_animation()});
    ReviewFrame recorded{.path = track, .origin = position, .basis = ride.camera_rotation(),
                         .airborne = ride.frame().airborne, .helpers_before = {}};
    LiveCamera automatic(game, ride, directory, std::nullopt);
    check(automatic.pose.eye == start, "Stock automatic live view did not match the marked chase camera");
    automatic.change_view(2);
    automatic.start_review(recorded, sampler);
    const auto spectator_eye = automatic.pose.eye;
    check(automatic.shot == CourseShot::Spectator && spectator_eye != start,
          "Playback with authored shots did not start in the course view");
    check(automatic.toggle_review_view(recorded, sampler) && !automatic.shot && automatic.pose.eye == start,
          "Replay rider view inherited the live camera instead of the authored default");
    check(automatic.toggle_review_view(recorded, sampler) && automatic.shot == CourseShot::Spectator &&
          automatic.pose.eye == spectator_eye, "Replay did not switch back to the course view");
    automatic.change_view(2);
    automatic.reset(ride);
    check(automatic.pose.eye == start, "Live restart did not restore the authored camera");
    far.reset(ride);
    check(far.pose.eye != start, "Live restart replaced an explicit camera with the authored default");

    LiveCamera preferred(game, ride, directory, 3);
    preferred.change_view(0);
    preferred.start_review(recorded, sampler);
    check(preferred.toggle_review_view(recorded, sampler) && preferred.pose.eye == far.pose.eye,
          "Replay rider view discarded the explicit camera preference");

    automatic.start_review(recorded, sampler);
    check(automatic.toggle_review_view(recorded, sampler) && !automatic.shot,
          "Could not enter the rider view before rewind");
    automatic.change_view(2);
    automatic.refresh_review(recorded, sampler);
    check(automatic.pose.eye != start, "Rewind fixture did not change the rider view");
    automatic.rewind_review(recorded, sampler);
    check(!automatic.shot && automatic.pose.eye == start,
          "Replay rewind changed the rider mode or kept the selected view");

    automatic.change_view(2);
    check(automatic.toggle_review_view(recorded, sampler) && automatic.shot == CourseShot::Spectator,
          "Could not select course shots before rewind");
    automatic.rewind_review(recorded, sampler);
    check(automatic.shot == CourseShot::Spectator && automatic.pose.eye == spectator_eye &&
          automatic.toggle_review_view(recorded, sampler) && !automatic.shot && automatic.pose.eye == start,
          "Replay rewind changed the shot mode or kept the hidden rider choice");

    preferred.change_view(0);
    preferred.rewind_review(recorded, sampler);
    check(!preferred.shot && preferred.pose.eye == far.pose.eye,
          "Replay rewind discarded the explicit camera preference");

    Workspace overlay(fs::temp_directory_path() / "shotless-replay");
    fs::create_directories(overlay.root / directory);
    check(bool(std::ofstream(overlay.root / directory / "object_data.txt") << ""),
          "Could not create the shotless course fixture");
    const Installation shotless(root, {overlay.root});
    LiveCamera fallback(shotless, ride, directory, std::nullopt);
    fallback.change_view(2);
    fallback.start_review(recorded, sampler);
    check(!fallback.shot && fallback.pose.eye == start && !fallback.toggle_review_view(recorded, sampler),
          "Replay without course shots did not fall back to the authored rider view");
    camera.change_view(2);
    camera.refresh(ride);
    const auto step = glm::distance(camera.pose.eye, start);
    const auto distance = glm::distance(far.pose.eye, start);
    check(step > 0 && step < distance && std::abs(step - distance * (.01f / camera.fade)) < .0001f,
          "Changing chase views cut directly to the new camera or used the wrong fade duration");
    camera.change_view(camera.cameras.size());
    camera.refresh(ride);
    check(camera.first_person(), "Switch into the head camera did not bypass the chase fade");
    camera.change_view(2);
    camera.refresh(ride);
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
    camera.reset(ride);
    check(camera.step_view(true) == 0 && camera.step_view(false) == camera.cameras.size(),
          "F1/F2 still treated first person as the first authored entry");
    camera.change_view(2);
    camera.refresh(ride);
    check(camera.pose.eye == far.pose.eye && camera.pose.forward == far.pose.forward,
          "Leaving the first authored chase view armed a fade");
    camera.change_view(camera.cameras.size());
    camera.refresh(ride);
    const auto head = camera.pose.eye;
    camera.change_view(2);
    camera.refresh(ride);
    check(glm::distance(camera.pose.eye, head) < glm::distance(camera.pose.eye, far.pose.eye),
          "Leaving a later head camera cut instead of fading from its displayed pose");

    auto settings = camera_settings(game, false, 1, true);
    const auto head_view = settings.entries.size() - 1;
    LiveCamera shared(game, ride, directory, int(head_view + 1));
    CameraVelocity history(read_observer_settings(game));
    glm::vec3 mean(0);
    for (int i = 0; i < 5; ++i) {
        ride.step({});
        mean = history.update(ride.published_velocity());
        shared.follow(ride);
    }
    check(shared.first_person(), "Expected first person while warming the shared observer");
    // A same-tick refresh must not enter another sample. Behind 1 cuts
    // from the first authored camera and must already know these samples.
    for (const auto view : {std::size_t(0), head_view, std::size_t(0)}) {
        shared.change_view(view);
        shared.refresh(ride);
    }
    ChaseCamera expected(settings.entries.front().children);
    const auto pose = expected.step(ride.frame().display_position(), mean, ride.terrain());
    check(shared.pose.eye == pose.eye && shared.pose.forward == pose.forward,
          "Chase lost the head view's velocity samples or counted a same-tick refresh");

    // A new run must start like a fresh observer, including on its first
    // sampled tick. Resetting only the cached mean would pass the preview.
    shared.reset(ride);
    LiveCamera fresh(game, ride, directory, 1);
    check(shared.pose.eye == fresh.pose.eye && shared.pose.forward == fresh.pose.forward,
          "Race reset preview used the previous run's velocity");
    ride.step({});
    shared.follow(ride);
    fresh.follow(ride);
    check(shared.pose.eye == fresh.pose.eye && shared.pose.forward == fresh.pose.forward,
          "First camera step after reset used the previous run's samples");

    ride.restart();
    shared.start_review(recorded, sampler);
    check(shared.toggle_review_view(recorded, sampler) && shared.first_person(),
          "The live countdown shot intercepted the recorded head view");
    history.reset();
    recorded.velocity = {20, 0, 0};
    FirstPersonCamera attached(settings.entries.at(head_view).children);
    for (int i = 0; i < 4; ++i) {
        shared.follow_review(recorded, sampler);
        mean = history.update(recorded.velocity);
        attached.update_markers([&] { return sampler.recorded_head_markers(recorded.pair.next); });
        const auto head_pose = attached.step(recorded.origin, recorded.basis, mean, recorded.airborne, ride.terrain());
        check(shared.pose.eye == head_pose.eye && shared.pose.forward == head_pose.forward,
              "Recorded head view did not follow ghost geometry and segment velocity");
    }

    // Rewind reselects the initial view and clears its filter, but not the
    // shared observer's velocity window: even the first chase tick uses it.
    LiveCamera warm(game, ride, directory, 1);
    warm.start_review(recorded, sampler);
    check(warm.toggle_review_view(recorded, sampler), "Warm rewind fixture has no course view");
    history.reset();
    for (int i = 0; i < 4; ++i) {
        warm.follow_review(recorded, sampler);
        history.update(recorded.velocity);
    }
    recorded.velocity = {};
    warm.rewind_review(recorded, sampler);
    ChaseCamera chase_after_wrap(settings.entries.front().children);
    const auto after_wrap = chase_after_wrap.step(recorded.origin, history.update(recorded.velocity), ride.terrain());
    check(!warm.shot && warm.pose.eye == after_wrap.eye && warm.pose.forward == after_wrap.forward,
          "Rewind discarded the recorded ride's shared velocity history");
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

void check_review_rate() {
    ReplayDirector director(flat, parse_settings("half speed", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={12.5,0,0}; time=0.125;
                 view_distance={50,50,0}; camera_speed={50,50,0}; };
    )"));
    ReviewClock clock;
    const glm::vec3 target{11, -5, 1};
    const auto preview = director.preview_review(target);
    director.preview_review(target);
    float cursor = clock.rate(); // First actor pass consumes 1, not the preview's 1/2.
    const auto first = director.step_review(target);
    clock.finish_cycle(&director);
    cursor += clock.rate();
    const auto second = director.step_review(target);
    clock.finish_cycle(&director);
    check(preview.eye == first.eye && first.eye.x == 7 && second.eye.x == 7.5f && cursor == 1.5f,
          "Review preview advanced the camera, or the half-speed rail changed how many updates ran");

    for (int i = 0; i < 4; ++i) clock.change_speed(false);
    clock.finish_cycle(&director);
    const float stopped_cursor = cursor + clock.rate();
    const auto stopped = director.step_review(target);
    check(stopped_cursor == cursor && stopped.eye.x == 8,
          "Stopping the replay cursor also stopped the admitted rail update");
    clock.change_speed(false);
    clock.change_speed(false);
    clock.finish_cycle(&director);
    check(std::abs(clock.rate() + .2222f) < 1e-7f,
          "Trackside rate did not multiply the signed requested speed");
    clock.finish_cycle();
    check(clock.rate() == -.4444f, "Leaving the rail retained its multiplier in rider view");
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
        check_selection(); check_initial_view(); check_sparse_placement(); check_course_shots(); check_transition();
        check_interrupted_switch();
        check_rail(); check_review_rate(); check_zoom(); check_obstructed_rail();
        for (int i = 1; i < argc; ++i) check_installed_switch(argv[i]);
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
