#include "replay_director.hpp"
#include "course_view.hpp"
#include "live_ride.hpp"
#include "replay_clock.hpp"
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
    track.points.assign(3, {position.x, position.y, position.z});
    ReplayAnimation prone{};
    prone.pose.first.first = {19, .5f}; // fall_ground_face
    const auto riding = ride.foot_animation();
    PoseSampler sampler(game, ride.sampler().player_config(), std::vector{riding, prone, riding});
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
    automatic.follow_review(recorded, sampler, {.farther = true});
    check(automatic.active == 1 && automatic.pose.eye != start, "F2 did not step to the next chase camera");
    automatic.follow_review(recorded, sampler, {.rewind = true, .nearer = true});
    check(automatic.first_person(), "F1 on rewind did not step from the restored default to the authored head view");
    automatic.follow_review(recorded, sampler, {.nearer = true, .farther = true});
    check(automatic.active == 0, "F1 at the first view did not clamp before F2");
    automatic.follow_review(recorded, sampler, {.farther = true});
    automatic.follow_review(recorded, sampler, {.rewind = true});
    check(!automatic.shot && automatic.pose.eye == start,
          "Replay rewind changed the rider mode or kept the selected view");

    automatic.change_view(2);
    check(automatic.toggle_review_view(recorded, sampler) && automatic.shot == CourseShot::Spectator,
          "Could not select course shots before rewind");
    automatic.follow_review(recorded, sampler, {.rewind = true, .farther = true});
    check(automatic.shot == CourseShot::Spectator && automatic.pose.eye == spectator_eye &&
          automatic.toggle_review_view(recorded, sampler) && !automatic.shot && automatic.pose.eye == start,
          "Replay rewind changed the shot mode or kept the hidden rider choice");

    preferred.change_view(0);
    preferred.follow_review(recorded, sampler, {.rewind = true, .farther = true});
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

    check(bool(std::ofstream(overlay.root / directory / "object_data.txt")
               << "Camera { loc={" << position.x - 20 << ",0," << position.z << R"(};
                   offset={0,-10,0}; camera_type=2; camera_target={12.5,0,0}; time=0.125;
                   view_distance={0,0,0}; camera_speed={75,100,0.125}; };)"),
          "Could not create the moving replay shot fixture");
    LiveCamera rail(shotless, ride, directory, 1);
    rail.start_review(recorded, sampler);
    rail.follow_review(recorded, sampler, {.nearer = true});
    check(rail.selected == 0, "Course shot applied F1 to the hidden rider view");
    const auto first_rail_eye = rail.pose.eye;
    rail.follow_review(recorded, sampler);
    check(rail.toggle_review_view(recorded, sampler) && !rail.shot,
          "Could not leave the moving course shot");
    rail.follow_review(recorded, sampler);
    rail.follow_review(recorded, sampler);
    check(rail.toggle_review_view(recorded, sampler) && rail.shot == CourseShot::Spectator &&
          rail.pose.eye.x == first_rail_eye.x + 2 && std::abs(rail.director.speed() - .79f) < 1e-6f,
          "Course shot preview restarted or advanced its rail while the rider view was active");
    const auto resumed_eye = rail.pose.eye;
    rail.follow_review(recorded, sampler);
    check(rail.pose.eye == resumed_eye && std::abs(rail.director.speed() - .81f) < 1e-6f,
          "Resuming the course shot skipped or repeated a rail step");
    rail.follow_review(recorded, sampler, {.rewind = true});
    check(rail.pose.eye == first_rail_eye && std::abs(rail.director.speed() - .77f) < 1e-6f,
          "A replay wrap did not reset the resumed rail to its first step");

    camera.change_view(2);
    camera.refresh(ride);
    const auto step = glm::distance(camera.pose.eye, start);
    const auto distance = glm::distance(far.pose.eye, start);
    check(step > 0 && step < distance && std::abs(step - distance * (.01f / camera.fade)) < .0001f,
          "Changing chase views cut directly to the new camera or used the wrong fade duration");
    camera.change_view(camera.cameras.size());
    camera.refresh(ride);
    check(camera.first_person(), "Switch into the head camera did not bypass the chase fade");
    // Establish the head as the outgoing sample, not just a paused preview.
    camera.reset(ride);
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
    camera.reset(ride);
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
 
    // The release tick itself can still have a stationary rider. Switch
    // while moving so an extra sample changes the filtered head direction.
    for (int i = 0; i < 200 && ride.published_velocity() == glm::vec3(0); ++i) {
        ride.step({});
        shared.follow(ride);
        fresh.follow(ride);
    }
    check(ride.published_velocity() != glm::vec3(0) && !shared.shot && !fresh.shot,
          "Head preview fixture never reached a moving chase view");
    history.restore(fresh.observer_history());
    shared.change_view(shared.step_view(true));
    fresh.change_view(fresh.step_view(true));
    // Preview F1 before movement, then refresh the paused view between real
    // samples across a full hidden-actor marker period. Only shared previews.
    for (int i = 0; i < 12; ++i) {
        shared.refresh(ride);
        check(shared.first_person(), "F1 preview did not show the head view");
        ride.step({});
        fresh.follow(ride);
        shared.follow(ride);
        check(fresh.first_person() && shared.first_person() && shared.pose.eye == fresh.pose.eye &&
              shared.pose.forward == fresh.pose.forward && shared.pose.roll == fresh.pose.roll &&
              shared.observer_history() == fresh.observer_history(),
              "Same-tick head preview changed the next live camera sample");
        if (i == 0) {
            FirstPersonCamera switched(settings.entries.at(head_view).children);
            switched.set_markers(ride.sampler().head_markers(ride.foot_animation()));
            const auto& frame = ride.frame();
            const auto first = switched.step(frame.display_position(), ride.camera_rotation(),
                                             history.update(ride.published_velocity()), frame.airborne, ride.terrain());
            check(fresh.pose.eye == first.eye && fresh.pose.forward == first.forward && fresh.pose.roll == first.roll,
                  "F1 did not use one post-movement update with the actor's held markers");
        }
    }
 
    // Move from the head to Behind 1, then compare keyboard F2 previews
    // with selecting Behind 2 only on the post-movement observer pass.
    const auto same_pose = [](const ChasePose& a, const ChasePose& b) {
        return a.eye == b.eye && a.forward == b.forward && a.roll == b.roll;
    };
    const auto advance_pair = [&] {
        ride.step({});
        shared.follow(ride);
        fresh.follow(ride);
        check(shared.active == fresh.active && same_pose(shared.pose, fresh.pose) &&
              shared.observer_history() == fresh.observer_history(),
              "Paused chase preview changed the post-movement camera or fade");
    };
    shared.change_view(shared.step_view(false));
    fresh.change_view(fresh.step_view(false));
    advance_pair();
    check(shared.active == 0 && ride.published_velocity() != glm::vec3(0),
          "F2 fixture did not reach a moving Behind 1 view");
    const auto preview_switch = [&](bool nearer) {
        const auto previous = shared.pose;
        shared.change_view(shared.step_view(nearer));
        shared.refresh(ride);
        const auto preview = shared.pose;
        check(shared.active == shared.selected && !same_pose(previous, preview),
              "Paused chase switch did not change the displayed camera");
        shared.refresh(ride);
        check(same_pose(preview, shared.pose), "Paused refresh advanced the chase fade");
    };
    // F2/F2/F1/F1 while paused: neither the outward nor the return
    // preview may supply the source pose of the next blend.
    const auto behind_one = shared.pose;
    preview_switch(false);
    const auto behind_two = shared.pose;
    preview_switch(false);
    preview_switch(true);
    check(same_pose(shared.pose, behind_two), "Behind 2 changed after previewing Behind 3 while paused");
    preview_switch(true);
    check(same_pose(shared.pose, behind_one), "Paused return did not restore Behind 1");
    preview_switch(false);
    fresh.change_view(fresh.step_view(false));
    advance_pair();
    check(shared.active == 1, "F2 did not select Behind 2");
    const auto during_fade = shared.pose;
    shared.refresh(ride);
    check(same_pose(shared.pose, during_fade), "Paused refresh moved an in-progress fade");
    preview_switch(false);
    preview_switch(true);
    check(same_pose(shared.pose, during_fade), "Rapid return discarded the in-progress chase fade");
    advance_pair();
    preview_switch(true);
    fresh.change_view(fresh.step_view(true));
    for (int i = 0; i < 40; ++i) advance_pair();

    ride.restart();
    LiveCamera pre_run(game, ride, directory, 1);
    const auto first_rail_step = pre_run.pose;
    pre_run.follow(ride);
    pre_run.follow(ride);
    check(pre_run.pose.eye != first_rail_step.eye, "Countdown fixture did not advance its rail");
    pre_run.reset_observer();
    check(!pre_run.shot && pre_run.pose.eye == glm::vec3(0) &&
          pre_run.pose.forward == glm::vec3(0, 0, 1) && pre_run.pose.roll == 0,
          "Simulation reset published a rail or retained the previous view before any actor pass");
    pre_run.follow(ride);
    check(pre_run.shot == CourseShot::Countdown && pre_run.pose.eye == first_rail_step.eye &&
          pre_run.pose.forward == first_rail_step.forward,
          "Simulation reset skipped the first rail step");

    CameraVelocity previous_run(read_observer_settings(game));
    for (int i = 0; i < 10; ++i) previous_run.update({-20,0,0});
    LiveCamera restarted(game, ride, directory, 1);
    restarted.reset_observer(previous_run.history());
    restarted.reset_observer();
    LiveCamera restored(game, ride, directory, 1);
    restored.reset(ride, restarted.observer_history());
    restarted.follow(ride);
    restored.follow(ride);
    for (int i = 0; i < 400 && pre_run.shot == CourseShot::Countdown; ++i) {
        check(pre_run.pose.eye == restarted.pose.eye && pre_run.pose.forward == restarted.pose.forward,
              "Old chase velocities changed the authored start shot");
        ride.step({});
        pre_run.follow(ride);
        restarted.follow(ride);
        restored.follow(ride);
    }
    check(!restarted.shot && glm::distance(restarted.pose.eye, pre_run.pose.eye) > .01f &&
          restarted.pose.eye == restored.pose.eye && restarted.pose.forward == restored.pose.forward,
          "Same-course restart or recorded history lost its influence on the first chase frame");

    ride.restart();
    recorded.pair = {1, 2, .5f};
    recorded.rig = {1, 2};
    recorded.helpers = 1;
    recorded.velocity = {20, 0, 0};
    shared.reset_observer(previous_run.history());
    history.restore(previous_run.history());
    shared.start_review(recorded, sampler);
    shared.follow_review(recorded, sampler);
    shared.follow_review(recorded, sampler, {.rewind = true});
    check(shared.shot == CourseShot::Spectator && shared.toggle_review_view(recorded, sampler) &&
          shared.first_person() && shared.observer_history() == history.history(),
          "Starting, following, or rewinding spectator review changed the live velocity window");
    FirstPersonCamera attached(settings.entries.at(head_view).children);
    for (int i = 0; i < 4; ++i) {
        // A rewind resets the information skin without replacing the board's
        // cached rig. The camera must see this even mid-phase.
        if (i == 2) recorded.helpers.reset();
        shared.follow_review(recorded, sampler);
        mean = history.update(recorded.velocity);
        attached.set_markers(sampler.head_markers(sampler.helper_animation(recorded.helpers)));
        const auto head_pose = attached.step(recorded.origin, recorded.basis, mean, recorded.airborne, ride.terrain());
        check(shared.pose.eye == head_pose.eye && shared.pose.forward == head_pose.forward && shared.pose.roll == head_pose.roll,
              "Recorded head view lost the actor's published markers, geometry, or segment velocity");
        if (i == 0) {
            auto endpoint = FirstPersonCamera(settings.entries.at(head_view).children);
            endpoint.set_markers(sampler.recorded_head_markers(recorded.pair.next));
            const auto wrong = endpoint.step(recorded.origin, recorded.basis, mean, recorded.airborne, ride.terrain());
            check(glm::distance(head_pose.eye, wrong.eye) > .01f,
                  "Held helper and destination clips did not discriminate the head view");
        }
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
    warm.follow_review(recorded, sampler, {.rewind = true, .nearer = true, .farther = true});
    ChaseCamera chase_after_wrap(settings.entries.front().children);
    const auto after_wrap = chase_after_wrap.step(recorded.origin, history.update(recorded.velocity), ride.terrain());
    check(!warm.shot && warm.pose.eye == after_wrap.eye && warm.pose.forward == after_wrap.forward &&
          warm.observer_history() == history.history(),
          "Rewind with both keys did not advance the shared velocity history exactly once");
    recorded.velocity = {0, 0, 25};
    warm.follow_review(recorded, sampler, {.nearer = true, .farther = true});
    const auto uninterrupted = chase_after_wrap.step(recorded.origin, history.update(recorded.velocity), ride.terrain());
    check(warm.pose.eye == uninterrupted.eye && warm.pose.forward == uninterrupted.forward &&
          warm.observer_history() == history.history(),
          "Returning to the same camera in one step reset its filter or sampled velocity twice");
}

