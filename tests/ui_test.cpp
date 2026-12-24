// Drives the real windows without a screen, playing into silence.
#include "check.h"
#include "ui/album_list.h"
#include "ui/dialogs.h"
#include "ui/main_window.h"
#include "ui/playlist_view.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QSlider>
#include <QStatusBar>
#include <QTabBar>
#include <QTableWidget>
#include <QTemporaryDir>

#include <cmath>

using namespace lv;
using namespace lv::ui;
using State = Controller::State;

static QTemporaryDir* g_dir;
static std::string path(const std::string& name) { return std8(g_dir->path()) + "/" + name; }

template <class F> static bool until(F done, int milliseconds = 10000) {
    QElapsedTimer t;
    for (t.start(); t.elapsed() < milliseconds; QThread::msleep(2)) {
        QApplication::processEvents();
        if (done()) return true;
    }
    return false;
}

static QString wav(const std::string& name, double seconds) {
    const uint32_t rate = 8000, bytes = uint32_t(seconds * rate) * 2;
    QByteArray b;
    const auto number = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i))); };
    b.append("RIFF"); number(36 + bytes, 4); b.append("WAVEfmt "); number(16, 4); number(1, 2); number(1, 2);
    number(rate, 4); number(rate * 2, 4); number(2, 2); number(16, 2); b.append("data"); number(bytes, 4);
    b.append(QByteArray(bytes, 1));
    QFile f(qt(path(name)));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
    return f.fileName();
}

static std::unique_ptr<Controller> open() {
    auto* s = new QSettings(qt(path("settings.ini")), QSettings::IniFormat);
    s->setValue("device", "null");
    return std::make_unique<Controller>(path("library.db"), path("playlists.db"), s);
}
static size_t count(Controller& c) { return c.lists().find(c.active())->items.size(); }
static QAction* action(MainWindow& w, const QString& menu, const QString& name) {
    for (auto* m : w.menuBar()->actions())
        if (m->text().remove('&') == menu) for (auto* a : m->menu()->actions()) if (a->text().remove('&') == name) return a;
    return nullptr;
}

static void menus(const char* file) {
    auto c = open();
    MainWindow w(c.get());
    QStringList real;
    for (auto* m : w.menuBar()->actions()) {
        real.append(m->text().remove('&') + ":");
        for (auto* a : m->menu()->actions()) {
            if (a->isSeparator()) continue;
            const QString key = a->shortcut().toString();
            real.append("  - " + a->text().remove('&') + (key.isEmpty() ? "" : " [" + key + "]"));
        }
    }
    QFile f(file);
    CHECK(f.open(QIODevice::ReadOnly));
    QStringList listed;
    for (auto& line : QString::fromUtf8(f.readAll()).split('\n')) if (!line.isEmpty() && !line.startsWith('#')) listed.append(line);
    for (int i = 0; i < std::max(real.size(), listed.size()); ++i)
        if (real.value(i) != listed.value(i)) { std::fprintf(stderr, "menu: '%s', listed: '%s'\n", qPrintable(real.value(i)), qPrintable(listed.value(i))); CHECK(false); }
}

static void playlists() {
    const QStringList files{wav("a.wav", 1), wav("b.wav", 1), wav("c.wav", 1)};
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->addFiles(files, c->active(), 0);
        CHECK(until([&] { return count(*c) == 3; }));
        TrackModel* m = w.playlist()->model();
        CHECK(m->rowCount() == 3 && m->index(1, 3).data().toString() == "b" && m->index(1, 4).data().toString() == "0:01");
        const auto names = [&] { QString s; for (int i = 0; i < m->rowCount(); ++i) s += m->index(i, 3).data().toString(); return s; };

        // Dragging the first two to the end, then undoing it
        std::unique_ptr<QMimeData> drag(m->mimeData({m->index(0, 0), m->index(1, 0)}));
        m->dropMimeData(drag.get(), Qt::MoveAction, 3, 0, {});
        CHECK(names() == "cab");
        action(w, "Edit", "Undo")->trigger();
        CHECK(names() == "abc");
        // The selection stays with its entry
        w.playlist()->setCurrentIndex(m->index(2, 0));
        m->dropMimeData(drag.get(), Qt::MoveAction, 3, 0, {});
        CHECK(names() == "cab" && w.playlist()->selection() == std::vector<size_t>{0});
        w.playlist()->selectAll();
        emit c->listsChanged();
        CHECK(w.playlist()->selection().size() == 3 && w.playlist()->selectionModel()->selection().size() == 1);
        w.playlist()->clearSelection();
        w.playlist()->setCurrentIndex(m->index(0, 0));
        w.playlist()->removeSelected();
        CHECK(names() == "ab");
        // Files from elsewhere
        QMimeData urls;
        urls.setUrls({QUrl::fromLocalFile(files[2])});
        m->dropMimeData(&urls, Qt::CopyAction, 1, 0, {});
        CHECK(until([&] { return names() == "acb"; }));

        action(w, "File", "New playlist")->trigger();
        auto* tabs = w.findChild<QTabBar*>("tabs");
        CHECK(tabs->count() == 2 && tabs->currentIndex() == 1 && m->rowCount() == 0);
        tabs->moveTab(1, 0);
        CHECK(c->lists().all()[0].name == "New playlist" && tabs->currentIndex() == 0);
        tabs->setCurrentIndex(1);
        CHECK(names() == "acb");
        QFile::remove(files[2]);
        action(w, "Edit", "Remove dead items")->trigger();
        CHECK(names() == "ab");
        SearchDialog search(c.get(), true, &w);
        search.setAttribute(Qt::WA_DeleteOnClose, false);
        search.findChild<QLineEdit*>()->setText("title IS b");
        auto* results = search.findChild<TrackView*>("results");
        CHECK(until([&] { return results->model()->rowCount() == 1; }));
        w.close();
    }
    auto c = open(); // after a restart
    CHECK(c->lists().all().size() == 2 && count(*c) == 2 && c->lists().all()[0].name == "New playlist");
}

