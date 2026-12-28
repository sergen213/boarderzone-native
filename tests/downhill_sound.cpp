#include "downhill_sound.hpp"
#include "arcade.hpp"
#include "live_audio.hpp"
#include "network_field.hpp"
#include "race_field.hpp"
#include "live_ride.hpp"
#include "path_report.hpp"
#include "ride_audio.hpp"
#include "ride_sound_event.hpp"
#include "sound.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-downhill-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create audio fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    void wind(bool patterned_whistle = false) const {
        fs::create_directories(root / "Data/GENERAL");
        fs::create_directories(root / "Data/snd");
        std::ofstream settings(root / "Data/GENERAL/Object_Classes.txt");
        settings.exceptions(std::ios::badbit | std::ios::failbit);
        settings << "Wind_Sound {\nsound_inertia = 0.02;\n";
        auto curve = [&](const char* prefix, float maximum, float height, float speed) {
            settings << prefix << "vol_min = 0;\n"
                     << prefix << "vol_max = " << maximum << ";\n"
                     << prefix << "h_vol_fact = " << height << ";\n"
                     << prefix << "v_vol_fact = " << speed << ";\n";
        };
        curve("humm_", 0.06f, 0, 0.003f);
        curve("whistle_", 0.2f, 0.02f, 0);
        curve("camera_humm_", 0.4f, 0, 0.01f);
        curve("camera_whistle_", 0.1f, 0.005f, 0.0006f);
        settings << "};\n";

        // Unsigned PCM: hum is positive on the left only; whistle is negative mono.
        auto wav = [&](const char* file, unsigned channels, unsigned rate) {
            std::ofstream out(root / "Data/snd" / file, std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            auto little = [&](unsigned value, unsigned bytes) {
                for (unsigned i = 0; i < bytes; ++i) out.put(static_cast<char>(value >> (8 * i)));
            };
            // Match the original whistle's odd, unpadded final data chunk.
            const unsigned frames = channels == 1 ? 121 : 120;
            out << "RIFF";
            little(36 + frames * channels, 4);
            out << "WAVEfmt ";
            little(16, 4);
            little(1, 2);
            little(channels, 2);
            little(rate, 4);
            little(rate * channels, 4);
            little(channels, 2);
            little(8, 2);
            out << "data";
            little(frames * channels, 4);
            for (unsigned i = 0; i < frames; ++i) {
                const int whistle = patterned_whistle && i < frames / 2 ? 192 : 64;
                out.put(static_cast<char>(channels == 2 ? 192 : whistle));
                if (channels == 2) out.put(static_cast<char>(128));
            }
        };
        wav("wind_humm.wav", 2, 6000);
        wav("wind_whistle.wav", 1, 11025);
    }

    void au(const char* name, unsigned frames, unsigned left, std::optional<unsigned> right = {}) const {
        const auto file = root / name;
        fs::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << ".snd";
        const unsigned channels = right ? 2 : 1;
        for (unsigned field : {24u, channels * frames, 1u, 22050u, channels})
            for (int shift : {24, 16, 8, 0}) out.put(static_cast<char>(field >> shift));
        for (unsigned i = 0; i < frames; ++i) {
            out.put(static_cast<char>(left));
            if (right) out.put(static_cast<char>(*right));
        }
    }
};

// Inspect actual mixed frames, not call counts or wall-clock durations. Only
// the callback writes data, and the game thread reads it after pausing.
struct Monitor {
    std::vector<float> data;
    std::atomic<std::size_t> used = 0;
    int rate = 0;

    static void SDLCALL record(void* user, const SDL_AudioSpec*, float* samples, int bytes) {
        auto& self = *static_cast<Monitor*>(user);
        const auto offset = self.used.load();
        const auto count = std::min(self.data.size() - offset, bytes / sizeof(float));
        std::copy_n(samples, count, self.data.data() + offset);
        self.used = offset + count;
    }

    void attach(DownhillSound& sound) {
        sound.pause(true);
        SDL_AudioSpec spec;
        check(SDL_GetAudioDeviceFormat(sound.device(), &spec, nullptr) && spec.channels == 2,
              "Expected stereo dummy playback");
        rate = spec.freq;
        data.resize(2 * rate / 8);
        check(SDL_SetAudioPostmixCallback(sound.device(), record, this), "Cannot monitor rider device");
    }

