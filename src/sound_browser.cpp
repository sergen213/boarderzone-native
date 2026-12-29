#include "sound_browser.hpp"
#include "launcher_workspace.hpp"

#include "sound.hpp"
#include "music_session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <array>
#include <exception>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
enum class Collection { all, effects, menu, board, voices, announcer, riders, music, tracks, halfpipe, custom };

bool includes(Collection collection, const SoundEntry& entry) {
    const auto announcer = entry.key.starts_with("data/snd/announcer/");
    switch (collection) {
    case Collection::all:
    case Collection::custom: return true;
    case Collection::effects: return entry.group == SoundGroup::effects;
    case Collection::menu: return entry.key.starts_with("data/main_menu/sounds/");
    case Collection::board: return entry.key.starts_with("data/snd/board_sounds/");
    case Collection::voices: return entry.group == SoundGroup::voices;
    case Collection::announcer: return announcer;
    case Collection::riders: return entry.group == SoundGroup::voices && !announcer;
    case Collection::music: return entry.group == SoundGroup::music;
    case Collection::tracks: return entry.tracks;
    case Collection::halfpipe: return entry.halfpipe;
    }
    return false;
}

QString display_name(const SoundEntry& entry) {
    auto key = QString::fromUtf8(entry.key.data(), static_cast<qsizetype>(entry.key.size()));
    if (entry.label.empty()) return key;
    return QString::fromStdString(entry.label) + "   ·   " + key;
}

