#pragma once
#include <QEvent>
#include <QString>
#include <optional>
#include <string_view>

class QWidget;

namespace boarder {
// UIT's name field mask (both editions, 10032aec), stored as Latin-1.
inline constexpr std::string_view authored_name_chars = "0123456789-abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                        "\xe5\xe4\xf6\xc5\xc4\xd6., ";

// Only player-name fields opt in. A custom menu accepts the request when
// its name row has focus; native QLineEdits use the property instead.
inline constexpr auto controller_name_property = "controllerPlayerName";
QEvent::Type controller_name_request();
std::optional<QString> edit_controller_name(QWidget* parent, const QString& initial, int limit);
} // namespace boarder
