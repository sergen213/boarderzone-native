#include "announcer_rules.hpp"
#include "installation.hpp"

#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using Keys = std::vector<std::string>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void synthetic() {
    AnnouncerRules rules(R"(
        // A numeric name is a weight only at the start of an alternative.
        360 { "Spin.AU" }; hand { "grab.au" }; end { "end.au" };
        choice
        {
          5 // deliberately silent

          // lines without tokens have no weight
          1 360 hand
          3 hand 360 // retain order
        };
        call { "start.au" CHARACTER_NAME EVENT_NAME TRICK_NAME end };
        CHARACTER_NAME { hand }; EVENT_NAME { hand }; TRICK_NAME { hand };
        cycle { "start.au" cycle };
        revised { 99 obsolete
                   1 "old.au" };
        revised { 1 first
                  1 second };
        first { "first.au" }; second { "second.au" }; First { "other.au" };
        repeated { first 360 first First "First.AU" };
        zero { 0 "never.au"
               1 "one.au" };
    )");
    std::uint32_t seed = 1;
    check(rules.expand("choice", seed) == Keys{"data/snd/announcer/spin.au", "data/snd/announcer/grab.au"}
          && seed == 0x18be873a, "roll 5 must select just the middle option and draw for both named rules");
    seed = 7;
    check(rules.expand("choice", seed) == Keys{"data/snd/announcer/grab.au", "data/snd/announcer/spin.au"},
          "numeric reference after another phrase was mistaken for a weight");
    seed = 2;
    check(rules.expand("choice", seed).empty() && seed == 0x2d26bd, "weighted silence lost or rerolled");
    check(rules.expand("zero", seed) == Keys{"data/snd/announcer/one.au"}, "zero weight selected");
    seed = 1;
    check(rules.expand("revised", seed) == Keys{"data/snd/announcer/second.au"},
          "redefinition retained the old choices, weight total or unresolved reference");
    check(rules.expand("repeated", seed) == Keys{"data/snd/announcer/first.au", "data/snd/announcer/spin.au",
          "data/snd/announcer/first.au", "data/snd/announcer/other.au", "data/snd/announcer/first.au"},
          "Repeated references were coalesced, or case-distinct rule names were confused");

    rules.bind("CHARACTER_NAME", {});
    rules.bind("EVENT_NAME", {});
    rules.bind("TRICK_NAME", Keys{"360", "unavailable", "hand"});
    seed = 1;
    check(rules.expand("call", seed) == Keys{"data/snd/announcer/start.au", "data/snd/announcer/spin.au",
          "data/snd/announcer/grab.au", "data/snd/announcer/end.au"} && seed == 0x2cd60a1e,
          "empty placeholders used defaults, or missing rules interrupted or advanced the stream");
    rules.bind("CHARACTER_NAME", Keys{"hand"});
    rules.bind("EVENT_NAME", Keys{"360"});
    rules.bind("TRICK_NAME", {});
    check(rules.expand("call", seed) == Keys{"data/snd/announcer/start.au", "data/snd/announcer/grab.au",
          "data/snd/announcer/spin.au", "data/snd/announcer/end.au"}, "empty trick dropped other cues or reused the previous trick");
    seed = 1;
    check(rules.expand("\"Spin.AU\"", seed) == Keys{"data/snd/announcer/spin.au"} && seed == 1,
          "a quoted request did not bypass rule selection");
    rules.bind("EVENT_NAME", Keys{"\"../outside.au\"", "\"C:\\outside.au\"", "\"bad.wav\"", "\"open.au",
                                  "\"Direct.AU\"", "hand", "\"end.au\""});
    check(rules.expand("EVENT_NAME", seed) == Keys{"data/snd/announcer/direct.au", "data/snd/announcer/grab.au",
          "data/snd/announcer/end.au"} && seed == 0xc823f683,
          "runtime leaves must stay in the sample directory, preserve order and consume no random draws");
    check(rules.expand("cycle", seed).empty(), "runaway expansion queued a partial line");
    rules.bind("TRICK_NAME", Keys{"TRICK_NAME"});
    check(rules.expand("TRICK_NAME", seed).empty(), "recursive substitution escaped limits");

    for (auto source : {"a { \"../outside.au\" };", "a { \"C:\\outside.au\" };", "a { \"bad.wav\" };",
                        "a { \"unterminated.au };", "a { b", "a { 2147483647 \"b.au\"\n1 \"c.au\" };",
                        "a { 99999999999 };", "a { \"ok.au\"\n0 undefined };"}) {
        try {
            AnnouncerRules invalid(source);
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::runtime_error(std::string("Accepted invalid announcer configuration: ") + source);
    }
}

