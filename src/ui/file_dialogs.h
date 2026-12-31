// Converting files, and copying, moving and renaming them by their tags.
#pragma once
#include "controller.h"
#include "convert/gain_scan.h"

#include <QDialog>
#include <QJsonObject>

#include <atomic>
#include <thread>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QHBoxLayout;
class QSpinBox;
class QTimer;
class QTreeWidget;

namespace lv::ui {

using Tracks = std::vector<core::TrackRef>;

// Shows how work in another thread goes on. Closing it cancels the work.
} // namespace lv::ui
namespace lv::convert { class Activity; }
namespace lv::ui {

class ProgressDialog : public QDialog {
    Q_OBJECT

public:
    ProgressDialog(const QString& title, QWidget* parent);
    ~ProgressDialog() override;
    // Report from work() with step() and problem(). finished runs in the main thread, also after a cancel.
    void run(std::function<void()> work, std::function<void()> finished = {});
    void step(size_t done, size_t total, const QString& text); // from any thread
    void problem(const QString& text);                         // too
    void watch(std::shared_ptr<const convert::Activity> activity); // shows this instead of steps: all files at once, and how fast it goes
    void sum(const QString& text) { sum_ = text; } // to be shown once it is done, such as how long that took. In the main thread
    void wrote(const std::string& path);           // a new file, from any thread. There is a button to look at them once it is done
    QString toShow() const;                        // what that marks in the file manager: the only file, or the first one or its folder in the folder that all are in
    const std::atomic<bool>* cancelled() const { return &cancel_; }
    bool finished() const { return finished_; }
    QString problems() const;

private:
    struct Row { QLabel* name; QProgressBar* bar; QLabel* speed; };
    void look();
    std::shared_ptr<const convert::Activity> activity_;
    std::vector<Row> rows_; // of the files at the same time
    QProgressBar* bar_;
    QLabel* now_;
    QPlainTextEdit* problems_;
    QPushButton *button_, *open_;
    std::string first_, folder_; // of the files that were written: one, and what all are in, with a slash
    std::atomic<bool> cancel_{false};
    bool finished_ = false;
    QString sum_;
    std::function<void()> after_;
    std::thread thread_;
};

// Settings that were saved under names, in a dialog that has them as JSON
class PresetList : public QWidget {
    Q_OBJECT

public:
    using Read = std::function<QJsonObject()>;
    using Show = std::function<void(const QJsonObject&)>;
    PresetList(Controller* controller, const QString& key, Read read, Show show, std::function<QString()> suggest, QWidget* parent = nullptr);
    void load();
    void save(const QString& name); // in place of one of that name
    void remove();

private:
    void fill(const QString& current);
    void ask();
    Controller* c_;
    const QString key_; // in the settings
    const Read read_;
    const Show show_;
    const std::function<QString()> suggest_; // a name for a new one
    QListWidget* list_;
    QPushButton *load_, *remove_;
};

// How to convert, as JSON: format, command and extension if that is "custom", bits, bitrate, folder, pattern, portable, replaygain, dsps, overwrite
class ConverterDialog : public QDialog {
    Q_OBJECT

public:
    ConverterDialog(Controller* controller, Tracks tracks, QWidget* parent);
    QJsonObject current() const;
    void show(const QJsonObject& settings);

private:
    Controller* c_;
    const Tracks tracks_;
    QComboBox *format_, *encoder_, *bits_, *profile_, *replayGain_;
    QSpinBox *bitrate_, *level_;
    QCheckBox* beside_;
    QLineEdit *command_, *extension_, *folder_, *pattern_, *joinedPattern_; // the last two in turns
    QComboBox* join_;
    QCheckBox *portable_, *dsps_, *overwrite_;
    QLabel *example_, *bitsLabel_, *bitrateLabel_;
    void showExample();
    void showFolder(); // whether it counts
    QHBoxLayout* destination_;
};
ProgressDialog* convertTracks(Controller* c, const Tracks& tracks, const QJsonObject& settings, QWidget* parent); // null if there is nothing to do
std::map<QString, size_t> lossySources(const Tracks& tracks); // how many there are of each lossy format
// Asks first if lossy tracks are to become lossy files again, which makes them worse. go gets those that are to be converted
void confirmConversion(const Tracks& tracks, const QJsonObject& settings, QWidget* parent, const std::function<void(const Tracks&)>& go);
void addConvertActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);

// Measures the loudness of files, then offers to save it in their tags.
ProgressDialog* scanReplayGain(Controller* c, const Tracks& tracks, convert::Albums albums, QWidget* parent);
class GainDialog : public QDialog { // what was found
    Q_OBJECT

public:
    GainDialog(Controller* controller, std::vector<convert::ScannedTrack> tracks, QWidget* parent);
    ProgressDialog* save();

private:
    Controller* c_;
    std::vector<convert::ScannedTrack> tracks_;
};
ProgressDialog* removeReplayGain(Controller* c, const Tracks& tracks, QWidget* parent); // null if there is none
void addUtilityActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);
ProgressDialog* verifyFiles(Controller* c, const Tracks& tracks, QWidget* parent);     // decodes them, and tells which are damaged
ProgressDialog* measureDecoding(Controller* c, const Tracks& tracks, QWidget* parent); // how fast that goes
ProgressDialog* deleteFiles(Controller* c, const std::set<std::string>& files, QWidget* parent); // into the trash, and out of the playlists
void addGainActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);

// Playback statistics and the tags play_count, first_played, last_played and rating
ProgressDialog* writeStatistics(Controller* c, const Tracks& tracks, QWidget* parent); // null if there is nothing to write
void readStatistics(Controller* c, const Tracks& tracks); // what is higher, earlier or later than what is known, and ratings that are missing
void addStatisticsActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);

// The forms that the tags of MP3 files have
class TagTypesDialog : public QDialog {
    Q_OBJECT

public:
    TagTypesDialog(Controller* controller, const Tracks& tracks, QWidget* parent);
    static bool suits(const core::Track& track); // by its name
    ProgressDialog* start();

private:
    void check();
    Controller* c_;
    Tracks tracks_; // one for each file
    QCheckBox *id3v1_, *id3v2_, *ape_;
    QComboBox* version_;
    QLabel* note_;
    QPushButton* run_;
    bool touched_ = false;
};
// In all these files, with a way back. change says which
ProgressDialog* changePictures(Controller* c, const Tracks& tracks, const library::PictureChange& change, QWidget* parent);
void addTaggingActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);

class FileOperationsDialog : public QDialog {
    Q_OBJECT

public:
    enum class Kind { Copy, Move, Rename };
    // Settings, as JSON: pattern, portable, and except for renaming folder, flat, others
    FileOperationsDialog(Controller* controller, Tracks tracks, Kind kind, QWidget* parent);
    QJsonObject current() const;
    void show(const QJsonObject& settings);
    void preview();
    ProgressDialog* start(); // does what the preview shows

private:
    Controller* c_;
    const Tracks tracks_;
    const Kind kind_;
    QLineEdit *folder_, *pattern_;
    QCheckBox *flat_, *others_, *portable_; // flat: straight into the folder, under their own names
    QTreeWidget* list_;
    QLabel* note_;
    QPushButton* run_;
    QTimer* wait_; // for the end of typing
    std::vector<library::FileMove> plan_;
};
void addFileActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent);

} // namespace lv::ui
