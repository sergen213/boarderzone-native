#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
class CourseProject;
class Installation;
std::vector<std::string> material_audio_files(const CourseProject& course, const Installation& game);
// Stage a same-size change to an existing level grid or AI path. Both byte
// views may contain NULs. A stale original is never replaced.
void save_overlay_file(const CourseProject& course, std::string_view key,
                       std::string_view original, std::string_view replacement);
// Re-encoding a material map may change its size. Only the current course's
// configured map can use this publication path.
void save_material_overlay(const CourseProject& course, std::string_view key,
                           std::string_view original, std::string_view replacement);
void save_material_audio(const CourseProject& course, std::string_view key,
                         std::string_view original, std::string_view replacement);
} // namespace boarder