    void capture(DownhillSound& sound, int ms) {
        check(SDL_AudioDevicePaused(sound.device()), "Dispatch or reset unpaused rider effects");
        used = 0;
        sound.pause(false);
        const auto target = std::size_t(2 * rate * ms / 1000);
        const auto deadline = SDL_GetTicks() + 2000;
        while (used < target && SDL_GetTicks() < deadline) SDL_Delay(1);
        sound.pause(true);
        check(used >= target, "Dummy playback did not reach requested audio frame");
    }

    void expect(int ms, float left, float right, const char* message) const {
        // 0x90 and 0x10 decode to +/-15996. Allow for SDL rate conversion.
        constexpr float amplitude = 15996.f / 32768;
        const auto offset = 2 * (rate * ms / 1000);
        check(std::abs(data[offset] - left * amplitude) < 0.003f &&
                  std::abs(data[offset + 1] - right * amplitude) < 0.003f,
              message);
    }
};

void playback() {
    Fixture files;
    files.au("Ride.AU", 441, 0x90, 0xff); // 20 ms, left only
    files.au("Turn.au", 441, 0xff, 0x90);
    files.au("ice.au", 441, 0x10, 0xff);
    files.au("hit.au", 1764, 0x90, 0xff); // 80 ms at the file rate
    files.au("stop.au", 1764, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    constexpr auto missing = "Disconnected ride speakers";
    set_audio_output(missing);
    DownhillSound sound(game);
    monitor.attach(sound);
    check(sound.output_warning().contains(missing) && sound.output_warning().contains("system default") &&
              audio_output() == missing,
          "Missing ride output was silently replaced");
    check(!sound.has_wind() && sound.update_wind({0, 4, 0}, 6).whistle == 0,
          "Missing wind resources must leave rider playback usable");

    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.5f, 1, true};
    event.canting = {"turn.au", 0.25f, 1, true};
    sound.update(event);
    monitor.capture(sound, 70);
    monitor.expect(55, 0.5f, 0.25f, "Independent loops did not continue across sample wraps");
    // Both constant channels must remain audible across every device-buffer
    // boundary, not only at a sample in the middle of a later buffer.
    for (int i = monitor.rate / 1000; i < monitor.rate * 70 / 1000; ++i)
        check(monitor.data[2 * i] > .2f && monitor.data[2 * i + 1] > .1f,
              "Resampler ran out of loop samples during a device callback");

    event.riding = {"ride.au", 1.5f, 1, false};
    event.canting = {"turn.au", 0, 1, false};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 0, "Loop gain change, silence or source volume ceiling");

    event.riding = {"ice.au", 0.5f, 1, true};
    event.canting = {};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, -0.5f, 0, "Material replacement did not stop previous loop");

    event = {};
    event.edge = RideAudioEdge::jump;
    event.impact = {"hit.au", 0.25f, 2, true};
    sound.update(event);
    sound.update(event); // Retrigger the same handle, don't stack it.
    event.edge = RideAudioEdge::crunch;
    event.impact.base_volume = 0.125f;
    sound.update(event);
    event.edge = RideAudioEdge::landing;
    event.impact.base_volume = 0.5f;
    event.full_stop = {"stop.au", 0.5f, 1, true};
    sound.update(event);
    sound.update({}); // A quiet dispatch must not cut off one-shots.
    monitor.capture(sound, 110);
    monitor.expect(20, 0.875f, 0.5f, "Wrong simultaneous impact, crunch, jump or stop mix");
    monitor.expect(60, 0, 0.5f, "Pitch multiplier did not halve impact duration");
    monitor.expect(100, 0, 0, "One-shot continued past EOF");

    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);
    sound.reset();
    event = {};
    event.riding = {"ride.au", 1, 1, false};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Reset retained queued effects or a volume update restarted a loop");
}