void installed(const fs::path& root) {
    const Installation game(root);
    AnnouncerRules rules(game);
    rules.bind("CHARACTER_NAME", Keys{"ulrika"});
    rules.bind("EVENT_NAME", Keys{"big_air"});
    rules.bind("TRICK_NAME", Keys{"fs", "360", "END_indy"});
    auto expect = [&](std::string_view rule, std::uint32_t seed, std::initializer_list<const char*> files) {
        const auto actual = rules.expand(rule, seed);
        Keys expected;
        for (const auto* file : files) {
            expected.push_back(std::string("data/snd/announcer/") + file);
            game.require(expected.back());
        }
        if (actual != expected) throw std::runtime_error("Wrong installed phrase: " + std::string(rule));
        return seed;
    };
    // Set_Game_Mode: US 10141ad7 / EU 10141a37 binds Big Air; US 10141d66 /
    // EU 10141cc6 chooses Alpine's quarter pipe or another venue's halfpipe.
    check(expect("welcome_to", 1, {"04as01a.au", "04as01b.au"}) == 0x18be873a, "event placeholder RNG");
    rules.bind("EVENT_NAME", Keys{"quarter_pipe"});
    expect("welcome_to", 1, {"04as01a.au", "04as01d.au"});
    rules.bind("EVENT_NAME", Keys{"half_pipe"});
    expect("welcome_to", 1, {"04as01a.au", "04as01c.au"});
    expect("next_up", 1, {"04as01e.au", "05cn02a.au"});
    expect("jumping", 2, {});
    check(expect("jumping", 1, {"05cn02a.au", "13dwbc2.au"}) == 0xe7847115, "named encouragement RNG");
    expect("jumping", 7, {"13dwdh1.au"});
    expect("falling", 10, {"13spk12.au", "05cn02a.au"});
    expect("END_normal", 1, {"071fsa2.au", "09spib1.au", "06tga3.au"});
    check(expect("END_high", 1, {"13dwd1.au", "071fsa2.au", "09spib1.au", "06tga3.au"}) == 0x3d6c1037,
          "nested praise and trick RNG");
    expect("END_technical", 3, {"071fsa2.au", "09spib1.au", "06tga3.au"});
    // Both editions use the same authored order: Big Air can praise the
    // rider after saying their name; Halfpipe has a name-last branch too.
    expect("big_air_success", 5, {"05cn02a.au", "13dwcb1.au"});
    expect("big_air_failure", 1, {"13dwdg1.au"});
    expect("pipe_success", 2, {"13dwk1.au", "05cn02a.au"});
    expect("pipe_failure", 1, {"13dwdg1.au"});
    check(expect("END_360", 1, {}) == 1, "undefined closing phrase consumed RNG");
    std::uint32_t seed = 1;
    rules.bind("TRICK_NAME", Keys{"360", "END_360", "END_bs"});
    check(rules.expand("END_normal", seed) ==
          Keys{"data/snd/announcer/09spib1.au", "data/snd/announcer/071bscb3.au"}, "missing trick token cut the line short");
    AnnouncerRules custom(game, "DATA\\snd\\announcer\\LINES.txt", "Data\\Snd\\Custom\\");
    custom.bind("EVENT_NAME", Keys{"half_pipe"});
    check(custom.expand("welcome_to", seed) ==
          Keys{"data/snd/custom/04as01a.au", "data/snd/custom/04as01c.au"}, "speaker directory override ignored");
}
} // namespace

int main(int argc, char** argv) {
    try {
        synthetic();
        for (int i = 1; i < argc; ++i) installed(argv[i]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
