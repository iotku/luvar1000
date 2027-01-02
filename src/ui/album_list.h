// The library as a tree.
#pragma once
#include "library_actions.h"

#include <QComboBox>
#include <QSet>
#include <QTimer>
#include <QTreeView>
#include <QWidget>

#include <atomic>
#include <optional>
#include <span>

class QLineEdit;
class QShowEvent;

namespace lv::ui {

class AlbumList : public QWidget {
    Q_OBJECT

public:
    explicit AlbumList(Controller* controller, QWidget* parent = nullptr);
    QTreeView* tree() const { return tree_; }
    std::vector<core::TrackRef> selectedTracks() const; // each once, in the tree's order
    void rebuild(); // in the background if there is much
    static constexpr char kFolders[] = "%folder_structure%"; // as a whole pattern
    static const std::vector<Pattern>& usualViews();
    static std::vector<Pattern> views(const QSettings& s);
    void setView(const QString& name); // if there is one of this name
    void loadView(); // the one in the settings, after an import was undone
    static void storeViews(QSettings& s, const std::vector<Pattern>& views); // the chosen one stays so
    // Lists of albums above All Music, such as those played most. They count for nothing there
    struct Section { const char *id, *title, *note; };
    static std::span<const Section> usualSections();
    static QStringList sections(const QSettings& s); // the ids of those that are shown, at first all
    static void storeSections(QSettings& s, const QStringList& shown);
    bool busy() const { return dirty_ || shown_ != version_ || wait_.isActive(); } // what is shown is not what was asked for last

protected:
    void showEvent(QShowEvent* e) override;

private:
    static constexpr uint32_t kLazyLeaf = UINT32_MAX;   // Node::child: children are tracks formatted on the fly
    static constexpr uint32_t kInSection = 0x80000000u; // QModelIndex internalId bit: node belongs to sections_
    static constexpr uint32_t kIsLeaf = 0x40000000u;    // QModelIndex internalId bit: lazy leaf under built_->nodes[id & kNodeMask]
    static constexpr uint32_t kNodeMask = 0x3FFFFFFFu;
    struct Node {
        uint32_t name = 0;                // where it starts in names
        uint32_t parent = UINT32_MAX;     // index in nodes, or UINT32_MAX for top-level
        uint32_t child = 0, children = 0; // which nodes, one after the other; kLazyLeaf if leaves are formatted on demand
        uint32_t track = 0, tracks = 0;   // which of the sorted tracks are inside, those of children too
    };
    class Model;
    class Tree;
    QString title() const; // of what is selected
    void loadOptions(); // which the preferences may have changed
    std::string format() const { return std8(views_[size_t(view_->currentIndex())].format); }
    void send(); // to the playlist for it
    void click(const char* setting); // what the preferences have for it
    struct Built {
        std::shared_ptr<const std::vector<core::Track>> library;
        std::string format;               // of the view
        std::vector<std::string> folders; // of the library
        std::shared_ptr<const std::vector<Node>> nodes; // the first is the whole library (or sections)
        std::shared_ptr<const std::vector<uint32_t>> tracks; // sorted as in the tree
        std::shared_ptr<const std::vector<char>> names; // each once, ended by a zero byte
        std::shared_ptr<const std::vector<uint32_t>> files; // the number of each track's file; null if all tracks are distinct files
        std::shared_ptr<const std::vector<uint32_t>> albums; // the number of each track's album, from 0 on; null if nobody needs it
        std::optional<core::TitleFormat> leafFormat; // for kLazyLeaf branches when !folderLeaves
        bool folderLeaves = false;
    };
    using BuiltRef = std::shared_ptr<const Built>;
    using Stop = std::shared_ptr<std::atomic<bool>>;
    static BuiltRef build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& format, const std::vector<std::string>& folders, bool needAlbums); // of everything
    static BuiltRef filtered(const Built& all, const std::string& filter, const std::atomic<bool>& stop);
    static BuiltRef numbered(const BuiltRef& all); // the same with the albums
    static BuiltRef sectionsOf(const Built& built, const QStringList& which, uint32_t seed); // each is a node without a parent, from the first on
    void show(BuiltRef all, BuiltRef built, BuiltRef sections);
    void refreshSections(); // only these, as something was played
    void showSections(BuiltRef sections);
    struct State { QSet<QString> open, hasInside, selected; };
    void remember(State& state, const QModelIndex& idx, const QString& path, bool keepSelected) const;
    void restore(const State& state, const QModelIndex& idx, const QString& path, bool keepSelected) const;

    Controller* c_;
    std::vector<Pattern> views_;
    bool counts_ = true;
    QComboBox* view_;
    QLineEdit* filter_;
    Model* model_;
    QTreeView* tree_;
    QStringList wanted_;   // sections
    uint32_t seed_;        // which albums are the random ones
    BuiltRef sections_;    // null if there are none
    BuiltRef all_, built_; // without the filter, which only takes away from it, and what is shown
    Stop stop_;            // of the work under way
    QTimer wait_, send_;   // while something is typed, or the selection changes
    uint64_t sectionsVersion_ = 0;
    bool same_ = false;    // items are only made anew
    bool closed_ = false;  // All Music, by the user. Stays so when the library changes
    bool wasShown_ = false;
    bool dirty_ = false;   // library changed while hidden after having been shown
    std::optional<State> savedState_; // expanded state kept while hidden across a library change
    uint64_t version_ = 0, shown_ = 0; // of what was asked for last, and of what is there
    QThreadPool pool_;     // last, so that it is waited for first
};

} // namespace lv::ui
