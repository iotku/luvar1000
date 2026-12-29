// Makes a video of a visualisation from a file, as fast as the computer can.
#pragma once
#include "components/components.h"
#include "convert/converter.h"
#include "convert/video_file.h"
#include "core/playlists.h"

#include <QDialog>
#include <QImage>
#include <QJsonObject>
#include <QString>

#include <chrono>
#include <deque>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace lv::ui {

class Controller;
class FileHearing;
class ProgressDialog;
class ComponentVisual;
struct FilmStage;
class Visualisation;

// A visualisation of a component, which its worker draws
struct ComponentPicture {
    std::string id; // of components::Offer::visuals. Empty: it is one of ours
    bridge::Bytes settings;
    std::function<std::shared_ptr<components::Host>(bridge::PageCallbacks)> open; // in another thread, as Wine has to start. Null if there is no use for it any more
    std::function<void(std::function<void()>)> later; // does something that may have to wait for that
    std::shared_ptr<FilmStage> stage; // a worker that shows it already, set up by the user. If it ends, open() is used from then on
};
struct RenderSettings {
    QString kind = "spectrum"; // of Visualisation::kinds()
    QJsonObject options;       // as Visualisation::setOptions() takes them
    convert::VideoSettings video;
    ComponentPicture component;
    core::Track track; // what a component is told of it
};
struct Rendered { // times are in seconds. Drawing and encoding go on at the same time
    size_t pictures = 0;
    double music = 0, took = 0, drawing = 0, encoding = 0; // the last two: without waiting for each other
    convert::VideoFile::Spent spent; // of encoding
    std::string encoder;
    std::vector<std::string> refused; // encoders tried before it
};

// How fast it goes. All are seconds
class RenderPace {
public:
    void at(double music); // what is made by now, of all videos. To be told a few times a second
    double speed() const;  // seconds of music made in one, over the last few. 0: not known yet
    double took() const;   // since it began
    QString text(double left) const; // such as "0:16 elapsed, 0:31 left"; left: of the music, or below 0 if not known

private:
    using Clock = std::chrono::steady_clock;
    const Clock::time_point began_ = Clock::now();
    std::deque<std::pair<Clock::time_point, double>> last_;
};

// Draws in the main thread, as widgets have to be, a little at a time. Two other threads read the file and encode.
// The video appears only once it is complete, and never in place of the source.
class VideoRender {
public:
    VideoRender(convert::Open open, audio::Track track, std::string path, RenderSettings settings); // begins at once
    ~VideoRender(); // stops
    VideoRender(const VideoRender&) = delete;
    VideoRender& operator=(const VideoRender&) = delete;

    enum class State { Busy, Waiting, Done }; // Waiting: nothing to draw at the moment
    State go(double seconds); // for about that long, in the main thread. Throws audio::Error
    double at() const, length() const; // seconds of the music; length: 0 if not known yet
    size_t pictures() const { return result_.pictures; } // so far
    const Rendered& result() const; // when it is done

private:
    struct Work;
    std::shared_ptr<Work> work_;
    std::unique_ptr<FileHearing> hearing_;
    std::unique_ptr<Visualisation> picture_;
    Rendered result_;
    bool over_ = false; // all is drawn
    const std::chrono::steady_clock::time_point began_;
};

class RenderDialog : public QDialog {
    Q_OBJECT

public:
    RenderDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent);
    QJsonObject current() const;
    void show(const QJsonObject& settings);

private:
    void fillOptions(const QJsonObject& chosen);
    void preview(); // shows what is chosen
    void fitPreview();
    bool eventFilter(QObject* watched, QEvent* event) override; // of the preview's place
    Controller* c_;
    const std::vector<core::TrackRef> tracks_;
    QComboBox *kind_, *size_, *rate_, *codec_, *encoder_, *music_;
    QWidget* options_;
    QFormLayout* optionRows_;
    QLineEdit* folder_;
    QCheckBox *beside_, *overwrite_;
    QWidget *place_, *shown_ = nullptr; // where the preview is, as large as fits, and that
    QLabel* hint_;
    QPushButton* play_;
};
ProgressDialog* renderTracks(Controller* c, const std::vector<core::TrackRef>& tracks, const QJsonObject& settings, QWidget* parent, ComponentVisual* preview = nullptr); // null if there is nothing to do. Otherwise it takes the preview's worker

} // namespace lv::ui
