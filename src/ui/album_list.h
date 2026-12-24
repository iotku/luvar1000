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
    void rebuild();

public slots:
    void sendToCurrent(); // replaces the active playlist
    void addToCurrent();
    void sendToNew();

private:
    struct Node { std::string name; uint32_t rank = 0; std::vector<Node> children; std::vector<uint32_t> tracks; };
    class Tree;
    void fill(QTreeWidgetItem* item, const Node& node);
    static void collect(const Node& node, std::vector<uint32_t>& out);

    Controller* c_;
    QComboBox* view_;
    QLineEdit* filter_;
    QTreeWidget* tree_;
    std::shared_ptr<const std::vector<core::Track>> library_;
    Node top_; // its only child is the whole library
};

} // namespace lv::ui
