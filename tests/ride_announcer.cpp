#include "ride_announcer.hpp"
#include "simulation_clock.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
using namespace boarder;
using namespace std::string_literals;

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct SpeechData {
    fs::path root = fs::temp_directory_path() / ("boarderzone-speech-" + std::to_string(std::random_device{}()));
    SpeechData() {
        check(fs::create_directory(root), "Cannot create speech directory");
        const auto folder = root / "data/snd/arena";
        fs::create_directories(folder);
        std::ofstream(folder / "rules.txt") << R"(
welcome_to { "intro.au" EVENT_NAME };
next_up { "next.au" CHARACTER_NAME };
big_air { "air.au" };
akiko { "rider.au" };
landing { "absent.au" TRICK_NAME };
method { "grab.au" };
EVENT_NAME { big_air };
CHARACTER_NAME { akiko };
TRICK_NAME { "intro.au" };
jumping { TRICK_NAME };
falling { TRICK_NAME };
echo { "air.au" };
silent { 1 };
verdict { 1 "next.au"
          1 "air.au"
          1 "rider.au" };
)";
        const auto sample = ".snd\0\0\0\x18\0\0\0\x08\0\0\0\x01\0\0\x56\x22\0\0\0\x01"
                            "\xff\x7f\xfe\x7e\xd5\x55\x90\x10"s;
        for (const char* name : {"intro", "next", "air", "rider", "grab"})
            std::ofstream(folder / (name + ".au"s), std::ios::binary) << sample;
    }
    ~SpeechData() { std::error_code error; fs::remove_all(root, error); }
};
} // namespace

