#pragma once
#include "art_pack.hpp"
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
ArtPack menu_art_pack(const std::vector<fs::path>& overlays, bool skip_art_pack);
void show_original_controls(const fs::path& root, const std::vector<fs::path>& overlays, bool skip_art_pack = false);
void show_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, const fs::path& capture,
                        NetworkRide& ride, MenuRide& race, bool skip_art_pack = false);
} // namespace boarder
