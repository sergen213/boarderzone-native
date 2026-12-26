#pragma once
#include <string_view>

class QWidget;

namespace boarder {
class CourseProject;
// Returns a zero-based scene record, or -1 if the selection did not change.
int browse_course_assets(QWidget* parent, const CourseProject& project, std::string_view weather, int selected);
} // namespace boarder
