#pragma once

#include "career.hpp"
#include "installation.hpp"

#include <QStringList>
#include <nlohmann/json_fwd.hpp>

class QScreen;
class QWidget;

namespace boarder {
struct ClubEventResult {
    QString message, next_action;
};

QStringList club_event_arguments(const fs::path& folder, QString action, bool goofy, const QScreen* screen);
ClubEventResult finish_club_event(QWidget* parent, Discipline discipline, const nlohmann::json& report);
void show_club_warning(QWidget* parent, const QString& message);
} // namespace boarder
