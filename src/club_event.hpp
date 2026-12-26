#pragma once

#include "career.hpp"
#include "installation.hpp"

#include <QByteArray>
#include <QStringList>

class QWidget;

namespace boarder {
struct ClubEventResult {
    QString message, next_action;
};

QStringList club_event_arguments(const fs::path& folder, QString action, bool goofy);
ClubEventResult finish_club_event(QWidget* parent, const Installation& game, Discipline discipline,
                                  const QByteArray& output);
void show_club_warning(QWidget* parent, const QString& message);
} // namespace boarder
