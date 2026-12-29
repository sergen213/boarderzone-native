#include "detail_settings.hpp"
#include "detail_arguments.hpp"

#include <QSettings>
#include <QString>
#include <stdexcept>

namespace boarder {
namespace {
constexpr auto preset_key = "originalDetail";
constexpr auto draft_key = "originalCustomDetail";

OriginalGraphics read_selection(const QSettings& settings, const char* key) {
    if (!settings.contains(key)) return {};
    try {
        return parse_detail_argument(settings.value(key).toString().toStdString());
    } catch (const std::runtime_error&) {
        // An unreadable preference must not discard the other half of the selection.
        return {};
    }
}
} // namespace

OriginalGraphics read_original_graphics(const QSettings& settings) {
    auto graphics = read_selection(settings, draft_key);
    graphics.preset = read_selection(settings, preset_key).preset;
    return graphics;
}

void save_original_graphics(QSettings& settings, const OriginalGraphics& graphics) {
    OriginalGraphics selection;
    selection.preset = graphics.preset;
    settings.setValue(preset_key, QString::fromStdString(detail_argument(selection)));
    // A preset-only launcher change need not replace the Custom settings.
    // The original menu supplies a new base when it switches to Custom.
    if (graphics.preset == GameDetail::custom || graphics != selection) {
        auto draft = graphics;
        draft.preset = GameDetail::custom;
        settings.setValue(draft_key, QString::fromStdString(detail_argument(draft)));
    }
}
} // namespace boarder