void check_rail() {
    ReplayDirector director(flat, parse_settings("rail", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={12.5,0,0}; time=0.125;
                 view_distance={0,0,0}; view_roll={0,25,0.125}; camera_speed={75,100,0.125}; };
        Camera { loc={12,0,1}; offset={0,-5,0}; view_distance={0,0,0}; camera_speed={1,1,0}; };
    )"));
    const auto rider = stationary({3,-5,6});
    const auto start = director.step(rider);
    check(start.eye == glm::vec3(3,-5,1) && std::abs(start.roll - .0349066f) < 1e-6f &&
          std::abs(director.speed() - .77f) < 1e-6f, "First shot tick did not advance all curves");
    // With the rail looking along +Z, positive view_roll banks right toward +Y.
    const auto view = camera_view_matrix(start);
    check(view[1][0] > 0 && view[0][1] > 0, "The observer mirrored the moving rail's bank");
    for (int i = 1; i < 12; ++i) director.step(rider);
    const auto held = director.step(rider);
    check(held.eye.x == 14 && std::abs(held.roll - .418879f) < 1e-6f,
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

    ReviewClock keyboard;
    for (int i = 0; i < 6; ++i) keyboard.adjust_speed(true, false);
    keyboard.finish_cycle();
    check(keyboard.rate() == 11.390625f, "The forward limit must be checked before multiplying");
    keyboard.adjust_speed(true, true);
    check(keyboard.rate() == 11.390625f, "The keyboard poll changed the rate during the actor pass");
    keyboard.finish_cycle();
    check(keyboard.rate() == 7.59375f, "Both speed keys did not process capped Faster before Slower");

    keyboard.stop();
    keyboard.adjust_speed(false, true);
    keyboard.finish_cycle();
    check(keyboard.rate() == -.1f, "Slower did not start reversing from zero");
    keyboard.adjust_speed(true, true);
    keyboard.finish_cycle(&director);
    check(keyboard.rate() == .05f, "The reverse speed chord lost the starting sign before applying the rail");

    keyboard.stop();
    keyboard.adjust_speed(false, true);
    keyboard.adjust_speed(true, false);
    keyboard.finish_cycle();
    check(keyboard.rate() == 0 && std::signbit(keyboard.rate()), "Faster from slow reverse did not publish negative zero");
    keyboard.adjust_speed(false, false);
    keyboard.finish_cycle();
    check(keyboard.rate() == 0 && !std::signbit(keyboard.rate()), "The next keyboard poll retained a reverse zero");
}

bool same_pose(ChasePose a, ChasePose b) {
    return a.eye == b.eye && a.forward == b.forward && a.roll == b.roll;
}

void check_recorded_director() {
    const auto shots = parse_settings("recorded rails", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={50,0,0}; time=2;
                 view_distance={25,25,0}; view_roll={0,200,2}; camera_speed={50,50,0}; };
        Camera { loc={22,0,1}; offset={0,-5,0}; camera_type=2; camera_target={-100,0,0}; time=2;
                 view_distance={25,25,0}; view_roll={0,-200,2}; };
    )");
    Trajectory path;
    path.points.assign(150, {6,-5,9});
    for (const auto tick : {2, 63, 64, 66, 67, 68, 127, 128, 129}) path.points[tick].x = 18;

    RecordedDirector sequential(flat, shots, path, false);
    check(sequential.available(), "Recorded spectator rails were not available");
    const auto first = sequential.sample(0);
    check(first.eye == glm::vec3(3.1875f,-5,3) && std::abs(first.roll - .0174533f) < 1e-6f,
          "Recorded sample zero did not advance the first rail tick");
    const auto early = sequential.sample(1.25);
    const auto cut = sequential.sample(1.75);
    check(early.eye == glm::vec3(4.3125f,-5,3) && cut.eye == glm::vec3(19.875f,-5,3) && cut.roll < 0 &&
          glm::distance(cut.forward, glm::normalize(glm::vec3(15,-5,9) - cut.eye)) < 1e-5f,
          "Fractional recorded shot did not score, zoom, and aim at the interpolated ghost");
    check(same_pose(sequential.sample(1.75), cut) && sequential.sample(2).eye.x == 20.625f &&
          same_pose(sequential.sample(3), first),
          "Repeated or fractional cut consumed a recorded rail tick");

    ReplayDirector observer(flat, shots);
    std::vector<ChasePose> whole, fractional;
    const auto position = [&](std::size_t i) { return glm::vec3(path.points[i].x, -5, 9); };
    for (std::size_t i = 0; i < path.points.size(); ++i) {
        whole.push_back(observer.step_review(position(i)));
        check(same_pose(sequential.sample(double(i)), whole.back()), "Sequential recording discarded a whole tick or cut");
        if (i + 1 == path.points.size()) break;
        fractional.push_back(observer.preview_review(glm::mix(position(i), position(i + 1), .75f)));
        check(same_pose(sequential.sample(i + .75), fractional.back()) &&
              same_pose(sequential.sample(double(i)), whole.back()), "Fractional preview mutated the whole record");
    }

    RecordedDirector direct(flat, shots, path, false);
    check(same_pose(direct.sample(130.75), fractional[130]) && same_pose(direct.sample(130), whole[130]),
          "Direct fractional seek skipped intervening cuts");
    for (const auto i : {149, 125, 65, 64, 63, 1, 0, 64, 128, 129, 130}) {
        check(same_pose(direct.sample(double(i)), whole[i]), "Seek across checkpoint blocks changed the spectator pose");
        if (i < 149)
            check(same_pose(direct.sample(i + .75), fractional[i]), "Reverse or skipped fractional seek changed its cut");
    }
}

