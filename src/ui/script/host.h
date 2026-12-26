// Everything a script of a panel can reach, and what it is told. One for each run of a script.
//
// The objects are in host_*.cpp, by subject, each as a list of members that the engine offers under their names.
#pragma once
#include "engine.h"
#include "files.h"
#include "graphics.h"
#include "tracks.h"

#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>

#include <map>
#include <set>

class QMenu;

namespace lv::ui {
class TrackView;
}

namespace lv::ui::script {

class Host;

class Members { // a shorter way to write them
public:
    using Call = std::function<Value(const Args&)>;
    explicit Members(std::vector<Engine::Member>& all) : all_(all) {}
    void method(const char* owner, const char* name, Call call) { add(Engine::Member::Method, owner, name, std::move(call)); }
    void get(const char* owner, const char* name, std::function<Value()> call) { add(Engine::Member::Get, owner, name, [call](const Args&) { return call(); }); }
    void set(const char* owner, const char* name, Call call) { add(Engine::Member::Set, owner, name, std::move(call)); }
    template <class T> void method(const char* name, std::function<Value(T&, const Args&)> call) { of(Engine::Member::Method, name, std::move(call)); }
    template <class T> void get(const char* name, std::function<Value(T&)> call) { of<T>(Engine::Member::Get, name, [call](T& t, const Args&) { return call(t); }); }
    template <class T> void set(const char* name, std::function<Value(T&, const Args&)> call) { of(Engine::Member::Set, name, std::move(call)); }
    void missing(const char* owner, std::initializer_list<const char*> names, const char* why = "this player does not have it"); // they say so when they are called

private:
    void add(Engine::Member::Type type, const char* owner, const char* name, Call call) { all_.push_back({type, owner, name, [call = std::move(call)](HostObject*, const Args& a) { return call(a); }}); }
    template <class T> void of(Engine::Member::Type type, const char* name, std::function<Value(T&, const Args&)> call) {
        all_.push_back({type, T::kKind, name, [call = std::move(call)](HostObject* self, const Args& a) { return call(dynamic_cast<T&>(*self), a); }});
    }
    std::vector<Engine::Member>& all_;
};

struct Rights { bool network = false, programs = false; }; // that the user gave this panel. See docs/scripted-panels.md

class Host : public QObject, public std::enable_shared_from_this<Host> {
    Q_OBJECT

public:
    struct Setup {
        Controller* controller;
        QWidget* panel;      // that shows it; it may go first
        QString name;        // of the script, for messages
        QString folder;      // its own, see Files
        QJsonObject properties;
        Rights rights;
    };
    explicit Host(Setup setup);
    ~Host() override;

    const std::vector<Engine::Member>& members() const { return members_; }
    // A member as the script would use it, also without an engine
    Value use(Engine::Member::Type type, const char* owner, const char* name, const List& args = {}, HostObject* self = nullptr);

    // Runs the script. False if it cannot, or did something wrong at once; stopped() then says what
    bool start(const QString& source, const QString& file);
    // Calls a function of the script, if there is one. Problems end the script
    Value send(const QString& callback, const List& args = {});
    Value send(const Function& function, const List& args = {});
    void stop(const QString& why = {}); // empty: nothing went wrong
    bool running() const { return running_; }
    void unload(); // tells the script, and stops it
    bool painting() const { return painting_; }
    void paint(QPainter& painter);

    static constexpr std::chrono::milliseconds kStart{5000}, kCall{2000}; // that the script may take, to begin and for each call
    Clock& clock() { return engine_ ? engine_->clock() : idle_; }
    Engine* engine() const { return engine_.get(); }

    Controller* controller() const { return c_; }
    QWidget* panel() const { return panel_; }
    const Files& files() const { return files_; }
    const Rights& rights() const { return setup_.rights; }
    const PictureMemoryRef& pictures() const { return pictures_; }
    const QJsonObject& properties() const { return properties_; }
    const QString& name() const { return setup_.name; }
    void log(const QString& text); // on the console, unless it is too much

    // What the panel knows
    QPoint mouse{-1, -1};
    QSet<int> keys; // pressed, by their numbers in Windows
    struct Sizes { int minWidth = 0, minHeight = 0, maxWidth = QWIDGETSIZE_MAX, maxHeight = QWIDGETSIZE_MAX; } sizes;
    bool grabsFocus = true;
    int wantedKeys = 0; // DLGC_ of Windows
    QPointer<QAction> picked; // by the user, in the menu that was shown last

signals:
    void stopped(const QString& why);
    void propertiesChanged();
    void reloadWanted();
    void editWanted();
    void propertiesWanted();
    void focusWanted();

private:
    void addDrawing(Members m);
    void addWindow(Members m);
    void addMenus(Members m);
    void addPlayer(Members m);
    void addTracks(Members m);
    void addPlaylists(Members m);
    void addUtilities(Members m);
    void addFiles(Members m);
    void followPlayer();
    template <class F> Value guarded(std::chrono::milliseconds most, F work);
    TrackView* playlistView() const; // that shows the active playlist
    const core::Playlist& listAt(const Args& args, size_t i = 0) const; // by its number, as an argument
    double numberOf(uint64_t list) const;                               // -1 if there is none
    std::shared_ptr<Bitmap> read(const QString& path) const;            // null if it is no picture
    std::function<QImage()> art(const Args& args, size_t at, bool wait);
    double timer(const Args& args, bool repeat);
    void include(const QString& path);
    void background(std::function<void()> work, std::function<void()> then); // work: in another thread; then: here, if the script still runs

    Setup setup_;
    Controller* c_;
    QPointer<QWidget> panel_;
    Files files_;
    TracksRef tracks_;
    PictureMemoryRef pictures_ = std::make_shared<PictureMemory>();
    QJsonObject properties_;
    std::vector<Engine::Member> members_;
    Clock idle_;
    std::unique_ptr<Engine> engine_;
    struct Timer { std::unique_ptr<QTimer> timer; Function function; List args; };
    std::map<int, Timer> timers_;
    std::map<int, Object> asked_; // web addresses, that have not answered yet
    int nextTimer_ = 1, nextCookie_ = 1;
    bool running_ = false, painting_ = false, defined_ = false;
    int depth_ = 0; // of calls into the script
    QString scriptName_, author_, version_;
    std::set<QString> included_;
    QElapsedTimer logged_;
    int lines_ = 0; // in this second
    // As the script was told last
    struct Listed { uint64_t id, revision; size_t count; std::string name; };
    std::vector<Listed> lists_;
    struct { bool playing = false, paused = false, stopAfter = false, followCursor = false, cursorFollows = false; double position = 0, volume = 0; int order = 0, gain = 0; uint64_t active = 0; size_t queue = 0; } told_;
    QElapsedTimer since_; // when position was told
    int focus_ = -1;
    std::shared_ptr<std::atomic<bool>> gone_ = std::make_shared<std::atomic<bool>>(false);
    QThreadPool pool_;
};

int windowsKey(int qtKey); // its number there; 0 if it has none

} // namespace lv::ui::script
