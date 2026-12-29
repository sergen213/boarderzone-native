#include "controller_name.hpp"

#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QTextBoundaryFinder>
#include <QVBoxLayout>
#include <array>
#include <utility>

namespace boarder {
namespace {
constexpr std::array character_rows{
    std::string_view("ABCDEFGHIJ"), std::string_view("KLMNOPQRST"),
    std::string_view("UVWXYZ\xc5\xc4\xd6-"), std::string_view("0123456789"),
};
constexpr int columns = 10;
constexpr int action_row = static_cast<int>(character_rows.size());
constexpr int space_column = 2;
constexpr int done_column = 7;
constexpr int default_line_edit_limit = 32'767;

bool authored(QChar ch) {
    return ch.unicode() <= 0xff && authored_name_chars.contains(ch.toLatin1());
}

class NameEditor final : public QDialog {
public:
    NameEditor(QWidget* parent, const QString& initial, int limit)
        : QDialog(parent), name_(initial), limit_(limit) {
        setObjectName(QStringLiteral("controllerNameEditor"));
        setWindowTitle(QStringLiteral("Player Name"));
        setFocusPolicy(Qt::StrongFocus);
        setLayoutDirection(Qt::LeftToRight);
        setStyleSheet(QStringLiteral(R"(
            QDialog#controllerNameEditor { background: #0b1c31; }
            QLabel { color: #e7f2fd; }
            QLabel#nameTitle { color: white; font-size: 23px; font-weight: 800; font-style: italic; }
            QLabel#nameCount { color: #ffd16a; font-size: 14px; font-weight: 700; }
            QLabel#controllerNameDraft {
                background: #061424; border: 1px solid #5a7597; border-radius: 4px;
                padding: 5px 10px; font-size: 20px; font-weight: 600;
            }
            QPushButton {
                background: #233f5e; border: 1px solid #597594; border-radius: 4px;
                color: #f1f7ff; padding: 4px 6px; font-size: 16px; font-weight: 700;
            }
            QPushButton#nameCommand { font-size: 12px; }
            QPushButton:hover { background: #345476; }
            QPushButton:checked, QPushButton:pressed {
                background: #ffd16a; border-color: #fff0c4; color: #171000;
            }
        )"));

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(8);
        auto* heading = new QHBoxLayout;
        auto* title = new QLabel(QStringLiteral("PLAYER NAME"), this);
        title->setObjectName(QStringLiteral("nameTitle"));
        count_ = new QLabel(this);
        count_->setObjectName(QStringLiteral("nameCount"));
        heading->addWidget(title, 1);
        heading->addWidget(count_);
        layout->addLayout(heading);

        draft_ = new QLabel(this);
        draft_->setObjectName(QStringLiteral("controllerNameDraft"));
        draft_->setTextFormat(Qt::PlainText);
        draft_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        draft_->setMinimumHeight(38);
        layout->addWidget(draft_);
        update_draft();

        auto* grid = new QGridLayout;
        grid->setSpacing(5);
        for (int col = 0; col < columns; ++col) grid->setColumnStretch(col, 1);
        for (int row = 0; row <= action_row; ++row) grid->setRowStretch(row, 1);
        const auto add_key = [&](int row, int col, int span, const QString& label) {
            auto* key = make_button(label);
            key->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            key->setMinimumHeight(32);
            key->setCheckable(true);
            key->setAutoExclusive(true);
            grid->addWidget(key, row, col, 1, span);
            for (int i = col; i < col + span; ++i) keys_[row][i] = key;
            connect(key, &QPushButton::clicked, this, [this, row, col] {
                row_ = row;
                column_ = col;
                activate();
            });
        };
        for (int row = 0; row < action_row; ++row) {
            for (int col = 0; col < columns; ++col)
                add_key(row, col, 1, QString(QLatin1Char(character_rows[row][col])));
        }
        add_key(action_row, 0, 1, QStringLiteral("."));
        add_key(action_row, 1, 1, QStringLiteral(","));
        add_key(action_row, space_column, done_column - space_column, QStringLiteral("Space"));
        add_key(action_row, done_column, columns - done_column, QStringLiteral("Done"));
        selected()->setChecked(true);
        layout->addLayout(grid, 1);

        auto* footer = new QHBoxLayout;
        footer->setSpacing(5);
        const auto add_command = [&](const QString& label, auto action) {
            auto* button = make_button(label);
            button->setObjectName(QStringLiteral("nameCommand"));
            footer->addWidget(button, 1);
            connect(button, &QPushButton::clicked, this, action);
            return button;
        };
        add_command(QStringLiteral("A  Type"), &NameEditor::activate);
        add_command(QStringLiteral("B  Cancel"), &NameEditor::reject);
        case_button_ = add_command(QStringLiteral("X  Lowercase"), &NameEditor::toggle_case);
        add_command(QStringLiteral("Y  Delete"), &NameEditor::erase_last);
        add_command(QStringLiteral("LB  Clear"), &NameEditor::clear_name);
        add_command(QStringLiteral("RB  Apply"), &NameEditor::accept);
        layout->addLayout(footer);

        resize(544, 344);
        setFocus();
    }

    QString take_name() { return std::move(name_); }

protected:
    bool event(QEvent* event) override {
        // QWidget normally reserves Tab and Backtab for focus traversal.
        if (event->type() != QEvent::KeyPress) return QDialog::event(event);
        const auto& key = *static_cast<QKeyEvent*>(event);
        switch (key.key()) {
        case Qt::Key_Left: move_column(-1); break;
        case Qt::Key_Right: move_column(1); break;
        case Qt::Key_Up: move_row(-1); break;
        case Qt::Key_Down: move_row(1); break;
        case Qt::Key_Return:
        case Qt::Key_Enter: activate(); break;
        case Qt::Key_Escape: reject(); break;
        case Qt::Key_Space: toggle_case(); break;
        case Qt::Key_Backspace: erase_last(); break;
        case Qt::Key_Backtab:
        case Qt::Key_PageUp: clear_name(); break;
        case Qt::Key_Tab:
            if (key.modifiers().testFlag(Qt::ShiftModifier)) clear_name();
            else accept();
            break;
        default: {
            if (key.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
                return QDialog::event(event);
            const auto text = key.text();
            if (text.size() != 1 || !authored(text.front())) return QDialog::event(event);
            append(text.front());
            break;
        }
        }
        event->accept();
        return true;
    }

private:
    QPushButton* make_button(const QString& label) {
        auto* button = new QPushButton(label, this);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoDefault(false);
        return button;
    }

    QPushButton* selected() const { return keys_[row_][column_]; }

    void move_column(int delta) {
        const auto* previous = selected();
        do {
            column_ = (column_ + delta + columns) % columns;
        } while (selected() == previous);
        selected()->setChecked(true);
    }

    void move_row(int delta) {
        constexpr int rows = action_row + 1;
        row_ = (row_ + delta + rows) % rows;
        selected()->setChecked(true);
    }

    void activate() {
        if (row_ == action_row && column_ >= done_column) accept();
        else if (row_ == action_row && column_ >= space_column) append(QLatin1Char(' '));
        else append(selected()->text().front());
    }

    void toggle_case() {
        uppercase_ = !uppercase_;
        for (int row = 0; row < action_row - 1; ++row) {
            for (int col = 0; col < columns; ++col) {
                const QChar ch = QLatin1Char(character_rows[row][col]);
                keys_[row][col]->setText(QString(uppercase_ ? ch : ch.toLower()));
            }
        }
        case_button_->setText(uppercase_ ? QStringLiteral("X  Lowercase") : QStringLiteral("X  Uppercase"));
    }

    void append(QChar ch) {
        if (name_.size() >= limit_ || !authored(ch)) return;
        name_.append(ch);
        update_draft();
    }

    void erase_last() {
        if (name_.isEmpty()) return;
        QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, name_);
        boundary.toEnd();
        name_.truncate(boundary.toPreviousBoundary());
        update_draft();
    }

    void clear_name() {
        name_.clear();
        update_draft();
    }

    void update_draft() {
        draft_->setText(name_);
        count_->setText(limit_ == default_line_edit_limit
            ? QStringLiteral("Length: %1").arg(name_.size())
            : QStringLiteral("%1 / %2").arg(name_.size()).arg(limit_));
    }

    QString name_;
    const int limit_;
    std::array<std::array<QPushButton*, columns>, action_row + 1> keys_{};
    QLabel* draft_ = nullptr;
    QLabel* count_ = nullptr;
    QPushButton* case_button_ = nullptr;
    int row_ = 0;
    int column_ = 0;
    bool uppercase_ = true;
};
} // namespace

std::optional<QString> edit_controller_name(QWidget* parent, const QString& initial, int limit) {
    NameEditor editor(parent, initial, limit);
    if (editor.exec() != QDialog::Accepted) return std::nullopt;
    return editor.take_name();
}
} // namespace boarder