void check_timed_recorded_shots() {
    using namespace std::chrono_literals;
    const auto shots = parse_settings("timed recording", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={12.5,0,0}; time=0.125;
                 view_distance={0,0,0}; camera_speed={25,87.5,0.05}; };
        Camera { loc={24,0,1}; offset={0,-5,0}; view_distance={0,0,0}; };
    )");
    Trajectory path;
    path.points.assign(40, {2,-5,9});
    for (auto i = 6u; i < path.points.size(); ++i) path.points[i].x = 24;

    RecordedDirector direct(flat, shots, path, false), timed(flat, shots, path, false);
    check(timed.has_rate_cues(), "A timed spectator shot did not enable course rate cues");
    ReplayPlayback single(0, false, 1), split(0, false, 1);
    timed.advance_playback(single, 35ms, 39);
    direct.advance_playback(split, 13ms, 39);
    direct.playback_pose(split.sample);
    direct.advance_playback(split, 22ms, 39);
    check(single.sample == 2.1875 && split.sample == single.sample && timed.playback_speed(single.speed) == .625 &&
          timed.playback_pose(single.sample).eye.x == 5,
          "Camera rate and travel did not follow completed observer ticks after advancing the cursor");

    single.change_speed(true);
    timed.advance_playback(single, 10ms, 39);
    check(single.speed == 1.5 && single.sample == 3.125 && timed.playback_speed(single.speed) == 1.125,
          "Manual speed replaced the camera cue or adjusted the effective rather than requested rate");
    single.toggle_pause(39);
    timed.advance_playback(single, 200ms, 39);
    check(single.sample == 3.125 && timed.playback_pose(single.sample).eye.x == 6,
          "Pause advanced the rider or the course rail");
    single.toggle_pause(39);

    timed.advance_playback(single, 4ms, 39);
    timed.suspend_playback(single);
    single.advance(10ms, 39);
    check(std::abs(single.sample - 5.075) < 1e-6 && timed.playback_speed(single.speed) == 1.5,
          "Rider view changed the displayed cursor or retained a spectator rate cue");
    timed.advance_playback(single, 10ms, 39);
    check(std::abs(single.sample - 6.575) < 1e-6 && timed.playback_pose(single.sample).eye.x == 24 &&
          timed.playback_speed(single.speed) == 1.5, "The next course shot inherited the previous shot's rate or rail");

    single.seek(1.5);
    timed.reset_playback();
    check(same_pose(timed.playback_pose(single.sample), timed.sample(single.sample)), "Direct seek reused the timed rail");
    single.speed = -1;
    timed.advance_playback(single, 10ms, 39);
    timed.advance_playback(single, 10ms, 39);
    check(single.sample == .125 && timed.playback_speed(single.speed) == -.5, "The cue lost the requested reverse sign");
    timed.advance_playback(single, 10ms, 39);
    check(single.sample == 0 && single.speed == 0, "The cue let rewind wrap at the start");
    const auto stopped_eye = timed.playback_pose(0).eye.x;
    timed.advance_playback(single, 24ms, 39);
    check(single.sample == 0 && timed.playback_pose(0).eye.x == stopped_eye + 2,
          "Manual stop froze the independently timed course rail");
    single.toggle_pause(39);
    timed.advance_playback(single, 6ms, 39);
    check(single.speed == 1 && std::abs(single.sample - .525) < 1e-6 && timed.playback_pose(single.sample).eye.x == stopped_eye + 2,
          "Resuming from a manual stop counted time elapsed before Space");
}