static void playback() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("a.wav", 0.6), wav("b.wav", 0.6), wav("c.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3; }));
    CHECK(w.statusBar()->findChild<QLabel*>() && c->state() == State::Stopped);
    const auto title = [&] { return c->track() ? qt(core::TitleFormat("%title%")(*c->track())) : QString("-"); };
    QStringList heard;
    QObject::connect(c.get(), &Controller::trackChanged, c.get(), [&] { heard.append(title()); });
    action(w, "Playback", "Play")->trigger();
    CHECK(c->state() == State::Playing && w.windowTitle().startsWith("a  ["));
    CHECK(until([&] { return title() == "c"; }));
    CHECK(heard == (QStringList{"a", "b", "c"}) && c->messages().isEmpty());
    CHECK(w.playlist()->currentIndex().row() == 2); // the cursor followed

    c->seek(20);
    CHECK(until([&] { return c->status().position > 20.1; }) && c->status().position < 25 && w.findChild<QSlider*>("seek")->value() > 20000);
    c->playOrPause();
    CHECK(c->state() == State::Paused);
    const double at = c->status().position;
    until([] { return false; }, 300);
    CHECK(std::fabs(c->status().position - at) < 0.3);
    action(w, "Playback", "Play")->trigger();
    CHECK(until([&] { return c->state() == State::Playing && c->status().position > at + 0.1; }));

    // The end of the last track ends playback
    c->seek(29.6);
    CHECK(until([&] { return c->state() == State::Stopped; }) && title() == "-");

    // Changes while a track plays decide what follows it
    c->playItem(c->active(), 0);
    CHECK(c->lists().enqueue(c->active(), 2));
    c->edited();
    CHECK(until([&] { return title() != "a"; }) && title() == "c" && c->lists().queue().empty());
    c->playItem(c->active(), 0);
    c->setStopAfter(true);
    CHECK(until([&] { return title() != "a"; }) && title() == "-" && c->state() == State::Stopped && !c->stopAfter());
    c->setOrder(2); // repeat track
    heard.clear();
    c->playItem(c->active(), 0);
    CHECK(until([&] { return heard.size() >= 3; }) && heard.count("a") == heard.size());
    c->next();
    CHECK(title() == "b");
    c->setOrder(0);
    c->previous();
    CHECK(title() == "a");

    // A file that is gone is skipped and reported
    QFile::remove(qt(path("b.wav")));
    CHECK(until([&] { return title() == "c"; }) && c->messages().size() == 1 && c->messages()[0].contains("b.wav"));
    w.findChild<QSlider*>("volume")->setValue(500);
    CHECK(std::fabs(c->volume() + 15.05) < 0.01 && until([&] { return !c->status().bitPerfect; }));
    c->stop();
    CHECK(c->state() == State::Stopped);
}

