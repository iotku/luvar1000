// Keeping the window above others.
#pragma once
#include <QObject>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class QWidget;

namespace lv::ui {

// Under Wayland, a program cannot ask for this. KWin, the window manager of KDE Plasma, does it for a script that it is given.
// The script stays, as a window that was hidden is a new one for KWin.
class KWinOnTop : public QObject {
    Q_OBJECT

public:
    using Done = std::function<void(bool worked)>;
    using QObject::QObject;
    ~KWinOnTop() override;
    void set(bool on, Done done);
    static QString script(qint64 pid, bool on);

private:
    void run(bool on, const Done& done);
    std::unique_ptr<QTemporaryDir> folder_;
    bool on_ = false;
};

class OnTop : public QObject {
    Q_OBJECT

public:
    explicit OnTop(QWidget* window);
    void set(bool on, KWinOnTop::Done done); // of a window that was shown

private:
    QWidget* window_;
    KWinOnTop kwin_;
};

} // namespace lv::ui