void spatial_playback() {
    Fixture files;
    files.au("ride.au", 441, 0x90);
    files.au("impact.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0.125f);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.5f, 1, true};
    event.impact = {"impact.au", 0.25f, 1, true};
    event.edge = RideAudioEdge::landing;
    sound.update_listener({{2, 1, 3}, {0, 0, 2}, {8, 1, 3}}, true);
    sound.update(event);
    auto expect = [&](float left, float right, const char* message) {
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, message);
    };
    // Quantize each source separately: loop 15 steps, landing 7.
    constexpr float near = 22.f / 64;
    expect(0, near, "Right-hand rider or configured source floor");
    sound.update_listener({{2, 1, 3}, {0, 1, -1}, {8, 1, 3}}, false);
    expect(0, near, "Between dispatches the playing sources must hold their previous stereo mix");
    sound.update_listener({{2, 1, 3}, {0, 1, -1}, {8, 1, 3}}, true);
    expect(near, 0, "Turning the camera did not move both loop and playing impact");
    sound.update_listener({{}, {0, 0, 1}, {3, 0, std::sqrt(27.f)}}, true);
    expect(near * 0.875f, near, "Off-axis balance did not use the cubic right projection");
    sound.update_listener({{}, {0, 0, 1}, {0, 0, 12}}, true);
    constexpr float far = 9.f / 64;
    expect(far, far, "Increasing listener distance did not attenuate both voices");
    sound.update_listener({{}, {0, 0, 1}, {}}, true);
    expect(2, 2, "Coincident listener must center and cap each source independently");
    // The HTL reciprocal multiplied by 0.11f leaves the cubic projection
    // just below unity. Ordinary normalization hard-pans this sample.
    sound.update_listener({{}, {0, 0, 1}, {-0.11f, 0, 0}}, true);
    expect(2, 2.f / 64, "Negative pan did not truncate toward center after the HTL projection");
    sound.update_listener({{}, {0, 0, 1}, {0.11f, 0, 0}}, true);
    expect(2.f / 64, 2, "Positive pan rounded up at the final channel step");
    sound.reset();
    event.impact = {};
    sound.update(event);
    expect(0.5f, 0.5f, "Reset retained listener gain, pan or impact tail");
}

void moving_sources() {
    Fixture files;
    fs::create_directories(files.root / "Data/snd");
    files.au("Data/snd/beep.au", 1764, 0x90);
    files.au("shot.au", 1764, 0x90); // 80 ms at normal speed
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);

    // Use half the original sound speed to make duration differences large
    // enough to observe in the stereo output, even with resampler padding.
    constexpr float half = 331.45f / 2;
    RideListener view{{}, {0, 0, 1}, {0, 0, 1}, {0, 0, half}, false};
    RideAudioUpdate event{};
    event.impact = {"shot.au", 1, 1, true};
    event.edge = RideAudioEdge::landing;
    sound.update_listener(view, true);
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(100, 1, 1, "Receding board did not stretch an 80 ms impact to 120 ms");
    sound.reset();
    view.velocity.z = -half;
    sound.update_listener(view, true);
    check(sound.rider_voice({"shot.au"}), "No moving rider line");
    monitor.capture(sound, 100);
    monitor.expect(28, 1, 1, "Approaching rider line ended early");
    monitor.expect(55, 0, 0, "Approaching rider line did not end at double speed");

    sound.reset();
    view.chase = true;
    sound.update_listener(view, true);
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(65, 1, 1, "Chase observer did not share the board's velocity");
    monitor.expect(95, 0, 0, "Chase observer stretched a co-moving impact");
    now += 2000;
    check(sound.collision({"shot.au", 1, 1, 7, {0, 0, -1}}), "No stationary collision");
    monitor.capture(sound, 90);
    monitor.expect(40, 1, 1, "Collision lost stationary source velocity");
    monitor.expect(67, 0, 0, "Moving observer did not raise collision pitch");

    sound.reset();
    now += 2000;
    view.velocity = {};
    sound.update_listener(view, false);
    LiveFrame frame;
    frame.tick = 1;
    std::array<CourseGate, 1> gates{};
    gates[0].center = {6, 0, 0};
    check(sound.update_race(frame, std::array{0}, gates) == 1, "No spatial gate cue");
    monitor.capture(sound, 13);
    monitor.expect(8, 0, 22.f / 64, "First gate update ignored the placed sound origin");
    view.forward.z = -1;
    sound.update_listener(view, true);
    monitor.capture(sound, 25);
    monitor.expect(14, 1, 0, "Gate tail did not retain panning after attenuation was disabled");
}

