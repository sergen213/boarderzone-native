#pragma once

#include <cstdint>
#include <vector>

namespace boarder {
namespace media { struct Track; }

// Original SKL indices, shared by time, rotation and translation for this bone.
// Reduce the imported track before transforming any root keys.
std::vector<std::uint32_t> rider_bone_keys(const media::Track& track, std::uint32_t keys_per_bone);
} // namespace boarder