void check_cut_aware_recorded_rails() {
    const auto shots = parse_settings("cut-aware rails", R"(
        Camera { loc={2,0,1}; offset={0,-5,0}; camera_type=2; camera_target={50,0,0}; time=2;
                 view_distance={0,100,2}; view_roll={0,200,2}; };
        Camera { loc={36,0,1}; offset={0,-5,0}; camera_type=2; camera_target={-50,0,0}; time=2;
                 view_distance={50,0,2}; view_roll={0,-200,2}; };
    )");
    Trajectory path;
    path.points.assign(140, {6,-5,9});
    // Jump onto the second rail at an even tick and back at an odd tick.
    for (std::size_t tick = 64; tick <= 128; ++tick) path.points[tick].x = 38;
    RecordedDirector recorded(flat, shots, path, true);
    const auto check_pose = [&](double tick, bool second, float elapsed) {
        const auto pose = recorded.sample(smooth_chase_sample(path.points, tick));
        const glm::vec3 rider{second ? 38.f : 6.f, -5, 9};
        const glm::vec3 rail{second ? 36.f - .25f * elapsed : 2.f + .25f * elapsed, -5, 1};
        const float zoom = second ? .5f - .0025f * elapsed : .005f * elapsed;
        const auto eye = glm::mix(rail, rider, zoom);
        check(glm::distance(pose.eye, eye) < 1e-5f &&
              std::abs(pose.roll - glm::radians(second ? -elapsed : elapsed)) < 1e-6f,
              "A cut-aware seek changed the rail's selection, travel, zoom or roll progress");
        check(glm::dot(pose.forward, glm::normalize(rider - pose.eye)) > .995f,
              "A cut-aware rail aimed between the two recorded positions");
    };

    check_pose(128.5, true, 65); // Cold seek across two checkpoint blocks.
    check_pose(63.5, false, 64);
    check_pose(64, true, 1);
    check_pose(64.5, true, 2);   // An ordinary fractional preview still advances a copy.
    check_pose(63.5, false, 64);
    check_pose(64, true, 1);
    check_pose(129, false, 1);
    check_pose(128.5, true, 65);
    check_pose(std::nextafter(129.0, 128.0), false, 1);
    check_pose(130, false, 2);
}