void optional_playback() {
    Fixture files;
    files.au("bump.au", 44100, 0x90);
    files.au("line.au", 44100, 0x10);
    files.au("short.au", 1764, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 1000;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const RideSoundEvent rock{"bump.au", 0.25f, 1, 23, {-6, 0, 0}};
    const RideSoundEvent tree{"bump.au", 0.5f, 1, 42, {-6, 0, 0}};
    now = 2999;
    check(!sound.collision(rock), "Object timer did not start with the race");
    now = 3000;
    check(sound.collision(rock) && !sound.collision(rock) && sound.collision(tree),
          "Placed objects shared a timer or a repeat stacked");
    check(sound.rider_voice({"line.au", 0.125f}), "Rider line did not start");
    check(!sound.rider_voice({}) && !sound.collision({}), "Empty event started a voice");
    monitor.capture(sound, 30);
    monitor.expect(15, 0.625f, 0.625f, "Empty request cut off the active line");
    {
        struct Capture {
            std::ostringstream errors;
            std::streambuf* saved = std::cerr.rdbuf(errors.rdbuf());
            ~Capture() { std::cerr.rdbuf(saved); }
        } capture;
        check(!sound.rider_voice({"missing.au"}) && !sound.collision({"missing.au", 1, 1, 99}),
              "Missing optional clip started playback");
        const auto errors = capture.errors.view();
        check(errors.contains("missing.au") && std::count(errors.begin(), errors.end(), '\n') == 1,
              "Missing optional clip must diagnose only once");
    }
    sound.update_listener({{}, {0, 0, 1}, {-6, 0, 0}}, true);
    monitor.capture(sound, 30);
    monitor.expect(15, 16.f / 64, 0, "Missing replacement did not stop speech independently of scenery");
    now = 4999;
    check(!sound.collision(rock), "Repeated object played before the timeout");
    now = 5000;
    check(sound.collision(rock) && sound.rider_voice({"short.au", 0.125f, 2}),
          "Suppressed hit extended cooldown or line failed to retrigger");
    sound.update_listener({{}, {0, 0, 1}, {6, 0, 0}}, true);
    monitor.capture(sound, 80);
    monitor.expect(15, 16.f / 64, 2.f / 64, "Placed sounds followed the moving rider or stacked");
    monitor.expect(65, 16.f / 64, 0, "Line rate ignored or line playback looped");
    check(sound.rider_voice({"line.au"}), "Replacement line did not start");
    sound.stop_rider();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Stopping rider retained scenery or rider lines");
    check(!sound.collision(rock), "Stopping rider reset a placement's timer");
    check(sound.rider_voice({"line.au", 0.25f}), "Rider line did not recover after stop");
    monitor.capture(sound, 30);
    monitor.expect(15, -0.25f, -0.25f, "Stopping rider retained listener gains");
    sound.reset();
    check(!sound.collision(tree), "Restart failed to rearm placement timers");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart retained rider line");
    now += 2000;
    check(sound.collision(tree), "Placement failed to rearm two seconds after restart");
}

void placement_selection() {
    Fixture files;
    files.au("impact.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const RideSoundEvent hit{"impact.au", 1, 1, 7, {.125f, 0, 0}};
    constexpr float left_eye = -1.875f, right_eye = 2.125f; // Exactly two units from the source.
    auto listen = [&](float x, bool dispatch) {
        sound.update_listener({{x, 0, 0}, {0, 0, 1}, {}}, dispatch);
    };
    auto expect = [&](float left, float right, const char* reason) {
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, reason);
    };

    // The placement is indexed before the first impact. The query at
    // x=-100 ends at the root split, just short of the placement's leaf.
    listen(left_eye, true);
    now = 2000;
    check(sound.collision(hit), "First selected hit did not start");
    listen(-100, false);
    expect(0, 1, "Non-dispatch camera movement dropped the impact");
    listen(-100, true);
    listen(left_eye, true);
    expect(0, 0, "Leaving range retained a tail or re-entry replayed the impact");
    now = 3999;
    check(!sound.collision(hit), "Observer loss rearmed the collision timer");

    // A trigger doesn't add a placement to the observer's previous list.
    // Two misses must neither release the new voice nor update its mix.
    listen(-100, true);
    listen(left_eye, false);
    now = 4000;
    check(sound.collision(hit), "Out-of-list hit did not start at the timeout");
    listen(-100, true);
    listen(-100, true);
    expect(0, 1, "Missed placement was treated as previously selected");
    listen(right_eye, true);
    expect(1, 0, "Entry did not refresh the playing placement");
    listen(-100, true);
    listen(right_eye, true);
    expect(0, 0, "Placement survived loss after entry");

    sound.stop_rider();
    now = 6000;
    check(sound.collision(hit), "Hit after observer shutdown did not start");
    listen(-100, true);
    expect(1, 1, "Observer shutdown retained placement membership");
}

void paused_replacement() {
    Fixture files;
    files.au("impact.au", 2205, 0x90, 0xff); // 100 ms on the left
    files.au("line.au", 44100, 0xff, 0x10);
    files.au("next.au", 1764, 0xff, 0x90); // 40 ms at double rate
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    now = 2000;
    check(sound.collision({"impact.au", 1, 1, 7}) && sound.rider_voice({"line.au"}),
          "Simultaneous impact and speech did not start");
    monitor.capture(sound, 15);
    monitor.expect(8, 1, -1, "Initial rider line and impact did not overlap");
    // The callback can overshoot the requested duration by a device buffer.
    // Only mixed frames, not time spent paused, count against the impact.
    const auto played = static_cast<int>(monitor.used.load() / 2);
    now += 2000;
    check(sound.rider_voice({"next.au", 1, 2}), "Paused replacement did not start");
    monitor.capture(sound, 110);
    for (int ms = 1; ms < 110; ++ms) {
        const int frame = played + monitor.rate * ms / 1000;
        if (ms == 40 || std::abs(frame - monitor.rate / 10) < monitor.rate / 1000) continue;
        monitor.expect(ms, frame < monitor.rate / 10 ? 1 : 0, ms < 40 ? 1 : 0,
                       "Speech replacement leaked the old line or changed the paused impact's playback position");
    }
}

void unavailable_material_cues() {
    Fixture files;
    files.au("ride.au", 441, 0x90, 0xff);
    files.au("turn.au", 441, 0xff, 0x90);
    files.au("stop.au", 1764, 0x10, 0xff);
    std::ofstream(files.root / "broken.au") << "invalid";
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    event.canting = {"turn.au", 1, 1, true};
    check(sound.update(event) == 0, "Loops counted as one-shots");
    event.riding = {"<not set>", 1, 1, true};
    event.canting.start = false;
    event.impact = {"broken.au", 1, 1, true};
    event.edge = RideAudioEdge::landing;
    event.full_stop = {"stop.au", 0.25f, 1, true};
    check(sound.update(event) == 1, "Unplayable landing counted or valid simultaneous stop skipped");
    monitor.capture(sound, 110);
    monitor.expect(20, -0.25f, 1, "Unresolved material left the old loop or silenced another cue");
    monitor.expect(95, 0, 1, "Material failure interrupted canting");
    event.riding = {"ride.au", 0.8f, 1, true};
    event.impact = event.full_stop = {};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 51.f / 64, 1, "Restored material did not rebind at the truncated volume");
    event.riding.base_rate = 0;
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(95, 51.f / 64, 1, "Zero base frequency did not play at the source rate floor");
}

