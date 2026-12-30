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
    // sandboxed: as a Flatpak, where our process has another number than KWin sees. Then the windows are known by the program's name
    explicit KWinOnTop(QObject* parent, bool sandboxed);
    ~KWinOnTop() override;
    void set(bool on, Done done);

private:
    void run(bool on, const Done& done);
    QString script(bool on) const;
    const bool sandboxed_;
    std::unique_ptr<QTemporaryDir> folder_;
    bool on_ = false;
};

class OnTop : public QObject {
    Q_OBJECT

public:
    explicit OnTop(QWidget* window);
    void set(bool on, KWinOnTop::Done done); // of a window that was shown
    // What lets a Flatpak do it, for a terminal. Empty where nothing does
    static QString permission(bool flatpak, const QString& desktop);
    static QString permission();

private:
    QWidget* window_;
    KWinOnTop kwin_;
};

} // namespace lv::ui
