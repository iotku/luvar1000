// The preferences pages about Windows components.
#pragma once
#include "controller.h"

#include <QImage>
#include <QPointer>
#include <QLabel>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

class QCheckBox;
class QComboBox;
class QMenu;
class QPushButton;
class QScrollArea;
class QThreadPool;
class QTreeWidget;

namespace lv::ui {

// Visible while bit-perfect output is forced: tells why the settings next to it do nothing
class BypassNote : public QLabel {
public:
    BypassNote(Controller* controller, const QString& what) : QLabel(what + " while \"Attempt bit-perfect output (exclusive mode)\" is on, under Playback > Output.") {
        setObjectName("bypass_note");
        setWordWrap(true);
        const auto show = [this, controller] { setVisible(controller->bitPerfect()); };
        if (!controller->bitPerfect()) hide(); // a layout shows the rest
        connect(controller, &Controller::optionsChanged, this, show);
    }
};

inline constexpr char kIssues[] = "https://github.com/iotku/luvar1000/issues";
// A component of the original that runs without Wine: what does not work can be our fault, and its author should not have to find that out
bool reportedToUs(const components::Component& component);

class ComponentsPage : public QWidget {
    Q_OBJECT

public:
    explicit ComponentsPage(Controller* controller, QWidget* parent = nullptr);

private:
    void explain(); // the selected one
    void reload();
    Controller* c_;
    QTreeWidget* list_;
    QLabel* note_;
    QPushButton* settings_; // of the selected one
};

// Shows pictures of a page or panel, and tells what the user does there. A page has its own size, a panel that of this
class DescribedLink;
class DescribedPage;

class PageView : public QWidget {
    Q_OBJECT

public:
    explicit PageView(bool panel = false, QWidget* parent = nullptr);
    void clear();
    void draw(const bridge::PagePicture& picture);
    void choose(const bridge::PageChoices& choices); // shows them as a menu
    void choose(const bridge::PageMenu& menu);
    void setTyping(bool on) { typing_ = on; } // the panel takes text now, so that keys for it are no shortcuts
    const QImage& picture() const { return picture_; }
    static double scale(QSize panel); // how much larger than its picture a panel of this size is, as pictures have a limit

signals:
    void input(const bridge::PageInput& input);
    void drawn();              // the last picture is on the screen
    void opening(QMenu* menu); // of the component, for more entries

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override { button(e, bridge::PageInput::Press); }
    void mouseReleaseEvent(QMouseEvent* e) override { button(e, bridge::PageInput::Release); }
    void mouseDoubleClickEvent(QMouseEvent* e) override { button(e, bridge::PageInput::DoubleClick); }
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override { key(e, true); }
    void keyReleaseEvent(QKeyEvent* e) override { key(e, false); }
    void inputMethodEvent(QInputMethodEvent* e) override;
    void focusInEvent(QFocusEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;
    bool focusNextPrevChild(bool) override { return false; } // Tab is for the page
    bool event(QEvent* e) override;

private:
    void button(QMouseEvent* e, uint32_t kind);
    void key(QKeyEvent* e, bool down);
    void sendMove();
    void answer(int choice);
    QPoint point(const QPointF& at) const; // of the picture
    double scale() const { return panel_ ? scale(size()) : 1; }
    const bool panel_;
    bool fresh_ = false; // the picture was not painted yet
    bool typing_ = false;
    void sendText(const QString& text);
    QImage picture_;
    std::optional<bridge::PageInput> move_; // not sent yet, as there are more than are of use
    QTimer moves_;
};

// Pages of components' preferences. They are drawn by a worker, which runs from the first look at one
// until the preferences are closed. What cannot be used this way can be opened in the component's own window.
class ComponentPage : public QWidget {
    Q_OBJECT

public:
    explicit ComponentPage(Controller* controller, QWidget* parent = nullptr);
    ~ComponentPage() override;
    void show(const QString& component, uint32_t page);
    void apply(); // all pages that were shown
    void reset(); // the one that is shown

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

private:
    struct Session {
        Controller::HostRef host; // null while it starts
        std::shared_ptr<QThreadPool> work; // one thing after the other, as the worker may take its time. Null if the component describes its pages
        QString problem;
        bool applied = false;
        QPointer<DescribedLink> link{};                 // of a component that describes its pages
        std::map<uint32_t, QPointer<DescribedPage>> pages{};
        std::set<uint32_t> touched{}; // which of them, since they were applied
        std::string path{};                             // what it was started for: this version of the component
        std::vector<bridge::ComponentVersion> versions{};
        std::vector<bridge::SettingsPage> settings{};
        bool of(const components::Offer& o) const { return path == o.component.path && versions == o.versions && settings == o.settings; }
    };
    void presentDescribed(const components::Offer& offer);
    void hideDescribed(const QWidget* but = nullptr);
    using Sessions = std::map<QString, std::shared_ptr<Session>>;
    void present();
    void say(const QString& text); // instead of the page
    void askForReports();
    void send(const bridge::PageInput& input);
    void close(Sessions::iterator session);
    std::shared_ptr<Session> start(const components::Offer& offer);
    std::shared_ptr<Session> current() const; // null if it is not usable
    Controller* c_;
    QString component_;
    uint32_t page_ = 0;
    Sessions sessions_; // by component
    QLabel *report_, *text_;
    QScrollArea* area_;
    PageView* view_;
    QPushButton *open_, *again_;
    QTimer resized_, watch_;
    bool window_ = false; // it is open in the component's own
};

// The windows that show a library: ours, and those of components.
class LibraryViewersPage : public QWidget {
    Q_OBJECT

public:
    explicit LibraryViewersPage(Controller* controller, QWidget* parent = nullptr);

signals:
    void albumListWanted();
    void folderWanted(const QString& address); // to be in the library

private:
    void reload();
    void choose(); // what can be done with the selected one
    const components::Offer* offer() const; // of the selected one; null for ours
    Controller* c_;
    QTreeWidget* list_;
    QPushButton *activate_, *add_;
    QLabel* note_;
};

class MovingList;

// Which decoders are used, and which goes first
class DecodingPage : public QWidget {
    Q_OBJECT

public:
    explicit DecodingPage(Controller* controller, QWidget* parent = nullptr);
    void apply();
    void reset();

signals:
    void settingsWanted(const QString& component); // for ours the id of the decoder

private:
    void show();
    Controller* c_;
    MovingList* list_;
    QStringList order_, off_; // by id; none in order_: as usual
};

// What one of our own decoders can be told, a switch for each option
class DecoderOptionsPage : public QWidget {
public:
    using Values = std::map<std::string, bool>; // by id
    DecoderOptionsPage(const std::vector<audio::DecoderOption>& options, const Values& now, std::function<void(const Values&)> use);
    void apply();
    void reset();

private:
    std::vector<std::pair<const audio::DecoderOption*, QCheckBox*>> boxes_;
    const std::function<void(const Values&)> use_;
};

// Changes are heard at once; revert() takes them back.
class DspPage : public QWidget {
    Q_OBJECT

public:
    explicit DspPage(Controller* controller, QWidget* parent = nullptr);
    void revert();
    void reset() { change({}); } // no DSPs
    void keep(); // from here on, revert() comes back to this

private:
    void reload();
    void change(std::vector<components::Dsp> dsps);
    void showPreset(); // the one in use
    Controller* c_;
    MovingList* active_;
    QTreeWidget* available_;
    QComboBox* presets_;
    QPushButton *save_, *remove_;
    QLabel* note_;
    QJsonArray before_;
};

} // namespace lv::ui
