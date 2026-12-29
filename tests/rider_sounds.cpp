#include "rider_sounds.hpp"
#include "ride_audio.hpp"
#include "ride_dispatch.hpp"

#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void expect(RideSoundEvent event, std::string_view file, float volume = .375f) {
    if (event.file != file || event.volume != volume || event.rate != 1)
        throw std::runtime_error("Expected rider clip " + std::string(file) + ", got " + std::string(event.file));
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-speech-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create rider speech fixture"); }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }

    void populate() const {
        fs::create_directories(root / "Data/Characters/Test");
        fs::create_directories(root / "Data/Characters/Alternate");
        std::ofstream(root / "Data/Characters/Alternate/speech_cfg.txt") << R"(
            base_volume=0.125; base_volume=0.5; BASE_VOLUME=0.75;
            medium_hit_file="old.au"; medium_hit_file="new.au"; MEDIUM_HIT_FILE="wrong.au";
            hop_3_file="first.au"; hop_3_file="last.au";
            hard_hit_file="old.au"; hard_hit_file="";
            VICTORY_3_FILE="wrong.au"; out_of_my_way_3_file="first.au"; out_of_my_way_3_file="Last.AU";
        )";
        std::ofstream cfg(root / "Data/Characters/Test/speech_cfg.txt");
        cfg.exceptions(std::ios::badbit | std::ios::failbit);
        cfg << R"(
            base_volume=0.375;
            medium_hit_file="Voice/Hit.AU"; hard_hit_file="hard.au"; close_call_file="close.au";
            medium_jump_file="jump.au"; death_scream_file="scream.au"; yippee_file="cheer.au";
        )";
        for (const char* key : {"easy_jump", "hop", "hard_landing", "out_of_my_way", "hit_by_other", "victory"})
            for (int i = 1; i <= 3; ++i)
                cfg << key << '_' << i << "_file=\"" << key << i << ".au\";\n";
    }
};

constexpr std::string_view fixture_player = "Data/Characters/Test/plrcnf.txt";

struct Rider {
    std::uint32_t speech_seed = 1;
    RiderSounds voice;
    RideDispatch control{};
    glm::vec3 origin{}, published_velocity{};
    HeightField terrain{4, 4, 1, std::vector<float>(16, 0)};

    explicit Rider(const Installation& game, std::string_view player = fixture_player,
                   SpeechClock clock = SpeechClock::steady)
        : voice(game, player, speech_seed, 0, clock) {}

    RideSoundEvent step(double now, int entry, int state, bool selected = true) {
        RideDispatchFrame frame{};
        frame.entry_state = entry;
        frame.state = state;
        return voice.dispatch(frame, control, origin, published_velocity, 1.f, terrain, now, selected);
    }

    void fall(bool started = true) {
        DownhillResult result{};
        result.falling = true;
        result.response.started_fall = started;
        voice.accept(result);
    }
};

void bindings(const Installation& game) {
    Rider r(game, "Data/Characters/Alternate/plrcnf.txt");
    r.fall();
    r.fall(false); // A subsequent response cannot clear the pending fall edge.
    expect(r.step(3, 11, 11), "new.au", .5f);
    expect(r.step(6, 10, 1), "last.au", .5f);
    // A selected, unconfigured line still replaces the previous sample.
    expect(r.voice.request(RiderLine::victory, 6, true), "<not set>", .5f);
    check(r.voice.request(RiderLine::hit_by_other, 8, true).file.empty(), "Blocked speech requested a missing sample");
    r.control.recovery_state = 11;
    expect(r.step(9, 2, 11), "<not set>", .5f);
    check(r.step(10, 10, 1).file.empty(), "Empty clip did not consume its cooldown");

    Rider missing(game, "Data/Characters/NoSpeech/plrcnf.txt");
    missing.fall();
    expect(missing.step(3, 11, 11), "<not set>", 1);
    expect(missing.voice.request(RiderLine::victory, 3, true), "<not set>", 1);
    expect(missing.voice.request(RiderLine::out_of_my_way, 3, true), "<not set>", 1);
}

void timer_precision(const Installation& game) {
    Rider r(game);
    r.voice.reset(1000);
    // At 2e9 and 8e9 Linux monotonic ticks the float spacings are 128
    // and 512 ticks. Exactly half a step rounds down to the even count.
    check(r.voice.request(RiderLine::hit_by_other, 1002.000000064, true).file.empty(), "Contact rounded a tie up");
    expect(r.voice.request(RiderLine::hit_by_other, 1002.000000065, true), "hit_by_other3.au");
    r.origin = {2, 0, 2};
    r.published_velocity = {0, -21, 0};
    check(r.step(1008.000000256, 6, 6).file.empty(), "Flight rounded a tie up");
    expect(r.step(1008.000000257, 7, 7), "scream.au");
}

