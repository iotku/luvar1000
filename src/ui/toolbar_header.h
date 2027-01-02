// A toolbar above an element of the layout, such as a playlist switcher over the playlist. Its parts are those of the main one, but for the menus.
#pragma once
#include "controller.h"

#include <QJsonObject>
#include <QMainWindow>

namespace lv::ui {

class ToolbarHeader : public QMainWindow { // which can arrange toolbars. It is no window of its own
    Q_OBJECT

public:
    // node: "bars", names from left to right, with | before those that begin a row; "buttons", names of commands; "state", where each is; "widths", of those that have one; "bare", it has no
    // element: it is only as high as its toolbars, while what is below is empty
    ToolbarHeader(Controller* controller, QWidget* content, const QJsonObject& node);
    void save(QJsonObject& node) const;
    void lock(bool on);
    QMenu* createPopupMenu() override; // also part of the menu for the layout

signals:
    void removeWanted(); // the toolbar, not what is below
    void lockWanted(bool on); // of all toolbars

protected:
    void showEvent(QShowEvent* e) override;
    bool event(QEvent* e) override;

private:
    void arrange(const QStringList& bars);
    void showEmpty();
    void fillButtons();
    QStringList shown() const;
    Controller* c_;
    std::vector<QToolBar*> bars_;
    QToolBar* buttonBar_;
    const bool bare_;
    QToolBar* empty_; // there while no other is, so that something can be clicked
    QJsonObject widths_;
    QStringList buttons_; // none: the standard ones
};

} // namespace lv::ui
