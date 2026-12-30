#pragma once
#include "installation.hpp"
#include <QStringList>
#include <nlohmann/json_fwd.hpp>

class QDialog;
class QScreen;
namespace boarder {
void size_menu_window(QDialog& menu, int size_percent = 100);
class NetworkSession;
using NetworkRide = nlohmann::json(const Installation&, NetworkSession&, const QScreen*);
using MenuRide = nlohmann::json(const QStringList&);
void show_original_controls(const fs::path& root, const std::vector<fs::path>& overlays);
void show_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, const fs::path& capture,
                        NetworkRide& ride, MenuRide& race);
} // namespace boarder
