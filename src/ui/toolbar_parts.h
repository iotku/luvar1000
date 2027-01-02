// What the toolbar can show besides menus, buttons, order, volume and seeking; and which buttons it has.
#pragma once
#include "controller.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QJsonObject>
#include <QToolBar>
#include <QVariant>

class QAction;
class QLabel;
class QListWidget;

namespace lv::ui {

// A choice of something that can also change elsewhere.
class Switcher : public QComboBox {
public:
    struct Entry { QString text; QVariant value; bool operator==(const Entry&) const = default; };
    struct What { std::vector<Entry> entries; QVariant now; }; // now: none of them if that has no entry
    // none: shown while there is no choice
    Switcher(const QString& none, std::function<What()> look, std::function<void(const QVariant&)> choose);
    // Asked before the list opens, and once before it is first shown. It calls what it is given when it is ready.
    std::function<void(std::function<void()>)> prepare;
    void refresh();
    void showPopup() override;
    bool eventFilter(QObject* o, QEvent* e) override;

protected:
    void showEvent(QShowEvent* e) override;

private:
    void open();
    bool isOpen() const { return view()->isVisible(); } // the desktop may close it without hidePopup()
    std::function<What()> look_;
    std::vector<Entry> shown_;
    bool prepared_ = false;
};

// A toolbar that can be given a width, which what is in it then fills. The last one of a row takes what is left anyway.
class SizedBar : public QToolBar {
    int wanted_ = 0;
    void spread();

public:
    using QToolBar::QToolBar;
    void setWanted(int width); // 0: as wide as what is in it
    QSize sizeHint() const override;
    void actionEvent(QActionEvent* e) override;
};
void setWidths(const std::vector<QToolBar*>& bars, const QJsonObject& widths, const std::function<QString(const QToolBar*)>& name); // those without one get none

struct BarKind { const char *name, *title; std::function<QWidget*(Controller*)> make; }; // name: as it is saved; make: what is in it, connected to the controller
const std::vector<BarKind>& barKinds(); // all but the menus and the buttons
const QStringList& orderNames();

namespace buttons { // of the toolbar, by the names of commands(). An empty one is a separator
const QStringList& standard();
QStringList load(const QSettings& settings);
void store(QSettings& settings, const QStringList& names); // the standard ones, or none, leave nothing there
void fill(QToolBar* bar, QWidget* window, const QStringList& names); // with those commands of the window that there are
}

class ButtonsDialog : public QDialog {
    Q_OBJECT

public:
    ButtonsDialog(const QStringList& commands, const QStringList& now, QWidget* parent);
    QStringList names() const;

private:
    void show(const QStringList& names);
    void add(const QString& name);
    QListWidget *all_, *chosen_;
};

} // namespace lv::ui
