#pragma once
#include "menu_art.hpp"
#include "unlocks.hpp"
#include <QStringList>
#include <memory>
#include <span>

class QKeyEvent;
class QSettings;
namespace boarder {
struct Championship;
struct NetworkOptions;
enum class Discipline;
class MenuModel;
class MenuResults;

struct NewPlayer {
    std::string name, character, board; // UTF-8 name and normalized config keys
    bool goofy;
};

// Action::play hands the host race arguments, a new player or a changed
// loadout. The club equipment page has a single exit, not a cancel button.
class RaceMenu {
public:
    RaceMenu(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
             const MenuStrings& strings, std::string_view action, bool modded,
             std::span<const std::string> profile_names = {});
    RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
             const Championship& profile, Discipline discipline);
    ~RaceMenu();
    const MenuSelectionPage& page() const { return pages_[step_]; }
    bool animated() const;
    int initial_focus() const;
    int hit(QPointF point) const;
    QRectF focus_bounds(int index) const { return items_[index].bounds.united(items_[index].plate_bounds); }
    int navigate(int from, int dx, int dy) const;
    enum class KeyAction { pass, update, typed };
    KeyAction edit(QKeyEvent& event);
    // back returns to the preceding menu; stop cancels the entire sequence.
    enum class Action { update, page, back, play, stop };
    Action choose(int index);
    Action back();
    QStringList arguments() const;
    RaceLoading loading() const;
    void network_choices(NetworkOptions& options) const;
    NewPlayer new_player() const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
private:
    RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
             std::string_view action, const Unlocks& available);
    const Installation& game_;
    MenuFont& font_;
    MenuSprites& sprites_;
    const MenuStrings& strings_;
    const Unlocks unlocks_;
    const Settings offsets_;
    CourseDefaults choices_;
    std::vector<MenuSelectionPage> pages_;
    std::size_t step_ = 0;
    std::string event_, name_;
    fs::path records_;
    bool editing_ = false, name_edited_ = false;
    std::vector<std::string> boards_, reserved_names_;
    std::size_t character_ = 0, board_ = 0;
    mutable double quality_start_ = -1;
    std::unique_ptr<MenuModel> model_;
    std::unique_ptr<MenuResults> results_;
    struct Item {
        bool enabled = true, checked = false;
        int quality = 0;
        float label_scale = 1;
        std::string text;
        MenuSprites normal, down;
        QRectF bounds, plate_bounds;
        QPointF label_offset;
    };
    std::vector<Item> items_;
    bool equipment() const;
    bool network() const;
    void save_choices(QSettings& prefs) const;
    std::string_view forward_id(std::size_t page_index) const;
    void load_page(std::string_view id);
    void load_equipment(const QSettings& prefs, std::string_view rider, std::string_view board);
    std::string course() const;
    std::string player() const;
    void prepare(std::size_t page_index) { prepare(page_index, board_); }
    void prepare(std::size_t page_index, std::size_t board_index);
    void select();
};
} // namespace boarder
