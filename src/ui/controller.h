// The player behind the windows: library, playlists, playback and settings. Lives in the main thread;
// files are read in others.
#pragma once
#include "audio/player.h"
#include "core/playlists.h"
#include "library/library.h"
#include "library/playlist_store.h"
#include "library/watcher.h"

#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

namespace lv::ui {

inline QString qt(const std::string& s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
inline std::string std8(const QString& s) { return s.toUtf8().toStdString(); }

class Controller : public QObject {
    Q_OBJECT

public:
    Controller(const std::string& libraryPath, const std::string& playlistsPath, QSettings* settings); // throws library::Error
    ~Controller() override;

    QSettings& settings() { return *settings_; }

    // Playlists. Change them through lists(), then call edited().
    core::Playlists& lists() { return lists_; }
    uint64_t active() const { return active_; } // the one shown
    void setActive(uint64_t list);
    void edited();
    void addFiles(const QStringList& paths, uint64_t list, size_t at); // files, folders and playlist files; read in the background

    // Library
    library::Library& library() { return library_; }
    void rescan();
    bool scanning() const { return scanning_; }
    void watchFolders(); // after they changed
    void writeTags(const std::vector<core::Track>& tracks, const std::map<std::string, std::vector<std::string>>& changes);

    // Playback
    using State = audio::Player::State;
    State state() const { return status_.state; }
    const audio::Player::Status& status() const { return status_; }
    core::TrackRef track() const { return track_; } // being played, or null
    std::vector<float> heard(size_t frames, uint32_t& rate) const { rate = 0; return player_ ? player_->heard(frames, rate) : std::vector<float>(frames); }
    core::TrackRef viewed() const; // what artwork and properties show: the selection or the playing track, as set
    double volume() const { return volume_; }       // decibels; 0 is unchanged, -100 is silence
    bool stopAfter() const { return stopAfter_; }
    // The tracks selected last, in whichever panel
    const std::vector<core::TrackRef>& selection() const { return selection_; }
    void setSelection(std::vector<core::TrackRef> tracks) { if (tracks.empty() && selection_.empty()) return; selection_ = std::move(tracks); emit selectionChanged(); }
    void setCursor(size_t index) { cursor_ = index; } // where Play starts in the active playlist
    core::TitleFormat::Extra extra(uint64_t list = 0, size_t index = SIZE_MAX); // fields such as %playback_time%
    void restartOutput(); // after the device changed
    void applyReplayGain();
    const QStringList& messages() const { return messages_; }

public slots:
    void play(); // resumes, or starts from the cursor
    void playItem(uint64_t list, size_t index);
    void playOrPause();
    void stop();
    void next();
    void previous();
    void playRandom();
    void seek(double seconds);
    void setVolume(double decibels);
    void setOrder(int order);
    void setStopAfter(bool on);
    void save();

signals:
    void listsChanged();     // contents, names or which there are
    void activeChanged();
    void libraryChanged();
    void scanProgress(qulonglong done, qulonglong total); // 0, 0: finished
    void trackChanged();
    void selectionChanged();
    void styleChanged(); // how playlists look, or what the viewers follow
    void stateChanged();
    void positionChanged();
    void optionsChanged();   // order, volume, stop after current
    void message(const QString& text);

private:
    void tick();
    void chooseNext();
    void start(const core::TrackRef& track, double position = 0);
    void ended();
    void report(const QString& text);
    audio::Player* player();
    void later(std::function<void()> work); // in another thread

    std::unique_ptr<QSettings> settings_;
    library::Library library_;
    library::PlaylistStore store_;
    core::Playlists lists_;
    uint64_t active_ = 0;
    size_t cursor_ = 0;

    std::unique_ptr<audio::Player> player_;
    audio::Player::Status status_;
    core::TrackRef track_;
    std::vector<core::TrackRef> selection_;
    core::Playlists::Choice choice_;
    size_t queued_ = 0;   // the player's track that lists_ is at
    size_t errors_ = 0, failures_ = 0; // seen of this player; in a row
    double volume_ = 0;
    bool playing_ = false, stopAfter_ = false;

    std::unique_ptr<library::Watcher> watcher_;
    bool scanning_ = false, scanAgain_ = false;
    std::atomic<bool> quit_{false};
    QThreadPool pool_;
    QTimer tick_, save_;
    QStringList messages_;
};

} // namespace lv::ui
