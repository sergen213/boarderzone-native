#pragma once

#include <string>
#include <string_view>

namespace boarder {
class CourseProject;

enum class StudioAsset { terrain, materials, route, sound };

// One outstanding edit per modal tool and course. No recovery key is ever
// used as an output path. Editors resolve it against the current asset list.
class AssetRecovery {
public:
    AssetRecovery(const CourseProject& course, StudioAsset asset);
    bool pending() const { return !bytes_.empty(); }
    std::string_view key() const;
    std::string_view data() const;
    void accept();
    void store(std::string_view key, std::string_view payload);
    void discard();
private:
    const CourseProject& course_;
    std::string name_, header_, bytes_;
    bool owned_ = false;
};
} // namespace boarder
