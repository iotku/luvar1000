// What can be done with tracks chosen in a view of the library.
#pragma once
#include "controller.h"

#include <span>

class QMenu;
class QMimeData;

namespace lv::ui {

using Tracks = std::vector<core::TrackRef>;

void sendToCurrent(Controller* c, const Tracks& tracks, const QString& name); // replaces the active playlist; name: of a new one, if that cannot be changed
void addToCurrent(Controller* c, const Tracks& tracks, const QString& name);
void sendToNew(Controller* c, const Tracks& tracks, const QString& name);
// What a click on something in a library view can do, as chosen in the preferences
struct LibraryAction { const char *id, *title; };
std::span<const LibraryAction> libraryActions();
void act(Controller* c, const QString& id, const Tracks& tracks, const QString& name); // nothing if there is no such action
// The playlist that shows what is selected in Facets or the album list
struct SelectionPlaylist {
    const char *group, *standard; // of settings; its name unless another was chosen
    bool usual;                   // whether it is on at first
    bool on(const QSettings& s) const { return s.value(QString(group) + "/playlist", usual).toBool(); }
    QString name(const QSettings& s) const;
    uint64_t send(Controller* c, const Tracks& tracks) const; // which it is
};
const SelectionPlaylist& selectionPlaylist(bool facets);

struct Pattern { // a view of the album list, or a column of Facets
    QString title, format;
    bool operator==(const Pattern&) const = default;
};
std::vector<Pattern> loadPatterns(const QSettings& s, const QString& key, const std::vector<Pattern>& usual, size_t most);
void storePatterns(QSettings& s, const QString& key, const std::vector<Pattern>& patterns, const std::vector<Pattern>& usual);

void fillLibraryMenu(QMenu* menu, Controller* c, const Tracks& tracks, const QString& name, QWidget* window);
QMimeData* dragged(const Tracks& tracks);

} // namespace lv::ui