static void media() {
    CHECK(QDir(g_dir->path()).mkpath("music/x"));
    wav("music/one.wav", 1);
    wav("music/x/two.wav", 1);
    auto c = open();
    c->settings().setValue("album_list/view", 5); // folders
    MainWindow w(c.get());
    w.show();
    c->library().addFolder(path("music"));
    c->watchFolders();
    c->rescan();
    QTreeWidget* tree = w.albums()->tree();
    CHECK(until([&] { return tree->topLevelItemCount() == 1; }) && tree->topLevelItem(0)->text(0) == "music (2)");
    tree->topLevelItem(0)->setExpanded(true);
    CHECK(tree->topLevelItem(0)->childCount() == 2);
    tree->topLevelItem(0)->setSelected(true);
    w.albums()->sendToCurrent();
    CHECK(count(*c) == 2);

    // A new file is noticed, and the tree stays open
    wav("music/three.wav", 1);
    CHECK(until([&] { return c->library().tracks()->size() == 3; }, 20000));
    CHECK(until([&] { return tree->topLevelItem(0)->text(0) == "music (3)"; }) && tree->topLevelItem(0)->isExpanded());

    // Editing tags shows up in the playlist and in the file
    PropertiesDialog d(c.get(), {c->lists().find(c->active())->items[0].track, c->lists().find(c->active())->items[1].track}, &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* table = d.findChild<QTableWidget*>("tags");
    CHECK(table->item(0, 0)->text() == "artist");
    table->item(0, 1)->setText("First; Second");
    d.apply();
    const auto artist = [&](size_t i) { return c->lists().find(c->active())->items[i].track->values("artist"); };
    const std::vector<std::string> both{"First", "Second"};
    CHECK(until([&] { return artist(0) == both && artist(1) == both; }));
    CHECK(library::readTracks(path("music/one.wav"))[0].values("artist") == both);
    CHECK(until([&] { return !c->scanning(); }));

    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    CHECK(p.findChild<QTableWidget*>("columns")->rowCount() == 5);
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(argc >= 3);
    QTemporaryDir dir;
    g_dir = &dir;
    const std::string t = argv[1];
    if (t == "menus") menus(argv[2]);
    else if (t == "playlists") playlists();
    else if (t == "playback") playback();
    else if (t == "library") media();
    else if (t == "picture") { // of a filled window: ui-test picture OUT FILE...
        auto c = open();
        MainWindow w(c.get());
        w.show();
        QStringList files;
        for (int i = 3; i < argc; ++i) files.append(argv[i]);
        c->library().addFolder(std8(files[0]));
        c->addFiles(files, c->active(), 0);
        c->rescan();
        CHECK(until([&] { return count(*c) > 0 && !c->library().tracks()->empty() && !c->scanning(); }));
        c->playItem(c->active(), 1);
        until([] { return false; }, 1500);
        CHECK(w.grab().save(QString(argv[2]) + "/window.png"));
        PropertiesDialog d(c.get(), {c->track()}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        d.show();
        CHECK(d.grab().save(QString(argv[2]) + "/properties.png"));
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.show();
        CHECK(p.grab().save(QString(argv[2]) + "/preferences.png"));
    }
    else if (t == "speed") { // ui-test speed COUNT
        const int n = QString(argv[2]).toInt();
        for (int i = 0; i < n; ++i) {
            const std::string folder = "large/" + std::to_string(i / 1000);
            if (i % 1000 == 0) CHECK(QDir(g_dir->path()).mkpath(qt(folder)));
            CHECK(QFile(qt(path(folder + "/" + std::to_string(i) + ".flac"))).open(QIODevice::WriteOnly));
        }
        auto c = open();
        MainWindow w(c.get());
        w.show();
        QElapsedTimer clock;
        const auto lap = [&](const char* what) { std::printf("%s: %lld ms\n", what, clock.restart()); std::fflush(stdout); };
        clock.start();
        c->library().addFolder(path("large"));
        c->library().scan([](const std::string& p) {
            const int i = QFileInfo(qt(p)).completeBaseName().toInt();
            core::Track track;
            track.path = p;
            track.length = 200;
            track.tags = {{"artist", "Artist " + std::to_string(i / 120)}, {"album", "Album " + std::to_string(i / 12)}, {"title", "Song " + std::to_string(i)}, {"tracknumber", std::to_string(i % 12 + 1)}, {"date", "1999"}};
            return std::vector{track};
        });
        lap("scan");
        emit c->libraryChanged();
        lap("album list");
        w.albums()->tree()->selectAll();
        w.albums()->sendToCurrent();
        lap("send everything to the playlist");
        QApplication::processEvents();
        lap("draw");
        w.playlist()->setCurrentIndex(w.playlist()->model()->index(n / 2, 0));
        w.playlist()->removeSelected();
        lap("remove one");
        w.playlist()->selectAll();
        lap("select all");
        emit c->listsChanged();
        lap("reload with everything selected");
        c->playItem(c->active(), 5);
        lap("play");
        QApplication::processEvents();
        lap("draw");
        c->save();
        lap("save");
    }
    else return 2;
}
