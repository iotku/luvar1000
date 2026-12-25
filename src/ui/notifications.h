// Short messages of the desktop: which song began, and what happened to playback.
// See https://specifications.freedesktop.org/notification-spec/latest/
#pragma once
#include "controller.h"

#include <QImage>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <optional>

namespace lv::ui {

class Notifications : public QObject {
    Q_OBJECT

public:
    Notifications(Controller* controller, QObject* parent);
    ~Notifications() override;
    static bool songs(QSettings& settings) { return settings.value("notify_song", false).toBool(); }
    static bool controls(QSettings& settings) { return settings.value("notify_controls", false).toBool(); }

private:
    struct Note { QString title, text; QImage picture; };
    void look(); // at what changed
    void song();
    void send(const Note& note); // in place of the one before
    Controller* c_;
    QTimer wait_; // one message for changes that come together, and for a slider that moves
    bool song_ = false;
    Controller::State state_;
    double volume_;
    uint shown_ = 0; // its number at the desktop
    bool busy_ = false;
    std::optional<Note> next_;
    uint64_t latest_ = 0; // counts up with each message
    std::atomic<bool> gone_{false};
    QThreadPool pool_; // last, so that it finishes first
};

} // namespace lv::ui