void independent_riders() {
    Fixture files;
    files.au("ride.au", 441, 0x90);
    files.au("line.au", 44100, 0x10);
    files.au("bump.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; }, 0, 2);
    monitor.attach(sound);
    now = 2000;
    sound.update_listener({{}, {0, 0, 1}, {-2, 0, 0}}, true);
    sound.position_rider(1, {2, 0, 0}, {});
    RideAudioUpdate ride{};
    ride.riding = {"ride.au", 0.25f, 1, true};
    sound.update(ride);
    sound.update(ride, 1);
    check(sound.rider_voice({"line.au", 0.125f}, 1, 1), "Rival speech did not start");
    monitor.capture(sound, 30);
    monitor.expect(15, 40.f / 64, 20.f / 64, "Rider voices shared a channel or listener position");
    check(sound.collision({"bump.au", 0.125f, 1, 8, {2, 0, 0}}), "Shared scenery sample did not start");
    sound.deactivate_rider(1);
    monitor.capture(sound, 30);
    monitor.expect(15, 40.f / 64, 20.f / 64, "Leaving rider cut off scenery or retained its own sounds");
    sound.position_rider(1, {-2, 0, 0}, {});
    ride.riding.base_volume = 0.125f;
    sound.update(ride, 1);
    monitor.capture(sound, 30);
    monitor.expect(15, 60.f / 64, 20.f / 64, "Rider re-entry affected another source");
    sound.reset();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart retained a rival or shared sound");
}

void installed_field(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    {
        const auto race = arcade_race(game, course, player, board, 17);
        LiveRide local(game, course, player, board, "night");
        RaceField field(game, race, local);
        LiveCamera camera(game, local, directory);
        LiveAudio audio(game, course, local, player, &field, nullptr, .5f, .5f, true);
        audio.sound.pause(true);
        auto advance = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                field.step({}, false);
                audio.step(camera);
            }
        };
        camera.pose.eye = local.frame().position;
        advance(5);
        check(!audio.rival_dispatches, "Field dispatched early");
        advance(1);
        const auto opponents = field.size() - 1;
        check(opponents && audio.rival_dispatches == opponents, "Starting field missing from sound observer");
        camera.pose.eye.x += 500;
        advance(6);
        check(audio.rival_dispatches == opponents, "Distant observer still selected opponents");
        camera.pose.eye = local.frame().position;
        advance(7);
        check(audio.rival_dispatches == 2 * opponents, "Rivals did not re-enter the observer");
        field.restart();
        audio.reset();
        advance(5);
        check(audio.rival_dispatches == opponents, "Restart lost observer clock phase or lane membership");
    }
    LobbyState lobby{{"Boarder Zone", course, "night", 2, 1, 600}, {}, 1};
    for (const auto* name : {"First", "Local"}) lobby.seats.push_back({{name, player, board}, true});
    LiveRide local(game, course, player, board, "night");
    NetworkField network(game, lobby, local);
    LiveCamera camera(game, local, directory);
    camera.pose.eye = local.frame().position;
    auto run = [&](bool spatial) {
        LiveAudio audio(game, course, local, player, nullptr, &network, .5f, .5f, spatial);
        audio.sound.pause(true);
        while (network.tick() < 420) {
            FieldTick tick{network.tick()};
            if (tick.tick >= 408) tick.disconnected = 1;
            tick.inputs[0].keys.cant = true;
            network.step(tick);
            audio.step(camera);
            if (network.tick() == 6) check(!audio.rival_dispatches, "Used a remote sample before its pair");
            if (network.tick() == 12)
                check(audio.rival_dispatches == unsigned(spatial), "Remote was not selected at the second dispatch");
            if (network.tick() == 408) {
                const auto& remote = network.snapshot(0);
                const auto input = network.rider(0).remote_audio_input(remote, 1);
                check(input.cant == 0 && input.velocity == remote.estimated_velocity() &&
                          input.position == remote.body().position,
                      "Network sound needs the sample estimate, not filtered collision velocity or live controls");
            }
        }
        check(audio.rival_dispatches == (spatial ? 67u : 0u), "Disconnected rider still receiving dispatches");
        return network.checksum();
    };
    const auto audible = run(true);
    network.restart();
    check(run(false) == audible, "Rider sound selection changed lockstep state");
}

