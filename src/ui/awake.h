// Keeps the screen on, and the screen saver away, while something plays, if that is wanted.
// See https://specifications.freedesktop.org/idle-inhibit-spec/latest/
#pragma once
#include "controller.h"

namespace lv::ui {

class Awake : public QObject {
    Q_OBJECT

public:
    Awake(Controller* controller, QObject* parent);
    ~Awake() override; // the desktop forgets the wish by itself

private:
    void look();
    void ask();
    void askPortal(); // where the desktop has only that, and in the Flatpak
    void release();
    void answered(bool worked);
    Controller* c_;
    bool wanted_ = false, busy_ = false, refused_ = false;
    std::optional<uint> cookie_; // what it is called at the desktop
    QString request_;            // or at the portal
};

} // namespace lv::ui