void reference_timer_precision(const Installation& game) {
    Rider r(game, fixture_player, SpeechClock::reference);
    r.voice.reset(1000);
    // At 10 MHz, one tick below 2 s and four below 8 s are binary32
    // halfway cases. Both round up, and the unrounded products exceed
    // their gates. The immediately preceding QPC ticks are still blocked.
    const auto contact = RiderLine::hit_by_other;
    check(r.voice.request(contact, 1001.9999998, true).file.empty(), "Reference contact opened before the tie");
    expect(r.voice.request(contact, 1001.9999999, true), "hit_by_other3.au");

    r.origin = {2, 0, 2};
    r.published_velocity = {0, -21, 0};
    check(r.step(1007.9999995, 6, 6).file.empty(), "Reference flight opened before the tie");
    expect(r.step(1007.9999996, 7, 7), "scream.au");
}

void reference_jump_fall_landing(const Installation& game) {
    Rider r(game, fixture_player, SpeechClock::reference);
    RideAudioUpdate jump{};
    jump.edge = RideAudioEdge::jump;
    expect(r.voice.material(jump, 974 / 100.0, true), "jump.au");
    r.fall();
    expect(r.step(1174 / 100.0, 11, 11), "voice/hit.au");

    RideAudioUpdate landing{};
    landing.edge = RideAudioEdge::landing;
    landing.hard_landing_speech = true;
    check(r.voice.material(landing, 1232 / 100.0, true).file.empty(), "Reference fall did not suppress landing speech");

    // The accepted jump consumed one draw; the fall and blocked landing
    // consumed none. The next accepted variant still uses the second draw.
    expect(r.voice.request(RiderLine::hit_by_other, 1374 / 100.0, true), "hit_by_other3.au");
}

void impacts(const Installation& game) {
    Rider r(game);
    r.fall();
    check(r.step(2, 11, 11).file.empty(), "Fall spoke at exactly two seconds");
    check(r.step(2.01, 11, 11).file.empty(), "Suppressed fall was deferred");
    r.fall();
    expect(r.step(2.02, 11, 11), "voice/hit.au");
    r.fall(false);
    check(r.step(5, 11, 11).file.empty(), "Continued tumble retriggered hit");
    r.fall();
    r.voice.cancel_fall();
    check(r.step(5.01, 1, 1).file.empty(), "Manual recovery played the queued hit");

    // +1c is read before dispatch writes the outgoing state. On the sync tick
    // the new value is already 2, but this first hard impact must still speak.
    r.control.recovery_state = 11;
    r.control.previous_state = 2;
    expect(r.step(5.02, 2, 11), "hard.au");
    r.control.recovery_state = 1;
    r.control.previous_state = 11;
    check(r.step(8, 2, 2).file.empty(), "Repeated recovery ignored the preceding state-2 exit");
    r.control.previous_state = 2;
    expect(r.step(8.01, 2, 1), "close.au");
    r.voice.cancel_fall();
    r.control.previous_state = 10; // dispatch_ride records the outgoing push on release.
    check(r.step(9, 10, 1).file.empty(), "Manual recovery reset the speech clock");
    r.control.previous_state = 2;
    expect(r.step(11, 2, 1), "close.au");
}

void unselected_fall(const Installation& game) {
    Rider r(game);
    r.fall();
    check(r.step(3, 11, 11, false).file.empty(), "Unselected fall played a line");
    RideAudioUpdate sideways_landing{};
    sideways_landing.hard_landing_speech = true;
    check(r.voice.material(sideways_landing, 3.1, true).file.empty(),
          "The unselected fall failed to claim the selected landing's cooldown");
    check(r.step(5.1, 11, 11).file.empty(), "The unselected fall played when the rider returned");
    expect(r.voice.material(sideways_landing, 5.1, true), "hard_landing3.au");
}

void recovery_voice(const Installation& game) {
    Rider r(game);
    r.origin = {2, 0, 2};
    r.published_velocity = {0, -21, 0};
    expect(r.step(3, 10, 1), "hop3.au");
    expect(r.step(9, 6, 6), "cheer.au");
    r.fall();
    r.voice.cancel_fall();
    check(r.step(9.01, 1, 1).file.empty(), "Recovery played the queued hit even though the rider was reset");
    expect(r.step(9.02, 10, 1), "hop3.au");
    check(r.step(11, 7, 7).file.empty(), "Recovery reset the independent airborne cooldown");
    check(r.step(11, 10, 1).file.empty(), "Recovery let the queued hit or airborne speech change the ordinary timer");
    expect(r.step(17.01, 7, 7), "scream.au");
}