class SoundBrowser final : public QDialog {
public:
    SoundBrowser(QWidget* parent, const Installation& game)
        : QDialog(parent), game_(game), catalog_(sound_catalog(game)) {
        setWindowTitle("Sounds and music");
        resize(720, 640);
        auto* layout = tool_.layout();
        tool_.load(game_);
        auto* output = new QHBoxLayout;
        output->addWidget(new QLabel("Audio output:"));
        output_->setAccessibleName("Audio output");
        output->addWidget(output_, 1);
        auto* rescan = new QPushButton("Refresh outputs");
        rescan->setAutoDefault(false);
        output->addWidget(rescan);
        layout->addLayout(output);
        output_status_->setTextFormat(Qt::PlainText);
        output_status_->setWordWrap(true);
        layout->addWidget(output_status_);
        connect(output_, &QComboBox::activated, this, &SoundBrowser::choose_output);
        connect(rescan, &QPushButton::clicked, this, &SoundBrowser::refresh_outputs);
        refresh_outputs();
        auto* source = new QHBoxLayout;
        source->addWidget(new QLabel("Ride music:"));
        source_path_->setReadOnly(true);
        source_path_->setAccessibleName("Ride music source");
        source_path_->setPlaceholderText("Original soundtrack");
        source->addWidget(source_path_, 1);
        auto* choose_folder = new QPushButton("Choose folder…");
        auto* choose_cue = new QPushButton("Choose CUE…");
        choose_folder->setAutoDefault(false);
        choose_cue->setAutoDefault(false);
        choose_cue->setToolTip("Play audio tracks from a CUE and its sibling BIN files without copying them.");
        restore_->setAutoDefault(false);
        source->addWidget(choose_folder);
        source->addWidget(choose_cue);
        source->addWidget(restore_);
        layout->addLayout(source);
        source_status_->setTextFormat(Qt::PlainText);
        source_status_->setWordWrap(true);
        layout->addWidget(source_status_);
        connect(choose_folder, &QPushButton::clicked, this, [this] {
            choose_source(QFileDialog::getExistingDirectory(this, "Choose ride music folder", source_directory()),
                          "Cannot use music folder");
        });
        connect(choose_cue, &QPushButton::clicked, this, [this] {
            choose_source(QFileDialog::getOpenFileName(this, "Choose ride music CUE", source_directory(),
                                                      "CUE sheets (*.cue *.CUE)"), "Cannot use music CUE");
        });
        connect(restore_, &QPushButton::clicked, this, &SoundBrowser::restore_originals);
        auto* filters = new QHBoxLayout;
        collection_->setAccessibleName("Sound collection");
        collection_->addItems({"All audio", "Effects", "Menu sounds", "Board sounds", "Voices",
                               "Announcer", "Riders", "Music", "Tracks playlist", "Halfpipe playlist",
                               "Custom ride music"});
        filters->addWidget(collection_);
        search_->setAccessibleName("Find audio");
        search_->setPlaceholderText("Find a filename, rider, song or speech rule");
        search_->setClearButtonEnabled(true);
        filters->addWidget(search_, 1);
        filters->addWidget(count_);
        layout->addLayout(filters);
        list_->setAccessibleName("Audio files");
        layout->addWidget(list_, 1);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        layout->addWidget(status_);

        auto* controls = new QHBoxLayout;
        play_->setAutoDefault(false);
        stop_->setAutoDefault(false);
        controls->addWidget(play_);
        controls->addWidget(stop_);
        controls->addWidget(loop_);
        controls->addWidget(advance_);
        controls->addStretch();
        layout->addLayout(controls);
        auto* volumes = new QGridLayout;
        add_volume(volumes, SoundGroup::effects, "Effects", "sound/effects");
        add_volume(volumes, SoundGroup::voices, "Voices", "sound/voices");
        add_volume(volumes, SoundGroup::music, "Music", "sound/music");
        layout->addLayout(volumes);
        auto* spatial = new QCheckBox("Spatial stereo during rides");
        spatial->setChecked(settings_.value(spatial_audio_key, true).toBool());
        spatial->setToolTip("Hear nearby riders with distance, pan and pitch changes. Turn off for your rider only. Applies on the next ride.");
        connect(spatial, &QCheckBox::toggled, this, [this](bool enabled) {
            settings_.setValue(spatial_audio_key, enabled);
        });
        layout->addWidget(spatial);
        auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
        layout->addWidget(close);
        connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(collection_, &QComboBox::currentIndexChanged, this, &SoundBrowser::refresh);
        connect(search_, &QLineEdit::textChanged, this, &SoundBrowser::refresh);
        connect(list_, &QListWidget::currentRowChanged, this, &SoundBrowser::selection_changed);
        connect(play_, &QPushButton::clicked, this, &SoundBrowser::play);
        connect(stop_, &QPushButton::clicked, this, &SoundBrowser::stop);
        connect(&timer_, &QTimer::timeout, this, &SoundBrowser::feed);
        const auto saved = settings_.value(ride_music_directory_key).toString();
        restore_->setEnabled(!saved.isEmpty());
        source_path_->setText(saved);
        if (!saved.isEmpty()) {
            try {
                load_source(saved);
                return;
            } catch (const std::runtime_error& error) {
                source_status_->setText("Using original ride music. " + QString::fromUtf8(error.what()));
            }
        } else {
            show_original_source();
        }
        refresh();
    }

private:
    void show_output_status(QString message = {}) {
        if (message.isEmpty())
            message = "Applies to menus and rides. Changing or refreshing the output restarts a playing preview.";
        if (output_save_failed_) message += " Could not save the output choice for future sessions.";
        output_status_->setText(message);
    }

    void refresh_outputs() {
        const bool replay = playback_.has_value();
        if (replay) stop();
        output_->clear();
        output_->addItem("System default", QString{});
        const auto preferred = QString::fromStdString(audio_output());
        QString warning;
        try {
            for (const auto& name : audio_outputs()) {
                const auto label = QString::fromStdString(name);
                output_->addItem(label, label);
            }
        } catch (const std::runtime_error& error) {
            warning = QString::fromUtf8(error.what());
        }
        if (!preferred.isEmpty()) {
            int index = output_->findData(preferred);
            if (index < 0) {
                index = output_->count();
                output_->addItem(preferred + " (unavailable)", preferred);
                if (!warning.isEmpty()) warning += ' ';
                warning += "Selected output unavailable. Playback will try the system default. Refresh to reconnect.";
            }
            output_->setCurrentIndex(index);
        }
        show_output_status(warning);
        if (replay) play();
    }

    void choose_output(int index) {
        const auto name = output_->itemData(index).toString();
        set_audio_output(name.toStdString());
        if (name.isEmpty()) settings_.remove(audio_output_key);
        else settings_.setValue(audio_output_key, name);
        settings_.sync();
        output_save_failed_ = settings_.status() != QSettings::NoError;
        refresh_outputs();
    }

