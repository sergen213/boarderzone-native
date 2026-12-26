#pragma once

#include <cstddef>

class QWidget;

namespace boarder {
class CourseProject;
struct Setting;

bool can_edit_scene_transform(const Setting& field);
// True only if the accepted value changed the selected property.
bool edit_scene_transform(QWidget* parent, CourseProject& project, std::size_t document,
                          std::size_t record, std::size_t field);
} // namespace boarder