void releases(const Installation& game) {
    Rider r(game);
    r.control.charge.load_time = .6f;
    check(r.step(3, 3, 4).file.empty(), "Exactly 60 percent charge spoke");
    r.control.charge.load_time = .61f;
    check(r.step(3.01, 3, 3).file.empty(), "Held charge spoke before release");
    expect(r.step(3.02, 3, 5), "easy_jump3.au");
    check(r.step(6, 10, 10).file.empty(), "Push pose spoke before release");
    check(r.step(6.01, 10, 1, false).file.empty(), "Unselected rider spoke");
    check(r.step(7, 10, 1).file.empty(), "Unselected release did not consume its cooldown");
    // The unselected variant was drawn; the cooldown rejection drew nothing.
    expect(r.step(9, 10, 1), "hop2.au");
}

void flight(const Installation& game) {
    Rider r(game);
    r.voice.reset(10);
    r.origin = {2, 0, 2};
    // A one-second projection over flat ground adds half the gravity back.
    r.published_velocity = {0, -16, 0};
    check(r.step(18, 6, 6).file.empty(), "Air timer opened at exactly eight seconds");
    r.published_velocity.y = -10 - .5f * 9.81f;
    check(r.step(18.01, 6, 6).file.empty(), "Trick spoke at exactly ten metres");
    // A shifted display sample alone can put the projection over the limit.
    r.origin.y = -.125f;
    expect(r.step(18.02, 6, 8), "cheer.au");
    expect(r.step(18.03, 10, 1), "hop3.au");
    r.origin.y = 0;
    r.published_velocity.y = -21;
    check(r.step(21, 7, 7).file.empty(), "Natural flight bypassed the trick timer");
    r.published_velocity.y = -15 - .5f * 9.81f;
    check(r.step(27, 7, 7).file.empty(), "Natural flight spoke at exactly fifteen metres");
    expect(r.step(27.01, 10, 1), "hop3.au");
    r.published_velocity.y = -21;
    expect(r.step(27.02, 7, 8), "scream.au");
    check(r.step(30, 6, 6).file.empty(), "Trick bypassed the natural-flight timer");

    // G 10096c28 runs after both airborne requests. The fall replaces
    // the air line but does not undo its independent eight-second timer.
    r.fall();
    expect(r.step(36, 6, 6), "voice/hit.au");
    check(r.step(40, 7, 7).file.empty(), "Replaced trick line lost its cooldown");
    expect(r.step(44.01, 7, 7), "scream.au");
}

void materials(const Installation& game) {
    Rider r(game);
    RideAudioUpdate landing{};
    landing.edge = RideAudioEdge::landing;
    check(r.voice.material(landing, 3, true).file.empty(), "Ordinary landing requested a hard landing");
    landing.edge = RideAudioEdge::unknown_previous_velocity;
    landing.unresolved_full_stop = true;
    check(r.voice.material(landing, 3, true).file.empty(), "Unknown board angle requested a hard landing");
    landing.hard_landing_speech = true;
    expect(r.voice.material(landing, 3, true), "hard_landing3.au");
    check(r.step(5, 10, 1).file.empty(), "Dispatch bypassed the full-stop cooldown");
    expect(r.step(5.01, 10, 1), "hop3.au");
    check(r.voice.material(landing, 6, true).file.empty(), "Full stop bypassed dispatch cooldown");

    r.voice.reset(10);
    expect(r.step(13, 10, 1), "hop2.au"); // Clearing timers does not rewind the two previous draws.

    Rider takeoff(game);
    RideAudioUpdate jump{};
    jump.edge = RideAudioEdge::jump;
    takeoff.voice.reset(10);
    // Low bytes 41, 35, 190, 132: even a timer-blocked jump rolls first.
    check(takeoff.voice.material(jump, 12, true).file.empty(), "Jump spoke at exactly two seconds");
    expect(takeoff.voice.material(jump, 12.01, true), "jump.au");
    check(takeoff.voice.material(jump, 15, true).file.empty(), "Rejected jump draw spoke");
    expect(takeoff.step(15.01, 10, 1), "hop1.au");
}

void out_of_my_way(const Installation& game) {
    Rider alternate(game, "Data/Characters/Alternate/plrcnf.txt");
    expect(alternate.voice.request(RiderLine::out_of_my_way, 0, true), "last.au", .5f);

    Rider r(game);
    // The second draw is consumed even though the rider isn't selected.
    const auto line = RiderLine::out_of_my_way;
    expect(r.voice.request(line, 0, true), "out_of_my_way3.au");
    check(r.voice.request(line, 1, false).file.empty(), "Unselected warning spoke");
    expect(r.voice.request(line, 9, true), "out_of_my_way2.au");
    expect(r.voice.request(line, 9, true), "out_of_my_way1.au");
    // Both timers were ready at nine seconds and must still be ready.
    expect(r.step(9, 2, 1), "close.au");
    r.origin = {2, 0, 2};
    r.published_velocity = {0, -21, 0};
    expect(r.step(9, 7, 7), "scream.au");
}