    void show_original_source() {
        source_status_->setText("Choose a folder with stereo ADP or 8- or 16-bit PCM WAV files, or a CUE with "
                                "its audio BIN files beside it. Menu music stays original.");
    }

    QString source_directory() const {
        const fs::path path(source_path_->text().toStdString());
        std::error_code error;
        return fs::is_directory(path, error) ? source_path_->text() : QString::fromStdString(path.parent_path().string());
    }

    void select_collection(Collection collection) {
        search_->clear();
        const auto index = static_cast<int>(collection);
        if (collection_->currentIndex() == index) refresh();
        else collection_->setCurrentIndex(index);
    }

    void load_source(const QString& path) {
        MusicDirectory music(path.toStdString());
        stop();
        custom_ = std::move(music);
        custom_songs_ = custom_->playlist();
        source_path_->setText(path);
        restore_->setEnabled(true);
        const bool from_disc = !custom_songs_.empty() && custom_songs_.front().cd_audio.size;
        auto summary = QString(from_disc ? "CD audio tracks: %1 (played directly from the BIN)."
                                         : "Custom songs: %1.").arg(custom_songs_.size());
        summary += " For downhill and halfpipe. Menu music stays original.";
        if (custom_->skipped()) summary += QString(" Skipped %1 invalid files.").arg(custom_->skipped());
        source_status_->setText(summary);
        select_collection(Collection::custom);
    }

    void save_source() {
        if (custom_) settings_.setValue(ride_music_directory_key, source_path_->text());
        else settings_.remove(ride_music_directory_key);
        settings_.sync();
        if (settings_.status() != QSettings::NoError)
            source_status_->setText(source_status_->text() +
                " Could not save the music choice. Future rides may use the previous setting.");
    }

    void choose_source(const QString& path, const QString& error_title) {
        if (path.isEmpty()) return;
        try {
            load_source(path);
            save_source();
        } catch (const std::runtime_error& error) {
            QMessageBox message(QMessageBox::Warning, error_title, {}, QMessageBox::Close, this);
            message.setTextFormat(Qt::PlainText);
            message.setText(QString::fromUtf8(error.what()));
            message.exec();
        }
    }

    void restore_originals() {
        stop();
        custom_songs_.clear();
        custom_.reset();
        source_path_->clear();
        restore_->setEnabled(false);
        show_original_source();
        save_source();
        select_collection(Collection::music);
    }

    bool browsing_custom() const {
        return collection_->currentIndex() == static_cast<int>(Collection::custom);
    }

    const std::vector<SoundEntry>& entries() const {
        return browsing_custom() ? custom_songs_ : catalog_;
    }
    void add_volume(QGridLayout* layout, SoundGroup group, const QString& name, const QString& key) {
        const int row = static_cast<int>(group);
        auto* slider = volume_[row] = new QSlider(Qt::Horizontal);
        slider->setRange(0, 100);
        slider->setAccessibleName(name + " volume");
        slider->setValue(settings_.value(key, group == SoundGroup::music ? default_music_percent : 50).toInt());
        auto* value = new QLabel(QString::number(slider->value()) + "%");
        layout->addWidget(new QLabel(name), row, 0);
        layout->addWidget(slider, row, 1);
        layout->addWidget(value, row, 2);
        connect(slider, &QSlider::valueChanged, this, [this, value, key](int level) {
            settings_.setValue(key, level);
            value->setText(QString::number(level) + "%");
        });
    }

    void refresh() {
        stop();
        list_->clear();
        const auto collection = static_cast<Collection>(collection_->currentIndex());
        const auto filter = search_->text().trimmed();
        advance_->setEnabled(collection == Collection::music || collection == Collection::tracks ||
                             collection == Collection::halfpipe || collection == Collection::custom);
        const auto& sounds = entries();
        for (std::size_t i = 0; i < sounds.size(); ++i) {
            if (!includes(collection, sounds[i])) continue;
            const auto label = display_name(sounds[i]);
            if (!label.contains(filter, Qt::CaseInsensitive)) continue;
            auto* item = new QListWidgetItem(label, list_);
            item->setData(Qt::UserRole, static_cast<int>(i));
        }
        count_->setText(QString::number(list_->count()));
        if (list_->count()) list_->setCurrentRow(0);
        else selection_changed();
    }

