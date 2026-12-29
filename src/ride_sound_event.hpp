#pragma once
#include <cstddef>
#include <glm/vec3.hpp>
#include <string_view>

namespace boarder {
// Counter precision affects cooldowns and therefore the shared race draw.
enum class SpeechClock { steady, reference };

// The file key borrows from the course or the rider. No key means no sound.
struct RideSoundEvent {
    std::string_view file;
    float volume = 1, rate = 1;
    std::size_t source = 0; // Placed scenery index, not the shared clip ID.
    glm::vec3 position{}; // A scenery emitter stays at the placement origin.
};
} // namespace boarder
