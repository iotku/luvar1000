// The library as a tree.
#pragma once
#include "library_actions.h"

#include <QComboBox>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

#include <atomic>
#include <span>

class QLineEdit;

namespace lv::ui {

class AlbumList : public QWidget {
    Q_OBJECT

public:
    explicit AlbumList(Controller* controller, QWidget* parent = nullptr);
    QTreeWidget* tree() const { return tree_; }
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
    static QStringList shownAtFirst(Controller* c); // all, but only if there is a server in the library
    static QStringList sections(Controller* c);     // the ids of those that are shown
    bool busy() const { return shown_ != version_ || wait_.isActive(); } // what is shown is not what was asked for last

private:
    struct Node {
        uint32_t name = 0;                // where it starts in names
        uint32_t child = 0, children = 0; // which nodes, one after the other
        uint32_t track = 0, tracks = 0;   // which of the sorted tracks are inside, those of children too
    };
    class Tree;
    QString title() const; // of what is selected
    void loadOptions(); // which the preferences may have changed
    std::string format() const { return std8(views_[size_t(view_->currentIndex())].format); }
    void send(); // to the playlist for it
    void click(const char* setting); // what the preferences have for it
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
        std::shared_ptr<const std::vector<uint32_t>> albums; // the number of each track's album, from 0 on; null if nobody needs it
    };
    using BuiltRef = std::shared_ptr<const Built>;
    using Stop = std::shared_ptr<std::atomic<bool>>;
    static BuiltRef build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& format, const std::vector<std::string>& folders); // of everything
    static BuiltRef filtered(const Built& all, const std::string& filter, const std::atomic<bool>& stop);
    static BuiltRef numbered(const BuiltRef& all); // the same with the albums
    static BuiltRef sectionsOf(const Built& built, const QStringList& which, uint32_t seed); // each is a node without a parent, from the first on
    void show(BuiltRef all, BuiltRef built, BuiltRef sections);
    void refreshSections(); // only these, as something was played
    void showSections(BuiltRef sections);
    const Built& of(uint32_t node) const { return node & kInSection ? *sections_ : *built_; }
    static constexpr uint32_t kInSection = 0x80000000; // of an item's node: it is one of sections_

    Controller* c_;
    std::vector<Pattern> views_;
    bool counts_ = true;
    QComboBox* view_;
    QLineEdit* filter_;
    QTreeWidget* tree_;
    QStringList wanted_;   // sections
    uint32_t seed_;        // which albums are the random ones
    BuiltRef sections_;    // null if there are none
    BuiltRef all_, built_; // without the filter, which only takes away from it, and what is shown
    Stop stop_;            // of the work under way
    QTimer wait_, send_;   // while something is typed, or the selection changes
    uint64_t sectionsVersion_ = 0;
    bool same_ = false;    // items are only made anew
    bool closed_ = false;  // All Music, by the user. Stays so when the library changes
    uint64_t version_ = 0, shown_ = 0; // of what was asked for last, and of what is there
    QThreadPool pool_;     // last, so that it is waited for first
};

} // namespace lv::ui
