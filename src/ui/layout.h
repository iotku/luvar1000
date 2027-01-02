// What fills the main window: panels in splitters and tabs, which the user can rearrange.
//
// A layout is JSON, one object per element: {"type": "horizontal", "children": [...], "sizes": [...]}.
// See docs/interface.md.
#pragma once
#include "controller.h"

#include <QJsonObject>
#include <QPointer>
#include <QWidget>

#include <map>

class QMenu;
class QSplitter;

namespace lv::ui {

class ComponentVisual;

struct Preset { QString name; QJsonObject layout; };
const std::vector<Preset>& presets(); // the first is the default
bool sameLayout(QJsonObject a, QJsonObject b); // but for sizes, and which tab is shown

class LayoutView : public QWidget {
    Q_OBJECT

public:
    using Path = std::vector<int>; // an element: its place in the outermost one, then in that, and so on

    explicit LayoutView(Controller* controller, QWidget* parent = nullptr);
    ~LayoutView() override;
    QJsonObject layout() const;             // as it is now, with the sizes
    void setLayout(const QJsonObject& root, const QJsonObject& toolbar = {}, const QJsonObject& playlist = {}); // anything unusable in it becomes an empty or labelled place. toolbar: see below; playlist: as playlistPart() in theme.h; empty: they stay
    // The window's own toolbar, which goes with the layout in files, and back when such an import is undone. Set by the window
    struct Toolbar { std::function<QJsonObject()> now; std::function<void(const QJsonObject&)> set; } toolbar;
    bool editing() const { return editing_; }
    void setEditing(bool on);
    void lockToolbars(bool on);

    // Edits. All can be undone.
    void replace(const Path& at, const QString& type); // a container takes in what was there
    void wrap(const Path& at, const QString& type); // puts it into a new container, as the first part
    void paste(const Path& at, const QJsonObject& element);
    void add(const Path& container, const QString& type);
    void add(const Path& container, const QJsonObject& element);
    void remove(const Path& at); // with all in it
    void attach(const Path& at, const QString& type); // puts a toolbar or playlist tabs above it
    void detach(const Path& at); // takes such a one away, and what it is above stays
    void move(const Path& at, int by);
    void lock(const Path& at, bool on); // the size of a part of a splitter
    void renameTab(const Path& at, const QString& title);
    bool undo();
    void forget() { undo_.clear(); } // starts anew
    bool canUndo() const { return !undo_.empty(); }

    QJsonObject element(const Path& at) const;
    Path at(QWidget* widget) const; // the innermost element around it
    void fillMenu(QMenu* menu, const Path& at);

signals:
    void rebuilt(); // all panels are new
    void editingChanged(bool on);
    void toolbarLockWanted(bool on); // by the menu of a toolbar in it

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    QWidget* build(const QJsonObject& node, const Path& path);
    QJsonObject capture(const QJsonObject& node, const Path& path) const;
    void change(const Path& at, const std::function<QJsonObject(QJsonObject)>& how);
    void rebuild();
    QJsonObject filled(QJsonObject node) const; // with panels where places wait for the component that now is there
    void linkFacets();
    void lockHandles(QSplitter* splitter, const QJsonArray& locked) const;
    void outline(const Path& at);

    Controller* c_;
    QJsonObject root_;
    std::map<Path, QWidget*> widgets_;
    struct Before { QJsonObject layout, toolbar, playlist; }; // the last two if they changed too
    std::vector<Before> undo_;
    QJsonObject copied_;
    QWidget* content_ = nullptr;
    std::vector<ComponentVisual*> visuals_; // of the layout before, while the next one is built: they go on in it
    std::vector<QPointer<QWidget>> old_; // replaced, but perhaps still handling an event
    std::map<QString, std::vector<QWidget*>> spare_; // views of the library by type, hidden, for the next layout that has one
    QWidget* outline_ = nullptr;
    bool editing_ = false;
};

QByteArray writeLayout(const QJsonObject& root, const QJsonObject& toolbar = {}, const QJsonObject& playlist = {});
QJsonObject readLayout(const QByteArray& text); // throws std::runtime_error

} // namespace lv::ui
