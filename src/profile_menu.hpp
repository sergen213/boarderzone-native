#pragma once
#include "menu_list.hpp"
#include "club_session.hpp"
#include <memory>
#include <optional>

namespace boarder {
struct NewPlayer;

class ProfileMenu {
public:
    ProfileMenu(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
                const MenuStrings& strings, Discipline discipline, const fs::path& selected,
                CareerRosterCursor* roster_cursor = nullptr);
    const MenuSelectionPage& page() const { return page_; }
    int initial_focus() const;
    QRectF focus_bounds(int index) const;
    int hit(QPointF point) const;
    void hover(int index);
    bool select_row(int index);
    int navigate(int from, int dx, int dy);
    void draw(QPainter& painter, int focus) const;
    enum class Action { update, refocus, create, open, back };
    std::unique_ptr<ClubSession> open(QWidget* parent);
    fs::path selected_path() const;
    void reload();
    Action choose(QWidget* parent, int index);
    const std::vector<std::string>& names() const { return names_; }
    void create(const NewPlayer& player);
    const QString& warning() const { return warning_; }

private:
    const Installation& game_;
    const fs::path& root_;
    MenuFont& font_;
    MenuSprites& sprites_;
    const MenuStrings& strings_;
    Discipline discipline_;
    MenuSelectionPage page_;
    PlayerProfiles profiles_;
    CareerRosterCursor* roster_cursor_;
    std::optional<MenuList> list_;
    int list_index_ = -1;
    QPointF label_offset_;
    enum class Source { native, windows_save, windows_index };
    struct Entry {
        fs::path path;
        Source source;
        int slot;
        std::string indexed_name;
        std::map<std::string, std::string> info;
    };
    std::vector<Entry> entries_;
    std::vector<std::string> names_, labels_;
    QString warning_;
    void load_entries(const fs::path& selected, std::string_view selected_indexed_name = {});
    int button(std::string_view id) const;
    bool enabled(int index) const;
    int row_start() const { return int(page_.controls.size()); }
    bool is_row(int index) const;
};
} // namespace boarder