    const SoundEntry& selected() const {
        return entries()[list_->currentItem()->data(Qt::UserRole).toInt()];
    }

    void selection_changed() {
        stop();
        const bool available = list_->currentItem() != nullptr;
        play_->setEnabled(available);
        if (!available) {
            status_->setText(browsing_custom() && !custom_ ? "Choose a music folder or CUE to preview your songs."
                                                          : "No matching audio installed.");
            return;
        }
        const auto& entry = selected();
        const auto format = browsing_custom() ? entry.label.c_str() :
                            entry.group != SoundGroup::music ? "AU · μ-law" :
                            entry.music_stereo ? "Stereo ADP" : "Mono ADP";
        status_->setText(QString("%1   ·   Clip gain %2%   ·   Press Play to listen.")
                             .arg(format).arg(entry.volume * 100, 0, 'f', 0));
    }

    void stop() {
        timer_.stop();
        playback_.reset();
        stop_->setEnabled(false);
        status_->setText("Stopped");
    }

    void play() {
        const auto& entry = selected();
        stop();
        try {
            const auto& file = browsing_custom() ? custom_->require(entry.key) : game_.require(entry.key);
            playback_.emplace(file, entry);
            const auto warning = playback_->output_warning();
            show_output_status(QString::fromUtf8(warning.data(), static_cast<qsizetype>(warning.size())));
            status_->setText(QString("Playing  ·  %1 Hz  ·  %2")
                                 .arg(playback_->rate()).arg(playback_->channels() == 1 ? "Mono" : "Stereo"));
            stop_->setEnabled(true);
            timer_.start(15);
            feed();
        } catch (const std::exception& error) {
            stop();
            status_->setText(QString::fromUtf8(error.what()));
        }
    }

    void feed() {
        const auto& entry = selected();
        const bool advance = advance_->isEnabled() && advance_->isChecked();
        const bool loop = loop_->isChecked();
        const auto gain = entry.volume * volume_[static_cast<int>(entry.group)]->value() / 100;
        try {
            if (playback_->update(gain, loop && !advance)) return;
        } catch (const std::exception& error) {
            stop();
            status_->setText(QString::fromUtf8(error.what()));
            return;
        }
        stop();
        const int next = list_->currentRow() + 1;
        if (advance && (next < list_->count() || loop)) {
            list_->setCurrentRow(next % list_->count());
            play();
        } else {
            status_->setText("Finished");
        }
    }

    const Installation& game_;
    const std::vector<SoundEntry> catalog_;
    LauncherTool tool_{this};
    QSettings settings_{"boarderzone-native", "viewer"};
    QComboBox* output_ = new QComboBox;
    QLabel* output_status_ = new QLabel;
    bool output_save_failed_ = false;
    std::optional<MusicDirectory> custom_;
    std::vector<SoundEntry> custom_songs_;
    QLineEdit* source_path_ = new QLineEdit;
    QLabel* source_status_ = new QLabel;
    QPushButton* restore_ = new QPushButton("Restore original music");
    QComboBox* collection_ = new QComboBox;
    QLineEdit* search_ = new QLineEdit;
    QLabel* count_ = new QLabel;
    QListWidget* list_ = new QListWidget;
    QLabel* status_ = new QLabel;
    QPushButton* play_ = new QPushButton("Play");
    QPushButton* stop_ = new QPushButton("Stop");
    QCheckBox* loop_ = new QCheckBox("Loop");
    QCheckBox* advance_ = new QCheckBox("Play next song");
    std::array<QSlider*, 3> volume_{};
    QTimer timer_;
    std::optional<SoundPlayback> playback_;
};
} // namespace

void show_sound_browser(QWidget* parent, const Installation& game) {
    try {
        SoundBrowser(parent, game).exec();
    } catch (const std::exception& error) {
        QMessageBox message(QMessageBox::Warning, "Cannot open audio", {}, QMessageBox::Close, parent);
        message.setTextFormat(Qt::PlainText);
        message.setText(QString::fromUtf8(error.what()));
        message.exec();
    }
}
} // namespace boarder
