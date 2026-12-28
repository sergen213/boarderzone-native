#pragma once
#include "movement.hpp"
#include "trick_speech.hpp"

#include <string>
#include <vector>

namespace boarder {
class TrickTracker {
public:
    // G 100aa220 clears hit history, not the takeoff lock or published HUD
    // line. Construct a new tracker for a new rider.
    void clear();
    std::span<const TrickHit> hits() const { return hits_; }
    std::string_view caption() const { return caption_; }
    void clear_caption() { caption_.clear(); }

    // Call before the first movement operation each tick. Speech stays in
    // call order, including interruptions, until the next tick or clear().
    void begin_tick(const TrickJudge& judge, int gesture, bool goofy);
    void finish(const TrickJudge& judge, const TrickScore& score);
    std::span<const TrickSpeech> speech() const { return speech_; }

    void takeoff(int side, bool reversed, const RideBasis& rotation, float flip,
                 float forward_speed, glm::vec3 reference);
    // Once per physics tick, including contact. A named gesture counts as
    // a grab even without the physics flag. After landing this ages the hit.
    void air(float clearance, const RideBasis& rotation, bool grabbing, glm::vec3 angular);
    void landing(float alignment);
    void fall();

private:
    struct Flight {
        float seconds = 0, angle = 0;
        unsigned grab_samples = 0;
        int gesture = 0;
        unsigned held = 0, longest = 0;
        TrickDescription description;
        int inversions = 0;
        bool reversed = false, forward = false, negative_flip = false, head_down = false;
    } flight_;
    float landing_age_ = 0; // Negative until the current jump has an accepted landing.
    std::vector<TrickHit> hits_;
    std::string caption_;
    std::vector<TrickSpeech> speech_;
    int gesture_ = 0;
    bool goofy_ = false;
    float max_height_ = 15, height_offset_ = 0, height_max_points_ = 10;
};
} // namespace boarder