int main() try {
    check(setenv("SDL_AUDIO_DRIVER", "dummy", 1) == 0, "Cannot select silent device");
    SpeechData data;
    const Installation game(data.root);
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", "akiko", "big_air", .5f);
    speaker.introduce();
    speaker.pause(true);
    speaker.update();
    check(speaker.report().at("queued") == 4 && speaker.report().at("clips_started") == 0,
          "Paused start played or skipped the rider introduction");
    speaker.pause(false);
    check(speaker.report().at("clips_started") == 0, "Resuming between ticks started a new word");
    speaker.update();
    speaker.pause(true);
    const TrickSpeech offer{.rule = "next_up", .trick = {}, .idle_only = true};
    speaker.submit({&offer, 1}, 1);
    const auto intro = speaker.report();
    check(intro.at("queued") == 3 && intro.at("last_clip") == "data/snd/arena/intro.au" &&
          !intro.at("playing").get<bool>() && intro.at("gain") == .4f,
          "Busy speaker accepted a second introduction or played out of order");
    speaker.pause(false);
    const TrickSpeech landing{.rule = "landing", .trick = {"method"}, .clear = true};
    speaker.submit({&landing, 1}, 425);
    speaker.update();
    speaker.update();
    const auto report = speaker.report();
    check(report.at("clips_started") == 2 && report.at("last_clip") == "data/snd/arena/grab.au" &&
          report.at("request_tick") == 425 && report.at("skipped") == 1 && report.at("interruptions") == 1,
          "An interrupted introduction or missing word blocked a trick call");

    // A handle alone does not imply busy. Keep offering without a frame
    // update: the first request after the final word drains must get in.
    speaker.pause(true);
    speaker.submit({&offer, 1}, 426);
    check(speaker.report().at("queued") == 0, "Paused word accepted an idle-only request");
    speaker.pause(false);
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    do {
        speaker.submit({&offer, 1}, 427);
        if (speaker.report().at("queued") != 0) break;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    const auto resumed = speaker.report();
    check(resumed.at("queued") == 2 && resumed.at("request_tick") == 427 && resumed.at("skipped") == 1 &&
          !resumed.at("playing").get<bool>(), "Finished word blocked an idle-only request");
    speaker.update();
    speaker.introduce();
    const auto replaced = speaker.report();
    check(replaced.at("queued") == 4 && !replaced.at("playing").get<bool>() && replaced.at("interruptions") == 2,
          "Mode introduction did not replace the current and queued words");
    speaker.stop();
    speaker.update();
    check(speaker.report().at("queued") == 0 && !speaker.report().at("playing").get<bool>(),
          "A word survived restart");

    RideAnnouncer calls(game, "data/snd/arena/rules.txt", "data/snd/arena", "akiko", "big_air", .5f);
    const TrickSpeech jump{"jumping", {}, false, true};
    calls.submit({&jump, 1}, 1);
    calls.submit({&jump, 1}, 2);
    calls.update();
    check(calls.report().at("last_clip") == "data/snd/arena/intro.au" && calls.report().at("request_tick") == 1,
          "A jump before the first landing lost the authored trick or accepted a second pending call");

    const TrickSpeech same_tick[]{landing, {"falling", {}, true}};
    calls.submit(same_tick, 425);
    calls.update();
    const auto fall = calls.report();
    check(fall.at("last_clip") == "data/snd/arena/grab.au" && fall.at("queued") == 0 &&
          fall.at("skipped") == 0 && fall.at("interruptions") == 2,
          "A same-tick fall played the pending landing or forgot its trick binding");

    // Two draws for jumping, three each for landing and falling. Draw nine
    // (26962 % 3) picks the middle clip despite the interrupted landing.
    const TrickSpeech finish[]{{{}, {}, true}, {"verdict", {}, false, true}};
    calls.submit(finish, 426);
    calls.update();
    check(calls.report().at("last_clip") == "data/snd/arena/air.au" && calls.report().at("request_tick") == 426,
          "Clear-only finish blocked idle speech or a rejected jump consumed a draw");

    // Silence consumes a draw but leaves no pending word. A quoted word
    // in the next binding is queued immediately, blocking the third offer.
    const TrickSpeech offers[]{{"silent", {}, true}, {"jumping", {"\"GRAB.AU\""}, false, true}, offer};
    calls.submit(offers, 427);
    calls.update();
    const auto literal = calls.report();
    check(literal.at("last_rule") == "jumping" && literal.at("last_clip") == "data/snd/arena/grab.au" &&
          literal.at("queued") == 0 && literal.at("skipped") == 0,
          "A silent line blocked speech or a bound sample failed to reserve the announcer");

    // Requests made before the speaker update append in order. The same
    // phrase may contribute a second occurrence of the very same sample.
    const TrickSpeech overlap[]{{"echo", {}, true}, {"echo", {}, false}, {"next_up", {}, false}, offer};
    calls.submit(overlap, 428);
    unsigned expected_starts = literal.at("clips_started").get<unsigned>();
    const auto drain_deadline = std::chrono::steady_clock::now() + 2s;
    for (const auto* clip : {"air.au", "air.au", "next.au", "rider.au"}) {
        ++expected_starts;
        auto word = calls.report();
        while (word.at("clips_started") != expected_starts && std::chrono::steady_clock::now() < drain_deadline) {
            calls.update();
            word = calls.report();
            if (word.at("clips_started") == expected_starts) break;
            std::this_thread::sleep_for(1ms);
        }
        check(word.at("clips_started") == expected_starts &&
              word.at("last_clip") == "data/snd/arena/"s + clip,
              "Same-tick playback lost a repeated word or changed the request order");
    }
    check(calls.report().at("queued") == 0 && calls.report().at("last_rule") == "next_up",
          "The idle-only request joined an already occupied same-tick queue");

    // A frame can run two course cycles in succession. The word requested
    // by the first cycle must start before the second cycle interrupts it.
    RideAnnouncer batched(game, "data/snd/arena/rules.txt", "data/snd/arena", "akiko", "big_air", .5f);
    SimulationClock clock;
    batched.introduce();
    for (int left = clock.advance(5ms).dispatches; left > 0; --left) batched.update();
    check(batched.report().at("clips_started") == 0, "A paint without a course cycle started commentary");
    const TrickSpeech transitions[]{{"echo", {}, true}, {"falling", {}, true}};
    const auto batch = clock.advance(15ms);
    check(batch.dispatches == 2, "Expected two course cycles in the same paint");
    for (int i = 0; i < batch.dispatches; ++i) {
        batched.update();
        batched.submit({&transitions[i], 1}, i + 1);
    }
    const auto interrupted = batched.report();
    check(interrupted.at("clips_started") == 2 && interrupted.at("last_clip") == "data/snd/arena/air.au" &&
          interrupted.at("queued") == 1 && !interrupted.at("playing").get<bool>(),
          "The second course cycle cleared the first cycle's commentary before it could start");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
