// Windows that a component describes and the player draws, see native/component/luvar_ui.h: what is between the worker, in other
// threads, and the widgets for a page, a tree and a text.
#pragma once
#include "bridge/protocol.h"

#include <QColor>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>
#include <vector>

class QMenu;
class QPalette;
class QThreadPool;

namespace lv::ui {

class DescribedLink;

// One of them, for the widget that draws it. Closed as this goes. All of this belongs to the thread of the windows
class DescribedView {
public:
    using Event = std::function<void(bridge::ViewEvent& event)>;
    using Closed = std::function<void(const QString& problem)>; // empty if the component wanted it
    using Applied = std::function<void(const QString& problem)>; // empty if it went well
    ~DescribedView();
    DescribedView(const DescribedView&) = delete;
    DescribedView& operator=(const DescribedView&) = delete;
    void listen(Event event, Closed closed); // once. Also gives what came before
    void send(bridge::ViewInput input); // waits for nothing. Before the window is open, it is kept until then
    uint32_t ask(bridge::ViewInput input); // the same with a number of its own, which it returns
    void apply(Applied done); // which is called even if this is gone by then, as long as the link is there
    bool closed() const;

private:
    friend class DescribedLink;
    struct State;
    DescribedView(DescribedLink* link, std::shared_ptr<State> state);
    const QPointer<DescribedLink> link_;
    const std::shared_ptr<State> state_;
};

// What several windows of one worker share. If it goes first, they are closed, but not told
class DescribedLink : public QObject {
    Q_OBJECT

public:
    struct Worker { // both may wait and throw. Called in another thread, one after the other. What they hold on to goes there, too, once this has gone
        std::function<uint32_t(const std::string& id)> open;      // WorkerClient::openDescribed()
        std::function<void(const bridge::ViewInput& input)> send; // WorkerClient::send()
        std::function<std::shared_ptr<const void>()> keep{};      // keeps the worker. At once, in our thread
    };
    explicit DescribedLink(QObject* parent = nullptr);
    ~DescribedLink() override;
    std::function<void(bridge::ViewEvent)> handler() const; // for the WorkerClient. Any thread, and also after this has gone
    void start(Worker worker);        // once there is one. Views may be open()ed before
    void fail(const QString& problem); // there will be none: closes the views
    std::unique_ptr<DescribedView> open(const std::string& id); // a Described. Whether that works is heard later
    bool idle() const { return views_.empty() && opening_.empty(); }

    std::function<void(std::unique_ptr<DescribedView> view, const QString& title)> onDialog; // the component opens one: see DescribedDialog
    std::function<void(const std::string& id)> onShow; // the component wants that Described to be seen

signals:
    void becameIdle(); // the last view is gone, and nothing is left to be applied

private:
    friend class DescribedView;
    using StateRef = std::shared_ptr<DescribedView::State>;
    struct Gate;
    void take(bridge::ViewEvent& e);
    void give(const StateRef& s, bridge::ViewEvent& e);
    void begin(const StateRef& s);
    void opened(const StateRef& s, uint32_t number, const QString& problem);
    void send(const StateRef& s, bridge::ViewInput input);
    void close(const StateRef& s, const QString& problem); // from the other side
    void leave(const StateRef& s);                         // from ours, once all is applied
    const std::shared_ptr<Gate> gate_;
    std::shared_ptr<const Worker> worker_;
    std::shared_ptr<QThreadPool> work_; // one thread, so that the order stays
    bool failed_ = false;
    QString problem_;
    std::vector<StateRef> opening_;
    std::map<uint32_t, StateRef> views_;
    std::map<uint32_t, std::vector<bridge::ViewEvent>> early_; // of those whose number is not known yet
};

// A menu with entries of the player and, after them, those of the component, which come later
class DescribedMenu : public QObject {
    Q_OBJECT

public:
    DescribedMenu(DescribedView* view, QWidget* on);
    ~DescribedMenu() override;
    // menu: with our entries, or none. It is shown once the component has answered or takes too long for that. ids: what it is for
    void open(QMenu* menu, const std::vector<std::string>& ids, const QPoint& at);
    void take(const bridge::ViewEvent& event); // those of the kind Menu

private:
    void show();
    void end();
    DescribedView* const view_;
    QWidget* const on_;
    QPointer<QMenu> menu_;
    std::vector<std::string> ids_;
    QPoint at_;
    QTimer late_;
    uint32_t number_ = 0; // that is not answered. 0: none
};

QColor warningColour(const QPalette& palette); // for text
void paintNote(QWidget* note, bool warning); // in that colour, or in the usual one. Again once the palette is another
QString withoutLetters(const std::string& text); // for a menu, button or label: & is only a sign

} // namespace lv::ui
