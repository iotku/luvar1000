// Visualisations of components, inside our own windows. Each has a worker, which sends pictures of it and is told what
// is heard.
#pragma once
#include "controller.h"

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <mutex>

class QLabel;
class QPushButton;

namespace lv::ui {

class PageView;
class DescribedPanel;

// Tells a worker what is played, all of it and nothing twice
class SoundFeed : public QObject {
    Q_OBJECT

public:
    SoundFeed(Controller* controller, const Controller::HostRef& host, std::shared_ptr<QThreadPool> work);
    void start() { on_ = true; timer_.start(); }
    void stop() { on_ = false; timer_.stop(); }

private:
    void tick();
    Controller* c_;
    std::weak_ptr<components::Host> host_;
    std::shared_ptr<QThreadPool> work_;
    std::shared_ptr<std::atomic<bool>> busy_ = std::make_shared<std::atomic<bool>>(false); // the last piece is not written yet
    double sent_ = 0, now_ = 0; // up to where, and what was heard then
    bool on_ = false; // the timer also rests while nothing plays
    QTimer timer_;
};

// The worker of a panel that was set up for videos: as it is, it draws them, one after the other
struct FilmStage {
    std::shared_ptr<components::Host> host;
    std::shared_ptr<QThreadPool> work; // may still have something for it
    std::atomic<uint32_t> films{0};    // that were begun
    void tell(std::function<void(bridge::FilmPicture)> f) { std::lock_guard lock(mutex_); told_ = std::move(f); }
    void drawn(bridge::FilmPicture p) { std::lock_guard lock(mutex_); if (told_) told_(std::move(p)); }

private:
    std::mutex mutex_;
    std::function<void(bridge::FilmPicture)> told_;
};

class ComponentVisual : public QWidget {
    Q_OBJECT

public:
    ComponentVisual(Controller* controller, const QString& component, const QString& id, const QString& name, bridge::Bytes settings, QWidget* parent = nullptr);
    ~ComponentVisual() override;
    const QString& component() const { return component_; }
    const QString& id() const { return id_; }
    const bridge::Bytes& settings() const { return settings_; } // what the component keeps for this one
    PageView* view() const { return view_; }
    void showFullScreen(); // until Escape or F11
    void beForVideo() { film_ = true; } // before it is shown
    std::shared_ptr<FilmStage> take();  // then this shows nothing any more. Null if it does not run

signals:
    void settingsChanged();

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override { resized_.start(); }
    void keyPressEvent(QKeyEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* event) override; // of the full screen

private:
    struct Session {
        Controller::HostRef host; // null while it starts
        std::shared_ptr<QThreadPool> work; // one thing after the other
        std::unique_ptr<SoundFeed> sound;
        std::shared_ptr<FilmStage> film;
        QString problem;
        bool resting = false; // it was told that nobody sees it
    };
    void present();
    void check(); // whether the component is there, and the same as before
    void say(const QString& text, bool again = false); // instead of the picture
    void send(const bridge::PageInput& input);
    void close();
    void tellSeen(); // whether anybody sees it
    bool seen() const { return full_ ? full_->isVisible() : isVisible(); }
    QSize wanted() const; // of the picture
    const components::Offer* offer() const; // null if the component does not have it
    Controller* c_;
    const QString component_, id_, name_;
    bridge::Bytes settings_;
    std::shared_ptr<Session> session_;
    bool film_ = false, taken_ = false;
    bool old_ = false; // the settings of the component changed since it started
    qint64 stamp_ = 0; // of the component's file then
    QSize asked_;
    QLabel* text_;
    QPushButton* again_;
    PageView* view_;
    DescribedPanel* described_ = nullptr; // instead of all that, for what a component only describes
    QPointer<QWidget> full_; // holds the view meanwhile
    QTimer resized_, watch_;
    QTimer gone_; // until it is told that nobody sees it
};

} // namespace lv::ui