void sample_priorities() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 2;\nstream_channel_num = 8;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    files.au("short.au", 1764, 0x10, 0xff);
    files.au("Data/snd/beep.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    now = 2000;
    check(sound.collision({"left.au", 1, 1, 1}) && sound.collision({"right.au", 1, 1, 2}),
          "Two free sample channels did not accept two impacts");
    check(sound.collision({"short.au", 0.5f, 0, 3}), "Equal-priority replacement was refused");
    monitor.capture(sound, 110);
    monitor.expect(15, -0.5f, 1, "Equal priorities did not steal the first channel");
    monitor.expect(100, 0, 1, "Zero stationary rate did not select the AU rate");
    check(sound.rider_voice({"left.au", 0.25f}), "Finished channel was not reusable");
    RideAudioUpdate event{};
    event.riding = {"left.au", 0.5f, 1, true};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 0.5f, 1, "Loop did not steal the earliest low-priority voice");
    event.riding.start = false;
    event.canting = {"right.au", 0.25f, 1, true};
    sound.update(event);
    check(!sound.rider_voice({"right.au"}), "Speech displaced a board loop");
    monitor.capture(sound, 30);
    monitor.expect(15, 0.5f, 0.25f, "Second board loop did not displace the remaining impact");
    LiveFrame frame;
    frame.tick = 1;
    auto gate = [&] { return sound.update_race(frame, std::array{0}, {}); };
    check(!gate() && !sound.collision({"left.au", 1, 1, 4}), "Protected loops admitted a priority-zero shot");
    sound.stop_board();
    check(!gate() && !sound.collision({"left.au", 1, 1, 4}), "Refused sample did not consume the trigger timer");
    now += 2000;
    check(gate() && sound.collision({"left.au", 1, 1, 4}), "Refused samples did not rearm after two seconds");
}

void single_sample_channel() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.edge = RideAudioEdge::landing;
    event.impact = {"left.au", 1, 1, true};
    event.full_stop = {"right.au", 1, 1, true};
    check(sound.update(event) == 1, "Stolen simultaneous shot counted as a start");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 1, "Same-dispatch replacement kept a stolen shot");
    event = {};
    event.riding = {"left.au", 1, 1, true};
    event.canting = {"right.au", 0.5f, 1, true};
    sound.update(event);
    event.riding = {};
    event.canting.start = false;
    sound.update(event);
    check(!sound.rider_voice({"left.au"}), "Stopping the old owner cleared the replacement channel");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0.5f, "Later loop did not win the equal-priority channel");
}

