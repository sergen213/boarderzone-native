#pragma once
#include <string_view>

class QWidget;

namespace boarder {
class CourseProject;
class Installation;
void validate_trick_course(const Installation& game, std::string_view course);
void show_track_validation(QWidget* parent, const CourseProject& project, std::string_view weather);
} // namespace boarder