void contact_and_finish(const Installation& game) {
    Rider r(game);
    const auto contact = RiderLine::hit_by_other;
    const auto victory = RiderLine::victory;
    check(r.voice.request(contact, 2, true).file.empty(), "Contact spoke at exactly two seconds");
    expect(r.voice.request(victory, 2, true), "victory3.au");
    // Victory during cooldown doesn't extend it. Contact shares the ordinary
    // timer and a blocked contact doesn't draw, leaving the third roll for victory.
    expect(r.voice.request(contact, 2.01, true), "hit_by_other3.au");
    check(r.step(3, 10, 1).file.empty(), "Push bypassed the contact cooldown");
    check(r.voice.request(contact, 4, true).file.empty(), "Contact bypassed its cooldown");
    expect(r.voice.request(victory, 4, true), "victory2.au");
    expect(r.voice.request(victory, 5, true), "victory1.au");
    check(r.voice.request(contact, 7, true).file.empty(), "Victory failed to consume a ready cooldown");

    r.voice.reset();
    check(r.voice.request(contact, 3, false).file.empty(), "Unselected contact spoke");
    check(r.voice.request(contact, 4, true).file.empty(), "Unselected contact skipped its cooldown");
    check(r.voice.request(victory, 6, false).file.empty(), "Unselected victory spoke");
    check(r.step(8, 10, 1).file.empty(), "Unselected victory skipped its cooldown");
    expect(r.voice.request(contact, 8.01, true), "hit_by_other2.au");
    expect(r.voice.request(contact, 11, true), "hit_by_other1.au");

    r.voice.reset(20);
    check(r.voice.request(victory, 23, true).file.starts_with("victory") &&
          r.voice.request(contact, 23, true).file.empty(),
          "A contact at the finish ignored the cooldown already claimed by victory");

    r.voice.reset(20);
    check(r.voice.request(contact, 23, true).file.starts_with("hit_by_other") &&
          r.voice.request(victory, 23, true).file.starts_with("victory"),
          "A preceding contact prevented a same-tick victory line");
    check(r.voice.request(contact, 25, true).file.empty() &&
          r.voice.request(contact, 25.01, true).file.starts_with("hit_by_other"),
          "The shared timer did not reopen strictly after the last accepted ordinary request");
}

void installed(const fs::path& root) {
    const Installation game(root);
    auto rider = [&](std::string_view player, std::string_view hit, std::string_view hop,
                     std::string_view contact, std::string_view victory, std::string_view warning, float gain) {
        Rider r(game, player);
        r.fall();
        expect(r.step(3, 11, 11), hit, gain);
        expect(r.step(6, 10, 1), hop, gain);
        expect(r.voice.request(RiderLine::hit_by_other, 9, true), contact, gain);
        expect(r.voice.request(RiderLine::victory, 9, true), victory, gain);
        expect(r.voice.request(RiderLine::out_of_my_way, 9, true), warning, gain);
        for (auto file : {hit, hop, contact, victory, warning}) game.require(file);
    };
    rider("Data/Characters/Akiko/plrcnf.txt", "data/snd/akiko/02bgs05a.au", "data/snd/akiko/oah03.au",
          "data/snd/akiko/03gc05f.au", "data/snd/akiko/03gc05h.au", "data/snd/akiko/03gc05a.au", .25f);
    rider("Data/Characters/Bulk_1/plrcnf.txt", "data/snd/akiko/02bgs05a.au", "data/snd/akiko/oah03.au",
          "data/snd/akiko/03gc05f.au", "data/snd/akiko/03gc05h.au", "data/snd/akiko/03gc05a.au", .25f);
    rider("Data/Characters/Karl/plrcnf.txt", "data/snd/karl/02bgs04a.au", "data/snd/karl/oah03.au",
          "data/snd/karl/03gc04f.au", "data/snd/karl/03gc04h.au", "data/snd/karl/03gc04a.au", .35f);
}
} // namespace

int main(int argc, char** argv) {
    try {
        Fixture fixture;
        fixture.populate();
        const Installation game(fixture.root);
        bindings(game);
        timer_precision(game);
        reference_timer_precision(game);
        reference_jump_fall_landing(game);
        impacts(game);
        unselected_fall(game);
        recovery_voice(game);
        releases(game);
        flight(game);
        materials(game);
        out_of_my_way(game);
        contact_and_finish(game);
        for (int i = 1; i < argc; ++i) installed(argv[i]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
