#include "rider_config.hpp"
#include "installation.hpp"
#include <stdexcept>

namespace boarder {
RiderConfig::RiderConfig(const Installation& game, std::string_view character)
    : game(game), character(resource_key(character)),
      general(read_settings(game.require("data/characters/plrgencnf.txt"))),
      player(read_settings(game.require(this->character))), mass(rider_mass(player)) {}

// G 1008ff20 and 100904f0 initialize individual and general settings
// before HTL 10001950 assigns only the keys encountered in the file.
float rider_mass(const Settings& player) {
    const float mass = number(player, "mass", 70);
    if (mass <= 0) throw std::runtime_error("Player mass must be positive");
    return mass;
}

float initial_jump_fraction(const Settings& general) {
    const float fraction = number(general, "jump_init_magnitude_factor", .6f);
    if (fraction < 0 || fraction > 1) throw std::runtime_error("jump_init_magnitude_factor must be in [0, 1]");
    return fraction;
}

float rider_reference_speed(const Settings& general) {
    return number(general, "reference_speed", 20);
}

RiderSequences rider_sequences(const Settings& rig) {
    // G 1007d320 reads every seq into the same object. Even a non-trick
    // row can supply the next trick's break point or filename.
    RiderSequences sequences;
    RiderSequence current;
    for (const auto& row : block(rig, "sequence_data")) {
        if (row.name != "seq") continue;
        std::string handle;
        for (const auto& field : row.children) {
            if (field.name == "handle") handle = text(field);
            else if (field.name == "filename") current.filename = text(field);
            else if (field.name == "break_point") current.break_point = number(field);
        }
        if (handle.empty()) throw std::runtime_error("Missing animation handle in sequence_data");
        if (current.filename.empty()) throw std::runtime_error("Missing animation filename for " + handle);
        const auto [entry, inserted] = sequences.try_emplace(std::move(handle), current);
        if (!inserted) throw std::runtime_error("Duplicate animation handle: " + entry->first);
    }
    return sequences;
}
} // namespace boarder
