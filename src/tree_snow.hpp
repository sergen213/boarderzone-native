#pragma once

#include <memory>

namespace hr::render { class IRenderer; }

namespace boarder {
struct CourseScene;
struct CourseSource;
struct TreeImpact;
class LiveRide;

class TreeSnow {
public:
    TreeSnow();
    ~TreeSnow();
    TreeSnow(const TreeSnow&) = delete;
    TreeSnow& operator=(const TreeSnow&) = delete;

    void load(const CourseSource& source, const CourseScene& scene, float wind);
    void reset();
    // Advance once after the real 100 Hz live update, even while no tree is hit.
    void step(const LiveRide& ride);
    void step(const TreeImpact* impact);
    unsigned draw(hr::render::IRenderer& renderer);

private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
