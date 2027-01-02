// Trees that a component describes, such as the library of a server, see native/component/luvar_ui.h
#pragma once
#include "described_view.h"
#include "library_actions.h"

#include <QCache>
#include <QPixmap>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeView;

namespace lv::ui {

class DescribedTree : public QWidget {
    Q_OBJECT

public:
    // What is done with tracks, once the component has said which they are. name: of what was chosen, for a new playlist. Those that are missing are not offered
    using Use = std::function<void(const Tracks& tracks, const QString& name)>;
    struct Actions {
        Use play{}, add{}, addToNew{}; // the first entries of the menu
        Use doubleClick{};             // and Enter, on what does not open. None: play
        std::function<Tracks(const std::vector<bridge::TrackData>&)> unpack{}; // if set, converts component tracks (e.g. aliasing library tracks)
    };
    DescribedTree(std::unique_ptr<DescribedView> view, Actions actions, QWidget* parent = nullptr);
    ~DescribedTree() override;
    QTreeView* tree() const;
    QLineEdit* search() const { return search_; }
    // The row that was current, by the ids of those it is in and its own, from the outside. It is selected once it is there, unless the user is quicker
    void goTo(std::vector<std::string> way);
    void styleChanged(); // for the signal of the Controller with this name: the font of album lists is that of the rows here, too

signals:
    void closed(const QString& problem); // by the component, or as its worker ended. It says so here, too
    void againWanted();                  // the user wants another try after that
    void placeChanged(const std::vector<std::string>& way); // for goTo() the next time. Not for what a search found

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    class Model;
    class Look;
    class View;
    struct Node;
    struct Asked { std::vector<std::string> ids; std::function<void(const Tracks&)> then; std::function<void()> failed; };
    void take(bridge::ViewEvent& event);
    void load(Node* node);              // asks for the rows below it
    void giveUp(uint32_t number);
    void drop(Node* node);              // what is below it, and what was asked for that
    void answered(Node* node, bridge::ViewEvent& event);
    void refresh(Node* node);           // they may be others by now
    void searchAnew();
    void keepOpen(const Node* node, std::set<std::string>& ids) const; // the ids of what is open
    void openWanted(const Node* node, size_t from, size_t count);
    void goOn(const Node* node);        // to where goTo() wants, whose rows are there now
    void notePlace();
    std::vector<const Node*> chosen(bool plays) const; // in the order of the rows. plays: only those with tracks, and none that is in another
    static std::vector<std::string> idsOf(const std::vector<const Node*>& nodes);
    QString nameOf(const std::vector<const Node*>& nodes) const;
    uint32_t tracks(const std::vector<const Node*>& nodes, std::function<void(const Tracks&)> then, std::function<void()> failed = {});
    void use(const Use& what);
    void activate(const QModelIndex& index);
    bool ownKey(QKeyEvent* event, bool now); // now: does it, else only says whether it is one
    void openMenu(const QPoint& at);
    void drag();
    void say(const QString& text, bool warning = false); // below the tree, in place of what the component says there
    void showNote();
    void lookForPictures();
    const std::unique_ptr<DescribedView> view_;
    const Actions actions_;
    Model* model_;
    View* tree_;
    QLineEdit* search_;
    QLabel* note_;
    QPushButton* again_;
    DescribedMenu* menu_;
    std::string searched_;         // what the rows are for
    std::set<std::string> before_; // what was open before the search
    std::set<std::string> wanted_; // to be opened once it is there
    std::vector<std::string> place_, way_; // where the user is, and where this is still going
    size_t gone_ = 0;                      // how much of way_ is behind
    bool going_ = false;                   // it is not the user who selects
    QString said_, status_;                // by us and by the component
    bool saidWarns_ = false, statusWarns_ = false;
    std::map<uint32_t, Node*> rows_;  // that are asked for
    std::map<uint32_t, Asked> tracks_;
    std::map<uint32_t, std::string> pictures_;
    QCache<QByteArray, QPixmap> cache_{400}; // null: there is none
    std::vector<std::string> told_; // which are selected
    QTimer typed_, slow_, selected_, look_, busy_;
    bool pictured_ = false; // some rows have one, so all are higher
    QThreadPool decoding_;  // last, so that it is waited for first
};

} // namespace lv::ui
