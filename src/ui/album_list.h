// The library as a tree.
#pragma once
#include "controller.h"

#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

#include <atomic>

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
    bool busy() const { return shown_ != version_ || wait_.isActive(); } // what is shown is not what was asked for last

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
        std::string format;               // of the view
        std::vector<std::string> folders; // of the library
        std::vector<Node> nodes; // the first is the whole library
        std::vector<uint32_t> tracks; // sorted as in the tree
        std::shared_ptr<const std::vector<char>> names; // each once, ended by a zero byte
        std::shared_ptr<const std::vector<uint32_t>> files; // the number of each track's file
    };
    using BuiltRef = std::shared_ptr<const Built>;
    using Stop = std::shared_ptr<std::atomic<bool>>;
    static BuiltRef build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& format, const std::vector<std::string>& folders); // of everything
    static BuiltRef filtered(const Built& all, const std::string& filter, const std::atomic<bool>& stop);
    void show(BuiltRef all, BuiltRef built);

    Controller* c_;
    QComboBox* view_;
    QLineEdit* filter_;
    QTreeWidget* tree_;
    BuiltRef all_, built_; // without the filter, which only takes away from it, and what is shown
    Stop stop_;            // of the work under way
    QTimer wait_;          // while something is typed
    uint64_t version_ = 0, shown_ = 0; // of what was asked for last, and of what is there
    QThreadPool pool_;     // last, so that it is waited for first
};

} // namespace lv::ui
