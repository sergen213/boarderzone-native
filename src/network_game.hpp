#pragma once
#include "course_view.hpp"
#include "network_session.hpp"

class QScreen;

namespace boarder {
// Enter after poll_lobby() reports loading. One connection spans all rounds.
nlohmann::json run_network_game(const Installation& game, NetworkSession& session, ViewOptions options);
nlohmann::json play_network_session(const Installation& game, NetworkSession& session, const QScreen* screen);
int show_network_menu(const fs::path& destination, int argc, char** argv, bool join_tab);
} // namespace boarder
