#pragma once
#include "menu_art.hpp"
#include "unlocks.hpp"
#include <QStringList>
#include <memory>
#include <optional>
#include <span>

class QKeyEvent;
class QSettings;
class QWidget;
namespace boarder {
struct Championship;
struct NetworkOptions;
struct RaceRules;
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
             std::span<const std::string> profile_names = {}, std::optional<std::string>* saved_text = nullptr,
             const ArtPack& pack = {});
    RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
             const Championship& profile, Discipline discipline, const ArtPack& pack = {});
    ~RaceMenu();
    const MenuSelectionPage& page() const { return pages_[step_]; }
    bool animated() const;
    int initial_focus() const;
    int hit(QPointF point) const;
    QRectF focus_bounds(int index) const { return items_[index].bounds.united(items_[index].plate_bounds); }
    int navigate(int from, int dx, int dy) const;
    bool focused_name_field(int index) const;
    enum class KeyAction { pass, update, typed, typed_and_pass };
    KeyAction edit(QKeyEvent& event, int focus = -1);
    KeyAction edit_controller_focused_name(QWidget* parent, int focus);
    // back returns to the preceding menu; stop cancels the entire sequence.
    enum class Action { update, page, back, play, stop };
    Action choose(int index);
    Action back();
    QStringList arguments() const;
    RaceLoading loading() const;
    void select_network_course(const RaceRules& rules);
    void network_choices(NetworkOptions& options) const;
    NewPlayer new_player() const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
private:
    RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
             std::string_view action, const Unlocks& available, const ArtPack& pack);
    const Installation& game_;
    const ArtPack pack_;
    MenuFont& font_;
    MenuSprites& sprites_;
    const MenuStrings& strings_;
    const Unlocks unlocks_;
    const Settings offsets_;
    CourseDefaults choices_;
    std::vector<MenuSelectionPage> pages_;
    std::size_t step_ = 0;
    std::string event_, name_;
    std::string local_text_;
    std::string* field_text_ = nullptr; // Latin-1 editor buffer, separate from the UTF-8 race name.
    fs::path records_;
    bool editing_ = false, arcade_text_published_ = false, course_only_ = false;
    std::vector<std::string> boards_, reserved_names_;
    std::string unavailable_fitted_board_;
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
    std::string_view forward_id(std::size_t page_index) const;
    void load_page(std::string_view id);
    void load_equipment(const QSettings& prefs, std::string_view rider, std::string_view board);
    std::string course() const;
    std::string player() const;
    KeyAction edit_focused_name(QKeyEvent& event, int focus);
    void publish_focused_name(int focus, bool changed);
    KeyAction publish_profile_name(const QString& candidate);
    void prepare(std::size_t page_index) { prepare(page_index, board_); }
    void prepare(std::size_t page_index, std::size_t board_index);
    void select();
};
} // namespace boarder
