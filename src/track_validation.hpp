#pragma once
#include <string_view>

class QWidget;

namespace boarder {
class CourseProject;
void show_track_validation(QWidget* parent, const CourseProject& project, std::string_view weather);
} // namespace boarder
