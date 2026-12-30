#include "material_audio_editor.hpp"
#include "editor_recovery.hpp"
#include "recovery_codec.hpp"
#include "course_project.hpp"
#include "media_reader.hpp"
#include "overlay_file.hpp"
#include "sound.hpp"
#include "world_config.hpp"

#include <QComboBox>
#include <QDialog>
#include <QGridLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QStringListModel>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
// G 100c3373, 100c351f, 100c36bf, 100c387a. The effect fields are
// registered too, but aren't part of the source bindings (100c3bc0).
constexpr std::array events{"riding", "canting", "jump", "landing"};

std::uint32_t sample_rate(const fs::path& file) {
    const auto bytes = media::media_bytes(file);
    const auto rate = read_au(bytes).rate;
    if (rate > 44100) throw std::runtime_error("Unsupported playback sample rate: " + file.string());
    return rate;
}

QStringList playable_sources(const Installation& game) {
    QStringList sources;
    for (const auto& [key, file] : game.files()) {
        if (!key.ends_with(".au") || key.find_first_of("\"\r\n") != std::string::npos) continue;
        const auto name = QString::fromStdString(key);
        if (name.toStdString() != key) continue; // Must round-trip through a quoted setting.
        try {
            sample_rate(file);
        } catch (const std::runtime_error&) {
            continue; // Never offer a corrupt or unsupported sample as a replacement.
        }
        sources.append(name);
    }
    return sources;
}

struct Field {
    QString value;
    std::uint32_t begin = 0, end = 0;
    bool authored() const { return begin != end; }
};
struct Cue { Field source, volume, frequency; };
struct Material {
    std::string key, bytes;
    QString name, error;
    std::array<Cue, events.size()> cues;
};

const Setting* unique_field(const Settings& fields, const std::string& key) {
    const Setting* found = nullptr;
    for (const auto& field : fields) {
        // Only compare known names. Unrelated setting names need not be valid paths.
        if (!std::ranges::equal(field.name, key, [](char c, char lower) {
                return ('A' <= c && c <= 'Z' ? c + 'a' - 'A' : c) == lower;
            })) continue;
        if (found) throw std::runtime_error("Duplicate material setting: " + key);
        found = &field;
    }
    return found;
}

std::string quoted(const Settings& fields, const std::string& key) {
    unique_field(fields, key);
    auto value = text(fields, key);
    if (value.empty() || value.find_first_of("\"\r\n") != std::string::npos)
        throw std::runtime_error("Invalid quoted value for " + key);
    return value;
}

Field multiplier(const Settings& fields, const std::string& key) {
    const auto* field = unique_field(fields, key);
    if (!field) return {"1"};
    number(fields, key);
    return {QString::fromStdString(field->value), field->begin, field->end};
}

Material parse_material(std::string key, std::string bytes) {
    const auto fields = parse_settings(key, bytes);
    Material material;
    material.key = std::move(key);
    material.bytes = std::move(bytes);
    material.name = QString::fromStdString(quoted(fields, "material_name"));
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto prefix = std::string("sound_") + events[i];
        const auto source = resource_key(quoted(fields, prefix));
        const auto& field = *find_setting(fields, prefix);
        material.cues[i] = {{QString::fromStdString(source), field.begin, field.end},
                            multiplier(fields, prefix + "_volume"), multiplier(fields, prefix + "_frequency")};
        if (unique_field(fields, prefix + "_effect")) number(fields, prefix + "_effect");
    }
    return material;
}

float scalar(const std::string& value, const std::string& label) {
    float result;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(result))
        throw std::runtime_error("Enter one finite number for " + label + " (use a decimal point).");
    return result;
}

class MaterialAudioEditor final : public QDialog {
    const CourseProject& course_;
    EditorRecovery recovery_;
    std::vector<Material> materials_;
    int active_ = -1;
    QComboBox* palette_ = new QComboBox(this);
    QStringListModel* sources_ = new QStringListModel(this);
    struct Row { QComboBox* source; QLineEdit *volume, *frequency; };
    std::array<Row, events.size()> rows_;
    QLabel* status_ = new QLabel(this);
    QPushButton* undo_ = new QPushButton(tr("Undo"), this);
    QPushButton* redo_ = new QPushButton(tr("Redo"), this);
    QPushButton* save_ = new QPushButton(tr("Save to project"), this);