void category_gains() {
    Fixture files;
    files.wind();
    files.au("Data/snd/beep.au", 1764, 0x90, 0xff);
    files.au("ride.au", 441, 0x90, 0xff);
    files.au("bump.au", 1764, 0xff, 0x90);
    files.au("line.au", 1764, 0x10, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    sound.set_effects_gain(0.25f);
    monitor.attach(sound);
    now = 2000;
    LiveFrame frame;
    frame.tick = 1;
    sound.update_listener({{}, {0, 0, 1}, {0, 0, 2}}, true);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.75f, 1, true};
    sound.update(event);
    check(sound.update_race(frame, std::array{0}, std::array<CourseGate, 1>{}) && sound.collision({"bump.au", 0.75f}) &&
              sound.rider_voice({"line.au", 0.1f}),
          "Category mix did not start all effects");
    monitor.capture(sound, 30);
    // Left: two capped effects at 25%, minus an independent line at 0.1 * 2.5.
    monitor.expect(15, 0.25f, 0.25f, "Effects gain scaled speech or was applied before source clipping");
    sound.reset();
    sound.update_listener({{}, {0, 0, 1}, {0, 0, 2}}, true);
    sound.update(event);
    sound.stop_board();
    check(sound.rider_voice({"line.au", 0.1f}), "No finish line");
    sound.stop_motion();
    monitor.capture(sound, 30);
    monitor.expect(15, -0.25f, 0, "Motion stop cut the spatial rider line or kept the board");
    sound.reset();
    for (int i = 0; i < 100; ++i) sound.update_wind({0, 4, 0}, 24);
    monitor.capture(sound, 30);
    constexpr float whistle = -(2.f / 64) * 16384 / 15996;
    monitor.expect(15, whistle, whistle, "Wind bypassed effects gain or quantized before master");
    sound.reset();
    sound.update_listener({{}, {0, 0, 1}, {0, 0, 2}}, true);
    check(sound.rider_voice({"line.au", 0.75f}, 0.3f), "No independent speech master");
    monitor.capture(sound, 30);
    monitor.expect(15, -19.f / 64, 0, "Speech master must follow source clipping and precede quantization");
}

void race_playback() {
    Fixture files;
    files.wind();
    files.au("Data/snd/Beep.AU", 1764, 0x90, 0xff); // 80 ms, left only
    files.au("ride.au", 441, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 5000;
    const auto outputs = audio_outputs();
    check(!outputs.empty(), "Cannot enumerate dummy ride output");
    set_audio_output(outputs.front());
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const auto* device = SDL_GetAudioDeviceName(sound.device());
    check(device && outputs.front() == device && sound.output_warning().empty(),
          "Ride events not routed to the selected audio output");
    LiveFrame frame;
    // Two separate second-checkpoint objects, as on Village Easy.
    std::array<int, 5> gates{-1, -1, -1, -1, -1};
    auto dispatch = [&](unsigned tick, unsigned elapsed_ms) {
        now = 5000 + elapsed_ms;
        frame.tick = tick;
        return sound.update_race(frame, gates, std::array<CourseGate, 5>{});
    };
    frame.ready = true;
    check(!dispatch(12, 110), "Ready prompt played a gate cue");
    frame.ready = false;
    frame.go = true;
    check(!dispatch(202, 2010), "Go prompt played a gate cue");
    frame.go = false;
    frame.released = true;
    check(!dispatch(302, 3010), "Movement release played a gate cue");
    frame.phase = RacePhase::running;
    gates[0] = 399;
    sound.update_listener({{}, {0, 0, 1}, {10, 0, 0}}, true);
    check(dispatch(400, 4000) == 1, "Shared start did not play on the crossing step");
    check(!dispatch(401, 4010), "Stale crossing played on the following step");
    monitor.capture(sound, 110);
    monitor.expect(20, 1, 0, "Wrong gate sample, base volume or channel");
    monitor.expect(65, 1, 0, "Gate sample did not retain the file rate");
    monitor.expect(100, 0, 0, "Gate sample looped");

    // No corresponding timer result: an out-of-order or repeated split
    // still reaches its sound source. The second plane hit is too soon.
    gates[2] = 700;
    check(dispatch(701, 7000) == 1, "Split sound depended on an accepted result");
    gates[2] = 701;
    gates[3] = 701;
    check(dispatch(702, 7010) == 1, "Repeated hit stacked or distinct gate was suppressed");
    monitor.capture(sound, 30);
    monitor.expect(15, 2, 0, "Gate instances did not retain independent voices");
    gates[2] = 900;
    check(!dispatch(901, 8999), "Gate retriggered inside two real seconds");
    gates[2] = 901;
    check(dispatch(902, 9000) == 1, "Suppressed crossing postponed the gate deadline");

    sound.reset();
    gates[1] = 100;
    check(!dispatch(101, 10999), "Restart did not arm a new gate timer");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart left a previous gate voice playing");
    RideAudioUpdate ride{};
    ride.riding = {"ride.au", 1, 1, true};
    sound.update(ride);
    sound.update_wind({0, 4, 0}, 24);
    frame.phase = RacePhase::missed_checkpoint;
    gates[4] = 200;
    check(dispatch(201, 11000) == 1, "Missed checkpoint muted the finish crossing");
    sound.stop_motion();
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 0, "Terminal motion stop cut off the finish or retained a rider");
}

