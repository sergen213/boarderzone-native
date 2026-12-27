#pragma once

#include "bone_math.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace boarder {

// Original SKL indices, shared by time, rotation and translation for this bone.
// Reduce the imported track before transforming any root keys.
std::vector<std::uint32_t> rider_bone_keys(const media::Track& track, std::uint32_t keys_per_bone);

// Each bone has its own reduced clock. The track borrows the clip's SKL bytes;
// the root flag comes from the hierarchy, not the clip.
class RiderChannel {
public:
    RiderChannel(const media::Track& track, std::uint32_t keys_per_bone, bool root);
    // The clip clamps the common time to [0, duration] before sampling.
    bone::Transform sample(float time);

private:
    media::Track track_;
    std::vector<std::uint32_t> retained_;
    bool root_;
    std::size_t first_ = 0;
    float start_ = -1, end_ = -1;
    bone::Transform a_{}, b_{};

    bone::Transform decode_key(const media::Key& key) const;
    void seek(float time);
};
} // namespace boarder
