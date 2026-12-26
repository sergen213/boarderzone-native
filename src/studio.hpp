#pragma once

#include "installation.hpp"

class QWidget;

namespace boarder {
void show_studio(QWidget* parent, const fs::path& root, std::string_view course, const fs::path& project);
} // namespace boarder