void check_recorded_availability() {
    Trajectory path;
    path.points.push_back({12,-5,1});
    check(!RecordedDirector(flat, {}, path, false).available(), "No-camera course exposed a spectator view");
    const auto live_only = parse_settings("live only", R"(
        Camera { loc={12,0,1}; camera_type=4; view_distance={0,0,0}; camera_speed={50,50,0}; };
        Camera { loc={12,0,1}; camera_type=5; view_distance={0,0,0}; camera_speed={75,75,0}; };
    )");
    check(!RecordedDirector(flat, live_only, path, false).available(), "Live start or finish enabled a recorded spectator view");

    auto mixed = live_only;
    auto spectator = parse_settings("out of range spectator", R"(
        Camera { loc={1,0,1}; camera_range_start=2; view_distance={0,0,0}; camera_speed={1,1,0}; };
    )");
    mixed.push_back(std::move(spectator.front()));
    RecordedDirector recorded(flat, mixed, path, false);
    check(recorded.available() && !recorded.has_rate_cues() && recorded.sample(0).eye == glm::vec3(1,-.5f,1),
          "Out-of-range spectator inherited a live override's shot or speed, or lost terrain eye clearance");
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

    Trajectory path;
    path.points = {{17,-1,2}, {1,-1,8}};
    RecordedDirector recorded(ridge, shots, path, false), raised(ridge, shots, path, true);
    check(same_pose(recorded.sample(0), original) && same_pose(raised.sample(0), lifted) &&
          same_pose(raised.sample(1), recovered),
          "Recorded course clearance changed the rail or persisted after clearing the ridge");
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
        check_recorded_director(); check_timed_recorded_shots(); check_cut_aware_recorded_rails(); check_recorded_availability();
        for (int i = 1; i < argc; ++i) check_installed_switch(argv[i]);
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
