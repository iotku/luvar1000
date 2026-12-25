// The library as a tree.
#pragma once
#include "controller.h"

#include <QTreeWidget>
#include <QWidget>

class QComboBox;
class QLineEdit;

namespace lv::ui {

class AlbumList : public QWidget {
    Q_OBJECT

public:
    explicit AlbumList(Controller* controller, QWidget* parent = nullptr);
    QTreeWidget* tree() const { return tree_; }
    std::vector<core::TrackRef> selectedTracks() const; // each once, in the tree's order
    void rebuild(); // in the background if there is much

public slots:
    void sendToCurrent(); // replaces the active playlist
    void addToCurrent();
    void sendToNew();

private:
    struct Node {
        uint32_t name = 0;                // where it starts in names
        uint32_t child = 0, children = 0; // which nodes, one after the other
        uint32_t track = 0, tracks = 0;   // which of the sorted tracks are inside, those of children too
    };
    class Tree;
    QTreeWidgetItem* item(uint32_t node) const;
    void fill(QTreeWidgetItem* parent, uint32_t node);
    struct Built {
        std::shared_ptr<const std::vector<core::Track>> library;
        std::vector<Node> nodes; // the first is the whole library
        std::vector<char> names; // each once, ended by a zero byte
        std::vector<uint32_t> tracks, files; // sorted as in the tree; the number of each track's file
    };
    static Built build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& filter, const std::string& format, const std::vector<std::string>& folders);
    void show(Built built);

    Controller* c_;
    QComboBox* view_;
    QLineEdit* filter_;
    QTreeWidget* tree_;
    Built built_;
    uint64_t version_ = 0; // of what was asked for last
    QThreadPool pool_;     // last, so that it is waited for first
};

} // namespace lv::ui
