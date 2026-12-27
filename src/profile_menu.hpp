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
                const MenuStrings& strings, Discipline discipline);
    const MenuSelectionPage& page() const { return page_; }
    int initial_focus() const;
    QRectF focus_bounds(int index) const;
    int hit(QPointF point) const;
    void hover(int index);
    bool select_row(int index);
    int navigate(int from, int dx, int dy);
    void draw(QPainter& painter, int focus) const;
    enum class Action { update, create, open, back };
    std::unique_ptr<ClubSession> open(QWidget* parent);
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
    std::optional<MenuList> list_;
    int list_index_ = -1, current_ = 0;
    QPointF label_offset_;
    struct Entry {
        fs::path path;
        bool installed;
        std::map<std::string, std::string> info;
    };
    std::vector<Entry> entries_;
    std::vector<std::string> names_, labels_;
    QString warning_;
    void load_entries(const fs::path& selected);
    void select(int index);
    int button(std::string_view id) const;
    bool enabled(int index) const;
    int row_start() const { return int(page_.controls.size()); }
    bool is_row(int index) const { return index >= row_start() || index == list_index_; }
};
} // namespace boarder