    // Source indices (including -1) are stable until reload. Keep text verbatim:
    // an unfinished multiplier is a valid draft even when it cannot be saved.
    struct Values {
        int source;
        QString volume, frequency;
        bool operator==(const Values&) const = default;
    };
    using Snapshot = std::array<Values, events.size()>;
    std::deque<Snapshot> history_;
    std::size_t cursor_ = 0;
    QLineEdit* typing_ = nullptr;

    Snapshot snapshot() const {
        Snapshot values;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            values[i] = {row.source->currentIndex(), row.volume->text(), row.frequency->text()};
        }
        return values;
    }

    void updateState() {
        if (active_ < 0) return;
        const auto& material = materials_[active_];
        bool dirty = false, missing = false;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            const auto& cue = material.cues[i];
            if (row.source->currentIndex() < 0) missing = true;
            else if (row.source->currentText() != cue.source.value) dirty = true;
            if (row.volume->text() != cue.volume.value || row.frequency->text() != cue.frequency.value) dirty = true;
        }
        setWindowModified(dirty);
        undo_->setEnabled(cursor_ != 0);
        redo_->setEnabled(cursor_ + 1 < history_.size());
        save_->setEnabled(dirty && !missing);
        status_->setText(!material.error.isEmpty() ? material.error :
                         missing ? tr("Choose a playable AU for each unavailable source before saving.") :
                         dirty ? tr("Unsaved surface sounds") : tr("No unsaved edits"));
    }

    void syncDraft() {
        updateState();
        const auto& current = materials_[active_];
        recovery_.sync(isWindowModified(), current.key, [&] {
            // Save the controls, including unfinished numbers. Save to
            // project still validates every sample, rate and multiplier.
            std::string data;
            recovery::put_number(data, recovery::checksum(current.bytes));
            for (const auto& row : rows_) {
                recovery::put_text(data, row.source->currentText().toStdString());
                recovery::put_text(data, row.volume->text().toStdString());
                recovery::put_text(data, row.frequency->text().toStdString());
            }
            return data;
        });
    }

    void changed(QLineEdit* edit = nullptr) {
        if (active_ < 0) return;
        auto next = snapshot();
        history_.resize(cursor_ + 1);
        if (edit && edit == typing_) history_.pop_back();
        typing_ = nullptr;
        if (history_.back() != next) {
            history_.push_back(std::move(next));
            if (history_.size() > 257) history_.pop_front(); // Current state plus 256 undo steps.
            typing_ = edit;
        }
        cursor_ = history_.size() - 1;
        syncDraft();
    }

    void replay(std::size_t index) {
        typing_ = nullptr;
        cursor_ = index;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            const auto& values = history_[cursor_][i];
            if (row.source->currentIndex() != values.source) {
                const QSignalBlocker guard(row.source);
                row.source->setCurrentIndex(values.source);
                row.source->setToolTip(row.source->currentText());
            }
            const auto fill = [](QLineEdit* edit, const QString& text) {
                if (edit->text() == text) return;
                const QSignalBlocker guard(edit);
                edit->setText(text);
            };
            fill(row.volume, values.volume);
            fill(row.frequency, values.frequency);
        }
        syncDraft();
    }

    // A focused line edit would otherwise undo its own text out of order.
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            const bool redo = key->matches(QKeySequence::Redo) ||
                              key->keyCombination() == (Qt::CTRL | Qt::Key_Y) ||
                              key->keyCombination() == (Qt::CTRL | Qt::SHIFT | Qt::Key_Z);
            if (redo || key->matches(QKeySequence::Undo)) {
                event->accept();
                if (event->type() == QEvent::KeyPress) (redo ? redo_ : undo_)->click();
                return true;
            }
        }
        return QDialog::eventFilter(watched, event);
    }

    void restore(std::string_view key, std::string_view data) {
        const auto found = std::ranges::find(materials_, key, &Material::key);
        if (found == materials_.end() || !found->error.isEmpty() ||
            recovery::take_number(data) != recovery::checksum(found->bytes))
            throw std::runtime_error("The recovered surface sound configuration has changed");
        const int index = int(found - materials_.begin());
        select(index);
        active_ = -1;
        for (auto& row : rows_) {
            const auto source = recovery::take_text(data);
            if (!source.empty()) {
                const int choice = row.source->findText(QString::fromStdString(std::string(source)));
                if (choice < 0) throw std::runtime_error("Recovered AU sample is unavailable: " + std::string(source));
                row.source->setCurrentIndex(choice);
            }
            for (auto* edit : {row.volume, row.frequency}) {
                const auto text = recovery::take_text(data);
                const auto value = QString::fromStdString(std::string(text));
                recovery::check_recovery(value.toStdString() == text && value.size() <= edit->maxLength() &&
                                         (edit->isEnabled() || value == edit->text()));
                edit->setText(value);
            }
        }
        recovery::check_recovery(data.empty());
        active_ = index;
        // The recovery slot still owns this draft; don't publish it again on open.
        history_.push_back(snapshot());
        cursor_ = 1;
        updateState();
        recovery::check_recovery(isWindowModified());
    }

    void select(int index) {
        active_ = -1; // Ignore intermediate changes while filling the four rows.
        const QSignalBlocker guard(palette_);
        palette_->setCurrentIndex(index);
        palette_->setToolTip(palette_->currentText());
        const auto& material = materials_[index];
        const auto fill = [](QLineEdit* edit, const Field& field) {
            edit->setText(field.value);
            edit->setEnabled(field.authored());
            edit->setToolTip(field.authored() ? QString{} : tr("Not specified in this material; the game uses 1."));
        };
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            const auto& cue = material.cues[i];
            row.source->setEnabled(material.error.isEmpty());
            row.source->setPlaceholderText(tr("Unavailable: %1").arg(cue.source.value));
            row.source->setCurrentIndex(row.source->findText(cue.source.value));
            fill(row.volume, cue.volume);
            fill(row.frequency, cue.frequency);
        }
        active_ = index;
        typing_ = nullptr;
        history_.clear();
        history_.push_back(snapshot());
        cursor_ = 0;
        updateState();
    }

    void reload(bool replace_edits) {
        if (replace_edits && !confirm_discard()) return;
        const auto game = course_.current_installation();
        std::vector<Material> loaded;
        int selected = 0;
        for (const auto& key : material_audio_files(course_, game)) {
            if (active_ >= 0 && materials_[active_].key == key) selected = int(loaded.size());
            try {
                loaded.push_back(parse_material(key, media::media_bytes(game.require(key))));
            } catch (const std::runtime_error& error) {
                // Some stock lists refer to absent materials. Keep the other entries editable.
                auto& unavailable = loaded.emplace_back();
                unavailable.key = key;
                unavailable.name = tr("Unavailable");
                unavailable.error = QString::fromUtf8(error.what());
            }
        }
        if (loaded.empty()) throw std::runtime_error("This course has no ground materials.");
        const auto sources = playable_sources(game);
        if (replace_edits && !recovery_.discard()) return;
        active_ = -1;
        const QSignalBlocker guard(palette_);
        materials_ = std::move(loaded);
        palette_->clear();
        for (const auto& material : materials_)
            palette_->addItem(material.name + "   ·   " + QString::fromStdString(material.key));
        sources_->setStringList(sources);
        select(selected);
    }

    Material replacement(const Material& material) const {
        struct Change { std::uint32_t begin, end; std::string value; };
        std::vector<Change> changes;
        const auto game = course_.current_installation(); // An AU may have changed since the last scan.
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            const auto& cue = material.cues[i];
            const auto source = row.source->currentText().toStdString();
            const auto volume = row.volume->text().toStdString();
            const auto frequency = row.frequency->text().toStdString();
            const std::string event = events[i];
            if (scalar(volume, event + " volume") < 0) throw std::runtime_error("Negative volume for " + event);
            const double rate = sample_rate(game.require(source)) * double(scalar(frequency, event + " frequency"));
            if (!(rate >= 1 && rate <= std::numeric_limits<int>::max()))
                throw std::runtime_error("Invalid playback rate for " + event);
            if (row.source->currentText() != cue.source.value)
                changes.push_back({cue.source.begin, cue.source.end, '"' + source + '"'});
            if (row.volume->text() != cue.volume.value)
                changes.push_back({cue.volume.begin, cue.volume.end, volume});
            if (row.frequency->text() != cue.frequency.value)
                changes.push_back({cue.frequency.begin, cue.frequency.end, frequency});
        }
        // Source order is arbitrary. Work backwards so the parser's byte ranges
        // stay valid and every comment, unknown field and untouched spelling survives.
        std::ranges::sort(changes, std::greater{}, &Change::begin);
        auto bytes = material.bytes;
        for (const auto& change : changes) bytes.replace(change.begin, change.end - change.begin, change.value);
        return parse_material(material.key, std::move(bytes));
    }

    void showError(const QString& title, const std::exception& error) {
        QMessageBox message(QMessageBox::Warning, title, QString::fromUtf8(error.what()), QMessageBox::Ok, this);
        message.setTextFormat(Qt::PlainText);
        message.exec();
    }
    void save() {
        try {
            auto& current = materials_[active_];
            QMessageBox warning(QMessageBox::Warning, tr("Shared surface sounds"),
                tr("Saving changes %1 on every track that uses this material while the project is active.").arg(current.name),
                QMessageBox::Save | QMessageBox::Cancel, this);
            warning.setObjectName("materialAudioSharedPrompt");
            warning.setTextFormat(Qt::PlainText);
            warning.setDefaultButton(QMessageBox::Cancel);
            if (warning.exec() != QMessageBox::Save) return;
            auto next = replacement(current);
            save_material_audio(course_, current.key, current.bytes, next.bytes);
            current = std::move(next);
            select(active_);
            recovery_.discard();
            status_->setText(tr("Saved to project"));
        } catch (const std::exception& error) {
            showError(tr("Cannot save surface sounds"), error);
        }
    }
    bool confirm_discard() {
        if (!isWindowModified()) return true;
        QMessageBox prompt(QMessageBox::Question, tr("Unsaved surface sounds"), tr("Discard unsaved sound edits?"),
                           QMessageBox::Discard | QMessageBox::Cancel, this);
        prompt.setObjectName("materialAudioDiscardPrompt");
        prompt.setDefaultButton(QMessageBox::Cancel);
        return prompt.exec() == QMessageBox::Discard;
    }
    bool discard() {
        return confirm_discard() && recovery_.discard();
    }
    void reject() override {
        if (discard()) QDialog::reject();
    }