void wind_channel_start() {
    Fixture files;
    files.wind(true);
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("ride.au", 441, 0x90, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    check(!sound.rider_voice({"ride.au"}), "Wind did not reserve its channel before the first camera update");
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Wind started at audible gain");

    sound.reset(); // Restart at the first sample while the device is paused.
    auto raise_wind = [&] {
        for (int i = 0; i < 100; ++i) sound.update_wind({0, 4, 0}, 24);
    };
    raise_wind();
    monitor.capture(sound, 45);
    // Both loops wanted the only channel. The later whistle won and
    // alternates every half of its 121-frame period at the file's 11,025 Hz.
    constexpr float amplitude = (11.f / 64) * 16384 / 15996;
    for (const int period : {0, 11, 22, 33}) {
        monitor.expect(period + 2, amplitude, amplitude, "Whistle sample rate or loop start");
        monitor.expect(period + 8, -amplitude, -amplitude, "Whistle loop length or final unpadded frame");
    }

    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);
    monitor.capture(sound, 20);
    monitor.expect(15, 1, 0, "Board loop did not displace wind");
    sound.stop_board();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Camera updates restarted a stolen wind voice");

    sound.reset();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(2, amplitude, amplitude, "Round reset did not restart wind");
    sound.stop_motion();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Camera updates restarted stopped wind");
}

void wind_playback() {
    Fixture files;
    files.wind();
    files.au("ride.au", 441, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    set_audio_output({});
    DownhillSound sound(game);
    monitor.attach(sound);
    check(sound.has_wind(), "Wind resources not recognized");
    auto expect = [](WindGains gains, float hum, float whistle, const char* message) {
        check(std::abs(gains.hum - hum) < 1e-8f && std::abs(gains.whistle - whistle) < 1e-8f, message);
    };
    auto seed = [&] {
        sound.reset();
        expect(sound.update_wind({0, 4, 0}, 3), 0, 0, "Wind seed, negative height or reset");
    };
    seed();
    expect(sound.update_wind({0.125f, 4, 0}, 6), 0.00075f, 0.0008f, "Ordinary wind factors");
    expect(sound.update_wind({0.125f, 4, 0}, 6), 0.000735f, 0.001584f, "Wind inertia");
    seed();
    expect(sound.update_wind({0, 4, 0.125f}, 6, true), 0.0025f, 0.00035f, "Observer wind factors");
    seed();
    expect(sound.update_wind({0, 5, 0}, 7), 0.0012f, 0.0008f, "Exactly one unit should not teleport");
    seed();
    expect(sound.update_wind({1.25f, 4, 0}, 6), 0, 0.0008f, "Teleport must discard speed only");
    expect(sound.update_wind({1.375f, 4, 0}, 6), 0.00075f, 0.001584f, "Eye not saved on teleport");

    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.25f, 1, true};
    sound.update(event);
    for (int i = 0; i < 100; ++i) sound.update_wind({i * 0.5f, 4, 0}, 24, true);
    auto expect_mix = [&](float rider, int hum, int whistle) {
        monitor.capture(sound, 70);
        constexpr float step = 16384.f / 15996 / 64;
        monitor.expect(55, step * (hum - whistle), rider - step * whistle,
                       "Wind and rider loops did not mix independently");
    };
    expect_mix(0.25f, 22, 5);
    sound.update_listener({{}, {0, 0, 1}, {-10, 0, 0}}, true);
    expect_mix(0, 22, 5);
    sound.stop_rider();
    expect_mix(0, 22, 5);
    for (int i = 0; i < 100; ++i) sound.update_wind({49.5f, 4, 0}, 24);
    sound.update({});
    expect_mix(0, 2, 11);
    sound.reset();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Reset left wind playing");
}

} // namespace

int main(int argc, char** argv) {
    try {
        check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
              "Cannot select dummy audio driver");
        playback();
        spatial_playback();
        moving_sources();
        optional_playback();
        placement_selection();
        paused_replacement();
        unavailable_material_cues();
        independent_riders();
        sample_priorities();
        single_sample_channel();
        category_gains();
        race_playback();
        wind_channel_start();
        wind_playback();
        for (int i = 1; i < argc; ++i) installed_field(Installation(argv[i]));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
