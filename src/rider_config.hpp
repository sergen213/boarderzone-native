#pragma once
#include "world_config.hpp"
#include <map>
#include <string>

namespace boarder {
class Installation;

// Parsed once while constructing a rider. The simulation keeps only the
// derived tuning, not the settings trees or a path back to the installation.
struct RiderConfig {
    RiderConfig(const Installation& game, std::string_view character);
    const Installation& game;
    std::string character;
    Settings general, player;
    float mass;
};

// HTL binds numeric rider fields by exact name and applies assignments in file order.
float rider_number(const Settings& settings, std::string_view name, float fallback);
float rider_mass(const Settings& player);
float initial_jump_fraction(const Settings& general);
float rider_reference_speed(const Settings& general);

struct RiderSequence {
    std::string filename;
    float break_point = 0;
};
using RiderSequences = std::map<std::string, RiderSequence, std::less<>>;
RiderSequences rider_sequences(const Settings& rig);
} // namespace boarder