public:
    void edit() {
        if (recovery_.open([&](std::string_view key, std::string_view data) { restore(key, data); })) exec();
    }
    MaterialAudioEditor(QWidget* parent, const CourseProject& course)
        : QDialog(parent), course_(course), recovery_(parent, course, StudioAsset::sound) {
        setObjectName("materialAudioEditor");
        installEventFilter(this);
        setWindowTitle(tr("Surface sounds[*] — Boarder Zone Studio"));
        auto* layout = new QVBoxLayout(this);
        auto* shared = new QLabel(tr("Edits affect every track sharing this material while this project is active."), this);
        shared->setWordWrap(true);
        layout->addWidget(shared);
        palette_->setObjectName("materialAudioPalette");
        palette_->installEventFilter(this);
        palette_->setAccessibleName(tr("Ground material"));
        palette_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        layout->addWidget(palette_);
        connect(palette_, &QComboBox::currentIndexChanged, this, [this](int index) {
            const QSignalBlocker guard(palette_);
            palette_->setCurrentIndex(active_);
            if (discard()) select(index);
        });
        auto* grid = new QGridLayout;
        layout->addLayout(grid);
        grid->setColumnStretch(1, 1);
        grid->addWidget(new QLabel(tr("Ride event"), this), 0, 0);
        grid->addWidget(new QLabel(tr("Sound source (AU)"), this), 0, 1);
        grid->addWidget(new QLabel(tr("Volume ×"), this), 0, 2);
        grid->addWidget(new QLabel(tr("Frequency ×"), this), 0, 3);
        const std::array labels{tr("Riding"), tr("Canting"), tr("Jump"), tr("Landing")};
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto prefix = QString("materialAudio_") + events[i];
            const int line = int(i) + 1;
            grid->addWidget(new QLabel(labels[i], this), line, 0);
            auto* source = new QComboBox(this);
            source->setObjectName(prefix + "_source");
            source->installEventFilter(this);
            source->setAccessibleName(tr("%1 source").arg(labels[i]));
            source->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            source->setMinimumContentsLength(16);
            source->setModel(sources_);
            connect(source, &QComboBox::currentTextChanged, source, &QWidget::setToolTip);
            connect(source, &QComboBox::currentIndexChanged, this, [this] { changed(); });
            grid->addWidget(source, line, 1);
            const auto input = [&](int column, const QString& suffix, const QString& label) {
                auto* edit = new QLineEdit(this);
                edit->setObjectName(prefix + suffix);
                edit->setAccessibleName(label);
                edit->setMaximumWidth(fontMetrics().horizontalAdvance("0000000000"));
                edit->installEventFilter(this);
                connect(edit, &QLineEdit::textChanged, this, [this, edit] {
                    changed(edit->isModified() ? edit : nullptr);
                });
                connect(edit, &QLineEdit::editingFinished, this, [this] { typing_ = nullptr; });
                grid->addWidget(edit, line, column);
                return edit;
            };
            rows_[i] = {source, input(2, "_volume", tr("%1 volume").arg(labels[i])),
                        input(3, "_frequency", tr("%1 frequency").arg(labels[i]))};
        }
        auto* hint = new QLabel(tr("1 = original sample level or speed. Greyed-out values use the game default."), this);
        hint->setWordWrap(true);
        layout->addWidget(hint);
        layout->addStretch();
        status_->setObjectName("materialAudioStatus");
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        auto* refresh = new QPushButton(tr("Reload"), this);
        refresh->setObjectName("materialAudioReload");
        refresh->setShortcut(QKeySequence::Refresh);
        connect(refresh, &QPushButton::clicked, this, [this] {
            try { reload(true); }
            catch (const std::exception& error) { showError(tr("Cannot reload surface sounds"), error); }
        });
        auto* close = new QPushButton(tr("Close"), this);
        close->setObjectName("materialAudioClose");
        connect(close, &QPushButton::clicked, this, [this] { reject(); });
        undo_->setObjectName("materialAudioUndo");
        redo_->setObjectName("materialAudioRedo");
        connect(undo_, &QPushButton::clicked, this, [this] { replay(cursor_ - 1); });
        connect(redo_, &QPushButton::clicked, this, [this] { replay(cursor_ + 1); });
        save_->setObjectName("materialAudioSave");
        save_->setShortcut(QKeySequence::Save);
        connect(save_, &QPushButton::clicked, this, [this] { save(); });
        for (auto* button : {undo_, redo_, refresh, save_, close}) {
            button->setAutoDefault(false);
            button->installEventFilter(this);
        }
        actions->addWidget(undo_);
        actions->addWidget(redo_);
        actions->addWidget(refresh);
        actions->addStretch();
        actions->addWidget(save_);
        actions->addWidget(close);
        reload(false);
        resize(QSize(810, sizeHint().height()).boundedTo(screen()->availableGeometry().size() * 0.9));
    }
};
} // namespace

void edit_material_audio(QWidget* parent, const CourseProject& course) {
    MaterialAudioEditor(parent, course).edit();
}
} // namespace boarder
