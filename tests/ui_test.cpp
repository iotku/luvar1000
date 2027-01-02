// Drives the real windows without a screen, playing into silence.
#include "../src/ui/component_pages.h"
#include "audio/equalizer.h"
#include "audio/resampler_dsp.h"
#include "check.h"
#include "ui/file_history.h"
#include "convert/batch.h"
#include "ui/advanced.h"
#include "ui/album_list.h"
#include "ui/columns/fcl.h"
#include "ui/component_visual.h"
#include "ui/context_menu.h"
#include "ui/file_types.h"
#include "ui/facets.h"
#include "ui/library_actions.h"
#include "ui/covers.h"
#include "ui/described_page.h"
#include "ui/described_text.h"
#include "ui/described_tree.h"
#include "ui/dialogs.h"
#include "ui/remote.h"
#include "ui/layout.h"
#include "ui/look.h"
#include "ui/notifications.h"
#include "ui/main_window.h"
#include "ui/menus.h"
#include "ui/mpris.h"
#include "ui/icons.h"
#include "ui/tag_question.h"
#include "ui/toolbar_header.h"
#include "ui/toolbar_parts.h"
#include "ui/tray.h"
#include "ui/panels.h"
#include "ui/file_dialogs.h"
#include "ui/global_keys.h"
#include "ui/places.h"
#include "ui/playlist_view.h"
#include "ui/shortcuts.h"
#include "ui/awake.h"
#include "ui/dsp_windows.h"
#include "ui/equalizer_window.h"
#include "audio/standard_dsps.h"
#include "ui/native_dsp_window.h"
#include "ui/on_top.h"
#include "ui/resampler_window.h"
#include "ui/radio_window.h"
#include "ui/preference_pages.h"
#include "audio/stream.h"
#include "ui/spectrum.h"
#include "ui/visualisation.h"
#include "ui/columns/interface.h"
#include "ui/render.h"
#include "ui/waveform.h"
#include "ui/web.h"

#include <QInputDialog>
#include <QTest>
#include <QTextBrowser>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusContext>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDialogButtonBox>
#include <QAbstractScrollArea>
#include <QProxyStyle>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QGroupBox>
#include <QFontDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyleFactory>
#include <QTabBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QUrl>
#include <QWindow>

#include <arpa/inet.h>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sys/socket.h>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <malloc.h>
#include <thread>
#include <fstream>
#include <sstream>

using namespace lv;
using namespace lv::ui;
using State = Controller::State;

static QTemporaryDir* g_dir;
static std::string path(const std::string& name) { return std8(g_dir->path()) + "/" + name; }

template <class F> static bool until(F done, int milliseconds = 10000) {
    QElapsedTimer t;
    for (t.start(); t.elapsed() < milliseconds; QThread::msleep(2)) {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // as a running program does
        if (done()) return true;
    }
    return false;
}

static QString wav(const std::string& name, double seconds, uint32_t rate = 8000, bool noise = false) {
    const uint32_t bytes = uint32_t(seconds * rate) * 2;
    QByteArray b;
    const auto number = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i))); };
    b.append("RIFF"); number(36 + bytes, 4); b.append("WAVEfmt "); number(16, 4); number(1, 2); number(1, 2);
    number(rate, 4); number(rate * 2, 4); number(2, 2); number(16, 2); b.append("data"); number(bytes, 4);
    if (noise) for (uint32_t i = 0, x = 1; i < bytes; i += 2) number((x = x * 1664525 + 1013904223) >> 18, 2);
    else b.append(QByteArray(bytes, 1));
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
    for (auto* m : w.findChild<QMenuBar*>()->actions())
        if (m->text().remove('&') == menu) for (auto* a : m->menu()->actions()) if (a->text().remove('&') == name) return a;
    return nullptr;
}

static AlbumList* albums(MainWindow& w) { return w.layout()->findChild<AlbumList*>(); }
static QModelIndex allMusic(const AlbumList* a) {
    const auto* m = a->tree()->model();
    return m->index(m->rowCount() - 1, 0); // below the sections
}

static void menus(const char* file) {
    auto c = open();
    MainWindow w(c.get());
    c->addFiles({wav("a.wav", 1), wav("b.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    QStringList real;
    const std::function<void(const QList<QAction*>&, const QString&)> visit = [&](const QList<QAction*>& actions, const QString& before) {
        for (auto* a : actions) {
            const QString key = a->shortcut().toString();
            real.append(before + "- " + (a->isSeparator() ? QString("---") : a->text().remove('&') + (key.isEmpty() ? "" : " [" + key + "]") + (a->menu() ? ":" : "")));
            if (a->menu()) { emit a->menu()->aboutToShow(); visit(a->menu()->actions(), before + "  "); }
        }
    };
    for (auto* m : w.findChild<QMenuBar*>()->actions()) {
        real.append(m->text().remove('&') + ":");
        visit(m->menu()->actions(), "  ");
    }
    real.append("Tracks:");
    w.playlist()->selectAll();
    QMenu tracks;
    w.playlist()->fillMenu(&tracks, false);
    visit(tracks.actions(), "  ");
    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) {
        const auto grab = [&](QMenu* m, const QString& name) { m->ensurePolished(); m->adjustSize(); m->grab().save(to + "/menu-" + name + ".png"); };
        grab(&tracks, "tracks");
        for (auto* a : tracks.actions()) if (a->menu()) grab(a->menu(), a->text());
        for (auto* m : w.findChild<QMenuBar*>()->actions()) grab(m->menu(), m->text().remove('&'));
    }
    QFile f(file);
    CHECK(f.open(QIODevice::ReadOnly));
    QStringList listed;
    for (auto& line : QString::fromUtf8(f.readAll()).split('\n')) if (!line.isEmpty() && !line.startsWith('#')) listed.append(line);
    if (real == listed) return;
    for (int i = 0; i < std::max(real.size(), listed.size()); ++i)
        if (real.value(i) != listed.value(i)) std::fprintf(stderr, "menu: '%s', listed: '%s'\n", qPrintable(real.value(i)), qPrintable(listed.value(i)));
    std::fprintf(stderr, "all:\n%s\n", qPrintable(real.join('\n')));
    CHECK(false);
}

// Entries that had other names in older versions, in what those saved
static void renamed() {
    auto c = open();
    auto& s = c->settings();
    s.setValue("shortcuts", QByteArray(R"({"View / Always on top":"Ctrl+T","View / Visualisations / Spectrum":"Ctrl+Shift+S","View / Console":"F4"})"));
    s.setValue("global_shortcuts", QStringList{"View / Playlist manager"});
    s.setValue("window/buttons", QStringList{"View / Internet radio", "Library / Album list"});
    s.setValue("context_menu", QStringList{"tagging/Attach picture", "tagging/Remove pictures...", "replaygain/Scan selection as a single album"});
    MainWindow w(c.get());
    CHECK(action(w, "View", "Always on Top")->shortcut() == QKeySequence("Ctrl+T") && action(w, "View", "Console")->shortcut() == QKeySequence("F4"));
    CHECK(action(w, "View", "Visualizations")->menu()->actions()[0]->shortcut() == QKeySequence("Ctrl+Shift+S"));
    CHECK(GlobalKeys::wanted(s) == QStringList{"View / Playlist Manager"});
    CHECK(buttons::load(s) == QStringList({"View / Internet Radio", "Library / Album List"}) && w.findChild<QToolBar*>("Playback buttons")->actions().size() == 2);
    CHECK(!contextShown(s, "tagging/Attach pictures") && !contextShown(s, "tagging/Remove all pictures...") && contextShown(s, "tagging/Remove pictures") && !contextShown(s, "replaygain/Scan as a single album"));
    ContextMenuPage page(c.get());
    page.apply();
    CHECK(s.value("context_menu").toStringList() == QStringList({"tagging/Attach pictures", "tagging/Remove all pictures...", "replaygain/Scan as a single album"}));
    ShortcutsPage keys(c.get(), &w);
    keys.apply();
    CHECK(QJsonDocument::fromJson(s.value("shortcuts").toByteArray()).object().keys() == QStringList({"View / Always on Top", "View / Console", "View / Visualizations / Spectrum"}));
}

// Verifying, measuring, saving as a playlist and deleting, by the right-click menu; and the marks of Play and Pause
static void utilities() {
    bridge::setEnvironment("XDG_DATA_HOME", QByteArray::fromStdString(path("data")));
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const QString good = wav("good.wav", 3), bad = wav("bad.wav", 3), last = wav("last.wav", 3);
    { QFile f(bad); CHECK(f.open(QIODevice::ReadWrite) && f.resize(f.size() / 2)); }
    c->addFiles({good, bad, last}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
    const auto items = [&](uint64_t list) { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(list)->items) t.push_back(i.track); return t; };
    const auto all = items(c->active());
    const auto finish = [&](ProgressDialog* p) {
        p->setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(until([&] { return p->finished(); }));
        QStringList said{p->problems()};
        for (auto* l : p->findChildren<QLabel*>()) said << l->text();
        delete p;
        return said.join("|");
    };
    const QString found = finish(verifyFiles(c.get(), {all[0], all[1], all[0]}, &w));
    CHECK(found.startsWith(bad + ": is damaged") && !found.contains(good + ": ") && found.contains("Done, with problems: 1 of 2 cannot be read without errors"));
    CHECK(finish(verifyFiles(c.get(), {all[0]}, &w)).contains("Done: no errors found"));
    CHECK(finish(measureDecoding(c.get(), {all[0], all[2]}, &w)).contains(QRegularExpression("Done: 0:06 of sound in [0-9.]+ s, .*x realtime")));

    // Deleting asks first
    const uint64_t first = c->active(), other = c->lists().create("Other");
    c->lists().insert(other, 0, {all[2], all[0], all[2]});
    c->edited();
    const auto ask = [&](const char* button) {
        QMenu m;
        addFileActions(&m, c.get(), {all[2]}, &w);
        for (auto* a : m.actions()) if (a->text() == "Delete file...") a->trigger();
        QPointer<QMessageBox> box = w.findChild<QMessageBox*>("delete_files");
        CHECK(box && box->text().contains(last) && box->defaultButton() == box->button(QMessageBox::Cancel));
        for (auto* b : box->buttons()) if (b->text().remove('&') == button) { b->click(); break; }
        CHECK(until([&] { return !box; }));
    };
    ask("Cancel");
    CHECK(QFile::exists(last) && items(first).size() == 3);
    if (!QFile::exists("/.flatpak-info")) { // there the desktop does it
        ask("Move to trash");
        CHECK(until([&] { return !QFile::exists(last) && items(first).size() == 2; }));
        CHECK(items(other).size() == 1 && items(other)[0]->path == all[0]->path);
        CHECK(QFile::exists(good) && QFile::exists(bad));
        CHECK(QFile::exists(qt(path("data/Trash/files/last.wav"))) && QFile::exists(qt(path("data/Trash/info/last.wav.trashinfo"))));
        CHECK(!finish(deleteFiles(c.get(), {path("missing.wav")}, &w)).isEmpty() && items(first).size() == 2);
    }

    // As a playlist
    QTimer::singleShot(200, [&] { auto* d = w.findChild<QFileDialog*>(); CHECK(d); d->findChild<QLineEdit*>("fileNameEdit")->setText(qt(path("saved.m3u8"))); QMetaObject::invokeMethod(d, "accept"); });
    saveTracks({all[1], all[0]}, &w);
    QFile saved(qt(path("saved.m3u8")));
    CHECK(saved.open(QIODevice::ReadOnly));
    const QByteArray text = saved.readAll();
    CHECK(text.contains("bad.wav") && text.indexOf("bad.wav") < text.indexOf("good.wav"));

    // The marks
    auto *play = action(w, "Playback", "Play"), *pause = action(w, "Playback", "Pause"), *stop = action(w, "Playback", "Stop");
    const auto marks = [&](bool playing, bool paused) { return until([&] { return play->isChecked() == playing && pause->isChecked() == paused; }); };
    CHECK(marks(false, false));
    pause->trigger(); // nothing plays
    CHECK(marks(false, false));
    c->playItem(first, 0);
    CHECK(marks(true, false));
    pause->trigger();
    CHECK(marks(true, true));
    play->trigger();
    CHECK(marks(true, false));
    play->trigger(); // stays
    CHECK(marks(true, false));
    stop->trigger();
    CHECK(marks(false, false));
}

// Large playlists that were removed, and what can be undone, leave memory and can still come back
static void removedLists() {
    auto c = open();
    const uint64_t first = c->active(), large = c->lists().create("Large"), small = c->lists().create("Small");
    std::vector<core::TrackRef> tracks;
    for (int i = 0; i < 6000; ++i) {
        core::Track t;
        t.path = "/none/" + std::to_string(i) + ".flac";
        t.tags = {{"title", std::to_string(i)}};
        t.info = {{"codec", "FLAC"}};
        t.modified = 1;
        tracks.push_back(std::make_shared<const core::Track>(std::move(t)));
    }
    c->lists().insert(large, 0, tracks);
    c->lists().insert(small, 0, {tracks[0]});
    const std::weak_ptr<const core::Track> watched = tracks[5];
    tracks.clear();
    const QString folder = qt(path("removed-entries"));
    const auto files = [&] { return QDir(folder).entryList({"*.db"}, QDir::Files).size(); };
    const auto store = [&] { c->storeUnused(std::chrono::seconds(0)); };
    const auto whole = [&] { const auto* p = c->lists().find(large); return p && p->items.size() == 6000 && p->items[5].track->values("title")[0] == "5"; };
    c->lists().remove(small);
    c->lists().remove(large);
    c->edited();
    c->storeUnused(std::chrono::seconds(60));
    CHECK(c->lists().away().empty() && files() == 0);
    store();
    CHECK(until([&] { return watched.expired() && files() == 1; }) && c->lists().away().size() == 1);
    CHECK(c->lists().restore() == large && whole() && c->lists().all()[1].id == large);
    c->edited();
    CHECK(c->lists().restore() == small && c->lists().undo(small) && !c->lists().restore() && c->active() == first);
    store();
    CHECK(until([&] { return files() == 0; }));
    // Clearing it
    const std::weak_ptr<const core::Track> again = c->lists().find(large)->items[5].track;
    CHECK(c->lists().replace(large, {}));
    c->edited();
    store();
    CHECK(until([&] { return again.expired() && files() == 1; }) && c->lists().undo(large) && whole() && c->lists().undo(large) && c->lists().find(large)->items.empty());
    CHECK(c->lists().redo(large) && whole());
    c->edited();
    // It cannot be read: nothing happens
    const std::weak_ptr<const core::Track> gone = c->lists().find(large)->items[5].track;
    CHECK(c->lists().replace(large, {}));
    store();
    CHECK(until([&] { return gone.expired() && files() == 1 && c->lists().away().size() == 1; })); // it is written, however slow the disk. Until then it comes from memory
    for (auto& f : QDir(folder).entryList(QDir::Files)) CHECK(QFile::rename(folder + "/" + f, folder + "/x" + f));
    CHECK(!c->lists().undo(large) && c->lists().find(large)->items.empty() && !c->console().filter("Cannot bring the entries back").isEmpty());
    for (auto& f : QDir(folder).entryList(QDir::Files)) if (!f.startsWith("x")) CHECK(QFile::remove(folder + "/" + f));
    for (auto& f : QDir(folder).entryList({"x*"}, QDir::Files)) CHECK(QFile::rename(folder + "/" + f, folder + "/" + f.mid(1)));
    CHECK(c->lists().undo(large) && whole());
    // It cannot be written: it stays
    c->lists().remove(large);
    c->edited();
    QDir(folder).removeRecursively();
    { QFile f(folder); CHECK(f.open(QIODevice::WriteOnly)); }
    store();
    CHECK(until([&] { return !c->console().filter("stay in memory").isEmpty() && c->lists().away().empty(); }));
    QFile::remove(folder);
    store();
    CHECK(until([&] { return files() == 1; }));
    c.reset();
    CHECK(!QFile::exists(folder));
}

static void playing_time() { // in a column, by its old and new names
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("a.wav", 20), wav("b.wav", 7)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    setPlaylistStyle(c.get(), {{"Length", "[%_time_elapsed% / ]%_length%", 120}, {"Left", "[%playback_time_remaining%]", 80}}, "");
    auto* m = w.playlist()->model();
    const auto text = [&](int row, int column = 0) { return m->index(row, column).data().toString(); };
    CHECK(text(0) == "0:20" && text(1) == "0:07" && text(0, 1).isEmpty());
    std::set<int> rows;
    size_t told = 0;
    QObject::connect(m, &QAbstractItemModel::dataChanged, m, [&](const QModelIndex& from, const QModelIndex& to) { if (from.row() == to.row()) { rows.insert(from.row()); ++told; } });
    c->playItem(c->active(), 0);
    CHECK(until([&] { return text(0) == "0:02 / 0:20"; }) && text(1) == "0:07" && (text(0, 1) == "0:17" || text(0, 1) == "0:18")); // rounded down
    CHECK(rows == std::set<int>{0} && told >= 1 && told <= 4); // once a second, and only that row
    setPlaylistStyle(c.get(), loadColumns(c->settings()), "Group"); // whose header is the first row
    rows.clear();
    CHECK(until([&] { return rows == std::set<int>{1}; }) && text(1).startsWith("0:0") && text(1).endsWith(" / 0:20"));
    c->stop();
    CHECK(until([&] { return text(1) == "0:20"; }));
}

static void playlists() {
    const QStringList files{wav("a.wav", 1), wav("b.wav", 1), wav("c.wav", 1)};
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->addFiles(files, c->active(), 0);
        CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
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
    { // Changes are written a moment later, without anybody asking
        c->lists().rename(c->active(), "Kept meanwhile");
        c->edited();
        CHECK(until([&] {
            try { for (auto& p : library::PlaylistStore(path("playlists.db")).load()) if (p.name == "Kept meanwhile") return true; } catch (const std::exception&) {} // it may be at it
            return false;
        }, 10000));
    }
}

// Files are listed before their tags are read.
static void unread() {
    QFile bad(qt(path("bad.flac")));
    CHECK(bad.open(QIODevice::WriteOnly) && bad.write("nothing") == 7);
    bad.close();
    const QString good = wav("good.wav", 5), list = qt(path("list.m3u"));
    QFile m3u(list);
    CHECK(m3u.open(QIODevice::WriteOnly) && m3u.write("#EXTINF:7,Gone\ngone.flac\ngood.wav\n") > 0);
    m3u.close();
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        size_t shown = 0;
        QObject::connect(c.get(), &Controller::listsChanged, c.get(), [&] { if (!shown) shown = c->unread() + 1000 * count(*c); });
        c->addFiles({good, bad.fileName(), qt(path("missing.wav"))}, c->active(), 0);
        CHECK(until([&] { return count(*c) > 0; }));
        CHECK(count(*c) == 2 && c->messages().size() == 1 && c->messages()[0].contains("missing.wav"));
        c->playItem(c->active(), 0); // does not wait for tags
        CHECK(c->state() == State::Playing);
        CHECK(until([&] { return !c->unread(); }) && count(*c) == 2 && c->messages().size() == 2 && c->messages()[1].contains("bad.flac")); // which stays
        CHECK(c->track() && c->track()->information("codec") && c->state() == State::Playing && c->lists().playing().index == 0);
        c->stop();
        CHECK(shown == 2000); // both, before either was read
        CHECK(c->lists().erase(c->active(), {1}));
        c->addFiles({list}, c->active(), 1);
        CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
        const auto& items = c->lists().find(c->active())->items;
        CHECK(items[1].track->values("title") == std::vector<std::string>{"Gone"} && items[1].track->length == 7 && items[2].track->length == 5);
    }
    CHECK(QFile::copy(good, qt(path("gone.flac")))); // what could not be read is tried again after a restart
    auto c = open();
    CHECK(count(*c) == 3 && c->unread() == 1);
    CHECK(until([&] { return !c->unread(); }) && c->lists().find(c->active())->items[1].track->length == 5);
}

// A playlist made on Windows, whose files are here in other places
static void foreignPlaylist() {
    CHECK(QDir(g_dir->path()).mkpath("lists/Disc") && QDir(g_dir->path()).mkpath("music/Ann"));
    wav("music/Ann/known.wav", 2);
    wav("lists/Disc/disc.wav", 3);
    const auto write = [](const char* name, const std::string& text) { QFile f(qt(path(name))); CHECK(f.open(QIODevice::WriteOnly) && f.write(text.data(), qint64(text.size())) == qint64(text.size())); };
    write("lists/Disc/disc.cue", "FILE \"disc.wav\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"A\"\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    TITLE \"B\"\n    INDEX 01 00:01:00\n");
    const auto number = [](size_t v) { std::string s; for (int i = 0; i < 4; ++i) s += char(v >> 8 * i); return s; };
    std::string texts, tracks;
    size_t count = 0;
    for (auto& [file, subsong] : std::vector<std::pair<std::string, size_t>>{{"D:\\Disc\\disc.cue", 2}, {"C:\\Music\\ann\\Known.wav", 0}, {"D:\\gone\\x.wav", 0}, {"D:\\Disc\\disc.cue", 1}, {"D:\\Disc\\disc.wav", 0}}) {
        tracks += number(0) + number(texts.size()) + number(subsong);
        texts += "file://" + file + '\0';
        ++count;
    }
    write("lists/old.fpl", "\xE1\xA0\x9C\x91\xF8\x3C\x77\x42\x85\x2C\x3B\xCC\x14\x01\xD3\xF2" + number(texts.size()) + texts + number(count) + tracks);
    write("lists/bad.fpl", "nothing");
    auto c = open();
    MainWindow w(c.get());
    c->library().addFolder(path("music"));
    c->rescan();
    CHECK(until([&] { return !c->scanning(); }) && c->library().tracks()->size() == 1);
    c->addFiles({qt(path("lists/old.fpl")), qt(path("lists/bad.fpl"))}, c->active(), 0);
    CHECK(until([&] { return count == 5 && ::count(*c) == 5 && !c->unread(); }));
    const auto& items = c->lists().find(c->active())->items;
    CHECK(items[0].track->values("title")[0] == "B" && items[3].track->values("title")[0] == "A" && items[0].track->sheet() == path("lists/Disc/disc.cue"));
    CHECK(items[1].track->path == path("music/Ann/known.wav") && items[2].track->path == "D:\\gone\\x.wav");
    CHECK(items[4].track->path == path("lists/Disc/disc.wav") && items[4].track->length == 3);
    CHECK(c->messages().size() == 1 && c->messages()[0].contains("bad.fpl"));
}

// A cue sheet's tracks stand for the file they play from, and count as one
static void counts() {
    CHECK(QDir(g_dir->path()).mkpath("music/disc"));
    wav("music/disc/disc.wav", 3);
    wav("music/other.wav", 1);
    QFile sheet(qt(path("music/disc/disc.cue")));
    CHECK(sheet.open(QIODevice::WriteOnly) && sheet.write("PERFORMER \"P\"\nTITLE \"D\"\nFILE \"disc.wav\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"A\"\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    TITLE \"B\"\n    INDEX 01 00:01:00\n") > 0);
    sheet.close();
    auto c = open();
    c->settings().setValue("album_list/view", 1); // by artist
    MainWindow w(c.get());
    c->library().addFolder(path("music"));
    c->rescan();
    // Sheets are left out at first, but what they name is known
    CHECK(until([&] { return !c->scanning(); }) && c->library().tracks()->size() == 2 && c->library().sheets()->size() == 1);
    { PreferencesDialog p(c.get(), &w); CHECK(p.findChild<QLineEdit*>("exclude")->text() == "*.cue"); p.reject(); }
    c->setFileTypes("", "");
    CHECK(c->excludedTypes().isEmpty());
    CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == 3; }) && library::countFiles(*c->library().tracks()) == 2);
    CHECK(until([&] { return !albums(w)->busy() && allMusic(albums(w)).data().toString() == "All Music (2)"; }));
    const auto* model = albums(w)->tree()->model();
    const QModelIndex root = allMusic(albums(w));
    QStringList names;
    for (int i = 0; i < model->rowCount(root); ++i) names.append(model->index(i, 0, root).data().toString());
    CHECK(names.contains("P (1)"));
    albums(w)->tree()->selectionModel()->select(root, QItemSelectionModel::Select);
    CHECK(albums(w)->selectedTracks().size() == 3);
    // The same when the folder is added itself, whether the library knows it or not
    c->addFiles({qt(path("music"))}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
    for (const bool out : {true, false}) { // without the sheet, its audio file is there as one track. The sheet still protects it
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.findChild<QLineEdit*>("exclude")->setText(out ? "*.CUE" : "");
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == (out ? 2 : 3); }));
        CHECK(c->library().sheets()->size() == 1);
        for (auto& t : *c->library().tracks()) if (out) CHECK(t.sheet().empty());
        p.reject();
    }
    { // in the preferences, where they are gone from the list as soon as that is applied
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        auto* folders = p.findChild<QListWidget*>("folders");
        folders->item(0)->setSelected(true);
        for (auto* b : p.findChildren<QPushButton*>()) if (b->text() == "Remove" && b->parentWidget() == folders->parentWidget()) b->click();
        CHECK(folders->count() == 0);
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        CHECK(c->library().tracks()->empty() && !albums(w)->tree()->model()->rowCount(allMusic(albums(w)))); // the scan has not even begun
        p.reject();
    }
    CHECK(until([&] { return !c->scanning(); }) && c->library().tracks()->empty());
    c->addFiles({qt(path("music"))}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 6 && !c->unread(); }));
    c->addFiles({qt(path("music/disc/disc.wav"))}, c->active(), 0); // asked for by itself
    CHECK(until([&] { return count(*c) == 7 && !c->unread(); }));
}

// A station that sends a tone and, every tenth of a second, the name of a song
class Radio {
    int listen_ = socket(AF_INET, SOCK_STREAM, 0);
    std::atomic<bool> quit_{false};
    std::thread thread_;
    std::mutex mutex_;
    QStringList asked_;

    void answer(int s) {
        char request[2048] = {};
        if (recv(s, request, sizeof request - 1, 0) <= 0) return;
        const std::string what = request;
        const auto say = [&](const std::string& bytes) { return ::send(s, bytes.data(), bytes.size(), MSG_NOSIGNAL) == ssize_t(bytes.size()); };
        if (what.find(" /echo") != what.npos) { // what was asked; with that status, if one is named. Two parts of a request may come one by one
            std::string all = what;
            while (all.find("\r\n\r\n") == all.npos || (all.rfind("POST", 0) == 0 && !all.ends_with("q=1"))) {
                const ssize_t n = recv(s, request, sizeof request, 0);
                if (n <= 0) break;
                all.append(request, size_t(n));
            }
            say("HTTP/1.0 " + std::string(all.find("/echo?404") != all.npos ? "404 Not Found" : "200 OK") + "\r\nX-Test: 1\r\n\r\n" + all);
            return;
        }
        if (what.rfind("GET /moved", 0) == 0) { say("HTTP/1.0 302 Found\r\nLocation: /echo?there\r\n\r\n"); return; }
        if (what.rfind("GET /list", 0) == 0) {
            say("HTTP/1.0 200 OK\r\nContent-Type: audio/x-scpls\r\n\r\n[playlist]\nFile1=live\nFile2=file:///etc/passwd\nFile3=http://127.0.0.1:1/x\nTitle3=Far away\n");
            return;
        }
        if (what.rfind("GET /json/", 0) == 0) {
            { std::lock_guard lock(mutex_); asked_.append(QString::fromStdString(what.substr(4, what.find(' ', 4) - 4))); }
            for (auto& [kind, answer] : {std::pair<std::string, std::string>{"countries", R"([{"name":"Germany","iso_3166_1":"DE"},{"name":"The United Kingdom Of Great Britain","iso_3166_1":"GB"},{"name":"Norway","iso_3166_1":"NO"}])"},
                                         {"languages", R"([{"name":"norwegian"},{"name":"english"}])"}, {"tags", R"([{"name":"jazz"},{"name":"acid jazz"},{"name":"r&b"}])"}})
                if (what.rfind("GET /json/" + kind, 0) == 0) { say("HTTP/1.0 200 OK\r\n\r\n" + answer); return; }
            std::string list = "[";
            const auto station = [&](const std::string& name, const std::string& url, int bitrate, int clicks) {
                list += (list.size() > 1 ? "," : "") + std::string("{\"stationuuid\":\"id-") + name + "\",\"name\":\" " + name + "\\n\",\"url\":\"" + url + "\",\"url_resolved\":\"" + std8(address) + "live\",\"homepage\":\"javascript:x\",\"tags\":\"jazz,<b>soul</b>\",\"country\":\"Norway\",\"codec\":\"MP3\",\"bitrate\":" + std::to_string(bitrate) + ",\"clickcount\":" + std::to_string(clicks) + "}";
            };
            if (what.find("name=nobody") == what.npos) { station("B", std8(address) + "live", 64, 900); station("A", std8(address) + "list.m3u", 320, 80); station("Bad", "file:///etc/passwd", 1, 7); }
            if (what.find("name=broken") != what.npos) list = "oops";
            say("HTTP/1.0 200 OK\r\nContent-Type: application/json\r\n\r\n" + (what.find("name=broken") != what.npos ? list : list + "]"));
            return;
        }
        if (what.rfind("GET /live", 0) != 0) { say("HTTP/1.0 404 Not Found\r\n\r\n"); return; }
        // 44.1 kHz, 16-bit, stereo, without an end
        const std::string tone = std::string("RIFF\xFF\xFF\xFF\xFFWAVEfmt \x10\0\0\0\1\0\2\0\x44\xAC\0\0\x10\xB1\2\0\4\0\x10\0data\xFF\xFF\xFF\xFF", 44) + std::string(20 * 176400, 1);
        say("HTTP/1.0 200 OK\r\nContent-Type: audio/wav\r\nicy-name: Test Radio\r\nicy-br: 1411\r\nicy-metaint: 17640\r\n\r\n");
        const auto begun = std::chrono::steady_clock::now();
        for (size_t n = 0; !quit_ && (n + 1) * 17640 < tone.size(); ++n) {
            std::string song = n < 30 ? "StreamTitle='Band - First';" : n < 60 ? "StreamTitle='';" : "StreamTitle='Second';";
            song.resize((song.size() + 15) / 16 * 16);
            if (!say(tone.substr(n * 17640, 17640) + char(song.size() / 16) + song)) return;
            while (!quit_ && n > 40 && std::chrono::steady_clock::now() - begun < std::chrono::milliseconds((n - 40) * 90)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        while (!quit_) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

public:
    QString address;
    QStringList asked() { std::lock_guard lock(mutex_); return asked_; } // of the list of stations
    Radio() {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof a;
        CHECK(bind(listen_, reinterpret_cast<sockaddr*>(&a), size) == 0 && listen(listen_, 16) == 0 && getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &size) == 0);
        address = QString("http://127.0.0.1:%1/").arg(ntohs(a.sin_port));
        thread_ = std::thread([this] {
            std::vector<std::thread> each;
            for (int s; (s = accept(listen_, nullptr, nullptr)) >= 0;) each.emplace_back([this, s] { answer(s); shutdown(s, SHUT_RDWR); close(s); });
            for (auto& t : each) t.join();
        });
    }
    ~Radio() { quit_ = true; shutdown(listen_, SHUT_RDWR); thread_.join(); close(listen_); }
};

// A web server with one file, which stops in the middle of the first answer
class FileServer {
    const int listen_ = socket(AF_INET, SOCK_STREAM, 0);
    const QByteArray file_;
    const qsizetype first_;
    std::atomic<bool> quit_{false};
    std::thread thread_;
    std::mutex mutex_;
    std::vector<qsizetype> asked_;

    void answer(int s) {
        char request[4096] = {};
        if (recv(s, request, sizeof request - 1, 0) <= 0) return;
        const std::string what = request;
        const size_t range = what.find("bytes=");
        const qsizetype from = range == what.npos ? 0 : std::strtoll(what.c_str() + range + 6, nullptr, 10);
        bool begins;
        { std::lock_guard lock(mutex_); begins = asked_.empty(); asked_.push_back(from); }
        const auto say = [&](const QByteArray& b) { return ::send(s, b.data(), size_t(b.size()), MSG_NOSIGNAL) == b.size(); };
        say("HTTP/1.1 206 Partial Content\r\nAccept-Ranges: bytes\r\nContent-Type: audio/wav\r\nConnection: close\r\nContent-Length: " + QByteArray::number(file_.size() - from) + "\r\nContent-Range: bytes " + QByteArray::number(from) + "-" + QByteArray::number(file_.size() - 1) + "/" + QByteArray::number(file_.size()) + "\r\n\r\n");
        if (!begins) { say(file_.mid(from)); return; }
        say(file_.first(first_));
        while (!quit_ && recv(s, request, 1, MSG_DONTWAIT) != 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

public:
    QString address;
    std::vector<qsizetype> asked() { std::lock_guard lock(mutex_); return asked_; } // where each answer began
    FileServer(QByteArray file, qsizetype first) : file_(std::move(file)), first_(first) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof a;
        CHECK(bind(listen_, reinterpret_cast<sockaddr*>(&a), size) == 0 && listen(listen_, 16) == 0 && getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &size) == 0);
        address = QString("http://127.0.0.1:%1/file.wav").arg(ntohs(a.sin_port));
        thread_ = std::thread([this] {
            std::vector<std::thread> each;
            for (int s; (s = accept(listen_, nullptr, nullptr)) >= 0;) each.emplace_back([this, s] { answer(s); shutdown(s, SHUT_RDWR); close(s); });
            for (auto& t : each) t.join();
        });
    }
    ~FileServer() { quit_ = true; shutdown(listen_, SHUT_RDWR); thread_.join(); close(listen_); }
};

static void advancedPage() {
    CHECK(QDir(g_dir->path()).mkpath("album"));
    const auto picture = [](const char* name, Qt::GlobalColor colour) { QImage i(64, 64, QImage::Format_RGB32); i.fill(colour); CHECK(i.save(qt(path(name)))); };
    picture("album/cover.png", Qt::red);
    picture("album/scan.png", Qt::blue);
    const auto file = wav("album/1.wav", 1);
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        w.layout()->setLayout(QJsonObject{{"type", "artwork"}});
        c->addFiles({file}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1; }));
        c->setSelection({c->lists().find(c->active())->items[0].track});
        auto* art = w.layout()->findChild<ArtworkPanel*>();
        const auto shows = [&](Qt::GlobalColor colour) { return until([&] { return art->grab().toImage().pixelColor(art->width() / 2, art->height() / 2) == QColor(colour); }); };
        CHECK(shows(Qt::red));

        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.showPage("Advanced");
        p.show();
        auto* tree = p.findChild<QTreeWidget*>("advanced");
        auto* filter = p.findChild<QLineEdit*>("advanced_filter");
        const auto item = [&](const QString& name) { const auto found = tree->findItems(name, Qt::MatchStartsWith | Qt::MatchRecursive); CHECK(found.size() == 1); return found[0]; };
        const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
        const auto edit = [&](const QString& name) { // as a click on the value does
            emit tree->itemClicked(item(name), 1);
            for (auto* e : tree->viewport()->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) if (e->isVisible()) return e;
            CHECK(!"an editor");
            return static_cast<QWidget*>(nullptr);
        };
        CHECK(item("Files")->text(1) == "2 s" && item("Wait")->text(1) == "15 s" && !item("Files")->font(0).bold());
        auto* names = qobject_cast<QLineEdit*>(edit("Names of"));
        CHECK(names && names->text() == "front;cover;%filename%;%album%;folder");
        names->setText("scan; cover");
        apply(); // with the editor still open
        CHECK(c->settings().value("advanced/cover_names") == "scan; cover" && item("Names of")->font(0).bold() && shows(Qt::blue));
        auto* wait = qobject_cast<QSpinBox*>(edit("Wait"));
        CHECK(wait && wait->maximum() == 120);
        wait->setValue(33);
        apply();
        CHECK(advanced(c->settings(), "patience") == 33 && item("Wait")->text(1) == "33 s");
        item("Prefer picture")->setCheckState(0, Qt::Checked);
        apply();
        CHECK(advanced(c->settings(), "cover_files_first").toBool());

        filter->setText("SERVER");
        CHECK(!item("Wait")->isHidden() && item("Files")->isHidden() && item("Display")->isHidden() && !item("Stations")->isHidden());
        filter->setText("networking");
        CHECK(!item("Attempts")->isHidden() && item("Playback")->isHidden());
        filter->clear();
        CHECK(!item("Files")->isHidden());

        p.findChild<QPushButton*>("reset_page")->click();
        CHECK(item("Wait")->text(1) == "15 s" && item("Prefer picture")->checkState(0) == Qt::Unchecked && advanced(c->settings(), "patience") == 33);
        apply();
        c->settings().beginGroup("advanced");
        CHECK(c->settings().allKeys().isEmpty());
        c->settings().endGroup();
        CHECK(shows(Qt::red));
        for (auto& [value, read] : {std::pair<QVariant, QVariant>{1000, 120}, {-5, 3}, {"text", 15}}) {
            c->settings().setValue("advanced/patience", value);
            CHECK(advanced(c->settings(), "patience") == read);
        }
        c->settings().remove("advanced/patience");
    }
}
static void tagging() {
    const auto mp3 = [](const char* name) { // silence
        const QString file = qt(path(name));
        QFile f(file);
        QByteArray frame("\xFF\xFB\x90\x00", 4);
        frame.resize(417, '\0');
        CHECK(f.open(QIODevice::WriteOnly) && f.write(frame.repeated(40)) == 40 * 417);
        return file;
    };
    const QString a = mp3("a.mp3"), b = mp3("b.mp3"), other = wav("c.wav", 1);
    using library::kId3v1, library::kId3v2, library::kApe, library::Mp3Tags;
    const auto has = [](const QString& f) { return library::mp3Tags(f.toStdString()); };
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({a, b, other}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3; }));
    const auto track = [&](size_t i) { return c->lists().find(c->active())->items[i].track; };
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };

    // The options are for files without tags
    {
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.showPage("Advanced");
        p.show();
        auto* tree = p.findChild<QTreeWidget*>("advanced");
        const auto item = [&](const char* name) { const auto found = tree->findItems(name, Qt::MatchStartsWith | Qt::MatchRecursive); CHECK(found.size() == 1); return found[0]; };
        CHECK(item("Kinds of tags")->text(1) == "ID3v2 + ID3v1");
        emit tree->itemClicked(item("Kinds of tags"), 1);
        QPointer<QComboBox> box = tree->viewport()->findChild<QComboBox*>();
        CHECK(box && box->count() == 4 && box->currentIndex() == 0);
        box->setCurrentIndex(1);
        emit box->activated(1);
        CHECK(item("Kinds of tags")->text(1) == "ID3v2" && until([&] { return !box; }));
        item("Write ID3v2.3")->setCheckState(0, Qt::Checked);
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    }
    library::writeTags(a.toStdString(), {{"title", {"One"}}, {"mood", {"Calm"}}});
    CHECK(has(a) == (Mp3Tags{kId3v2, 3}));
    for (const char* key : {"advanced/mp3_tags", "advanced/mp3_old_id3v2"}) c->settings().remove(key);
    c->applyAdvanced();
    library::writeTags(b.toStdString(), {{"title", {"Two"}}});
    CHECK(has(b) == (Mp3Tags{kId3v2 | kId3v1, 4}));

    // The menu
    const auto offered = [&](std::vector<size_t> which) {
        std::vector<core::TrackRef> t;
        for (auto i : which) t.push_back(track(i));
        QMenu menu;
        addTaggingActions(&menu, c.get(), t, &w);
        CHECK(menu.actions().size() == 5 && menu.actions()[2]->isEnabled() && menu.actions()[3]->isEnabled() && menu.actions()[4]->isEnabled());
        return menu.actions()[0]->isEnabled();
    };
    CHECK(offered({0}) && offered({0, 2}) && !offered({2}));

    // One file: shows what it has
    const auto box = [](TagTypesDialog* d, const char* name) { return d->findChild<QCheckBox*>(name); };
    {
        TagTypesDialog d(c.get(), {track(0)}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        d.show();
        auto* version = d.findChild<QComboBox*>("version");
        CHECK(until([&] { return !box(&d, "id3v1")->isChecked(); }) && box(&d, "id3v2")->isChecked() && !box(&d, "ape")->isChecked() && version->currentData() == 3);
        auto* run = d.findChild<QDialogButtonBox*>()->buttons()[0];
        for (auto* button : d.findChild<QDialogButtonBox*>()->buttons()) if (button->text().contains("Update")) run = button;
        CHECK(run->isEnabled());
        box(&d, "id3v2")->click();
        CHECK(!run->isEnabled() && !version->isEnabled());
        box(&d, "ape")->click();
        CHECK(run->isEnabled());
        CHECK(finish(d.start()).isEmpty());
        CHECK(has(a).kinds == kApe && until([&] { return track(0)->values("mood") == std::vector<std::string>{"Calm"}; }) && track(0)->values("title") == std::vector<std::string>{"One"});
    }
    { // Several, of which one is not an MP3 file and one is there twice
        TagTypesDialog d(c.get(), {track(0), track(1), track(2), track(1)}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(d.windowTitle().contains("2 files") && box(&d, "id3v2")->isChecked() && box(&d, "id3v1")->isChecked());
        box(&d, "id3v1")->click();
        CHECK(finish(d.start()).isEmpty());
        CHECK(has(a) == (Mp3Tags{kId3v2, 4}) && has(b) == (Mp3Tags{kId3v2, 4}));
    }
    { // A file that is not what its name says
        QFile f(b);
        CHECK(f.open(QIODevice::WriteOnly) && f.write("words") == 5);
        f.close();
        TagTypesDialog d(c.get(), {track(1)}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(finish(d.start()).contains("b.mp3"));
    }
}
// What components ask servers for
static void askServers() {
    Radio server;
    const auto ask = [&](const std::string& method, const std::string& path, const std::string& headers = "", const std::string& body = "", std::function<bool()> unwanted = [] { return false; }) {
        bridge::SourceQuestion q;
        q.method = method; q.path = path.find("://") == path.npos ? std8(server.address) + path : path; q.headers = headers; q.body.assign(body.begin(), body.end());
        bridge::SourceAnswer a;
        std::string problem;
        std::thread([&] { try { askServer(q, a, unwanted); } catch (const std::exception& e) { problem = *e.what() ? e.what() : "?"; } }).join(); // none of Qt's
        return std::tuple(a.status, std::string(a.body.begin(), a.body.end()), a.headers, problem);
    };
    const auto has = [](const std::string& text, const char* what) { return QString::fromStdString(text).contains(what, Qt::CaseInsensitive); };
    {
        const auto [status, body, headers, problem] = ask("GET", "echo", "Cookie: appver=2.0.2\r\ncharset: utf-8\r\n");
        CHECK(problem.empty() && status == "200 OK" && body.rfind("GET /echo ", 0) == 0 && has(headers, "x-test: 1\r\n"));
        CHECK(has(body, "cookie: appver=2.0.2\r\n") && has(body, "charset: utf-8\r\n") && has(body, "user-agent: " APP_NAME "/"));
    }
    {
        const auto [status, body, headers, problem] = ask("POST", "echo", "User-Agent: own\r\nContent-Type: text/x\r\n", "q=1");
        CHECK(problem.empty() && body.rfind("POST /echo ", 0) == 0 && body.ends_with("\r\n\r\nq=1") && has(body, "user-agent: own\r\n") && has(body, "content-type: text/x\r\n") && !has(body, APP_NAME));
    }
    {
        const auto [status, body, headers, problem] = ask("GET", "echo?404");
        CHECK(problem.empty() && status == "404 Not Found" && body.rfind("GET /echo?404", 0) == 0);
    }
    CHECK(std::get<1>(ask("GET", "moved")).rfind("GET /echo?there", 0) == 0);
    CHECK(!std::get<3>(ask("GET", "http://127.0.0.1:1/")).empty() && !std::get<3>(ask("GET", "file:///etc/passwd")).empty() && !std::get<3>(ask("PUT", "echo")).empty());
    std::atomic<int> looked{0};
    CHECK(std::get<3>(ask("GET", "live", "", "", [&] { return ++looked > 4; })) == "given up"); // has no end
    audio::setNetwork({"127.0.0.1:1"});
    CHECK(!std::get<3>(ask("GET", "echo")).empty());
    audio::setNetwork({});
}

// A web server with files that it makes up: /file?SIZE, /cut?SIZE ends in the middle, /never says nothing, /stops only the headers
class MadeUpFiles {
    int listen_ = socket(AF_INET, SOCK_STREAM, 0);
    std::atomic<bool> quit_{false};
    std::thread thread_;

    void answer(int s) {
        std::string asked;
        char b[4096];
        for (ssize_t n; asked.find("\r\n\r\n") == asked.npos && (n = recv(s, b, sizeof b, 0)) > 0;) asked.append(b, size_t(n));
        const auto say = [&](const std::string& bytes) { return ::send(s, bytes.data(), bytes.size(), MSG_NOSIGNAL) == ssize_t(bytes.size()); };
        const auto starts = [&](const char* what) { return asked.rfind(std::string("GET /") + what, 0) == 0; };
        const auto wait = [&] { char c; while (!quit_ && recv(s, &c, 1, MSG_DONTWAIT) != 0) std::this_thread::sleep_for(std::chrono::milliseconds(5)); if (!quit_) ++left; };
        if (starts("never")) return wait();
        if (starts("stops")) { say("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n"); return wait(); }
        if (starts("moved")) { say("HTTP/1.1 302 Found\r\nLocation: /file?100000\r\nContent-Length: 6\r\n\r\nmoved!"); return; }
        if (starts("missing")) { say("HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\ngone"); return; }
        if (starts("open-ended")) { say("HTTP/1.0 200 OK\r\n\r\nsome bytes"); return; }
        if (asked.find('?') == asked.npos) return; // it went before it asked
        const size_t size = std::stoul(asked.substr(asked.find('?') + 1));
        if (!say("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(size) + "\r\nX-Encoding: " + (asked.find("identity") != asked.npos ? "none" : "any") + "\r\n\r\n")) return;
        std::string part;
        for (size_t at = 0, end = starts("cut") ? size / 2 : size; at < end; at += part.size()) {
            part.resize(std::min<size_t>(end - at, 65536));
            for (size_t i = 0; i < part.size(); ++i) part[i] = char(byte(at + i));
            if (!say(part)) { ++left; return; }
            sent += part.size();
        }
    }

public:
    QString address;
    std::atomic<size_t> sent{0};
    std::atomic<int> left{0}; // how many went before the end
    static uint8_t byte(size_t at) { return uint8_t((at * 2654435761u) >> 13); }
    MadeUpFiles() {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof a;
        CHECK(bind(listen_, reinterpret_cast<sockaddr*>(&a), size) == 0 && listen(listen_, 16) == 0 && getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &size) == 0);
        address = QString("http://127.0.0.1:%1/").arg(ntohs(a.sin_port));
        thread_ = std::thread([this] {
            std::vector<std::thread> each;
            for (int s; (s = accept(listen_, nullptr, nullptr)) >= 0;) each.emplace_back([this, s] { answer(s); shutdown(s, SHUT_RDWR); close(s); });
            for (auto& t : each) t.join();
        });
    }
    ~MadeUpFiles() { quit_ = true; shutdown(listen_, SHUT_RDWR); thread_.join(); close(listen_); }
};

static size_t memoryInUse() { // resident, in bytes
    std::ifstream in("/proc/self/statm");
    size_t all = 0, resident = 0;
    in >> all >> resident;
    return resident * size_t(sysconf(_SC_PAGESIZE));
}

// Answers in parts, as for files that are larger than a message
static void webParts() {
    using Kind = bridge::SourceQuestion;
    MadeUpFiles server;
    std::mutex mutex;
    std::condition_variable came;
    std::map<uint32_t, bridge::SourceAnswer> answers;
    auto parts = std::make_unique<WebParts>([&](const bridge::SourceAnswer& a) { { std::lock_guard l(mutex); CHECK(!answers.count(a.number)); answers[a.number] = a; } came.notify_all(); });
    uint32_t last = 0;
    const auto ask = [&](const char* path) {
        Kind q;
        q.number = ++last; q.kind = Kind::Web; q.parts = true; q.method = "GET"; q.path = std8(server.address) + path;
        std::thread([&] { CHECK(parts->ask(q)); }).join(); // as from the one that reads what the worker says
        return q.number;
    };
    const auto about = [&](uint32_t kind, uint32_t source) {
        Kind q;
        q.number = kind == Kind::Close ? 0 : ++last; q.kind = kind; q.source = source;
        return parts->ask(q) ? q.number : UINT32_MAX;
    };
    const auto there = [&](uint32_t number, int ms = 10000) {
        std::unique_lock l(mutex);
        if (!came.wait_for(l, std::chrono::milliseconds(ms), [&] { return answers.count(number) > 0; })) return std::optional<bridge::SourceAnswer>();
        auto a = std::move(answers[number]);
        answers.erase(number);
        return std::optional(std::move(a));
    };
    { // Others are not for this one
        Kind q;
        q.kind = Kind::Web;
        CHECK(!parts->ask(q));
        q.kind = Kind::Read;
        CHECK(!parts->ask(q) && about(Kind::Close, 99) == UINT32_MAX);
    }
    { // A large one, in the right order. A component that takes its time holds up the server, not us
        const size_t size = 200u << 20;
        const uint32_t file = ask(("file?" + std::to_string(size)).c_str());
        const auto head = there(file);
        CHECK(head && head->problem.empty() && head->status == "200 OK" && qt(head->headers).contains("Content-Length: 209715200", Qt::CaseInsensitive) && head->body.empty());
        CHECK(qt(head->headers).contains("X-Encoding: none", Qt::CaseInsensitive)); // newer versions of Qt change the case
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        const size_t before = memoryInUse(), ahead = server.sent;
        CHECK(ahead < (24u << 20)); // with what the system holds for both sockets
        size_t at = 0, most = before, largest = 0;
        for (;;) {
            const auto a = there(about(Kind::More, file));
            CHECK(a && a->problem.empty() && a->body.size() <= (1u << 20));
            if (a->body.empty()) break;
            bool same = true;
            for (size_t i = 0; i < a->body.size(); ++i) same &= a->body[i] == MadeUpFiles::byte(at + i);
            CHECK(same);
            at += a->body.size();
            largest = std::max(largest, a->body.size());
            most = std::max(most, memoryInUse());
        }
        CHECK(at == size);
        std::printf("200 MB in parts of up to %zu KB: %zu MB sent ahead, %zu MB more in use at most\n", largest >> 10, ahead >> 20, (most - before) >> 20);
#if !defined(__SANITIZE_ADDRESS__)
        CHECK(most - before < (40u << 20));
#endif
        CHECK(there(about(Kind::More, file))->problem == "this is not open"); // it was at its end
    }
    { // Refused, moved, without a length, broken off
        uint32_t n = ask("missing");
        CHECK(there(n)->status == "404 Not Found");
        const auto gone = there(about(Kind::More, n));
        CHECK(std::string(gone->body.begin(), gone->body.end()) == "gone" && there(about(Kind::More, n))->body.empty());
        n = ask("moved");
        CHECK(there(n)->status == "200 OK");
        size_t size = 0;
        for (;;) { const auto a = there(about(Kind::More, n)); CHECK(a->problem.empty()); if (a->body.empty()) break; if (!size) CHECK(a->body[1] == MadeUpFiles::byte(1)); size += a->body.size(); }
        CHECK(size == 100000);
        n = ask("open-ended");
        CHECK(there(n)->status == "200 OK" && there(about(Kind::More, n))->body.size() == 10);
        const auto end = there(about(Kind::More, n));
        CHECK(end->body.empty() && end->problem.empty());
        n = ask("cut?3000000");
        CHECK(there(n)->problem.empty());
        size = 0;
        std::string problem;
        while (problem.empty()) { const auto a = there(about(Kind::More, n)); problem = a->problem; size += a->body.size(); CHECK(!a->body.empty() || !problem.empty()); }
        CHECK(size == 1500000);
        n = ++last;
        Kind bad;
        bad.number = n; bad.kind = Kind::Web; bad.parts = true; bad.method = "GET"; bad.path = "file:///etc/passwd";
        CHECK(parts->ask(bad) && !there(n)->problem.empty());
    }
    { // Many of one server that stay open, as of a component that plays, reads ahead and fetches covers
        const int left = server.left;
        std::vector<uint32_t> open;
        for (int i = 0; i < 12; ++i) open.push_back(ask("file?900000000"));
        int began = 0;
        for (const uint32_t n : open) if (const auto a = there(n, 3000)) began += a->problem.empty();
        std::printf("%d of 12 began\n", began);
        CHECK(began == 12);
        for (const uint32_t n : open) CHECK(about(Kind::Close, n) == 0);
        CHECK(until([&] { return server.left == left + 12; }));
    }
    { // Given up: before the headers, while a part is waited for, and with much still to come
        const int left = server.left;
        const uint32_t never = ask("never"), stops = ask("stops"), much = ask("file?900000000");
        CHECK(there(stops) && there(much));
        const uint32_t part = about(Kind::More, stops);
        CHECK(!there(part, 200));
        for (const uint32_t n : {never, stops, much}) CHECK(about(Kind::Close, n) == 0);
        CHECK(until([&] { return server.left == left + 3; }) && !there(never, 100) && !there(part, 10));
        CHECK(about(Kind::Close, never) == UINT32_MAX);
    }
    { // A server that says nothing more
        audio::Network set;
        set.patience = 1;
        audio::setNetwork(set);
        const uint32_t n = ask("stops");
        CHECK(there(n));
        std::this_thread::sleep_for(std::chrono::milliseconds(1300)); // nobody waits, so that is no reason
        CHECK(there(about(Kind::More, n))->problem == "the server does not answer" && there(ask("never"))->problem == "the server does not answer");
        audio::setNetwork({});
    }
    ask("never"); // and all of it ends with this
    parts.reset();
    CHECK(answers.empty());
}

static void network() {
    Radio station;
    auto c = open();
    PreferencesDialog p(c.get(), nullptr);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto choice = [&](const char* name) { auto* b = p.findChild<QAbstractButton*>(name); CHECK(b); return b; };
    auto* server = p.findChild<QLineEdit*>("proxy_server");
    auto* port = p.findChild<QSpinBox*>("proxy_port");
    const auto reached = [&] { // in another thread, as the station is in this one
        std::atomic<int> result{-1};
        std::thread t([&] { try { result = audio::openNative({std8(station.address + "live")})->info().format.rate == 44100; } catch (const std::exception&) { result = 0; } });
        CHECK(until([&] { return result >= 0; }));
        t.join();
        return result == 1;
    };
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    CHECK(choice("proxy_system")->isChecked() && !server->isEnabled() && port->value() == 8080 && choice("check_certificates")->isChecked());
    choice("proxy_http")->setChecked(true);
    CHECK(server->isEnabled());
    server->setText("127.0.0.1");
    port->setValue(1); // where nobody is
    choice("check_certificates")->setChecked(false);
    apply();
    CHECK(c->settings().value("proxy") == "http" && !c->settings().value("check_certificates").toBool());
    CHECK(!reached());
    choice("proxy_none")->setChecked(true);
    apply();
    CHECK(reached());
    choice("proxy_http")->setChecked(true);
    apply();
    CHECK(!reached());
    audio::setNetwork({});
    auto again = open(); // which uses what is set
    CHECK(!reached());
    CHECK(again->settings().value("proxy_port").toInt() == 1);
}
static void radio() {
    Radio station;
    auto c = open();
    MainWindow w(c.get());
    w.show();
    CHECK(action(w, "File", "Add location...")->shortcut() == QKeySequence("Ctrl+U"));
    c->addFiles({station.address + "list.pls"}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    const auto item = [&](size_t i) { return c->lists().find(c->active())->items[i].track; };
    CHECK(item(0)->path == std8(station.address + "live") && item(0)->values("title") == std::vector<std::string>{"Test Radio"} && *item(0)->information("bitrate") == "1411");
    CHECK(item(1)->values("title")[0] == "Far away" && c->messages().isEmpty()); // it was not asked, as its name is known

    { // One that nobody sees is of use only without a playlist in the layout, and empty otherwise
        auto* spare = w.findChild<TrackView*>("hidden");
        CHECK(spare && spare != w.playlist() && spare->model()->items().empty());
        const QJsonObject layout = w.layout()->layout();
        w.layout()->setLayout(QJsonObject{{"type", "properties"}});
        CHECK(w.playlist() == spare && spare->model()->items().size() == 2);
        c->edited();
        CHECK(spare->model()->items().size() == 2);
        w.layout()->setLayout(layout);
        c->edited();
        CHECK(w.playlist() != spare && spare->model()->items().empty());
    }
    auto* table = w.playlist()->model();
    const auto cell = [&](int column) { return table->index(0, column).data().toString(); };
    int songs = 0;
    QObject::connect(c.get(), &Controller::songChanged, [&] { ++songs; });
    c->playItem(c->active(), 0);
    CHECK(until([&] { return w.windowTitle().startsWith("Band - [Test Radio] First"); }));
    CHECK(cell(1) == "Band - [Test Radio]" && cell(3) == "First");
    CHECK(c->status().position < 2.7); // the next song has arrived, but is not heard yet
    CHECK(until([&] { return cell(3) == "Test Radio" && cell(1).isEmpty(); }) && c->status().position > 2.5);
    CHECK(until([&] { return cell(3) == "Second" && cell(1) == "[Test Radio]"; }) && c->status().position > 5);
    CHECK((songs == 3 || songs == 4) && item(0)->values("title")[0] == "Test Radio"); // the playlist keeps the station, which may be known a moment before its first song
    const double at = c->status().position;
    c->seek(1);
    CHECK(until([&] { return c->status().position > at + 0.3; })); // which a station cannot
    QMenu menu;
    auto* view = w.playlist();
    view->selectAll();
    view->addTrackActions(&menu, true);
    for (auto* a : menu.actions()) if (QStringList{"Convert", "File Operations", "Open containing folder"}.contains(a->text())) CHECK(!a->isEnabled());
    action(w, "Edit", "Remove dead items")->trigger();
    CHECK(count(*c) == 2);
    c->stop();
    CHECK(cell(3) == "Test Radio" && c->messages().isEmpty());
    c->addFiles({"HTTP" + station.address.mid(4) + "list.pls"}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 4 && !c->unread(); }) && item(0)->path == std8(station.address + "live") && c->messages().isEmpty());
    CHECK(audio::isStream("Https://host") && !audio::isStream("/HTTP://host"));
    CHECK(audio::openNative({"HTTP" + std8(station.address).substr(4) + "live"})->info().format.rate == 44100); // from an older playlist
    c->addFiles({station.address + "nothing"}, c->active(), 0);
    CHECK(until([&] { return c->messages().size() == 1; }) && c->messages()[0].contains("404"));
}

static void equalizerWindow() {
    const QString file = QString::fromStdString(path("loud.wav"));
    auto c = open();
    MainWindow w(c.get());
    w.show();
    auto* entry = [&] { for (auto* m : w.findChildren<QMenu*>()) if (QString(m->title()).remove('&') == "DSP") return m->actions()[0]; return static_cast<QAction*>(nullptr); }();
    entry->trigger();
    QPointer<EqualizerWindow> e = w.findChild<EqualizerWindow*>();
    CHECK(e && e->isVisible());
    auto* enabled = e->findChild<QCheckBox*>("enabled");
    const auto sliders = [&] { return e->findChildren<QSlider*>(); };
    const auto button = [&](const char* text) { for (auto* b : e->findChildren<QPushButton*>()) if (b->text() == text) return b; return static_cast<QPushButton*>(nullptr); };
    const auto saved = [&](size_t i) { return audio::EqualizerBands::from(c->readDsps(QJsonDocument::fromJson(c->settings().value("dsps").toByteArray()).array()).at(i).preset); };
    CHECK(sliders().size() == 18 && !enabled->isChecked() && c->dsps().empty());
    sliders()[3]->setValue(6); // kept, though not in use yet
    enabled->click();
    CHECK(c->dsps().size() == 1 && saved(0).gains[3] == 6 && !c->dsps()[0].component.path.empty());
    sliders()[4]->setValue(9);
    CHECK(saved(0).gains[4] == 9);
    button("Auto level")->click();
    CHECK(e->bands().gains[4] == 0 && saved(0).gains[3] == -3 && saved(0).gains[0] == -9);
    { // Drawing across the bands, only if wanted; what a fast mouse skips is filled in
        const auto before = e->bands();
        auto *first = sliders()[2], *last = sliders()[6];
        const auto mouse = [&](QEvent::Type type, QSlider* at, int y) {
            const QPointF p = first->mapFrom(e, at->geometry().topLeft() + QPoint(at->width() / 2, y));
            QMouseEvent m(type, p, first->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {});
            QApplication::sendEvent(first, &m);
        };
        const auto drag = [&] { mouse(QEvent::MouseButtonPress, first, 0); mouse(QEvent::MouseMove, last, last->height()); mouse(QEvent::MouseButtonRelease, last, last->height()); };
        drag();
        for (size_t i = 0; i < 18; ++i) CHECK(i == 2 || e->bands().gains[i] == before.gains[i]);
        e->findChild<QCheckBox*>("across")->setChecked(true);
        drag();
        CHECK(e->bands().gains[2] == 20 && e->bands().gains[3] == 10 && e->bands().gains[4] == 0 && e->bands().gains[5] == -10 && e->bands().gains[6] == -20 && e->bands().gains[7] == before.gains[7]);
        CHECK(saved(0) == e->bands() && sliders()[5]->value() == -10);
        mouse(QEvent::MouseMove, sliders()[9], 0); // no button was pressed there
        CHECK(e->bands().gains[9] == before.gains[9]);
        e->findChild<QCheckBox*>("across")->setChecked(false);
    }
    // Another before it, moved, changed and removed elsewhere: the window follows
    auto two = c->dsps();
    two.insert(two.begin(), two[0]);
    two[0].preset = audio::EqualizerBands{}.preset();
    c->setDsps(two);
    sliders()[0]->setValue(5);
    CHECK(saved(0).flat() && saved(1).gains[0] == 5);
    configureDsp(c.get(), 0, e);
    CHECK(w.findChildren<EqualizerWindow*>().size() == 1 && e->bands().flat());
    c->setDsps({});
    CHECK(!enabled->isChecked());
    // It is heard, and shown among the DSPs without any component
    PreferencesDialog p(c.get(), nullptr);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* available = p.findChild<QTreeWidget*>("available_dsps");
    const auto ours = [](const QTreeWidget* list, const QString& name) { const auto all = list->findItems(name + " (Native)", Qt::MatchExactly); CHECK(all.size() == 1); return all[0]; };
    CHECK(available->topLevelItemCount() == int(components::builtIn().dsps.size()) && ours(available, "Resampler (SoX)") && ours(available, "Crossfader"));
    emit available->itemClicked(ours(available, "Equalizer"), 1);
    CHECK(c->dsps().size() == 1 && enabled->isChecked());
    audio::EqualizerBands all;
    all.gains.fill(-20);
    e->setBands(all);
    const auto loud = [&] { double most = 0; uint32_t rate; for (double s : c->heard(4096, rate)) most = std::max(most, std::abs(s)); return most; };
    { // half of full scale, 30 s of 1 kHz
        QFile f(file);
        CHECK(f.open(QIODevice::WriteOnly));
        QByteArray a("RIFF\xFF\xFF\xFF\x7FWAVEfmt \x10\0\0\0\1\0\2\0\x44\xAC\0\0\x10\xB1\2\0\4\0\x10\0data", 40);
        const quint32 size = 30 * 176400;
        a.append(reinterpret_cast<const char*>(&size), 4);
        for (int i = 0; i < 30 * 44100; ++i) { const auto s = qint16(16384 * std::sin(2 * M_PI * 1000 * i / 44100)); for (int k = 0; k < 2; ++k) a.append(reinterpret_cast<const char*>(&s), 2); }
        f.write(a);
    }
    c->openFiles({file});
    CHECK(until([&] { return loud() > 0; }));
    CHECK(until([&] { return loud() > 0.03 && loud() < 0.07; }));
    button("Zero all")->click();
    CHECK(until([&] { return loud() > 0.4; }));
    enabled->click();
    CHECK(c->dsps().empty());
    // The resampler: heard at once, and Cancel takes it back
    const auto& resampler = components::resampler();
    c->setDsps({{components::builtIn().component, resampler.guid, resampler.name, true, resampler.defaultPreset}});
    uint32_t rate = 0;
    CHECK(until([&] { c->heard(64, rate); return rate == 48000; }));
    {
        ResamplerWindow r(c.get(), 0);
        r.show();
        auto* target = r.findChild<QComboBox*>("target");
        CHECK(target->currentText() == "48000 Hz");
        target->setCurrentIndex(target->findData(2));
        CHECK(until([&] { c->heard(64, rate); return rate == 88200; }) && r.settings().times == 2);
        for (auto* b : r.findChildren<QCheckBox*>()) if (b->text() == "44100 Hz") b->setChecked(true);
        CHECK(until([&] { c->heard(64, rate); return rate == 44100; }));
        r.reject();
        CHECK(c->dsps()[0].preset == resampler.defaultPreset && until([&] { c->heard(64, rate); return rate == 48000; }));
    }
    { // Dragged rows change places once half of the neighbour is covered, wherever the cursor is
        std::vector<components::Dsp> some;
        for (auto* guid : {"limiter", "mono-to-stereo", "swap-stereo", "stereo-to-mono"}) { const auto o = components::builtIn(guid); some.push_back({components::builtIn().component, o.guid, o.name, o.hasConfig, o.defaultPreset}); }
        c->setDsps(some);
        p.showPage("DSP Manager");
        p.show();
        QApplication::processEvents();
        auto* active = p.findChild<QTreeWidget*>("active_dsps");
        auto* floating = active->findChild<QLabel*>("floating");
        const int h = active->visualItemRect(active->topLevelItem(0)).height();
        const auto mouse = [&](QEvent::Type type, int y) {
            QMouseEvent m(type, QPointF(20, y), active->viewport()->mapToGlobal(QPointF(20, y)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {});
            QApplication::sendEvent(active->viewport(), &m);
        };
        const auto order = [&] { QString s; for (int i = 0; i < active->topLevelItemCount(); ++i) s += QString::number(active->topLevelItem(i)->data(0, Qt::UserRole).toUInt()); return s; };
        const auto chain = [&] { QString s; for (auto& d : c->dsps()) for (size_t i = 0; i < some.size(); ++i) if (some[i].guid == d.guid) s += QString::number(i); return s; };
        CHECK(h > 10 && order() == "0123");
        for (const int grip : {1, h - 2}) { // at the top or at the bottom of the row
            const int from = 2 * h + grip;
            mouse(QEvent::MouseButtonPress, from);
            mouse(QEvent::MouseMove, from - h);
            CHECK(floating->isVisible() && floating->y() == h && order() == "0213");
            mouse(QEvent::MouseMove, from - h / 2);
            CHECK(order() == "0213" || h % 2); // half and half: it stays
            mouse(QEvent::MouseMove, from - h / 2 + 2);
            CHECK(order() == "0123");
            mouse(QEvent::MouseMove, from - h / 2 - 1);
            CHECK(order() == "0213");
            mouse(QEvent::MouseMove, from - 9 * h); // several at once, and no further than the first
            CHECK(order() == "2013" && floating->y() == 0);
            mouse(QEvent::MouseMove, from + 9 * h);
            CHECK(order() == "0132" && floating->y() == 3 * h && chain() == "0123");
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(active, &escape);
            CHECK(order() == "0123" && !floating->isVisible() && p.isVisible());
            mouse(QEvent::MouseMove, from - h); // it is over, though the button is still held
            mouse(QEvent::MouseButtonRelease, from - h);
            CHECK(order() == "0123" && chain() == "0123");
        }
        mouse(QEvent::MouseButtonPress, h / 2);
        mouse(QEvent::MouseMove, h / 2 + 2 * h);
        if (qEnvironmentVariableIsSet("LUVAR_PICTURES")) p.grab().save(qEnvironmentVariable("LUVAR_PICTURES") + "/dragging.png");
        mouse(QEvent::MouseButtonRelease, h / 2 + 2 * h);
        CHECK(chain() == "1203" && order() == "0123" && !floating->isVisible());
        p.hide();
    }
    { // One with only values to set, and all of them together: this is what the player offers
        const auto skip = components::builtIn("skip-silence");
        c->setDsps({{components::builtIn().component, skip.guid, skip.name, skip.hasConfig, skip.defaultPreset}});
        DspWindow d(c.get(), 0);
        d.show();
        CHECK(DspWindow::covers(c->dsps()[0]) && d.windowTitle() == "Skip silence");
        auto* level = d.findChild<QSlider*>("level");
        level->setValue(-40);
        const auto now = [&] { return audio::SkipSilenceSettings::from(c->dsps()[0].preset); };
        CHECK(now().level == -40 && now().length == 1000);
        d.findChild<QSpinBox*>()->setValue(700);
        CHECK(now().length == 700);
        d.reject();
        CHECK(now() == audio::SkipSilenceSettings{});
        std::vector<components::Dsp> all;
        for (auto& o : components::builtIn().dsps) all.push_back({components::builtIn().component, o.guid, o.name, o.hasConfig, o.defaultPreset});
        c->setDsps(all);
        c->play();
        CHECK(until([&] { c->heard(64, rate); return rate == 48000 && loud() > 0.1; }) && c->messages().empty());
    }
    { // One from native/, whose window is made from what it says of its settings
        const auto* parametric = native::findDsp("parametric-eq");
        CHECK(parametric && !available->findItems("Parametric equalizer (Native)", Qt::MatchExactly).isEmpty());
        const auto usual = native::Settings(parametric->settings).preset();
        c->setDsps({{components::builtIn().component, parametric->id, parametric->name, true, usual}});
        CHECK(NativeDspWindow::covers(c->dsps()[0]) && until([&] { return loud() > 0.4; }));
        NativeDspWindow w(c.get(), 0);
        w.show();
        auto* text = w.findChild<QPlainTextEdit*>("filters");
        auto* ok = w.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        text->setPlainText("Preamp: -20 dB\nFilter 1: ON PK Fc 8000 Hz Gain -3.0 dB Q 2");
        CHECK(ok->isEnabled() && until([&] { return loud() > 0.03 && loud() < 0.07; }));
        const auto valid = c->dsps()[0].preset;
        text->setPlainText("Preamp: -20 dB\nFilter 1: ON PK");
        CHECK(!ok->isEnabled() && w.findChild<QLabel*>("problem")->text().startsWith("Line 2") && c->dsps()[0].preset == valid);
        w.reject();
        CHECK(c->dsps()[0].preset == usual && until([&] { return loud() > 0.4; }));
    }
    c->stop();
    e->close();
    CHECK(until([&] { return !e; }));
}
static void stations() {
    Radio server;
    CHECK(stationQuery({"", {}, {}, {"r&b soul", ""}}).contains("tag=r%26b%20soul") && !stationQuery({}).contains("tag") && !stationQuery({"", {}, {}, {"x", ""}}).contains("Exact"));
    CHECK(stationQuery({"a", {"Norway", "NO"}, {"norwegian", "norwegian"}, {}}).endsWith("name=a&countrycode=NO&language=norwegian&languageExact=true"));
    // From the best to what does not fit
    const char* uk = "United Kingdom Of Great Britain And Northern Ireland";
    const std::vector<std::pair<QString, QString>> fits{{"jazz", "Jazz"}, {"ger", "Germany"}, {"kingdom", uk}, {"orwa", "Norway"}, {"brit unit", uk}, {"usa", "United States Of America"}, {"gemrany", "Germany"}, {"nrwy", "Norway"}};
    for (size_t i = 0, last = 99; i < fits.size(); ++i) { const auto f = size_t(fuzzy(fits[i].first, fits[i].second)); CHECK(f && f < last); last = f; }
    CHECK(fuzzy("uk", uk) == fuzzy("uk", "Ukraine") && fuzzy("cote", QString::fromUtf8("C\xC3\xB4te D'Ivoire")) && fuzzy("norwegain", "norwegian") && fuzzy("r&b", "r&b"));
    CHECK(!fuzzy("usa", "Germany") && !fuzzy("xyz", uk) && !fuzzy("jazz", "metal") && !fuzzy("", "a") && !fuzzy("&", "r&b"));
    CHECK_THROWS(readStations("{}"), std::runtime_error);
    auto c = open();
    c->settings().setValue("radio/server", server.address.chopped(1));
    MainWindow w(c.get());
    w.show();
    const uint64_t mine = c->active();
    auto* entry = action(w, "View", "Internet Radio");
    entry->trigger();
    entry->trigger();
    CHECK(w.findChildren<RadioWindow*>().size() == 1);
    QPointer<RadioWindow> r = w.findChild<RadioWindow*>();
    auto *found = r->findChild<QTreeWidget*>("found"), *known = r->findChild<QTreeWidget*>("known");
    auto* words = r->findChild<QLineEdit*>("words");
    const auto note = [&] { return r->findChild<QLabel*>("note")->text(); };
    const auto button = [&](const char* text) -> QPushButton* { for (auto* b : r->findChildren<QPushButton*>()) if (b->text() == text) return b; return nullptr; };
    CHECK(r->findChild<QTabWidget*>()->currentIndex() == 1 && r->findChild<QTabWidget*>()->tabText(0) == "Known stations"); // as none is known
    CHECK(until([&] { return found->topLevelItemCount() == 2; }) && note() == "The 2 most popular stations" && !button("Play")->isEnabled());
    CHECK(found->topLevelItem(0)->text(0) == "B" && found->topLevelItem(0)->text(1) == "jazz, <b>soul</b>" && found->topLevelItem(1)->text(5) == "320 kbps");
    found->sortItems(5, Qt::AscendingOrder);
    CHECK(found->topLevelItem(0)->text(0) == "B");
    found->sortItems(0, Qt::AscendingOrder);
    CHECK(found->topLevelItem(0)->text(0) == "A");
    // The lists: chosen in them, found while typing, combined, and emptied again
    auto *land = r->findChild<FuzzyBox*>("country"), *language = r->findChild<FuzzyBox*>("language"), *tag = r->findChild<FuzzyBox*>("tag");
    CHECK(until([&] { return land->filled() && language->filled() && tag->filled(); }));
    const auto asked = [&](const char* what) { return until([&] { return server.asked().last().endsWith(what); }); };
    CHECK(land->itemText(0) == "Any country" && land->itemText(3) == "United Kingdom Of Great Britain" && tag->itemText(1) == "jazz" && land->currentIndex() == -1);
    land->setCurrentIndex(2);
    emit land->activated(2);
    CHECK(land->words() == "Norway" && asked("&countrycode=NO"));
    const auto press = [](QWidget* w, int key, const QString& text) { QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier, text); QApplication::sendEvent(w, &down); };
    for (const QChar ch : QString("acd jaz")) press(tag->lineEdit(), 0, ch);
    CHECK(tag->suggestions("jaz").size() == 2 && tag->suggestions("jaz")[0].text == "jazz");
    press(tag->lineEdit(), Qt::Key_Return, "\r");
    CHECK(tag->words() == "acid jazz" && asked("&countrycode=NO&tag=acid%20jazz&tagExact=true"));
    land->lineEdit()->clear();
    CHECK(land->value().isEmpty() && asked("limit=500&tag=acid%20jazz&tagExact=true"));
    emit tag->activated(0);
    CHECK(tag->words().isEmpty() && asked("limit=500"));
    language->choose("klingon"); // not in the list, so as it is
    CHECK(asked("&language=klingon"));
    language->choose("");
    words->setText("nobody");
    emit words->returnPressed();
    CHECK(until([&] { return note() == "Nothing found"; }) && !server.asked().filter("name=nobody").isEmpty());
    words->setText("broken");
    emit words->returnPressed();
    CHECK(until([&] { return note().contains("cannot be reached"); }));
    words->setText("jazz");
    emit words->returnPressed();
    CHECK(until([&] { return note() == "2 stations"; }));

    // Playing uses a playlist of its own, where nothing is twice, and tells the list
    for (int i = 0; i < 2; ++i) {
        found->setCurrentItem(found->topLevelItem(1));
        button("Play")->click();
        CHECK(until([&] { return c->state() == State::Playing && c->status().position > 0.1; }));
    }
    const auto* list = c->lists().find(c->active());
    CHECK(list->name == "Internet radio" && c->active() != mine && list->items.size() == 1 && list->items[0].track->values("title")[0] == "B" && c->lists().find(mine)->items.empty());
    CHECK(until([&] { return server.asked().filter("/json/url/id-B").size() == 2; }));
    CHECK(until([&] { return w.windowTitle().contains("[B]"); })); // the name from the list, above the song
    c->stop();
    c->setActive(mine);
    found->setCurrentItem(found->topLevelItem(0));
    button("Add to playlist")->click();
    CHECK(count(*c) == 1 && c->lists().find(mine)->items[0].track->path.str() == std8(server.address + "live")); // not the playlist that it has as its address
    CHECK(c->state() == State::Stopped && known->topLevelItemCount() == 1); // both have the same address here
    r->close();
    CHECK(until([&] { return !r; }));
    entry->trigger();
    r = w.findChild<RadioWindow*>();
    known = r->findChild<QTreeWidget*>("known");
    CHECK(known->topLevelItemCount() == 1 && known->topLevelItem(0)->text(0) == "A");
    CHECK(r->findChild<QTabWidget*>()->currentIndex() == 0 && note().isEmpty()); // what is known comes first, and nothing is asked for it
    known->setCurrentItem(known->topLevelItem(0));
    button("Remove")->click();
    CHECK(known->topLevelItemCount() == 0);
    c->settings().setValue("radio/server", "http://127.0.0.1:1");
    r->findChild<QTabWidget*>()->setCurrentIndex(1);
    CHECK(until([&] { return note().contains("cannot be reached"); }) && !c->console().filter("Internet radio: ").isEmpty());
}

// The playback buttons are the last to go when the window gets narrow
static void toolbar() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto bar = [&](const char* name) { return w.findChild<QToolBar*>(name); };
    for (int width = 1100; width > 0; width -= 50) {
        w.resize(width, 600);
        QApplication::processEvents();
        QString line = QString("%1 (%2):").arg(width).arg(w.width());
        for (auto* name : {"Menu", "Playback buttons", "Playback order", "Spectrum", "Volume", "Seekbar"}) line += QString(" %1+%2/%3").arg(bar(name)->x()).arg(bar(name)->width()).arg(bar(name)->sizeHint().width());
        std::puts(qPrintable(line));
        if (bar("Menu")->width() < bar("Menu")->sizeHint().width()) // the others gave way before
            CHECK(bar("Spectrum")->width() < 50 && bar("Volume")->width() < 80 && bar("Seekbar")->width() < 100 && bar("Playback order")->width() < 80);
        if (qEnvironmentVariableIsSet("LUVAR_PICTURES") && width % 200 == 0) w.grab(QRect(0, 0, w.width(), 60)).save(qEnvironmentVariable("LUVAR_PICTURES") + QString("/bar%1.png").arg(width));
        for (auto* a : bar("Playback buttons")->actions()) {
            const QWidget* b = bar("Playback buttons")->widgetForAction(a);
            CHECK(b->isVisible() && w.rect().contains(QRect(b->mapTo(&w, QPoint()), b->size())));
        }
        if (w.width() > width) break;
    }
    // Its menu: a lock at the top, the parts, and at the bottom the way back
    w.resize(1100, 600);
    const auto entry = [&](int at, auto act) {
        const std::unique_ptr<QMenu> m(w.createPopupMenu());
        const auto all = m->actions();
        CHECK(all.size() == 22 && all.first()->text() == "Lock the toolbar" && all[1]->isSeparator() && all[2]->text() == "Menu" && all[19]->text() == "Reset toolbar" && all.last()->text() == "Customize buttons...");
        act(at < 0 ? all[all.size() + at] : all[at]);
    };
    const auto before = [&] { std::vector<int> x; QApplication::processEvents(); for (auto* b : w.findChildren<QToolBar*>()) x.push_back(b->isVisible() ? b->x() : -1); return x; };
    entry(-3, [](QAction* a) { a->trigger(); });
    const auto usual = before();
    entry(0, [](QAction* a) { CHECK(!a->isChecked()); a->trigger(); });
    CHECK(!bar("Volume")->isMovable() && !bar("Menu")->isMovable());
    entry(0, [](QAction* a) { CHECK(a->isChecked()); });
    MainWindow again(c.get());
    CHECK(!again.findChild<QToolBar*>("Volume")->isMovable()); // it is remembered
    entry(0, [](QAction* a) { a->trigger(); });
    CHECK(bar("Volume")->isMovable() && before() == usual);
    bar("Spectrum")->hide();
    w.addToolBar(Qt::BottomToolBarArea, bar("Volume"));
    w.insertToolBar(bar("Menu"), bar("Seekbar"));
    CHECK(before() != usual);
    entry(-3, [](QAction* a) { a->trigger(); });
    CHECK(before() == usual && w.toolBarArea(bar("Volume")) == Qt::TopToolBarArea);
}

// A key in a long playlist looks for a title that begins with it, and does not take minutes
static void typing() {
    auto c = open();
    std::vector<core::TrackRef> tracks;
    constexpr size_t kMany = 200000;
    for (size_t i = 0; i < kMany; ++i) {
        core::Track t;
        t.path = "/none/" + std::to_string(i) + ".flac";
        t.tags = {{"artist", "A"}, {"album", std::to_string(i / 12)}, {"title", (i == kMany - 5 ? "z" : "t") + std::to_string(i)}};
        tracks.push_back(std::make_shared<core::Track>(t));
    }
    c->lists().insert(c->active(), 0, tracks);
    c->edited();
    c->lists().play(c->active(), kMany - 1); // where looking for it takes longest
    for (const char* groups : {"", kAlbumHeader}) {
        setPlaylistStyle(c.get(), defaultColumns(), groups);
        TrackView v(c.get(), true);
        v.setAttribute(Qt::WA_DontShowOnScreen);
        v.resize(800, 700);
        v.show();
        CHECK(until([&] { return v.model()->items().size() == kMany; }));
        int title = 0;
        while (v.model()->headerData(title, Qt::Horizontal, Qt::DisplayRole).toString() != "Title / track artist") ++title;
        for (const int key : {Qt::Key_X, Qt::Key_Z}) { // nowhere, and near the end
            until([] { return false; }, QApplication::keyboardInputInterval() + 50);
            v.setCurrentIndex(v.model()->index(v.model()->row(0), title));
            QElapsedTimer taken;
            taken.start();
            QKeyEvent e(QEvent::KeyPress, key, {}, QString(QChar(key)).toLower());
            QApplication::sendEvent(&v, &e);
            std::printf("%s, key %c: %lld ms\n", *groups ? "grouped" : "plain", key, static_cast<long long>(taken.elapsed()));
            CHECK(taken.elapsed() < 5000);
            CHECK(v.selection() == (key == Qt::Key_Z ? std::vector<size_t>{kMany - 5} : v.selection()));
        }
        until([&] { v.viewport()->update(); QApplication::processEvents(); return true; });
    }
}

static void toolbarHeader() {
    auto c = open();
    const QString file = wav("steps.wav", 20);
    MainWindow w(c.get());
    w.resize(1100, 600);
    w.show();
    LayoutView* l = w.layout();
    l->setLayout({{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "album_list"}}, QJsonObject{{"type", "playlist"}}}}, {"sizes", QJsonArray{300, 800}}});
    l->replace({1}, "toolbar"); // which goes above what was there
    const auto header = [&] { return l->findChild<ToolbarHeader*>(); };
    const auto shown = [&] { QApplication::processEvents(); return l->element({1})["bars"].toVariant().toStringList(); };
    CHECK(shown() == QStringList({"Playlist switcher"}) && l->element({1, 0})["type"] == "playlist" && header()->findChild<TrackView*>() == w.playlist());
    // The switcher is as wide as the playlist below it, and does what the one at the top does
    auto* box = header()->findChild<QComboBox*>();
    CHECK(header()->findChildren<QComboBox*>().size() == 1); // the others are only made once they are wanted
    CHECK(box->isVisible() && box->width() > w.playlist()->width() - 40 && box->mapTo(l, QPoint(0, box->height())).y() <= w.playlist()->mapTo(l, QPoint()).y());
    const auto first = c->active(), second = c->lists().create("Second");
    c->edited();
    CHECK(box->count() == 2 && box->currentIndex() == 0);
    box->setCurrentIndex(1);
    emit box->activated(1);
    CHECK(c->active() == second);
    c->setActive(first);
    CHECK(box->currentIndex() == 0);
    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) w.grab().save(to + "/toolbar_header.png");

    // Its own menu, with which parts it has
    const auto toggle = [&](const QString& name) {
        const std::unique_ptr<QMenu> m(header()->createPopupMenu());
        for (auto* a : m->actions()) if (a->text() == name) { a->trigger(); QApplication::processEvents(); return; }
        CHECK(!"there");
    };
    for (auto* name : {"Search", "Volume", "Seekbar", "Playback order", "Buttons"}) toggle(name);
    CHECK(shown().size() == 6 && header()->findChild<QToolBar*>("Header: Playback buttons")->actions().size() == 6);
    c->setOrder(3);
    c->setVolume(-6);
    for (auto* o : w.findChildren<QComboBox*>("order")) CHECK(o->currentIndex() == 3);
    CHECK(w.findChildren<QSlider*>("volume").size() == 2);
    for (auto* v : w.findChildren<QSlider*>("volume")) CHECK(v->value() == fromDecibels(-6));
    header()->findChild<QSlider*>("volume")->setValue(1000);
    for (auto* v : w.findChildren<QSlider*>("volume")) CHECK(v->value() == 1000);
    CHECK(c->volume() == 0);
    // Locked with all others
    auto* main = w.findChild<QToolBar*>("Volume");
    CHECK(main->isMovable() && header()->findChild<QToolBar*>("Header: Volume")->isMovable());
    toggle("Lock the toolbar");
    CHECK(!main->isMovable() && !header()->findChild<QToolBar*>("Header: Volume")->isMovable());
    toggle("Lock the toolbar");
    CHECK(main->isMovable() && header()->findChild<QToolBar*>("Header: Volume")->isMovable());

    // Searching opens the window for that, once
    auto* search = header()->findChild<QLineEdit*>("toolbar_search");
    for (auto* text : {"bach", "mozart"}) {
        search->setText(text);
        emit search->returnPressed();
        CHECK(w.findChildren<SearchDialog*>().size() == 1 && w.findChild<SearchDialog*>()->findChild<QLineEdit*>()->text() == text);
    }
    delete w.findChild<SearchDialog*>();

    // All of it is part of the layout: written, read again, and undone
    toggle("Seekbar");
    const QStringList now = shown();
    const QJsonObject all = readLayout(writeLayout(l->layout()));
    CHECK(!now.contains("Seekbar") && now.size() == 5);
    const int x = header()->findChild<QToolBar*>("Header: Volume")->x();
    l->setLayout(presets()[0].layout);
    CHECK(!header());
    CHECK(l->undo() && until([&] { return shown() == now && header()->findChild<QToolBar*>("Header: Volume")->x() == x; }));
    l->setLayout(presets()[0].layout);
    l->setLayout(all);
    CHECK(shown() == now && sameLayout(l->layout(), all));
    toggle("Reset toolbar");
    CHECK(shown() == QStringList({"Playlist switcher"}));
    // Buttons that are chosen are shown, and where there were none, the choice starts with none
    {
        auto* bar = header()->findChild<QToolBar*>("Header: Playback buttons");
        const auto customize = [&](int had, const std::function<void(ButtonsDialog&)>& how) {
            toggle("Customize buttons...");
            ButtonsDialog* d = nullptr;
            for (auto* x : w.findChildren<ButtonsDialog*>()) if (x->isVisible()) d = x;
            CHECK(d && d->names().size() == had);
            how(*d);
            d->accept();
            QApplication::processEvents();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        CHECK(!bar->isVisible());
        customize(0, [](ButtonsDialog& d) {
            auto* all = d.findChild<QListWidget*>("commands");
            all->setCurrentItem(all->findItems("Edit / Undo", Qt::MatchExactly).value(0));
            d.findChild<QPushButton*>("add")->click();
        });
        CHECK(bar->isVisible() && bar->actions().size() == 1 && shown() == QStringList({"Playlist switcher", "Playback buttons"}));
        customize(1, [](ButtonsDialog& d) { d.findChild<QPushButton*>("remove")->click(); });
        CHECK(!bar->isVisible() && shown() == QStringList({"Playlist switcher"}));
        toggle("Buttons"); // ticked by itself, it has the usual ones
        CHECK(bar->isVisible() && bar->actions().size() == 6);
        customize(6, [](ButtonsDialog&) {});
        CHECK(bar->isVisible() && bar->actions().size() == 6);
        toggle("Buttons");
    }
    // Without any part it stays, to be clicked, also when it is read again
    toggle("Playlist switcher");
    for (int i = 0; i < 2; ++i) {
        auto* empty = header()->findChild<QToolBar*>("Header: empty");
        CHECK(shown().isEmpty() && empty->isVisible() && empty->height() > 10 && header()->childAt(empty->geometry().center()));
        if (i == 0) l->setLayout(readLayout(writeLayout(l->layout())));
    }
    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) w.grab().save(to + "/toolbar_empty.png");
    toggle("Volume");
    CHECK(shown() == QStringList({"Volume"}) && !header()->findChild<QToolBar*>("Header: empty")->isVisible());
    // As an import writes it, with rows and buttons, and with what is not known
    l->setLayout({{"type", "toolbar"}, {"bars", QJsonArray{"Playback buttons", "Nothing", "|Playlist switcher"}}, {"buttons", QJsonArray{"Playback / Stop", "", "File / Preferences"}}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}}}});
    QApplication::processEvents();
    auto *buttons = header()->findChild<QToolBar*>("Header: Playback buttons"), *lists = header()->findChild<QToolBar*>("Header: Playlist switcher");
    CHECK(buttons->actions().size() == 3 && buttons->actions()[0]->text().remove('&') == "Stop" && lists->y() > buttons->y());
    CHECK(l->layout()["bars"].toVariant().toStringList() == QStringList({"Playback buttons", "|Playlist switcher"}) && l->layout()["buttons"].toArray().size() == 3);
    // While the layout is edited, its menu has the same
    QMenu m;
    l->fillMenu(&m, {});
    QMenu* bars = nullptr;
    for (auto* a : m.actions()) if (a->text() == "Toolbars") bars = a->menu();
    CHECK(bars && bars->actions().size() > 12);
    l->remove({0});
    CHECK(header() && !w.playlist()->isVisible());
}
static void formatHelp() { // as a component asks for it
    auto c = open();
    MainWindow w(c.get());
    w.show();
    for (int i = 0; i < 2; ++i) emit c->helpWanted();
    const auto all = w.findChildren<QDialog*>("format_help");
    CHECK(all.size() == 1 && all[0]->isVisible());
    auto* view = all[0]->findChild<QTextBrowser*>();
    const QString text = view->toPlainText();
    CHECK(text.startsWith("Title formatting") && text.contains("%play_count%") && text.contains("$blend(") && text.contains("%queue_total%"));
    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) all[0]->grab().save(to + "/format_help.png");
    all[0]->close();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    emit c->helpWanted();
    CHECK(w.findChildren<QDialog*>("format_help").size() == 1);
    const auto choose = [&](const QString& name) { for (auto& i : commands(&w)) if (i.name == name) return i.action->trigger(), true; return false; };
    CHECK(choose("Help / Title formatting help") && w.findChildren<QDialog*>("format_help").size() == 1);
    for (int i = 0; i < 2; ++i) CHECK(choose("Help / Search query syntax"));
    const auto searches = w.findChildren<QDialog*>("query_help");
    CHECK(searches.size() == 1 && searches[0]->isVisible());
    auto* query = searches[0]->findChild<QTextBrowser*>();
    CHECK(query->toPlainText().startsWith("Searches") && query->toPlainText().contains("DURING LAST 2 WEEKS") && query->toPlainText().contains("SORT BY"));
    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) searches[0]->grab().save(to + "/query_help.png");
    w.findChild<QDialog*>("format_help")->close();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    emit query->anchorClicked(QUrl("titleformat.md")); // is here, too
    CHECK(w.findChildren<QDialog*>("format_help").size() == 1);
    { // From a field of a window that blocks the main one
        QDialog d(&w);
        auto* field = new QLineEdit(&d);
        d.open();
        showQueryHelp(field);
        CHECK(d.findChildren<QDialog*>("query_help").size() == 1 && w.findChildren<QDialog*>("query_help").size() == 1);
    }
    showQueryHelp(&w);
    CHECK(w.findChildren<QDialog*>("query_help").size() == 1);
}
static void attached() { // toolbars and playlist tabs come and go, and the panel below stays
    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 600);
    w.show();
    LayoutView* l = w.layout();
    const std::function<QString(const QJsonObject&)> shape = [&](const QJsonObject& o) {
        QStringList in;
        for (auto x : o["children"].toArray()) in << shape(x.toObject());
        return o["type"].toString() + (in.isEmpty() ? "" : "(" + in.join(",") + ")");
    };
    const auto now = [&] { QApplication::processEvents(); return shape(l->layout()); };
    const auto entry = [](QMenu& m, const QString& name) { for (auto* a : m.actions()) if (a->text() == name) return a; return static_cast<QAction*>(nullptr); };
    const auto press = [&](const LayoutView::Path& at, const QString& name) { QMenu m; l->fillMenu(&m, at); auto* a = entry(m, name); CHECK(a); a->trigger(); };
    const auto ticked = [&](const LayoutView::Path& at, const QString& name) { QMenu m; l->fillMenu(&m, at); auto* a = entry(m, name); return a ? int(a->isChecked()) : -1; };
    l->setLayout({{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "album_list"}}, QJsonObject{{"type", "playlist"}, {"caption", true}, {"title", "Mine"}}}}, {"sizes", QJsonArray{300, 700}}});
    const LayoutView::Path panel{1};
    CHECK(ticked(panel, "Toolbar above") == 0 && ticked(panel, "Playlist tabs above") == 0 && ticked({0}, "Toolbar above") == 0 && ticked({0}, "Playlist tabs above") == -1);
    // On and off, from the panel and from what is above it
    press(panel, "Playlist tabs above");
    CHECK(now() == "horizontal(album_list,playlist_tabs(playlist))" && l->element(panel)["title"] == "Mine" && !l->element({1, 0}).contains("title"));
    press({1, 0}, "Toolbar above");
    CHECK(now() == "horizontal(album_list,playlist_tabs(toolbar(playlist)))");
    for (const LayoutView::Path& at : {LayoutView::Path{1}, {1, 0}, {1, 0, 0}}) CHECK(ticked(at, "Toolbar above") == 1 && ticked(at, "Playlist tabs above") == 1);
    press({1, 0, 0}, "Playlist tabs above");
    CHECK(now() == "horizontal(album_list,toolbar(playlist))" && l->element(panel)["title"] == "Mine");
    // Its own menu says what stays and what goes
    {
        QMenu m;
        l->fillMenu(&m, panel);
        CHECK(entry(m, "Cut with Playlist view") && entry(m, "Copy with Playlist view") && !entry(m, "Remove") && !entry(m, "Replace UI element") && !entry(m, "Change to"));
    }
    press(panel, "Remove Toolbar, keep Playlist view");
    CHECK(now() == "horizontal(album_list,playlist)" && l->element(panel)["title"] == "Mine" && l->element(panel)["caption"].toBool());
    CHECK(l->undo() && now() == "horizontal(album_list,toolbar(playlist))");
    // Also with the layout not being edited
    {
        const std::unique_ptr<QMenu> m(l->findChild<ToolbarHeader*>()->createPopupMenu());
        entry(*m, "Remove this toolbar")->trigger();
    }
    CHECK(until([&] { return now() == "horizontal(album_list,playlist)"; }));
    // Splitting keeps what is there, also with a toolbar above or if it is a splitter itself. It is no matter of replacing
    {
        QMenu m, around;
        l->fillMenu(&m, panel);
        l->fillMenu(&around, {});
        for (auto* menu : {&m, &around}) for (auto* a : entry(*menu, "Replace UI element")->menu()->actions()) CHECK(!a->text().startsWith("Splitter") && a->text() != "Tabs");
        CHECK(!entry(m, "Change to") && entry(around, "Change to")->menu()->actions().size() == 2 && entry(*entry(around, "Add UI element")->menu(), "Tabs"));
        entry(*entry(around, "Change to")->menu(), "Splitter (top/bottom)")->trigger();
        CHECK(now() == "vertical(album_list,playlist)" && l->undo());
    }
    const auto splits = [&](const LayoutView::Path& at, const QString& name, const QString& then) { press(at, name); CHECK(now() == then && l->undo()); };
    splits(panel, "Split left/right", "horizontal(album_list,horizontal(playlist,empty))");
    splits(panel, "Split top/bottom", "horizontal(album_list,vertical(playlist,empty))");
    splits(panel, "Put into tabs", "horizontal(album_list,tabs(playlist,empty))");
    splits({}, "Split top/bottom", "vertical(horizontal(album_list,playlist),empty)");
    splits({}, "Split left/right", "horizontal(horizontal(album_list,playlist),empty)");
    press(panel, "Toolbar above");
    splits(panel, "Split top/bottom", "horizontal(album_list,vertical(toolbar(playlist),empty))");
    splits({1, 0}, "Split top/bottom", "horizontal(album_list,toolbar(vertical(playlist,empty)))");
    press(panel, "Toolbar above");
    CHECK(now() == "horizontal(album_list,playlist)");
    // Both together can still go
    press(panel, "Toolbar above");
    press({1, 0}, "Remove");
    CHECK(now() == "horizontal(album_list,toolbar(empty))");
    press(panel, "Remove");
    CHECK(now() == "album_list");
    // The whole window's only panel
    press({}, "Toolbar above");
    CHECK(now() == "toolbar(album_list)");
    press({}, "Toolbar above");
    CHECK(now() == "album_list");
}
static void ownButtons() { // each toolbar has its own, chosen by a right-click on it
    auto c = open();
    QStringList saved[3];
    QJsonObject layout;
    const auto names = [](QToolBar* b) { QStringList out; for (auto* a : b->actions()) out << a->property("command").toString(); return out; };
    {
        MainWindow w(c.get());
        w.resize(1300, 600);
        w.show();
        const QJsonObject one{{"type", "toolbar"}, {"bars", QJsonArray{"Playback buttons"}}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}}}};
        w.layout()->setLayout({{"type", "horizontal"}, {"children", QJsonArray{one, one}}, {"sizes", QJsonArray{600, 600}}});
        QApplication::processEvents();
        std::vector<QToolBar*> bars{w.findChild<QToolBar*>("Playback buttons")};
        for (auto* b : w.findChildren<QToolBar*>("Header: Playback buttons")) bars.push_back(b);
        CHECK(bars.size() == 3);
        if (bars[1]->mapTo(&w, QPoint()).x() > bars[2]->mapTo(&w, QPoint()).x()) std::swap(bars[1], bars[2]);
        const char* wanted[] = {"File / Preferences", "View / Always on Top", "Edit / Undo"};
        const auto customize = [&](size_t i, const std::function<void(ButtonsDialog&)>& how) {
            QWidget* on = bars[i]->widgetForAction(bars[i]->actions().value(0));
            if (!on) on = bars[i];
            QContextMenuEvent right(QContextMenuEvent::Mouse, on->rect().center(), on->mapToGlobal(on->rect().center()));
            QApplication::sendEvent(on, &right);
            QMenu* m = nullptr;
            CHECK(until([&] { m = qobject_cast<QMenu*>(QApplication::activePopupWidget()); return m; }));
            QAction* entry = nullptr;
            for (auto* a : m->actions()) if (a->text() == "Customize buttons...") entry = a;
            CHECK(entry);
            entry->trigger();
            m->close();
            ButtonsDialog* d = nullptr;
            CHECK(until([&] { for (auto* x : w.findChildren<ButtonsDialog*>()) if (x->isVisible()) d = x; return d; }));
            CHECK(d->names() == names(bars[i]));
            how(*d);
            d->accept();
            QApplication::processEvents();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        for (size_t i = 0; i < 3; ++i) customize(i, [&](ButtonsDialog& d) {
            auto* all = d.findChild<QListWidget*>("commands");
            all->setCurrentItem(all->findItems(wanted[i], Qt::MatchExactly).value(0));
            CHECK(all->currentItem());
            d.findChild<QPushButton*>("add")->click();
        });
        // The same from the menu for the layout, while that is edited
        for (int i : {0, 1}) {
            QMenu m;
            w.layout()->fillMenu(&m, {i});
            for (auto* a : m.actions()) if (a->text() == "Toolbars") for (auto* b : a->menu()->actions()) if (b->text() == "Customize buttons...") b->trigger();
            ButtonsDialog* d = nullptr;
            for (auto* x : w.findChildren<ButtonsDialog*>()) if (x->isVisible()) d = x;
            CHECK(d && d->names() == names(bars[size_t(i) + 1]) && d->names().last() == wanted[i + 1]);
            d->reject();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        for (size_t i = 0; i < 3; ++i) { saved[i] = names(bars[i]); std::printf("%s\n", qPrintable(saved[i].join(", "))); CHECK(saved[i].size() == 7 && saved[i].last() == wanted[i]); }
        w.close();
    }
    MainWindow again(c.get()); // and still after a restart
    again.show();
    QApplication::processEvents();
    std::vector<QToolBar*> bars{again.findChild<QToolBar*>("Playback buttons")};
    for (auto* b : again.findChildren<QToolBar*>("Header: Playback buttons")) bars.push_back(b);
    CHECK(bars.size() == 3);
    if (bars[1]->mapTo(&again, QPoint()).x() > bars[2]->mapTo(&again, QPoint()).x()) std::swap(bars[1], bars[2]);
    for (size_t i = 0; i < 3; ++i) CHECK(names(bars[i]) == saved[i]);
}
static void moreToolbars() {
    auto c = open();
    const auto& eq = components::builtIn().dsps[0];
    const auto chain = [&] { return std::vector<components::Dsp>{{components::builtIn().component, eq.guid, eq.name, eq.hasConfig, eq.defaultPreset}}; };
    c->settings().setValue("dsp_presets", QJsonDocument(QJsonObject{{"Loud", Controller::writeDsps(chain())}}).toJson());
    {   // What an older version saved does not know the new parts
        QMainWindow old;
        for (auto* name : {"Playback buttons", "Menu", "Playback order", "Spectrum", "Volume", "Seekbar"}) { auto* b = old.addToolBar(name); b->setObjectName(name); }
        old.show();
        c->settings().setValue("window/toolbars", old.saveState(2));
    }
    MainWindow w(c.get());
    w.resize(1500, 600);
    w.show();
    QApplication::processEvents();
    const auto bar = [&](const char* name) { return w.findChild<QToolBar*>(name); };
    const char* more[] = {"DSP switcher", "Output switcher", "Playlist switcher", "ReplayGain mode", "Stream selector", "Oscilloscope", "Peak meter", "VU meter", "Layout editing mode"};
    CHECK(bar("Playback buttons")->x() < bar("Menu")->x());
    for (auto* name : more) CHECK(!bar(name)->isVisible());
    for (auto* name : more) bar(name)->toggleViewAction()->trigger();
    QApplication::processEvents();
    const auto apart = [&] {
        for (auto* a : w.findChildren<QToolBar*>()) for (auto* b : w.findChildren<QToolBar*>())
            if (a != b && a->isVisible() && b->isVisible() && a->geometry().intersects(b->geometry())) return false;
        return true;
    };
    for (auto* name : more) CHECK(bar(name)->isVisible() && bar(name)->y() < w.centralWidget()->y());
    CHECK(apart());
    if (qEnvironmentVariableIsSet("LUVAR_PICTURES")) w.grab(QRect(0, 0, w.width(), 90)).save(qEnvironmentVariable("LUVAR_PICTURES") + "/more_toolbars.png");
    const auto box = [&](const char* name) { return static_cast<Switcher*>(bar(name)->findChild<QComboBox*>()); };
    const auto pick = [&](const char* name, const QString& text) { auto* b = box(name); const int at = b->findText(text); CHECK(at >= 0); b->setCurrentIndex(at); emit b->activated(at); };

    // DSP presets
    CHECK(box("DSP switcher")->currentText() == "Off" && box("DSP switcher")->itemText(1) == "Loud");
    pick("DSP switcher", "Loud");
    CHECK(c->dsps().size() == 1 && box("DSP switcher")->currentText() == "Loud");
    auto changed = c->dsps();
    changed.push_back(changed[0]);
    c->setDsps(changed);
    CHECK(box("DSP switcher")->currentIndex() == -1); // a chain that is no preset
    pick("DSP switcher", "DSP Manager...");
    auto* p = w.findChild<PreferencesDialog*>();
    CHECK(p && box("DSP switcher")->currentIndex() == -1 && c->dsps().size() == 2);
    // Their page shows the preset in use, and Cancel does not take back what was chosen in the toolbar
    auto* chains = p->findChild<QComboBox*>("dsp_presets");
    const auto button = [&](const char* text) { for (auto* b : chains->parentWidget()->findChildren<QPushButton*>()) if (b->text() == text) return b; CHECK(!"there"); return static_cast<QPushButton*>(nullptr); };
    CHECK(chains->currentText().isEmpty());
    pick("DSP switcher", "Loud");
    CHECK(chains->currentText() == "Loud" && button("Save")->isEnabled());
    c->setDsps({});
    CHECK(chains->currentText() == "Off" && box("DSP switcher")->currentText() == "Off" && !button("Save")->isEnabled() && !button("Delete")->isEnabled());
    c->setDsps(changed);
    chains->setEditText("Twice");
    button("Save")->click();
    CHECK(chains->currentText() == "Twice" && chains->count() == 3 && box("DSP switcher")->currentText() == "Twice");
    button("Delete")->click();
    CHECK(chains->currentText().isEmpty() && chains->count() == 2 && box("DSP switcher")->currentIndex() == -1 && c->dspPresetNames() == QStringList({"Off", "Loud"}));
    pick("DSP switcher", "Loud");
    p->findChild<DspPage*>()->revert(); // as Cancel does
    CHECK(c->dsps().size() == 1 && chains->currentText() == "Loud");

    // ReplayGain and the device: the preferences, which are open, follow and do not put them back
    pick("ReplayGain mode", "Album gain");
    CHECK(c->settings().value("replaygain/mode").toInt() == 2);
    c->settings().setValue("replaygain/mode", 1);
    c->changeReplayGain();
    CHECK(box("ReplayGain mode")->currentText() == "Track gain");
    c->setBitPerfect(true); // which does without it, but does not forget it
    CHECK(box("ReplayGain mode")->currentText() == "No ReplayGain" && !box("ReplayGain mode")->isEnabled() && box("ReplayGain mode")->toolTip().contains("bit-perfect") && c->settings().value("replaygain/mode").toInt() == 1);
    CHECK(box("DSP switcher")->currentText() == "Off" && !box("DSP switcher")->isEnabled() && box("DSP switcher")->toolTip().contains("bit-perfect") && c->dsps().size() == 1);
    c->setBitPerfect(false);
    CHECK(box("DSP switcher")->currentText() == "Loud" && box("DSP switcher")->isEnabled() && !box("DSP switcher")->toolTip().contains("bit-perfect"));
    CHECK(box("ReplayGain mode")->currentText() == "Track gain" && box("ReplayGain mode")->isEnabled() && !box("ReplayGain mode")->toolTip().contains("bit-perfect"));
    // A desktop may close the list itself, without a word to the box: it still follows, and opens again
    auto* output = box("Output switcher");
    for (int i = 0; i < 2; ++i) {
        output->showPopup();
        CHECK(until([&] { return output->view()->isVisible(); }));
        output->view()->window()->close();
        CHECK(!output->view()->isVisible());
    }
    output->showPopup();
    CHECK(until([&] { return output->view()->isVisible(); }));
    c->setDevice("hw:CARD=Gone,DEV=0", 0);
    CHECK(output->currentText() != "hw:CARD=Gone,DEV=0"); // not while it is open
    output->view()->window()->close();
    CHECK(until([&] { return output->currentText() == "hw:CARD=Gone,DEV=0"; }));
    pick("Output switcher", "System default");
    CHECK(c->settings().value("device").toString().isEmpty() && p->findChild<DevicePicker*>()->name().isEmpty());
    for (auto* b : p->findChildren<QPushButton*>()) if (b->text().remove('&') == "OK") b->click();
    CHECK(c->settings().value("device").toString().isEmpty() && c->settings().value("replaygain/mode").toInt() == 1);

    // Playlists
    const uint64_t first = c->active(), second = c->lists().create("Second");
    c->edited();
    CHECK(box("Playlist switcher")->count() == int(c->lists().all().size()));
    pick("Playlist switcher", "Second");
    CHECK(c->active() == second);
    c->setActive(first);
    CHECK(box("Playlist switcher")->currentData(Qt::ToolTipRole).toString() == qt(c->lists().find(first)->name));
    CHECK(!box("Stream selector")->isEnabled()); // nothing plays
    c->addFiles({wav("stream.wav", 5)}, first, 0);
    CHECK(until([&] { return c->lists().find(first)->items.size() >= 1; }));
    c->playItem(first, c->lists().find(first)->items.size() - 1);
    CHECK(until([&] { return box("Stream selector")->isEnabled(); }));
    CHECK(box("Stream selector")->currentText().startsWith("PCM, ") && box("Stream selector")->currentText().endsWith("ch") && box("Stream selector")->count() == 1);
    c->stop();
    CHECK(until([&] { return !box("Stream selector")->isEnabled(); }));

    // Layout editing, by the same command as in the menu
    auto* edit = bar("Layout editing mode")->actions()[0];
    edit->trigger();
    CHECK(w.layout()->editing() && edit->isChecked());
    edit->trigger();
    CHECK(!w.layout()->editing() && !edit->isChecked());

    // Icons, only of buttons. What has none shows its name
    {
        QStringList none, some;
        for (auto& i : commands(&w)) {
            CHECK(!i.action->isIconVisibleInMenu());
            (i.action->icon().isNull() ? none : some) << i.name;
        }
        for (const char* group : {"Edit / Sort / Sort by ", "Playback / Order / ", "View / Layout / ", "View / Visualizations / "}) none.erase(std::remove_if(none.begin(), none.end(), [&](auto& n) { return n.startsWith(group); }), none.end());
        if (none != QStringList{"Library / Undo file changes", "Library / Redo file changes"}) std::fprintf(stderr, "without an icon: %s\n", qPrintable(none.join(", ")));
        CHECK(none == QStringList({"Library / Undo file changes", "Library / Redo file changes"}));
        if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) {
            QImage all(6 * 260, (int(some.size()) / 6 + 1) * 44, QImage::Format_RGB32);
            QPainter p(&all);
            for (int i = 0; i < some.size(); ++i) {
                const QPoint at(i % 6 * 260, i / 6 * 44);
                p.fillRect(QRect(at, QSize(130, 44)), QColor(239, 240, 241));
                p.fillRect(QRect(at + QPoint(130, 0), QSize(130, 44)), QColor(49, 54, 59));
                for (const bool dark : {false, true}) {
                    const QColor ink = dark ? QColor(252, 252, 252) : QColor(35, 38, 41);
                    const QIcon icon = commandIcon(some[i], ink);
                    icon.paint(&p, QRect(at + QPoint(dark ? 134 : 4, 13), QSize(18, 18)));
                    icon.paint(&p, QRect(at + QPoint(dark ? 160 : 30, 4), QSize(36, 36)));
                    p.setPen(ink);
                    p.setFont(QFont("sans", 6));
                    p.drawText(QRect(at + QPoint(dark ? 198 : 68, 2), QSize(60, 40)), Qt::AlignVCenter | Qt::TextWordWrap, some[i].section(" / ", -1));
                }
            }
            CHECK(all.save(to + "/icons.png"));
        }
    }

    // Buttons
    const auto names = [&] { QStringList out; for (auto* a : bar("Playback buttons")->actions()) out << (a->isSeparator() ? "-" : a->property("command").toString()); return out; };
    CHECK(names() == buttons::standard());
    const auto ask = [&](auto act) {
        const std::unique_ptr<QMenu> m(w.createPopupMenu());
        m->actions().last()->trigger();
        ButtonsDialog* d = nullptr;
        for (auto* i : w.findChildren<ButtonsDialog*>()) if (i->isVisible()) d = i;
        CHECK(d);
        act(*d);
        d->accept();
        QApplication::processEvents();
    };
    ask([&](ButtonsDialog& d) {
        const auto click = [&](const char* name) { d.findChild<QPushButton*>(name)->click(); };
        auto *all = d.findChild<QListWidget*>("commands"), *chosen = d.findChild<QListWidget*>("chosen");
        CHECK(chosen->count() == 6);
        chosen->setCurrentRow(0);
        click("remove");
        chosen->setCurrentRow(4);
        click("separator");
        all->setCurrentItem(all->findItems("Playback / Stop after current", Qt::MatchExactly).value(0));
        click("add");
        click("up");
        if (qEnvironmentVariableIsSet("LUVAR_PICTURES")) d.grab().save(qEnvironmentVariable("LUVAR_PICTURES") + "/buttons.png");
    });
    const QStringList mine{"Playback / Play", "Playback / Pause", "Playback / Previous", "Playback / Next", "Playback / Random", "Playback / Stop after current", "-"};
    CHECK(names() == mine);
    bar("Playback buttons")->actions()[5]->trigger();
    CHECK(c->stopAfter() && bar("Playback buttons")->actions()[5]->isChecked());
    c->setStopAfter(false);

    // All of it is remembered, and the other interface has its own
    w.close();
    MainWindow again(c.get());
    again.show();
    QApplication::processEvents();
    CHECK(again.findChild<QToolBar*>("DSP switcher")->isVisible() && again.findChild<QToolBar*>("Playback buttons")->actions().size() == 7);
    columns::switchTo(c->settings(), true);
    again.adoptInterface();
    CHECK(!again.findChild<QToolBar*>("DSP switcher")->isVisible() && again.findChild<QToolBar*>("Playback buttons")->actions().size() == 6);
    columns::switchTo(c->settings(), false);
    again.adoptInterface();
    CHECK(again.findChild<QToolBar*>("DSP switcher")->isVisible() && again.findChild<QToolBar*>("Playback buttons")->actions().size() == 7);
    const std::unique_ptr<QMenu> m(again.createPopupMenu());
    m->actions()[19]->trigger();
    CHECK(!again.findChild<QToolBar*>("DSP switcher")->isVisible() && again.findChild<QToolBar*>("Playback buttons")->actions().size() == 6);
}

static void folders() {
    for (auto* f : {"one", "two"}) CHECK(QDir(g_dir->path()).mkpath(QString("music/") + f));
    const auto add = [](const char* folder, const char* name) { wav(std::string("music/") + folder + "/" + name, 1); };
    add("one", "1.wav");
    add("two", "1.wav");
    {
        auto c = open();
        c->settings().setValue("library/automatic", false);
        for (auto* f : {"one", "two"}) c->library().addFolder(path(std::string("music/") + f));
        c->rescan();
        const auto tracks = [&] { return c->library().tracks()->size(); };
        CHECK(until([&] { return !c->scanning() && tracks() == 2; }) && !c->settings().contains("library/unfinished"));
        PreferencesDialog p(c.get(), nullptr);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.showPage("Media Library");
        p.show();
        QApplication::processEvents();
        auto* list = p.findChild<QListWidget*>("folders");
        auto* rescan = p.findChild<QPushButton*>("rescan");
        const auto click = [](QWidget* w, QPoint at) {
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent e(type, at, w->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(w, &e);
            }
        };
        const auto select = [&](int row) { click(list->viewport(), list->visualItemRect(list->item(row)).center()); };
        CHECK(list->count() == 2 && list->selectedItems().isEmpty());

        // Only the selected folder
        add("one", "2.wav");
        add("two", "2.wav");
        select(1);
        CHECK(list->selectedItems().size() == 1 && list->selectedItems()[0]->text().endsWith("two"));
        rescan->click();
        CHECK(until([&] { return !c->scanning(); }) && tracks() == 3);
        // A click below the folders or beside the list selects none, which means all
        click(list->viewport(), {5, list->viewport()->height() - 2});
        CHECK(list->selectedItems().isEmpty());
        select(0);
        CHECK(list->selectedItems().size() == 1);
        click(list->parentWidget(), {1, 1});
        CHECK(list->selectedItems().isEmpty());
        rescan->click();
        CHECK(until([&] { return !c->scanning(); }) && tracks() == 4);

        // Closed before a scan was done
        add("one", "3.wav");
        c->rescan({false, {path("music/one")}, {}});
        CHECK(c->settings().contains("library/unfinished"));
    }
    auto c = open(); // goes on, though it does not look for changes by itself
    CHECK(!c->automatic() && until([&] { return !c->scanning(); }) && c->library().tracks()->size() == 5);
    CHECK(!c->settings().contains("library/unfinished"));
}

static void outputFailure() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("a.wav", 30), wav("b.wav", 30), wav("c.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3; }));
    const auto box = [&]() -> QMessageBox* {
        for (auto* b : w.findChildren<QMessageBox*>("output_failed")) if (b->isVisible()) return b;
        return nullptr;
    };
    const auto press = [&](const QString& name) {
        for (auto* b : box()->buttons()) if (b->text().remove('&') == name) return b->click();
        CHECK(!"no such button");
    };
    int told = 0;
    QObject::connect(c.get(), &Controller::outputFailed, [&] { ++told; });
    c->settings().setValue("device", "hw:CARD=missing,DEV=0");
    c->playItem(c->active(), 1);
    CHECK(until([&] { return box(); }));
    until([] { return false; }, 500);
    CHECK(told == 1 && c->state() == State::Paused && c->lists().playing().index == 1 && c->messages().size() == 1);
    CHECK(box()->informativeText().contains("missing"));
    // In vain
    press("Try again");
    CHECK(until([&] { return told == 2 && box(); }) && c->state() == State::Paused && c->lists().playing().index == 1);
    // It works again, and goes on with the same track
    c->settings().setValue("device", "null");
    press("Try again");
    CHECK(until([&] { return c->state() == State::Playing && c->status().position > 0.1; }) && !box() && c->lists().playing().index == 1);
    // Choosing another output does the same, and stopping puts the message away
    c->settings().setValue("device", "hw:CARD=missing,DEV=0");
    c->restartOutput();
    CHECK(until([&] { return told == 3 && box(); }));
    c->settings().setValue("device", "null");
    c->restartOutput();
    CHECK(until([&] { return c->state() == State::Playing && !box(); }) && c->lists().playing().index == 1);
    c->settings().setValue("device", "hw:CARD=missing,DEV=0");
    c->playItem(c->active(), 2);
    c->restartOutput();
    CHECK(until([&] { return told == 4 && box(); }));
    c->stop();
    CHECK(until([&] { return !box(); }) && c->state() == State::Stopped);
}

// The filtered tree is as if the library had only those tracks, in each view
static void filtering() {
    auto c = open();
    MainWindow w(c.get());
    library::ScanOptions options; // enough for the search to run in the background, on several threads
    options.list = [](const std::string& folder, const auto&) {
        std::vector<core::Track> tracks;
        const bool wanted = folder == "fake://wanted";
        for (int i = 0; i < 4500; ++i) {
            const std::string artist = "Artist " + std::to_string(i % 50), album = "Album " + std::to_string(i % 200);
            core::Track t;
            t.path = folder + "/" + artist + "/" + album + "/" + std::to_string(i) + ".flac";
            t.modified = 1;
            t.length = 1;
            t.tags = {{"artist", artist}, {"album", wanted && i % 3 ? album : "Other " + album}, {"title", "Song " + std::to_string(i)}, {"genre", i % 2 ? "Rock" : "Jazz"}, {"comment", wanted ? "CAF\u00c9" : "no"}};
            tracks.push_back(std::move(t));
        }
        return tracks;
    };
    c->library().addFolder("fake://wanted");
    c->library().addFolder("fake://others");
    c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
    emit c->libraryChanged();
    auto* list = albums(w);
    auto* filter = w.findChild<QLineEdit*>("album_filter");
    auto* view = list->findChild<QComboBox*>();
    const auto text = [&] {
        CHECK(until([&] { return !list->busy(); }));
        const auto* m = list->tree()->model();
        QStringList out;
        const std::function<void(const QModelIndex&, int)> visit = [&](const QModelIndex& item, int depth) {
            out.append(QString(depth, ' ') + item.data().toString());
            list->tree()->expand(item);
            for (int i = 0; i < m->rowCount(item); ++i) visit(m->index(i, 0, item), depth + 1);
        };
        visit(allMusic(list), 0);
        return out;
    };
    std::vector<QStringList> filtered;
    for (int v = 0; v < view->count(); ++v) {
        view->setCurrentIndex(v);
        filter->setText("comment IS cafe");
        filtered.push_back(text());
        CHECK(filtered.back()[0] == "All Music (4500)");
    }
    list->tree()->selectionModel()->select(list->tree()->model()->index(0, 0, allMusic(list)), QItemSelectionModel::Select);
    CHECK(!list->selectedTracks().empty() && list->selectedTracks()[0]->path.str().starts_with("fake://wanted/"));
    // While something else is typed; what is half typed matches nothing
    for (const char* t : {"c", "comment IS", "comment IS no", "nothing like it"}) { filter->setText(t); until([] { return false; }, 105); }
    CHECK(text() == QStringList{"All Music"} && list->selectedTracks().empty());
    filter->setText("");
    CHECK(text()[0] == "All Music (9000)");
    c->library().removeFolder("fake://others");
    emit c->libraryChanged();
    for (int v = 0; v < view->count(); ++v) {
        view->setCurrentIndex(v);
        CHECK(text() == filtered[size_t(v)]);
    }
}

// Console, equalizer, library search and peak meter in the main window
static void morePanels() {
    CHECK(QDir(g_dir->path()).mkpath("found"));
    for (auto* n : {"found/abc.wav", "found/abd.wav", "found/x.wav"}) wav(n, 30);
    auto c = open();
    MainWindow w(c.get());
    w.resize(1100, 800);
    w.show();
    c->library().addFolder(path("found"));
    c->rescan();
    CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == 3; }));
    const auto one = [](const char* type) { return QJsonObject{{"type", type}}; };
    const auto with = [](const char* type, QJsonArray children) { return QJsonObject{{"type", type}, {"children", children}}; };
    const QJsonObject all = with("vertical", {with("horizontal", {one("search"), one("console")}), with("horizontal", {one("peak_meter"), one("vu_meter")}), one("equalizer")});
    w.layout()->setLayout(all);
    until([] { return false; }, 100);

    // The console begins at its end, and follows
    auto* console = w.layout()->findChild<ConsoleView*>();
    CHECK(console && console->isReadOnly() && console->toPlainText() == c->console().join('\n'));
    for (int i = 0; i < 100; ++i) c->log(QString("line %1").arg(i));
    CHECK(until([&] { return console->toPlainText().endsWith("line 99"); }) && until([&] { return console->verticalScrollBar()->value() == console->verticalScrollBar()->maximum(); }));

    // The search stays as it is in another layout, and follows the library
    auto* search = w.layout()->findChild<SearchView*>();
    auto* results = search->findChild<TrackView*>("results");
    search->findChild<QLineEdit*>()->setText("ab");
    CHECK(until([&] { return results->model()->rowCount() == 2; }));
    CHECK(w.playlist() != results);
    w.layout()->setLayout(with("horizontal", {one("playlist"), one("search")}));
    until([] { return false; }, 50);
    CHECK(w.layout()->findChildren<SearchView*>().size() == 1 && w.layout()->findChild<SearchView*>() == search && search->isVisible() && results->model()->rowCount() == 2);
    const std::weak_ptr<const std::vector<core::Track>> before = c->library().tracks();
    wav("found/abe.wav", 1);
    c->rescan();
    CHECK(until([&] { return results->model()->rowCount() == 3; }));
    CHECK(until([&] { return before.expired(); })); // nothing holds on to the library as it was
    w.layout()->setLayout(all);
    until([] { return false; }, 100);

    // The equalizer: the same one as in the window
    auto* e = w.layout()->findChild<EqualizerPanel*>();
    CHECK(e && e->isVisible() && c->dsps().empty());
    e->findChild<QCheckBox*>("enabled")->click();
    e->findChildren<QSlider*>()[3]->setValue(6);
    CHECK(c->dsps().size() == 1 && audio::EqualizerBands::from(c->dsps()[0].preset).gains[3] == 6);
    EqualizerWindow::open(c.get(), &w);
    QPointer<EqualizerWindow> window = w.findChild<EqualizerWindow*>();
    CHECK(window && window->bands() == e->bands());
    window->findChildren<QSlider*>()[4]->setValue(-7);
    CHECK(until([&] { return e->bands().gains[4] == -7 && e->findChildren<QSlider*>()[4]->value() == -7; }));
    window->close();
    CHECK(until([&] { return !window; }));
    e->findChild<QCheckBox*>("enabled")->click();
    CHECK(c->dsps().empty());

    // The peak meter: at once up to the highest sample, where the line stays for a second
    c->addFiles({qt(path("found/abc.wav"))}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1; }));
    c->playItem(c->active(), 0);
    auto* meter = w.layout()->findChild<VuMeter*>("peak_meter");
    const double peak = 20 * std::log10(257 / 32768.0);
    CHECK(until([&] { return meter->levels().size() == 1 && std::fabs(meter->levels()[0].loud - peak) < 0.1 && std::fabs(meter->levels()[0].peak - peak) < 0.1; }));
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) w.grab().save(shot);
    c->playOrPause();
    CHECK(until([&] { return meter->levels()[0].loud < peak - 5; }));
    CHECK(std::fabs(meter->levels()[0].peak - peak) < 0.1);
    CHECK(until([&] { return meter->levels()[0].peak < peak - 1; }));
    w.layout()->setLayout(one("console")); // with the others gone, and twice
    w.layout()->setLayout(with("horizontal", {one("equalizer"), one("equalizer")}));
    until([] { return false; }, 50);
    w.resize(500, 300);
    until([] { return false; }, 50);
    CHECK(w.width() == 500); // it scrolls where it does not fit
}

static void writeDll(const char* name);

// The waveform of the playing track, and going somewhere in it
static void waveform() {
    // Made of blocks of any size, all channels together
    const auto block = [](std::vector<double> samples, uint32_t channels) { audio::Block b; b.format.rate = 1000; b.format.channels = channels; b.samples = std::move(samples); return b; };
    using Point = Waveform::Point;
    WaveformBuilder two(2.048); // a frame for each point
    two.add(block({1, -0.5, 0, 0}, 2));
    two.add(block({-1, -1}, 2));
    CHECK(two.now().points == std::vector<Point>({{-64, 127, 100}, {0, 0, 0}, {-127, -127, 127}}) || two.now().points == std::vector<Point>({{-63, 127, 100}, {0, 0, 0}, {-127, -127, 127}}));
    for (const double told : {0.0, 1.0, 10.0}) { // length as the file says it, which is really 10 s
        WaveformBuilder b(told);
        for (int i = 0; i < 100; ++i) b.add(block(std::vector<double>(100, i == 50 ? 1 : 0.25), 1));
        const Waveform w = b.now();
        CHECK(w.points.size() >= 900 && w.points.size() <= 2 * Waveform::kPoints && std::fabs(w.seconds() - 10) < 2 * w.step);
        CHECK(w.over(2, 3) == (Point{32, 32, 32}) && w.over(5.02, 5.08) == (Point{127, 127, 127}) && w.over(4, 6).high == 127 && w.over(4, 6).low == 32 && w.over(11, 12) == Point{});
    }
    CHECK(WaveformBuilder(1).now().points.empty() && Waveform{}.over(0, 1) == Point{});

    // On disk, until the file changes
    const WaveformStore store(qt(path("kept")));
    const audio::Track file{std8(wav("kept.wav", 1))}, other{file.path, 1};
    const Waveform some{0.5, {{-1, 2, 3}, {-127, 127, 255}}};
    store.keep(file, WaveformStore::version(file), some);
    CHECK(store.find(file) && store.find(file)->points == some.points && store.find(file)->step == 0.5 && !store.find(other));
    wav("kept.wav", 2);
    CHECK(!store.find(file));
    CHECK(WaveformStore::version({path("nothing.wav")}).empty() && !WaveformStore("").find(file));
    for (auto& f : QDir(qt(path("kept"))).entryInfoList(QDir::Files)) { QFile broken(f.filePath()); CHECK(broken.open(QIODevice::ReadWrite) && broken.resize(20)); }
    CHECK(!store.find(file));

    // Ten seconds of silence, twenty of a tone, thirty of a quiet one
    bridge::setEnvironment("XDG_CACHE_HOME", QByteArray::fromStdString(path("cache")));
    const auto shaped = [](const std::string& name) {
        const QString file = wav(name, 60);
        QFile f(file);
        CHECK(f.open(QIODevice::ReadWrite) && f.seek(44));
        QByteArray b;
        for (int i = 0; i < 60 * 8000; ++i) { const double loud = i < 80000 ? 0 : i < 240000 ? 0.8 : 0.2; const auto v = int16_t(std::lround(32767 * loud * std::sin(i * 0.3))); b.append(char(v & 255)).append(char(v >> 8)); }
        CHECK(f.write(b) == b.size());
        return file;
    };
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 500);
    w.show();
    const auto one = [](const char* type) { return QJsonObject{{"type", type}}; };
    const auto with = [](const char* type, QJsonArray children) { return QJsonObject{{"type", type}, {"children", children}}; };
    w.layout()->setLayout(with("vertical", {one("playlist"), one("waveform")}));
    auto* bar = w.layout()->findChild<WaveformSeekbar*>();
    CHECK(bar && bar->waveform().points.empty() && !bar->whole());
    c->addFiles({shaped("shaped.wav"), wav("next.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return bar->whole(); }));
    const auto right = [&] {
        const Waveform& v = bar->waveform();
        return std::fabs(v.seconds() - 60) < 0.1 && v.over(1, 9) == Point{} && std::abs(v.over(11, 29).high - 102) <= 1 && std::abs(v.over(11, 29).low + 102) <= 1 && std::abs(v.over(11, 29).loud - 72) <= 1 && std::abs(v.over(31, 59).high - 25) <= 1;
    };
    CHECK(right());

    // A click, or letting go after dragging, goes there; another button calls it off
    const auto mouse = [&](QEvent::Type type, double part, Qt::MouseButton button = Qt::LeftButton) {
        const QPointF at(bar->width() * part, 5);
        QMouseEvent e(type, at, bar->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, {});
        QApplication::sendEvent(bar, &e);
    };
    const auto near = [&](double seconds) { return until([&] { return std::fabs(c->status().position - seconds) < 1; }, 1500); };
    mouse(QEvent::MouseButtonPress, 0.5);
    mouse(QEvent::MouseButtonRelease, 0.5);
    CHECK(near(30));
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { mouse(QEvent::MouseMove, 0.75); w.grab().save(shot + "-waveform.png"); }
    mouse(QEvent::MouseButtonPress, 0.6);
    mouse(QEvent::MouseMove, 0.2);
    CHECK(c->status().position < 35);
    mouse(QEvent::MouseButtonRelease, 0.2);
    CHECK(near(12));
    mouse(QEvent::MouseButtonPress, 0.8);
    mouse(QEvent::MouseButtonPress, 0.8, Qt::RightButton);
    mouse(QEvent::MouseButtonRelease, 0.8);
    CHECK(!near(48));

    // Another track, then this one again: from disk, unless it was changed
    const auto files = [] { return QDir(WaveformStore::usual()).entryList(QDir::Files).size(); };
    CHECK(WaveformStore::usual().startsWith(qt(path("cache"))) && until([&] { return files() == 1; }));
    c->playItem(c->active(), 1);
    CHECK(bar->waveform().points.empty() && until([&] { return bar->whole() && files() == 2; }) && std::fabs(bar->waveform().seconds() - 30) < 0.1);
    QElapsedTimer clock;
    clock.start();
    c->playItem(c->active(), 0);
    CHECK(until([&] { return bar->whole(); }) && right() && clock.elapsed() < 250); // sooner than a scan begins
    c->stop();
    CHECK(bar->waveform().points.empty());
    mouse(QEvent::MouseButtonPress, 0.5); // nowhere to go
    mouse(QEvent::MouseButtonRelease, 0.5);
    CHECK(c->state() == State::Stopped);

    // Not while nobody sees it, but once they do
    w.layout()->setLayout(with("tabs", {one("playlist"), one("waveform")}));
    bar = w.layout()->findChild<WaveformSeekbar*>();
    wav("shaped.wav", 40); // changed
    c->playItem(c->active(), 0);
    until([] { return false; }, 600);
    CHECK(!bar->isVisible() && bar->waveform().points.empty() && !bar->whole());
    w.layout()->findChild<QTabWidget*>()->setCurrentIndex(1);
    CHECK(until([&] { return bar->whole(); }) && std::fabs(bar->waveform().seconds() - 40) < 0.1);
    c->playItem(c->active(), 1);
    w.layout()->setLayout(one("playlist")); // goes while it may be reading
    c->playItem(c->active(), 0);
    c->stop();

    // By a component, from the same worker as what is heard, which goes on meanwhile
    bridge::setEnvironment("LUVAR_FAKE_MASKS", "*.FAKE;*.WAV");
    writeDll("foo_fake.dll");
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    w.layout()->setLayout(with("vertical", {one("playlist"), one("waveform")}));
    bar = w.layout()->findChild<WaveformSeekbar*>();
    c->addFiles({wav("tune.long.fake.wav", 60)}, c->active(), 0);
    CHECK(until([&] { return count(*c) >= 3 && !c->unread(); }));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Playing && c->status().position > 0.2 && c->decoder(); }));
    const double from = c->status().position;
    CHECK(until([&] { return bar->whole(); }) && bar->waveform().over(0.1, 0.5) == (Point{32, 32, 32}) && bar->waveform().over(4, 10) == (Point{32, 32, 32})); // more than it says
    CHECK(until([&] { return c->status().position > from + 0.5; }) && !c->status().underruns);

    // A slow one is read from where it plays first, and what was left out afterwards
    c->addFiles({wav("tune.slow.fake.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) >= 4 && !c->unread(); }));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Playing && bar->waveform().seconds() > 3; }));
    c->seek(40);
    CHECK(until([&] { return bar->waveform().over(44, 46) == (Point{32, 32, 32}); }) && !bar->whole() && bar->waveform().over(30, 38) == Point{});
    CHECK(until([&] { return bar->whole(); }, 15000) && std::fabs(bar->waveform().seconds() - 60) < 0.5 && !c->status().underruns);
    for (int i = 0; i < 59; ++i) CHECK(bar->waveform().over(i, i + 1) == (Point{32, 32, 32}));

    // From a server: what has arrived is there for both, and nothing is asked for twice
    QFile f(shaped("served.wav"));
    CHECK(f.open(QIODevice::ReadOnly));
    FileServer server(f.readAll(), 300000);
    const std::string where = "fake://elsewhere" + std8(server.address);
    c->addFiles({qt(where)}, c->active(), 0);
    CHECK(until([&] { return c->lists().find(c->active())->items[0].track->path.str() == where && !c->unread(); }) && server.asked().empty());
    c->playItem(c->active(), 0);
    CHECK(until([&] { return bar->waveform().seconds() > 17; }) && !bar->whole() && bar->waveform().over(1, 9) == Point{} && bar->waveform().over(11, 17).high > 100);
    for (const double to : {10.0, 2.0, 15.0}) {
        QElapsedTimer taken;
        taken.start();
        c->seek(to);
        CHECK(near(to) && taken.elapsed() < 1000);
    }
    CHECK(server.asked() == std::vector<qsizetype>{0});
    c->seek(50); // which comes first now, and then what was left out
    CHECK(near(50) && until([&] { return bar->whole(); }) && right());
    const auto asked = server.asked();
    CHECK(asked.size() == 3 && asked[1] > 700000 && asked[2] <= 300000 && asked[2] > 200000);
    c->seek(25);
    CHECK(near(25) && server.asked().size() == 3);
}

// Columns of values that narrow each other
static void facets() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 600);
    w.show();
    const auto fill = [&](const std::string& folder, int count, std::function<core::Track(int)> make) {
        library::ScanOptions options;
        options.list = [=](const std::string&, const auto&) {
            std::vector<core::Track> tracks;
            for (int i = 0; i < count; ++i) { tracks.push_back(make(i)); tracks.back().path = folder + "/" + std::to_string(i) + ".flac"; tracks.back().modified = 1; tracks.back().length = 1; }
            return tracks;
        };
        c->library().addFolder(folder);
        c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
        emit c->libraryChanged();
    };
    fill("fake://few", 6, [](int i) {
        core::Track t;
        t.tags = std::vector<core::Fields>{{{"artist", "Zed"}, {"album", "One"}, {"genre", "Rock"}, {"genre", "Pop"}, {"date", "2001-02-03"}, {"tracknumber", "2"}},
                                           {{"artist", "zed"}, {"album", "One"}, {"genre", "rock"}, {"date", "2001-02-03"}, {"tracknumber", "1"}},
                                           {{"artist", "Abe"}, {"album", "Two"}, {"genre", "Jazz"}, {"date", "1999"}, {"tracknumber", "1"}},
                                           {{"artist", "Guest"}, {"album artist", "Abe"}, {"album", "Two"}, {"genre", "Jazz"}, {"tracknumber", "10"}},
                                           {{"artist", "Abe"}, {"album", "Two"}, {"genre", "Pop"}, {"tracknumber", "9"}},
                                           {{"title", "nothing else"}}}[size_t(i)];
        return t;
    });
    const uint64_t mine = c->active();
    c->lists().insert(mine, 0, {std::make_shared<core::Track>()});
    c->edited();
    w.layout()->setLayout(QJsonObject{{"type", "vertical"}, {"children", QJsonArray{QJsonObject{{"type", "facets"}}, QJsonObject{{"type", "playlist"}}}}});
    auto* f = w.layout()->findChild<Facets*>();
    const auto column = [&](size_t i) {
        CHECK(until([&] { return !f->busy(); }));
        QStringList out;
        auto* m = f->column(i)->model();
        for (int r = 0; r < m->rowCount(); ++r) out.append(m->index(r, 0).data().toString());
        return out.join("|");
    };
    const auto choose = [&](size_t i, QList<int> rows) {
        auto* s = f->column(i)->selectionModel();
        QItemSelection all;
        for (const int r : rows) all.select(s->model()->index(r, 0), s->model()->index(r, 0));
        s->select(all, QItemSelectionModel::ClearAndSelect);
    };
    const auto numbers = [&] {
        std::string out;
        for (auto& t : f->selectedTracks()) out += t->path.str().substr(t->path.str().rfind('/') + 1, 1);
        return out;
    };
    CHECK(column(0) == "All (4)|? (1)|Jazz (2)|Pop (2)|Rock (2)"); // two genres count for both, and case does not matter
    CHECK(column(1) == "All (3)|? (1)|Abe (3)|Zed (2)" && column(2) == "All (3)|? (1)|One (2)|Two (3)");
    CHECK(until([] { return false; }, 200) || (c->active() == mine && c->lists().all().size() == 1)); // nothing was chosen yet
    choose(0, {3}); // Pop
    CHECK(column(0) == "All (4)|? (1)|Jazz (2)|Pop (2)|Rock (2)" && column(1) == "All (2)|Abe (1)|Zed (1)" && column(2) == "All (2)|One (1)|Two (1)");
    choose(1, {1});
    CHECK(column(2) == "All (1)|Two (1)" && numbers() == "4");
    CHECK(until([&] { return c->active() != mine && count(*c) == 1; }) && c->lists().find(c->active())->name == "Library selection" && c->lists().find(mine)->items.size() == 1);
    choose(0, {2, 3}); // Abe stays chosen
    CHECK(column(1) == "All (2)|Abe (3)|Zed (1)" && f->column(1)->selectionModel()->selectedRows().value(0).row() == 1 && column(2) == "All (1)|Two (3)");
    CHECK(numbers() == "243"); // in the order of dates, those without one last, then of track numbers
    const uint64_t own = c->active();
    CHECK(until([&] { return count(*c) == 3; }) && c->active() == own && c->lists().all().size() == 2);
    f->hide(); // it holds nothing of a library that changed meanwhile, and knows what was chosen
    emit c->libraryChanged();
    CHECK(f->busy() && f->selectedTracks().empty() && f->column(0)->model()->rowCount() == 1);
    emit c->libraryChanged();
    until([] { return false; }, 200);
    CHECK(count(*c) == 3);
    f->setVisible(true);
    CHECK(column(1) == "All (2)|Abe (3)|Zed (1)" && numbers() == "243");
    choose(0, {4}); // Rock has none by Abe: all again
    CHECK(column(1) == "All (1)|Zed (2)" && f->column(1)->selectionModel()->selectedRows().value(0).row() == 0 && numbers() == "10");
    choose(0, {0});
    CHECK(numbers().size() == 6);

    // The filter
    auto* filter = f->findChild<QLineEdit*>("facets_filter");
    filter->setText("artist HAS guest");
    CHECK(column(0) == "All (1)|Jazz (1)" && column(1) == "All (1)|Abe (1)" && until([&] { return count(*c) == 1; }));
    filter->setText("artist HAS");
    CHECK(column(0) == "All (0)" && numbers().empty());
    filter->clear();
    CHECK(column(0).startsWith("All (4)") && until([&] { return count(*c) == 6; }));

    // A track that goes on playing, and lists of the user that have the name
    c->lists().setQuery(own, "ALL", false);
    c->edited();
    choose(1, {3});
    CHECK(until([&] { return c->active() != own && count(*c) == 2; }) && c->lists().all().size() == 3);

    // Columns
    const auto entry = [&](QMenu& m, const QString& sub, const QString& name) {
        for (auto* a : m.actions()) {
            if (sub.isEmpty() && a->text() == name) return a;
            if (a->menu() && a->text() == sub) for (auto* b : a->menu()->actions()) if (b->text() == name) return b;
        }
        return static_cast<QAction*>(nullptr);
    };
    const auto press = [&](size_t at, const QString& sub, const QString& name) { QMenu m; f->fillColumnMenu(&m, at); auto* a = entry(m, sub, name); CHECK(a); if (a) a->trigger(); };
    press(0, "Show", "Year");
    CHECK(column(0) == "All (3)|1999 (1)|2001 (2)|? (3)");
    press(0, "Add column", "Artist");
    CHECK(f->fields().size() == 4 && column(1) == "All (4)|? (1)|Abe (2)|Guest (1)|Zed (2)");
    press(2, "", "Remove column");
    CHECK(f->fields().size() == 3 && f->fields()[2].title == "Album");
    {
        Facets again(c.get());
        CHECK(again.fields() == f->fields());
    }
    f->setFields({{"First letter", "$upper($left(%artist%,1))"}});
    CHECK(column(0) == "All (4)|? (1)|A (2)|G (1)|Z (2)");
    { QMenu m; f->fillColumnMenu(&m, 0); CHECK(!entry(m, "", "Remove column")->isEnabled()); }
    press(0, "", "Reset columns");
    CHECK(f->fields().size() == 3 && column(0).startsWith("All (4)|? (1)|Jazz"));

    // Without the playlist, a double-click adds
    c->setActive(mine);
    { QMenu m; f->fillColumnMenu(&m, 0); for (auto* a : m.actions()) if (a->isCheckable()) { CHECK(a->isChecked()); a->trigger(); } }
    choose(0, {2});
    until([] { return false; }, 200);
    CHECK(c->active() == mine && count(*c) == 1);
    emit f->column(0)->doubleClicked(f->column(0)->model()->index(2, 0));
    CHECK(count(*c) == 3);
    c->settings().setValue("facets/playlist", true);

    // Another layout keeps it as it is
    w.layout()->setLayout(QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}, QJsonObject{{"type", "facets"}}}}});
    QApplication::processEvents();
    CHECK(w.layout()->findChildren<Facets*>().size() == 1 && w.layout()->findChild<Facets*>() == f);
    CHECK(f->isVisible());
    CHECK(numbers() == "23");
    // Without sizes, both get as much
    for (const char* type : {"facets", "album_list"}) {
        w.layout()->setLayout(QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}, QJsonObject{{"type", type}}}}});
        const auto even = [&] { const auto s = w.layout()->layout()["sizes"].toArray(); return s.size() == 2 && std::abs(s[0].toInt() - s[1].toInt()) < 30; };
        CHECK(until(even, 1000));
        if (!even()) qWarning() << type << w.layout()->layout()["sizes"].toArray();
    }
    w.layout()->setLayout(QJsonObject{{"type", "facets"}});

    // Many tracks
    const int many = qEnvironmentVariableIntValue("LV_MANY") ? qEnvironmentVariableIntValue("LV_MANY") : 5000;
    fill("fake://many", many, [](int i) {
        core::Track t;
        t.tags = {{"artist", "Artist " + std::to_string(i / 120)}, {"album", "Album " + std::to_string(i / 12)}, {"genre", i % 7 ? "Metal" : "Folk"}, {"title", "Song " + std::to_string(i)}, {"tracknumber", std::to_string(i % 12 + 1)}, {"date", std::to_string(1960 + i / 12 % 60)}};
        return t;
    });
    QElapsedTimer time;
    time.start();
    emit c->libraryChanged();
    CHECK(until([&] { return !f->busy(); }, 60000));
    const auto read = time.restart();
    CHECK(f->column(0)->selectionModel()->selectedRows().value(0).data().toString() == "Jazz (2)"); // still chosen
    choose(0, {0});
    const auto all = time.restart();
    CHECK(until([&] { return count(*c) == size_t(many) + 6; }, 60000));
    const auto sent = time.restart();
    choose(1, {5});
    const auto one = time.elapsed();
    CHECK(until([&] { return count(*c) == 120; }));
    emit f->column(1)->doubleClicked(f->column(1)->model()->index(5, 0));
    CHECK(count(*c) == 120);
    if (qEnvironmentVariableIsSet("LV_MANY")) qWarning("%d tracks: read %lld ms, choose all %lld ms, in the playlist after %lld ms, choose one %lld ms", many, read, all, sent, one);
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { until([] { return false; }, 300); w.grab().save(shot); }
}

// Open replaces the playlist and plays at once; Add files only adds
static void opening() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto choose = [&](const char* entry, const QString& file) { // in the dialog
        QTimer::singleShot(300, &w, [&w, file] {
            auto* d = w.findChild<QFileDialog*>();
            CHECK(d);
            d->findChild<QLineEdit*>("fileNameEdit")->setText(file); // selectFile() finds nothing until the folder is read
            QMetaObject::invokeMethod(d, "accept");
        });
        action(w, "File", entry)->trigger();
    };
    const auto items = [&]() -> const auto& { return c->lists().find(c->active())->items; };
    const auto playing = [&](const char* name) { return c->state() == State::Playing && c->track() && c->track()->path.str() == path(name) && c->lists().playing().index == 0; };
    const QString a = wav("a.wav", 30), b = wav("b.wav", 30), d = wav("d.wav", 30);
    choose("Add files...", a);
    CHECK(until([&] { return count(*c) == 1 && !c->unread(); }) && c->state() == State::Stopped);
    choose("Open...", b);
    CHECK(until([&] { return playing("b.wav") && !c->unread(); }) && count(*c) == 1);
    choose("Add files...", a);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }) && playing("b.wav") && items()[1].track->path == path("a.wav"));
    c->openFiles({d, a}); // also while something plays
    CHECK(until([&] { return playing("d.wav") && !c->unread(); }) && count(*c) == 2);
    CHECK(c->lists().undo(c->active()) && items()[0].track->path == path("b.wav") && count(*c) == 2); // in one step
    c->edited();
    c->openFiles({qt(path("missing.wav"))}); // nothing to open changes nothing
    CHECK(until([&] { return c->messages().size() == 1; }) && count(*c) == 2 && c->state() == State::Playing);
    const uint64_t automatic = c->lists().create("Automatic");
    c->lists().setQuery(automatic, "ALL", false);
    c->edited();
    c->setActive(automatic);
    c->openFiles({a});
    CHECK(until([&] { return c->messages().size() == 2; }) && c->track()->path.str() != path("a.wav"));
}

// A file that cannot be read stays, is told of, and is read again when it is played
static void unreadable() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    CHECK(until([&] { return !c->unread(); }));
    std::vector<size_t> all; // from the test before
    for (size_t i = 0; i < size_t(count(*c)); ++i) all.push_back(i);
    if (!all.empty()) CHECK(c->lists().erase(c->active(), all));
    c->edited();
    const auto write = [&](const QByteArray& data) { QFile f(qt(path("later.wav"))); CHECK(f.open(QIODevice::WriteOnly) && f.write(data) == data.size()); };
    write("not audio");
    const auto told = c->messages().size();
    c->addFiles({qt(path("later.wav"))}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1 && !c->unread(); }));
    const auto last = [&] { return c->lists().find(c->active())->items[0].track; };
    CHECK(last()->path == path("later.wav") && last()->info.empty() && c->messages().size() == told + 1);
    // The message is in the place of the other text, not on top of it
    const auto* status = w.findChild<QLabel*>("status");
    CHECK(status->isVisible() && c->messages().back().endsWith(status->text()) && status->text().size() > 5 && w.statusBar()->currentMessage().isEmpty());
    const int narrow = w.minimumSizeHint().width(), low = status->sizeHint().height();
    emit c->message(QString("long ").repeated(300) + "\nand more");
    CHECK(w.minimumSizeHint().width() == narrow && status->sizeHint().height() == low);
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Stopped && !c->unread(); }));
    CHECK(count(*c) == 1 && last()->info.empty() && c->messages().size() > told + 1);
    QFile good(wav("good.wav", 30));
    CHECK(good.open(QIODevice::ReadOnly));
    write(good.readAll());
    c->playItem(c->active(), 0);
    CHECK(until([&] { return last()->length == 30 && c->track() == last(); }) && c->state() == State::Playing && count(*c) == 1);
    c->stop();
    CHECK(until([&] { return status->text() == "Playback stopped."; }, 8000));

    // What only a component may play stays too, and is read once there is one. Pictures and texts go
    QStringList others;
    for (const char* name : {"song.fake", "cover.jpg", "notes.txt", "nothing", "odd.zzz"}) { QFile f(qt(path(name))); CHECK(f.open(QIODevice::WriteOnly) && f.write("12345") == 5); others.append(f.fileName()); }
    const auto before = c->messages().size();
    c->addFiles(others, c->active(), SIZE_MAX);
    CHECK(until([&] { return count(*c) >= 3 && !c->unread(); }) && count(*c) == 3 && c->messages().size() == before + 5);
    CHECK(c->messages().filter("It stays in the playlist").size() == 2 && c->messages().filter("Nothing here plays song.fake yet").size() == 1);
    const auto items = [&]() -> auto& { return c->lists().find(c->active())->items; };
    CHECK(items()[1].track->path == path("song.fake") && items()[1].track->info.empty() && items()[2].track->path == path("odd.zzz"));
    writeDll("foo_fake.dll");
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return count(*c) == 5 && !c->unread(); }));
    for (size_t i = 1; i < 4; ++i) CHECK(items()[i].track->path == path("song.fake") && !items()[i].track->info.empty());
    CHECK(items()[4].track->path == path("odd.zzz"));
}

static void playback() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("a.wav", 0.6), wav("b.wav", 0.6), wav("c.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
    CHECK(w.statusBar()->findChild<QLabel*>() && c->state() == State::Stopped);
    const auto title = [&] { return c->track() ? qt(core::TitleFormat("%title%")(*c->track())) : QString("-"); };
    QStringList heard;
    QObject::connect(c.get(), &Controller::trackChanged, c.get(), [&] { heard.append(title()); });
    action(w, "Playback", "Play")->trigger();
    CHECK(c->state() == State::Playing && w.windowTitle().contains(QRegularExpression("^a  \\[" APP_NAME " \\d+\\.\\d+\\.\\d+\\]$")));
    CHECK(until([&] { return title() == "c"; }));
    CHECK(heard == (QStringList{"a", "b", "c"}) && c->messages().isEmpty());
    CHECK(w.playlist()->currentIndex().row() == 2); // the cursor followed
    // Its tags are changed while it plays, which is no new track
    {
        w.playlist()->setCurrentIndex(w.playlist()->model()->index(0, 0));
        c->writeTags({*c->track()}, {{"title", {"Other"}}});
        CHECK(until([&] { return title() == "Other"; }) && w.windowTitle().startsWith("Other  [") && heard.size() == 3);
        CHECK(c->track() == c->lists().find(c->active())->items[2].track && w.playlist()->currentIndex().row() == 0 && c->state() == State::Playing);
        c->writeTags({*c->track()}, {{"title", {"c"}}});
        CHECK(until([&] { return title() == "c"; }));
        w.playlist()->setCurrentIndex(w.playlist()->model()->index(2, 0));
    }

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

    // Changes while a track plays decide what follows it, up to when that is decoded: 2 s before the end
    c->addFiles({wav("d.wav", 3)}, c->active(), 3);
    CHECK(until([&] { return count(*c) == 4; }));
    c->playItem(c->active(), 3);
    CHECK(c->lists().enqueue(c->active(), 2));
    c->edited();
    CHECK(until([&] { return title() != "d"; }) && title() == "c" && c->lists().queue().empty());
    c->playItem(c->active(), 3);
    c->setStopAfter(true);
    CHECK(until([&] { return title() != "d"; }) && title() == "-" && c->state() == State::Stopped && !c->stopAfter());
    c->setOrder(2); // repeat track
    heard.clear();
    c->playItem(c->active(), 0);
    CHECK(until([&] { return heard.size() >= 3; }) && heard.count("a") == heard.size());
    c->next();
    CHECK(title() == "b");
    c->setOrder(0);
    c->previous();
    CHECK(title() == "a");

    { // Playback follows the cursor, once it was moved
        auto* view = w.findChild<TrackView*>("playlist");
        const auto cursor = [&](int row) { view->setCurrentIndex(view->model()->index(row, 0)); };
        const auto follows = [&] { return c->settings().value("playback_follows_cursor", false).toBool(); };
        c->playItem(c->active(), 0);
        cursor(2);
        c->next();
        CHECK(title() == "b"); // not unless it is asked for
        action(w, "Playback", "Playback follows cursor")->trigger();
        CHECK(follows() && action(w, "Playback", "Playback follows cursor")->isChecked());
        c->playItem(c->active(), 3);
        cursor(0);
        CHECK(until([&] { return title() != "d"; }) && title() == "a"); // by itself, though d is the last
        c->edited(); // the same cursor is shown again
        c->next();
        CHECK(title() == "b"); // the cursor was used up
        cursor(3);
        CHECK(c->lists().enqueue(c->active(), 2));
        c->edited();
        c->next();
        CHECK(title() == "c"); // the queue goes first
        cursor(0);
        cursor(2); // back to what plays
        c->next();
        CHECK(title() == "d");
        c->settings().setValue("cursor_follows_playback", false);
        cursor(1);
        c->next();
        CHECK(title() == "b");
        c->next();
        CHECK(title() == "c"); // though the cursor is still at b
        c->settings().setValue("cursor_follows_playback", true);
        { // With both, the cursor goes along, and still decides once it is moved: again and again, in any order, and in another playlist
            const auto at = [&] { return int(view->model()->item(view->currentIndex().row())); };
            const uint64_t list = c->active();
            c->playItem(list, 0);
            CHECK(at() == 0); // at once: a and b are short, and the next may play before anything is waited for
            for (const int row : {3, 1, 3}) {
                cursor(row);
                c->next();
                CHECK(title() == QString("abcd")[row] && at() == row);
            }
            CHECK(until([&] { return title() != "d"; }, 8000) && title() == "-"); // where nothing was moved, the order decides: that was the last
            for (const int order : {2, 3, 4}) { // repeat track, random, shuffle
                c->setOrder(order);
                c->playItem(list, 0);
                cursor(3);
                c->next();
                CHECK(title() == "d");
                cursor(0);
                CHECK(until([&] { return title() != "d"; }, 8000) && title() == "a" && at() == 0); // by itself
            }
            c->setOrder(0);
            const uint64_t other = c->lists().create("Other");
            c->lists().insert(other, 0, {c->lists().find(list)->items[2].track, c->lists().find(list)->items[1].track});
            c->edited();
            c->playItem(list, 0);
            c->setActive(other);
            cursor(1);
            c->next();
            CHECK(title() == "b" && c->lists().playing().list == other && at() == 1);
            c->setActive(list);
            c->lists().remove(other);
            c->edited();
            // Several that are selected stay so
            c->playItem(list, 0);
            view->selectAll();
            c->next();
            CHECK(title() == "b" && view->selection().size() == 4);
            cursor(3);
            c->next();
            CHECK(title() == "d");
        }
        action(w, "Playback", "Playback follows cursor")->trigger();
        CHECK(!follows());
    }

    // A file that is gone is skipped and reported. Stopped first, as the next file is opened ahead of time
    c->stop();
    QFile::remove(qt(path("b.wav")));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return title() == "c"; }) && c->messages().size() == 1 && c->messages()[0].contains("b.wav"));
    // The console says what went on
    const auto says = [&](const QString& what) { return !c->console().filter(what).isEmpty(); };
    CHECK(says("Playing " + qt(path("a.wav"))) && says("bit-perfect") && says("decoded by the player") && says("b.wav: cannot open") && says("Stopped") && says(APP_NAME " "));
    CHECK(withoutSecrets("x http://me:pass@host:80/a?u=me&t=1a2b#c y?z=1") == "x http://...@host:80/a?u=...&t=...#c y?z=1" && withoutSecrets("navidrome://track/1 " + qt(path("a=b.wav"))) == "navidrome://track/1 " + qt(path("a=b.wav")));
    w.findChild<QSlider*>("volume")->setValue(500);
    CHECK(std::fabs(c->volume() + 15.05) < 0.01 && until([&] { return !c->status().bitPerfect; }));
    { // Forced to be bit-perfect: nothing that changes the sound has a say, and all is as before afterwards
        auto* volume = w.findChild<QSlider*>("volume");
        const auto o = components::builtIn("crossfader");
        c->setDsps({{components::builtIn().component, o.guid, o.name, true, o.defaultPreset}});
        c->settings().setValue("replaygain/mode", 1);
        const auto page = [&](auto change) {
            PreferencesDialog p(c.get(), &w);
            change(p);
            p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
            const auto notes = p.findChildren<QLabel*>("bypass_note");
            CHECK(notes.size() == 2);
            for (auto* n : notes) CHECK(n->isHidden() != c->bitPerfect());
        };
        {
            PreferencesDialog p(c.get(), &w);
            auto* box = p.findChild<QCheckBox*>("bit_perfect");
            auto* state = p.findChild<QLabel*>("bit_perfect_state");
            auto* device = p.findChild<DevicePicker*>();
            auto* needs = p.findChild<NeedsView*>();
            const auto says = [&](const char* text) { return state->text().contains(text); };
            const auto need = [&](const QString& text) { for (auto* l : needs->findChildren<QLabel*>()) if (!l->isHidden() && l->text() == text) return l; return static_cast<QLabel*>(nullptr); };
            const auto red = [&](const QString& text) { auto* l = need("✗  " + text); return l && l->palette().color(QPalette::WindowText).red() > 150 && l->palette().color(QPalette::WindowText).green() < 130; };
            const auto why = [&](const QString& text) { auto* l = need("✗  " + text); return l ? l->toolTip() : ""; };
            c->playItem(c->active(), 0);
            CHECK(until([&] { return says("Not bit-perfect: ") && red("Volume at 100%"); }) && why("Volume at 100%") == "it is at -15.1 dB" && red("ReplayGain off") && red("No active DSPs") && why("No active DSPs").startsWith("there is one: "));
            CHECK(need("✓  Lossless file") && need("✓  No resampling") && need("✓  Lossless file")->palette().color(QPalette::WindowText) == needs->palette().color(QPalette::WindowText));
            box->setChecked(true);
            CHECK(says("After Apply") && need("✓  Volume at 100%") && need("✓  No active DSPs") && need("✓  ReplayGain off"));
            const QString before = device->name();
            const auto press = [&](const char* server) { for (auto* b : device->findChildren<QRadioButton*>()) if (b->text() == server) b->click(); };
            press("JACK");
            CHECK(device->name() == "jack" && device->findChild<QComboBox*>("devices")->currentText() == "JACK server");
            CHECK(red("Direct access to the device") && why("Direct access to the device").startsWith("JACK"));
            press("PipeWire");
            CHECK(device->name() == "" && !p.findChild<QComboBox*>("pipewire_buffer")->parentWidget()->isHidden());
            CHECK(need("?  Exclusive access"));
            box->setChecked(false);
            CHECK(red("Exclusive access (needs the option above)"));
            press("ALSA"); // which still has what was chosen there
            CHECK(device->name() == before && p.findChild<QComboBox*>("pipewire_buffer")->parentWidget()->isHidden());
            CHECK(says("Not bit-perfect: "));
            c->stop();
            CHECK(says("Nothing plays now") && need("?  Lossless file"));
            { // The longest list there is, and the longest reason, fit
                p.show();
                p.showPage("Output");
                std::vector<Controller::Need> most;
                for (auto* t : {"Volume at 100%", "ReplayGain off", "No active DSPs", "Lossless file", "No resampling", "Player at 100% in mixer", "Exclusive access (needs the option above)", "No other program", "Is a sound card", "Device at 100% in mixer", "File's sample rate", "File's channels", "All 24 bits passed on"})
                    most.push_back({t, most.size() % 4 != 3, "why"});
                needs->show(most);
                state->setText("Not bit-perfect: PipeWire did not give exclusive access to the device, perhaps as another program uses it.");
                until([] { return false; }, 100);
                const auto fits = [&](QLabel* l) { return l->isVisible() && l->height() >= (l->wordWrap() ? l->heightForWidth(l->width()) : l->sizeHint().height()) && (l->wordWrap() || l->width() >= l->sizeHint().width()) && p.rect().contains(QRect(l->mapTo(&p, QPoint()), l->size())); };
                int shown = 0;
                for (auto* l : needs->findChildren<QLabel*>()) { ++shown; CHECK(fits(l) && l->toolTip().isEmpty() == l->text().startsWith("✓")); }
                CHECK(shown == 13 && fits(state));
                if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) p.grab().save(shot);
            }
        }
        c->playItem(c->active(), 0);
        c->playOrPause();
        CHECK(c->state() == State::Paused);
        page([&](PreferencesDialog& p) {
            CHECK(!p.findChild<QCheckBox*>("bit_perfect")->isChecked() && p.findChild<QCheckBox*>("bit_perfect")->toolTip().contains("full volume") && p.findChild<QCheckBox*>("fading")->isEnabled());
            p.findChild<QCheckBox*>("bit_perfect")->setChecked(true);
            CHECK(!p.findChild<QCheckBox*>("fading")->isEnabled());
        });
        CHECK(c->state() == State::Paused); // it is louder now, so not by itself
        c->playItem(c->active(), 0);
        CHECK(until([&] { return c->status().bitPerfect; }) && c->volume() == 0 && !volume->isEnabled() && volume->value() == 1000);
        CHECK(volume->toolTip().contains("Attempt bit-perfect output (exclusive mode)"));
        c->setVolume(-30); // as shortcuts and the desktop's controls do
        CHECK(c->volume() == 0 && c->messages().back().contains("Attempt bit-perfect output (exclusive mode)"));
        CHECK(fades(c->settings()).pause == audio::Player::Fades::One{});
        page([&](PreferencesDialog& p) { p.findChild<QCheckBox*>("bit_perfect")->setChecked(false); });
        CHECK(volume->isEnabled() && volume->value() == 500 && std::fabs(c->volume() + 15.05) < 0.01 && !volume->toolTip().contains("force"));
        CHECK(until([&] { return !c->status().output.empty() && !c->status().bitPerfect; }));
        c->setDsps({});
        c->settings().setValue("replaygain/mode", 0);
    }
    { // Fading
        PreferencesDialog p(c.get(), &w);
        auto* events = p.findChild<QTreeWidget*>("fades");
        auto *in = p.findChild<QSlider*>("fade_in"), *out = p.findChild<QSlider*>("fade_out");
        CHECK(events->topLevelItemCount() == 4 && events->topLevelItem(1)->text(1) == "100 ms" && events->topLevelItem(3)->text(2) == "0 ms" && in->value() == 10);
        events->setCurrentItem(events->topLevelItem(1));
        out->setValue(25);
        CHECK(events->topLevelItem(1)->text(2) == "250 ms" && events->topLevelItem(0)->text(2) == "100 ms");
        events->setCurrentItem(events->topLevelItem(3));
        CHECK(in->value() == 0 && out->value() == 0 && events->topLevelItem(1)->text(2) == "250 ms");
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        const auto f = fades(c->settings());
        CHECK(f.seek == (audio::Player::Fades::One{0.1, 0.25}) && f.pause == (audio::Player::Fades::One{0.1, 0.1}) && f.automatic == audio::Player::Fades::One{});
        p.findChild<QCheckBox*>("fading")->setChecked(false);
        CHECK(!events->isEnabled() && !in->isEnabled());
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        CHECK(fades(c->settings()).seek == audio::Player::Fades::One{});
        c->settings().setValue("fading/enabled", true);
    }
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
    auto* tree = albums(w)->tree();
    auto* model = tree->model();
    CHECK(until([&] { return allMusic(albums(w)).data().toString() == "All Music (2)"; }) && tree->isExpanded(allMusic(albums(w))));
    const auto folder = [&] { return model->index(0, 0, allMusic(albums(w))); };
    CHECK(folder().data().toString() == "music (2)");
    tree->expand(folder());
    CHECK(model->rowCount(folder()) == 2);
    tree->selectionModel()->select(folder(), QItemSelectionModel::Select);
    sendToCurrent(c.get(), albums(w)->selectedTracks(), "");
    CHECK(count(*c) == 2);

    // A new file is noticed, and the tree stays open
    wav("music/three.wav", 1);
    CHECK(until([&] { return c->library().tracks()->size() == 3; }, 20000));
    CHECK(until([&] { return folder().isValid() && folder().data().toString() == "music (3)"; }) && tree->isExpanded(folder()));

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
    CHECK(p.findChild<QComboBox*>("pipewire_buffer")->currentData().toInt() == 0);
    p.findChild<QComboBox*>("pipewire_buffer")->setCurrentIndex(p.findChild<QComboBox*>("pipewire_buffer")->findData(256));
    auto* dsd = p.findChild<QComboBox*>("dsd");
    CHECK(dsd->currentIndex() == 0); // to PCM
    dsd->setCurrentIndex(2);
    p.findChild<QCheckBox*>("automatic")->setChecked(false);
    p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    CHECK(c->settings().value("pipewire_buffer").toInt() == 256 && !c->automatic());
    CHECK(c->settings().value("dop").toBool() && c->settings().value("dop_only").toBool());
    wav("music/four.wav", 1); // nobody looks
    until([] { return false; }, 3000);
    CHECK(c->library().tracks()->size() == 3 && !c->scanning());
    c->rescan();
    CHECK(until([&] { return c->library().tracks()->size() == 4; }));
    CHECK(p.findChild<DevicePicker*>()->name() == "null"); // the one that is set, though not listed
    {
        const std::string name = "A sound card with a really long name that would not fit into any window, Analog Stereo";
        DevicePicker d({{"hw:CARD=A,DEV=0", "Card, USB"}, {"hw:CARD=B,DEV=0", "Card, USB"}, {"hw:CARD=C,DEV=0", name}, {"pipewire:sink.a", "Speakers"}, {"pipewire:sink.b", ""}}, "pipewire:sink.b");
        d.resize(400, 80);
        d.show();
        auto* list = d.findChild<QComboBox*>("devices");
        const auto buttons = d.findChildren<QRadioButton*>();
        int told = 0;
        QObject::connect(&d, &DevicePicker::changed, [&] { ++told; });
        CHECK(buttons.size() == 3 && buttons[0]->isChecked() && list->count() == 3 && list->currentText() == "pipewire:sink.b" && list->itemText(0) == "System default");
        buttons[1]->click();
        CHECK(told == 1 && list->count() == 3 && d.name() == "hw:CARD=A,DEV=0" && list->itemText(0) == "Card, USB (hw:CARD=A,DEV=0)" && list->itemText(2) == qt(name));
        CHECK(d.width() == 400 && list->view()->minimumWidth() > list->fontMetrics().horizontalAdvance(qt(name)));
        list->setCurrentIndex(2);
        CHECK(told == 2 && d.name() == "hw:CARD=C,DEV=0" && list->toolTip().contains(qt(name)));
        buttons[0]->click();
        CHECK(d.name() == "pipewire:sink.b");
        buttons[1]->click();
        CHECK(d.name() == "hw:CARD=C,DEV=0"); // each keeps its own
        d.setHidden({"hw:CARD=A,DEV=0", "hw:CARD=C,DEV=0", "", "pipewire:sink.b"});
        CHECK(list->count() == 2 && d.name() == "hw:CARD=C,DEV=0" && list->itemText(0) == "Card, USB (hw:CARD=B,DEV=0)"); // the chosen one stays
        list->setCurrentIndex(0);
        CHECK(d.name() == "hw:CARD=B,DEV=0");
        buttons[0]->click();
        CHECK(d.name() == "pipewire:sink.a" && list->count() == 1);
        DevicePicker gone({}, "pipewire:unplugged");
        CHECK(gone.name() == "pipewire:unplugged" && gone.findChild<QComboBox*>("devices")->currentText().contains("not found now") && !gone.findChildren<QRadioButton*>()[1]->isEnabled());
    }
}

static void writeDll(const char* name) { // as much of a 64-bit library as is looked at
    std::string dll = "MZ";
    dll.resize(0x3C);
    dll += std::string("\x40\0\0\0PE\0\0\x64\x86", 10) + std::string(100, 'x');
    std::ofstream(path(name), std::ios::binary) << dll;
}

// A decoder that wants to know what is played is not started before one of its own files is
static void quietDecoder() {
    writeDll("foo_fake_plain.dll");
    { std::ofstream(path("song.fake")) << "12345"; }
    bridge::setEnvironment("LUVAR_FAKE_LOG", path("heard").c_str());
    auto c = open();
    c->installComponents({qt(path("foo_fake_plain.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }) && c->offers()[0].listens && c->offers()[0].viewers.empty());
    c->addFiles({wav("a.wav", 30), qt(path("song.fake"))}, c->active(), 0);
    CHECK(until([&] { return count(*c) >= 2 && !c->unread(); }));
    c->playItem(c->active(), 0);
    until([] { return false; }, 700);
    CHECK(c->state() == State::Playing && !QFile::exists(qt(path("heard"))));
    c->playItem(c->active(), 1);
    CHECK(until([&] { return QFile::exists(qt(path("heard"))); }));
}

// Who is told what is played, and has a worker for that, while nothing of it is open
static void background() {
    bridge::setEnvironment("LUVAR_FAKE_LOG", path("heard").c_str());
    bridge::setEnvironment("LUVAR_FAKE_NO_DSPS", "1");
    writeDll("foo_fake_plain_only.dll");
    auto c = open();
    c->installComponents({qt(path("foo_fake_plain_only.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    const auto offer = [&]() -> const components::Offer& { return c->offers()[0]; };
    CHECK(offer().listens && offer().onlyVisual() && offer().visuals.size() == 2 && !c->toldInBackground(offer()));
    PreferencesDialog p(c.get(), nullptr);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    p.showPage("Components");
    p.show();
    auto* list = p.findChild<QTreeWidget*>("components");
    const auto press = [&](bool was) { // the entry in its menu
        CHECK(list->topLevelItem(0)->toolTip(0).contains("only while it is open") == !was);
        QTimer::singleShot(50, [was] {
            auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            CHECK(m && m->actions().size() == 6 && m->actions()[3]->text() == "Tell it what is played in the background" && m->actions()[3]->isChecked() == was);
            m->actions()[3]->trigger();
            m->close();
        });
        emit list->customContextMenuRequested(list->visualItemRect(list->topLevelItem(0)).center());
    };
    const auto heard = [&] { return QFile::exists(qt(path("heard"))); };
    const auto quiet = [&] { // also with another track
        until([] { return false; }, 300);
        QFile::remove(qt(path("heard")));
        c->playItem(c->active(), 1);
        until([] { return false; }, 700);
        return c->state() == State::Playing && !heard();
    };
    c->addFiles({wav("a.wav", 30), wav("b.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    c->playItem(c->active(), 0);
    CHECK(quiet());
    press(false);
    CHECK(c->toldInBackground(offer()) && until(heard)); // at once
    press(true);
    CHECK(!c->toldInBackground(offer()) && quiet());
    c->setToldInBackground("foo_fake_plain_only", true); // and off again while it starts
    c->setToldInBackground("foo_fake_plain_only", false);
    CHECK(quiet());
}

// Output > Devices: what can be chosen, and what goes with a device
static void deviceOptions() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto& eq = components::equalizer();
    CHECK(c->dsps().empty());
    c->setDeviceOptions({{"null", {}}, {"hw:CARD=Gone,DEV=0", {true, "Loud", 24}}});
    c->settings().setValue("dsp_presets", QJsonDocument(QJsonObject{{"Loud", Controller::writeDsps({{components::builtIn().component, eq.guid, eq.name, eq.hasConfig, eq.defaultPreset}})}}).toJson());
    c->settings().setValue("device", "null");
    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    p.showPage("Devices");
    p.show();
    auto* list = p.findChild<QTreeWidget*>("output_devices");
    CHECK(list && list->isVisible());
    const auto row = [&](const char* name) { for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->data(0, Qt::UserRole) == name) return list->topLevelItem(i); CHECK(!"there"); return static_cast<QTreeWidgetItem*>(nullptr); };
    const auto box = [&](const char* name, int column) { return static_cast<QComboBox*>(list->itemWidget(row(name), column)); };
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    const char* gone = "hw:CARD=Gone,DEV=0";
    CHECK(row("")->checkState(0) == Qt::Checked && row(gone)->checkState(0) == Qt::Unchecked && row(gone)->text(0).contains("not found now"));
    CHECK(box(gone, 1)->currentText() == "Loud" && box(gone, 2)->currentText() == "24" && box("", 1)->currentText() == "<not set>" && box("", 2)->currentText() == "<auto>");
    if (audio::hasPipewire()) CHECK(!box("", 2)->isEnabled());
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) p.grab().save(shot + "-devices.png");

    row(gone)->setCheckState(0, Qt::Checked);
    box(gone, 2)->setCurrentIndex(box(gone, 2)->findData(16));
    apply();
    const auto saved = c->deviceOptions();
    CHECK(saved.size() == 1 && saved.at(gone) == Controller::DeviceOptions({false, "Loud", 16}) && c->dsps().empty());
    // Switching to it brings its DSPs, which Cancel does not take back
    p.findChild<DevicePicker*>()->choose(gone);
    apply();
    CHECK(c->settings().value("device") == gone && c->dsps().size() == 1 && c->dsps()[0].name == eq.name);
    p.reject();
    CHECK(c->dsps().size() == 1);
    c->setDsps({});
    c->setDevice(gone, 0);
    CHECK(c->dsps().empty()); // only when it changes
    c->setDevice("null", 0);
    c->settings().remove("dsp_presets");
    c->setDevice(gone, 0);
    CHECK(c->dsps().empty() && c->messages().size() == 1 && c->messages()[0].contains("Loud"));

    p.showPage("Devices");
    p.show();
    CHECK(box(gone, 1)->currentText() == "Loud (deleted)");
    p.findChild<QPushButton*>("reset_page")->click();
    apply();
    CHECK(!c->settings().contains("devices"));
    p.reject();

    // PipeWire has no device while we use its card directly, but it can still be chosen
    const audio::Device card{"hw:CARD=A,DEV=0", "Card", "A"}, sink{"pipewire:sink.a", "Speakers", "A"}, other{"pipewire:sink.b", "Phones", "B"}, new_{"pipewire:sink.new", "Digital", "A"};
    using List = std::vector<audio::Device>;
    c->setDevice("null", 0);
    c->addFiles({wav("a.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1; }));
    CHECK(c->devices({card, sink, other}) == List({card, sink, other}) && c->devices({card, other}) == List({card, other}));
    c->settings().setValue("device", "hw:CARD=A,DEV=0");
    CHECK(c->devices({card}) == List({card})); // nothing has it yet
    c->playItem(c->active(), 0);
    auto now = c->devices({card, other});
    CHECK(now.size() == 3 && now[2].name == "pipewire:sink.a" && now[2].description == "Speakers (in use directly by " APP_NAME ")");
    CHECK(c->devices({other}) == List({other})); // unplugged
    c->devices({card, new_, other}); // set to another kind of output since
    now = c->devices({card});
    CHECK(now.size() == 2 && now[1].name == "pipewire:sink.new");
    c->settings().setValue("device", "null");
    CHECK(c->devices({card}) == List({card}));
    c->stop();
    // A number that its sink got when it was made anew is not kept, nor in the way when it changes
    const std::string lasting = "pipewire:alsa_output.a.analog-stereo";
    const audio::Device plain{lasting, "Speakers", "A"}, fourth{lasting + ".4", "Speakers", "A"}, fifth{lasting + ".5", "Speakers", "A"};
    c->settings().setValue("device", qt(fourth.name));
    c->setDeviceOptions({{qt(fourth.name), {true, {}, 0}}});
    CHECK(c->devices({other}) == List({other}) && c->settings().value("device") == qt(fourth.name)); // not there now
    CHECK(c->devices({fifth, other}) == List({plain, other}) && c->settings().value("device") == qt(lasting));
    CHECK(c->deviceOptions().size() == 1 && c->deviceOptions().at(qt(lasting)).hidden);
    CHECK(c->devices({plain}) == List({plain}) && c->devices({plain, fifth}) == List({plain, fifth})); // two of a kind
    CHECK(DevicePicker(c->devices({fourth}), c->settings().value("device").toString()).findChild<QComboBox*>("devices")->currentText() == "Speakers");
    c->setDeviceOptions({});
    c->settings().setValue("device", "null");

    // The list follows while it is shown, and what is chosen stays
    DevicePicker d({card, sink, other}, "pipewire:sink.b");
    int told = 0;
    QObject::connect(&d, &DevicePicker::changed, [&] { ++told; });
    auto* names = d.findChild<QComboBox*>("devices");
    d.setDevices({card, sink, new_, other});
    CHECK(d.name() == "pipewire:sink.b" && names->currentText() == "Phones" && names->count() == 4);
    d.setDevices({card, sink});
    CHECK(d.name() == "pipewire:sink.b" && names->currentText().contains("not found now"));
    d.setDevices({card, other, sink});
    CHECK(d.name() == "pipewire:sink.b" && names->currentText() == "Phones" && names->count() == 3 && !told);
}

// By hand, with a real sound card that PipeWire has as well: from the one to the other and back, as a user does it.
// LV_CARD is such as hw:CARD=Loopback,DEV=0
static void cardSwitch() {
    const QString direct = qEnvironmentVariable("LV_CARD");
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("a.wav", 60)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1; }));
    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    p.showPage("Output");
    p.show();
    auto* device = p.findChild<DevicePicker*>();
    auto* names = device->findChild<QComboBox*>("devices");
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    const auto select = [&](const QString& part) { for (auto* b : device->findChildren<QRadioButton*>()) if (b->text() == "PipeWire") b->click(); for (int i = 0; i < names->count(); ++i) if (names->itemText(i).contains(part)) { names->setCurrentIndex(i); return true; } return false; };
    const auto shown = [&](const char* part) { for (int i = 0; i < names->count(); ++i) if (names->itemText(i).contains(part)) return true; return false; };
    CHECK(select("Loopback") && device->name().startsWith("pipewire:"));
    const QString sink = device->name();
    const auto plays = [&](const char* on) {
        const double from = c->status().position;
        const bool good = until([&] { return c->state() == State::Playing && QString::fromStdString(c->status().output).startsWith(on) && c->status().position > from + 0.5; });
        std::fprintf(stderr, "%s, at %.1f s, %s\n", c->status().output.c_str(), c->status().position, c->status().outputError.c_str());
        return good;
    };
    for (const bool playing : {true, false}) {
        device->choose(direct);
        apply();
        c->playItem(c->active(), 0);
        CHECK(plays("ALSA"));
        CHECK(until([&] { return select("in use directly"); }) && device->name() == sink);
        if (!playing) c->stop();
        CHECK(!until([&] { return device->name() != sink; }, 4000) && names->currentText().contains("in use directly") == playing); // the list was looked up again. Stopping releases the card
        const double at = c->status().position;
        QElapsedTimer clock;
        clock.start();
        apply();
        if (!playing) c->playItem(c->active(), 0);
        CHECK(plays("PipeWire: Loopback") && (!playing || c->status().position >= at));
        std::fprintf(stderr, "switched in %lld ms\n", clock.elapsed());
        CHECK(until([&] { return !shown("in use directly") && shown("Loopback"); }));
    }
    // Straight to the default device
    device->choose(direct);
    apply();
    CHECK(plays("ALSA"));
    device->choose("");
    apply();
    CHECK(plays("PipeWire") && until([&] { return QString::fromStdString(c->status().output).contains("Loopback"); }));
    // Waiting for a device that does not come holds up nothing
    device->choose("pipewire:nowhere");
    apply();
    until([] { return false; }, 500);
    QElapsedTimer clock;
    clock.start();
    c->stop();
    c->setDevice("null", 0);
    c->restartOutput();
    CHECK(clock.elapsed() < 500);
}

// Which decoder plays a file: on or off, and in which order
static void decoding() {
    bridge::setEnvironment("LUVAR_FAKE_MASKS", "*.FAKE;*.WAV");
    writeDll("foo_fake.dll");
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    c->addFiles({wav("long.fake.wav", 60)}, c->active(), 0);
    CHECK(until([&] { return count(*c) >= 1 && !c->unread(); }));
    c->playItem(c->active(), 0);
    const auto plays = [&](float level) { return until([&] { uint32_t rate; const auto v = c->heard(50, rate); return v[0] == v[49] && std::abs(v[0] - level) < 1e-6f; }); };
    const float component = 0.25f, ours = 257 / 32768.0f; // what wav() writes
    CHECK(plays(component));

    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    p.showPage("Decoding");
    p.show();
    auto* list = p.findChild<QTreeWidget*>("decoders");
    CHECK(list && list->isVisible());
    QTreeWidget* tree = nullptr;
    for (auto* t : p.findChildren<QTreeWidget*>()) if (!t->findItems("Keyboard Shortcuts", Qt::MatchExactly).isEmpty()) tree = t;
    CHECK(tree && tree->currentItem()->text(0) == "Decoding");
    auto* playback = tree->currentItem()->parent();
    CHECK(playback->text(0) == "Playback" && playback->child(0)->text(0) == "Decoding" && playback->child(1)->text(0) == "DSP Manager" && playback->child(2)->text(0) == "Output");
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) p.grab().save(shot + "-decoding.png");
    const auto row = [&](const char* text) { for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->text(0).contains(text)) return i; CHECK(!"there"); return -1; };
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    CHECK(row("foo_fake") == 0 && row("WAV (FFmpeg)") > 0 && list->topLevelItem(0)->text(1) == "configure" && list->topLevelItem(1)->text(1).isEmpty());

    list->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
    CHECK(plays(component)); // not before Apply
    apply();
    CHECK(plays(ours) && c->state() == State::Playing);
    list->topLevelItem(0)->setCheckState(0, Qt::Checked);
    apply();
    CHECK(plays(component));

    // Dragged to the end, after the built-in one
    const auto mouse = [&](QEvent::Type type, int y) {
        const QPointF at(60, y);
        QMouseEvent e(type, at, list->viewport()->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {});
        QApplication::sendEvent(list->viewport(), &e);
    };
    const int first = list->visualItemRect(list->topLevelItem(0)).center().y();
    mouse(QEvent::MouseButtonPress, first);
    mouse(QEvent::MouseMove, first + 40);
    mouse(QEvent::MouseMove, list->visualItemRect(list->topLevelItem(list->topLevelItemCount() - 1)).center().y());
    mouse(QEvent::MouseButtonRelease, list->visualItemRect(list->topLevelItem(list->topLevelItemCount() - 1)).center().y());
    CHECK(row("foo_fake") > row("WAV (FFmpeg)") && list->topLevelItem(row("foo_fake"))->checkState(0) == Qt::Checked);
    apply();
    CHECK(plays(ours) && until([&] { return !c->decoder(); })); // the status follows what is heard
    list->topLevelItem(row("WAV (FFmpeg)"))->setCheckState(0, Qt::Unchecked);
    apply();
    CHECK(plays(component) && until([&] { return c->decoder() != nullptr; }));

    // None at all: the file stays, and why it does not play is said
    list->topLevelItem(row("foo_fake"))->setCheckState(0, Qt::Unchecked);
    apply();
    CHECK(plays(component)); // what is heard goes on
    c->stop();
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->messages().join("").contains("no decoder for .wav files is on"); }) && count(*c) >= 1);
    c->stop();
    p.findChild<QPushButton*>("reset_page")->click();
    CHECK(row("foo_fake") == 0 && list->topLevelItem(0)->checkState(0) == Qt::Checked);
    apply();
    CHECK(!c->settings().contains("decoding/order") && !c->settings().contains("decoding/off"));
    c->playItem(c->active(), 0);
    CHECK(plays(component));
    c->stop();

    // "configure" leads to the page of the component
    const QRect at = list->visualRect(list->model()->index(0, 1));
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, QPointF(at.center()), list->viewport()->mapToGlobal(QPointF(at.center())), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
        QApplication::sendEvent(list->viewport(), &e);
    }
    CHECK(tree->currentItem()->text(0) != "Decoding" && !list->isVisible());

    // The one of an FFmpeg decoder leads to ours. What is chosen there is kept once it is applied
    p.showPage("Decoding");
    CHECK(list->topLevelItem(row("AC-3 (FFmpeg)"))->text(1) == "configure" && list->topLevelItem(row("FLAC (FFmpeg)"))->text(1).isEmpty());
    list->itemClicked(list->topLevelItem(row("AC-3 (FFmpeg)")), 1);
    CHECK(tree->currentItem()->text(0) == "FFmpeg" && tree->currentItem()->parent()->text(0) == "Decoding");
    if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) p.grab().save(shot + "-ffmpeg.png");
    auto *less = p.findChild<QCheckBox*>("decoder_compression"), *stereo = p.findChild<QCheckBox*>("decoder_stereo");
    CHECK(less->isVisible() && !less->isChecked() && !stereo->isChecked());
    stereo->setChecked(true);
    CHECK(!c->settings().contains("decoder_ffmpeg/stereo"));
    apply();
    CHECK(c->settings().value("decoder_ffmpeg/stereo").toBool() && !c->settings().contains("decoder_ffmpeg/compression"));
    p.findChild<QPushButton*>("reset_page")->click();
    CHECK(!stereo->isChecked() && c->settings().contains("decoder_ffmpeg/stereo"));
    apply();
    CHECK(!c->settings().contains("decoder_ffmpeg/stereo"));

    // A file that plays is opened again for it, where it is
    const QString six = qt(path("six.ac3"));
    if (QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "sine=440:duration=20", "-ac", "6", six})) return void(std::puts("no ffmpeg program here, so AC-3 was not tried"));
    const size_t had = count(*c);
    c->addFiles({six}, c->active(), had);
    CHECK(until([&] { return count(*c) == had + 1 && !c->unread(); }));
    c->playItem(c->active(), had);
    CHECK(until([&] { return c->status().info.format.channels == 6 && c->status().position > 0.3; }));
    stereo->setChecked(true);
    apply();
    CHECK(until([&] { return c->status().info.format.channels == 2 && c->status().position > 0.3; }) && c->state() == State::Playing);
    c->stop();
    p.findChild<QPushButton*>("reset_page")->click();
    apply();
}

struct Heard : QObject { // from the player
    Q_OBJECT
public:
    QVariantMap now;
    QList<qlonglong> jumps;
public slots:
    void changed(const QString&, const QVariantMap& what, const QStringList&) { now.insert(what); }
    void seeked(qlonglong to) { jumps.append(to); }
};

// As a desktop sees and controls us, over a bus of our own
static QString startBus(QProcess& daemon) { // empty if there is none here
    // Not each system has the usual settings where the daemon looks
    { std::ofstream(path("bus.conf")) << "<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>"; }
    daemon.start("dbus-daemon", {"--config-file=" + qt(path("bus.conf")), "--nofork", "--print-address"});
    if (!daemon.waitForStarted()) return {};
    if (!daemon.waitForReadyRead()) std::fputs(daemon.readAllStandardError().constData(), stderr);
    const QString address = QString::fromUtf8(daemon.readLine()).trimmed();
    bridge::setEnvironment("DBUS_SESSION_BUS_ADDRESS", address.toUtf8());
    return address;
}
static int mpris() {
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        auto desktop = QDBusConnection::connectToBus(address, "desktop");
        CHECK(desktop.isConnected());
        const QString name = QString("org.mpris.MediaPlayer2.") + APP_NAME, path = "/org/mpris/MediaPlayer2", player = "org.mpris.MediaPlayer2.Player";
        const auto ask = [&](const QString& interface, const QString& method, const QVariantList& arguments = {}) { // we are both ends, so nobody may block
            auto m = QDBusMessage::createMethodCall(name, path, interface, method);
            m.setArguments(arguments);
            QDBusPendingCall call = desktop.asyncCall(m);
            CHECK(until([&] { return call.isFinished(); }));
            if (call.isError()) std::fprintf(stderr, "%s: %s\n", qPrintable(method), qPrintable(call.error().message()));
            CHECK(!call.isError());
            return call.reply().arguments().value(0);
        };
        const auto get = [&](const QString& property, const QString& interface = "org.mpris.MediaPlayer2.Player") { return ask("org.freedesktop.DBus.Properties", "Get", {interface, property}).value<QDBusVariant>().variant(); };
        const auto set = [&](const QString& property, const QVariant& value) { ask("org.freedesktop.DBus.Properties", "Set", {player, property, QVariant::fromValue(QDBusVariant(value))}); };
        const auto tell = [&](const QString& method, const QVariantList& arguments = {}) { ask(player, method, arguments); };
        const auto metadata = [&] { return qdbus_cast<QVariantMap>(get("Metadata")); };

        auto* mpris = new Mpris(c.get(), &w);
        Heard heard;
        CHECK(desktop.connect(name, path, "org.freedesktop.DBus.Properties", "PropertiesChanged", &heard, SLOT(changed(QString,QVariantMap,QStringList))));
        CHECK(desktop.connect(name, path, player, "Seeked", &heard, SLOT(seeked(qlonglong))));
        CHECK(get("Identity", "org.mpris.MediaPlayer2") == APP_NAME && get("CanRaise", "org.mpris.MediaPlayer2").toBool());
        CHECK(get("PlaybackStatus") == "Stopped" && metadata().isEmpty() && !get("CanPlay").toBool());

        QImage red(900, 900, QImage::Format_RGB32);
        red.fill(Qt::red);
        const QString a = wav("a.wav", 30), b = wav("b.wav", 30);
        CHECK(red.save(QFileInfo(a).path() + "/folder.png"));
        c->addFiles({a, b}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 2 && !c->unread() && heard.now["CanPlay"].toBool(); }));
        tell("PlayPause");
        CHECK(c->state() == State::Playing && get("PlaybackStatus") == "Playing");
        CHECK(until([&] { return heard.now["PlaybackStatus"] == "Playing" && get("CanSeek").toBool() && metadata().contains("mpris:artUrl"); }));
        const auto first = metadata();
        CHECK(first["xesam:title"] == "a" && std::abs(first["mpris:length"].toLongLong() - 30000000) < 1000 && first["xesam:url"] == QUrl::fromLocalFile(a).toString());
        const QString cover = QUrl(first["mpris:artUrl"].toString()).toLocalFile();
        CHECK(QImage(cover).size() == QSize(512, 512));
        CHECK(qdbus_cast<QVariantMap>(heard.now["Metadata"]) == first && heard.now["CanSeek"].toBool());

        const auto id = first["mpris:trackid"];
        CHECK(id.canConvert<QDBusObjectPath>() && id.value<QDBusObjectPath>().path().startsWith("/"));
        CHECK(until([&] { return c->status().position > 0.3; }) && heard.jumps.isEmpty()); // playing on is none
        tell("SetPosition", {id, qlonglong(20000000)});
        CHECK(until([&] { return heard.jumps.size() == 1; }) && std::abs(heard.jumps[0] - 20000000) < 1000000);
        CHECK(std::abs(get("Position").toLongLong() - 20000000) < 2000000);
        tell("SetPosition", {QVariant::fromValue(QDBusObjectPath("/another")), qlonglong(0)});
        tell("SetPosition", {id, qlonglong(99000000)});
        CHECK(c->status().position > 19);
        tell("Seek", {qlonglong(-10000000)});
        CHECK(until([&] { return heard.jumps.size() == 2; }) && c->status().position < 12);
        tell("Pause");
        CHECK(c->state() == State::Paused && until([&] { return heard.now["PlaybackStatus"] == "Paused"; }));
        tell("Pause"); // still
        CHECK(c->state() == State::Paused);
        tell("Play");
        tell("Play"); // does not start again
        CHECK(c->state() == State::Playing && c->status().position > 9);

        tell("Next");
        CHECK(until([&] { return qdbus_cast<QVariantMap>(heard.now["Metadata"])["xesam:title"] == "b"; }) && metadata()["mpris:trackid"] != id);
        CHECK(until([&] { return metadata().contains("mpris:artUrl"); }) && !QFile::exists(cover)); // no more than the last is kept
        tell("Previous");
        CHECK(metadata()["xesam:title"] == "a");
        CHECK(until([&] { return get("CanSeek").toBool(); }));
        tell("Seek", {qlonglong(60000000)}); // beyond the end is the next one
        CHECK(metadata()["xesam:title"] == "b");

        set("Volume", 0.5);
        CHECK(std::abs(get("Volume").toDouble() - 0.5) < 0.002 && w.findChild<QSlider*>("volume")->value() == 500);
        set("Volume", 7.0);
        CHECK(c->volume() == 0);
        set("Shuffle", true);
        CHECK(c->lists().order == core::Order::ShuffleTracks && get("LoopStatus") == "None" && until([&] { return heard.now["Shuffle"].toBool(); }));
        set("LoopStatus", "Track");
        CHECK(c->lists().order == core::Order::RepeatTrack && !get("Shuffle").toBool());
        set("LoopStatus", "None");
        CHECK(c->lists().order == core::Order::Default);
        tell("Stop");
        CHECK(until([&] { return heard.now["PlaybackStatus"] == "Stopped"; }) && metadata().isEmpty());

        { // when we run twice, both can be told apart. A second connection stands for the other
            delete mpris;
            CHECK(desktop.registerService(name));
            Mpris second(c.get(), &w);
            CHECK(desktop.interface()->isServiceRegistered(name + ".instance" + QString::number(QCoreApplication::applicationPid())));
            CHECK(desktop.unregisterService(name));
        }
        new Mpris(c.get(), &w);
        ask("org.mpris.MediaPlayer2", "Quit");
        CHECK(until([&] { return !w.isVisible(); }));
        QDBusConnection::disconnectFromBus("desktop");
    }
    daemon.kill();
    daemon.waitForFinished();
    return 0;
}

// The part of the desktop that shows such icons, in a process of its own, as Qt waits for its answers
class Teller : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "test.Teller")
public:
    QStringList told;
public slots:
    Q_SCRIPTABLE void tell(const QString& what) { told.append(what); }
};

// With a real KWin that shows nothing. This program is started again as its client
static int onTopClient(const char* passed) {
    CHECK(QGuiApplication::platformName().startsWith("wayland"));
    Teller teller;
    auto bus = QDBusConnection::sessionBus();
    CHECK(bus.registerObject("/teller", &teller, QDBusConnection::ExportScriptableSlots) && bus.registerService("test.Teller"));
    int asked = 0;
    const auto above = [&] { // what KWin says of each of our windows
        teller.told.clear();
        QFile f(qt(path("ask" + std::to_string(++asked) + ".js")));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write(QString("var l = (workspace.windowList ? workspace.windowList() : workspace.clientList()).filter(w => w.pid === %1 && w.normalWindow).map(w => w.caption + '=' + w.keepAbove).sort();"
                        "callDBus('test.Teller', '/teller', 'test.Teller', 'tell', l.join(' '));").arg(QCoreApplication::applicationPid()).toUtf8());
        f.close();
        QDBusInterface kwin("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting");
        kwin.call("loadScript", f.fileName(), QString::number(asked));
        kwin.call("start");
        until([&] { return !teller.told.isEmpty(); });
        kwin.call("unloadScript", QString::number(asked));
        return teller.told.value(0);
    };
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        const auto title = [&] { return w.windowTitle(); };
        CHECK(until([&] { return above() == title() + "=false"; }));
        auto* a = action(w, "View", "Always on Top");
        a->trigger();
        CHECK(until([&] { return above() == title() + "=true"; }) && a->isChecked() && c->settings().value("always_on_top").toBool());
        w.hide();
        CHECK(until([&] { return above().isEmpty(); }));
        w.show(); // a new window for KWin
        CHECK(until([&] { return above() == title() + "=true"; }));
        a->trigger();
        CHECK(until([&] { return above() == title() + "=false"; }) && !c->settings().value("always_on_top").toBool());
        w.hide();
        w.show();
        until([] { return false; }, 300);
        CHECK(until([&] { return above() == title() + "=false"; }));
        a->trigger();
        CHECK(until([&] { return above() == title() + "=true"; }));
    }
    CHECK(until([&] { return above().isEmpty(); }));
    auto c = open(); // as at the next start
    MainWindow w(c.get());
    w.show();
    CHECK(action(w, "View", "Always on Top")->isChecked() && until([&] { return above() == w.windowTitle() + "=true"; }));
    // As a Flatpak, by name
    action(w, "View", "Always on Top")->trigger();
    CHECK(until([&] { return above() == w.windowTitle() + "=false"; }));
    for (const bool ours : {false, true}) {
        QGuiApplication::setDesktopFileName(ours ? "test.player" : "test.other");
        KWinOnTop sandboxed(nullptr, true);
        w.hide();
        QGuiApplication::setDesktopFileName("test.player");
        w.show();
        if (!ours) QGuiApplication::setDesktopFileName("test.other"); // the script is for this one
        bool worked = false;
        sandboxed.set(true, [&](bool did) { worked = did; });
        CHECK(until([&] { return worked; }));
        until([] { return false; }, 300);
        CHECK(until([&] { return above() == w.windowTitle() + (ours ? "=true" : "=false"); }));
    }
    CHECK(QFile(passed).open(QIODevice::WriteOnly));
    return 0;
}
static int onTop() {
    QGuiApplication::setDesktopFileName("test.player");
    CHECK(OnTop::permission(true, "KDE") == "flatpak override --user --talk-name=org.kde.KWin test.player");
    CHECK(OnTop::permission(false, "KDE").isEmpty() && OnTop::permission(true, "GNOME").isEmpty() && OnTop::permission(true, "").isEmpty());
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        auto* a = action(w, "View", "Always on Top");
        const auto flag = [&] { return bool(w.windowHandle()->flags() & Qt::WindowStaysOnTopHint); };
        CHECK(!flag() && !a->isChecked());
        a->trigger();
        CHECK(flag() && w.isVisible());
        w.hide();
        w.show();
        CHECK(flag());
    }
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        CHECK(w.windowHandle()->flags() & Qt::WindowStaysOnTopHint);
        action(w, "View", "Always on Top")->trigger();
        CHECK(!(w.windowHandle()->flags() & Qt::WindowStaysOnTopHint) && !c->settings().value("always_on_top").toBool());
    }
    if (QStandardPaths::findExecutable("kwin_wayland").isEmpty()) return 0;
    QProcess daemon, kwin;
    if (startBus(daemon).isEmpty()) return 0;
    auto e = QProcessEnvironment::systemEnvironment();
    for (auto* folder : {"XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"}) e.insert(folder, g_dir->path()); // it keeps nothing
    e.insert("QT_QPA_PLATFORM", "wayland");
    e.remove("DISPLAY");
    kwin.setProcessEnvironment(e);
    kwin.setProcessChannelMode(QProcess::ForwardedChannels);
    kwin.start("kwin_wayland", {"--virtual", "--no-lockscreen", "--socket", "luvar-test", "--exit-with-session", QCoreApplication::applicationFilePath() + " on_top_client " + qt(path("client-ok"))});
    if (!kwin.waitForStarted()) return 0; // not allowed in some containers
    CHECK(kwin.waitForFinished(50000));
    CHECK(QFile::exists(qt(path("client-ok"))));
    return 0;
}

class Watcher : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ yes)
    Q_PROPERTY(int ProtocolVersion READ zero)

public:
    bool yes() const { return true; }
    int zero() const { return 0; }

public slots:
    void RegisterStatusNotifierItem(const QString& service) { std::puts(qPrintable(service)); std::fflush(stdout); }
};
static int trayWatcher() {
    Watcher w;
    auto bus = QDBusConnection::sessionBus();
    if (!bus.registerObject("/StatusNotifierWatcher", &w, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties)) return 1;
    if (!bus.registerService("org.kde.StatusNotifierWatcher")) return 1;
    std::puts("ready");
    std::fflush(stdout);
    return QApplication::exec();
}

static void resuming() {
    {
        auto c = open();
        c->addFiles({wav("a.wav", 30), wav("b.wav", 30), wav("c.wav", 30)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
        c->playItem(c->active(), 1);
        c->seek(12);
        CHECK(until([&] { return c->status().position > 12.1; }));
    }
    { // Not unless it is wanted
        auto c = open();
        c->resume();
        CHECK(c->state() == State::Stopped);
        PreferencesDialog p(c.get(), nullptr);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        const auto box = [&](const char* name) { return p.findChild<QCheckBox*>(name); };
        CHECK(!box("save_playback_state")->isChecked() && !box("stop_after_current")->isChecked() && box("reset_stop_after")->isChecked() && !box("keep_awake")->isChecked());
        box("save_playback_state")->setChecked(true);
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        CHECK(c->settings().value("save_playback_state").toBool());
        c->playItem(c->active(), 1);
        c->seek(12);
        CHECK(until([&] { return c->status().position > 12.1; }));
    }
    { // The same entry, also if others came before it
        auto c = open();
        c->lists().insert(c->active(), 0, {c->lists().find(c->active())->items[2].track});
        c->resume();
        CHECK(c->state() == State::Playing && c->lists().playing().index == 2 && c->status().position >= 12 && c->status().position < 14);
        CHECK(until([&] { return c->status().position > 13; }));
        c->playOrPause();
    }
    { // Paused, it stays so, silently, and can go on. Once is enough
        auto c = open();
        c->resume();
        CHECK(c->state() == State::Paused);
        const double at = c->status().position;
        until([] { return false; }, 400);
        CHECK(at > 12.9 && at < 15 && c->status().position == at && c->state() == State::Paused);
        CHECK(!c->settings().contains("resume"));
        c->playOrPause();
        CHECK(until([&] { return c->status().position > at + 0.2; }));
        c->stop();
    }
    {
        auto c = open();
        c->resume();
        CHECK(c->state() == State::Stopped); // as it was
        // Stopping after each track, which stays that way if wanted
        c->setOption("reset_stop_after", false);
        c->setStopAfter(true);
        c->playItem(c->active(), 0);
        c->seek(29.7);
        CHECK(until([&] { return c->state() == State::Stopped; }) && c->stopAfter());
    }
    {
        auto c = open();
        CHECK(c->stopAfter());
        c->setOption("reset_stop_after", true);
        PreferencesDialog p(c.get(), nullptr);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(p.findChild<QCheckBox*>("stop_after_current")->isChecked());
        c->playItem(c->active(), 0);
        c->stop(); // by hand, too
        CHECK(!c->stopAfter() && !c->settings().value("stop_after_current").toBool() && !p.findChild<QCheckBox*>("stop_after_current")->isChecked());
        c->playItem(c->active(), 0);
    }
    { // Closing the window stops playback, but the place is kept, and is in the file by then
        auto c = open();
        MainWindow w(c.get());
        bool finished = false;
        QObject::connect(&w, &MainWindow::finished, &w, [&] { finished = true; });
        w.show();
        c->setStopAfter(true);
        c->playItem(c->active(), 1);
        c->seek(12);
        CHECK(until([&] { return c->status().position > 12.1; }));
        w.quit();
        CHECK(finished && c->state() == State::Stopped);
        QFile f(c->settings().fileName());
        CHECK(f.open(QIODevice::ReadOnly) && f.readAll().contains("resume="));
    }
    {
        auto c = open();
        CHECK(c->stopAfter());
        c->resume();
        CHECK(c->state() == State::Playing && c->lists().playing().index == 1 && c->status().position >= 12 && c->status().position < 14);
        c->setStopAfter(false);
        MainWindow w(c.get());
        c->stop(); // by hand: nothing to go on with
        w.quit();
        CHECK(!c->settings().contains("resume"));
        c->playItem(c->active(), 0);
    }
    auto c = open(); // the entry is gone
    c->lists().erase(c->active(), {0, 1, 2, 3});
    c->resume();
    CHECK(c->state() == State::Stopped);
}

class Saver : public QObject { // the desktop's, and the portal
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.ScreenSaver")
public:
    int on = 0, asked = 0;
public slots:
    uint Inhibit(const QString& who, const QString&) { ++on; ++asked; return who == APP_NAME ? 0 : 1; } // 0 is a cookie like others
    void UnInhibit(uint cookie) { if (!cookie) --on; }
};
class Portal : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Inhibit")
public:
    int asked = 0;
public slots:
    QDBusObjectPath Inhibit(const QString&, uint flags, const QVariantMap& options) { if (flags == 8 && options.contains("reason")) ++asked; return QDBusObjectPath("/request/1"); }
};
class PortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")
public:
    int closed = 0;
public slots:
    void Close() { ++closed; }
};
static int awake() {
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    {
        auto c = open();
        Awake a(c.get(), nullptr);
        c->addFiles({wav("a.wav", 30)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1; }));
        c->setOption("keep_awake", true);
        c->playItem(c->active(), 0); // nobody is there to ask
        CHECK(until([&] { return !c->console().filter("no way to keep the screen on").isEmpty(); }));
        c->stop();

        auto desktop = QDBusConnection::connectToBus(address, "saver");
        Portal portal;
        PortalRequest request;
        CHECK(desktop.registerObject("/org/freedesktop/portal/desktop", &portal, QDBusConnection::ExportAllSlots) && desktop.registerObject("/request/1", &request, QDBusConnection::ExportAllSlots) && desktop.registerService("org.freedesktop.portal.Desktop"));
        c->setOption("keep_awake", true); // tries again
        c->playItem(c->active(), 0);
        CHECK(until([&] { return portal.asked == 1; }));
        until([] { return false; }, 100);
        c->playOrPause();
        CHECK(until([&] { return request.closed == 1; }));

        Saver saver;
        CHECK(desktop.registerObject("/org/freedesktop/ScreenSaver", &saver, QDBusConnection::ExportAllSlots) && desktop.registerService("org.freedesktop.ScreenSaver"));
        c->playOrPause();
        CHECK(until([&] { return saver.on == 1; }));
        c->setOption("keep_awake", false);
        CHECK(until([&] { return saver.on == 0; }));
        c->setOption("keep_awake", true);
        c->stop(); // before there was an answer
        until([] { return false; }, 300);
        CHECK(saver.on == 0 && saver.asked == 2 && portal.asked == 1);
    }
    daemon.kill();
    daemon.waitForFinished();
    return 0;
}

class FileManager : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")
public:
    QStringList shown;
public slots:
    void ShowItems(const QStringList& what, const QString&) { shown += what; }
};
class OpenPortal : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.OpenURI")
public:
    QStringList shown;
public slots:
    QDBusObjectPath OpenDirectory(const QString&, const QDBusUnixFileDescriptor& file, const QVariantMap&) {
        shown += QFile::symLinkTarget("/proc/self/fd/" + QString::number(file.fileDescriptor()));
        return QDBusObjectPath("/request/1");
    }
};
static int containing_folder() {
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    {
        const QString file = QFileInfo(wav("a #1.wav", 1)).canonicalFilePath(), link = qt(path("share"));
        CHECK(QFile::link(QFileInfo(file).path(), link));
        const QString through = link + "/a #1.wav";
        CHECK(!askFileManager(file, false) && !askFileManager(file, true)); // nobody is there

        auto desktop = QDBusConnection::connectToBus(address, "files");
        FileManager manager;
        OpenPortal portal;
        CHECK(desktop.registerObject("/org/freedesktop/FileManager1", &manager, QDBusConnection::ExportAllSlots) && desktop.registerService("org.freedesktop.FileManager1"));
        CHECK(desktop.registerObject("/org/freedesktop/portal/desktop", &portal, QDBusConnection::ExportAllSlots) && desktop.registerService("org.freedesktop.portal.Desktop"));
        showInFileManager(through); // the file and not its folder, and where it really is
        CHECK(until([&] { return manager.shown.size() == 1; }));
        CHECK(manager.shown[0] == QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded) && manager.shown[0].endsWith("a%20%231.wav") && portal.shown.isEmpty());

        std::atomic<int> done{-1}; // it is answered in this thread
        std::thread asking([&] { done = askFileManager(through, true); });
        const bool answered = until([&] { return done >= 0; });
        asking.join();
        CHECK(answered && done == 1 && portal.shown == QStringList{file} && manager.shown.size() == 1);
        CHECK(!askFileManager(file + ".gone", true));

        // The button once files were written. It closes the window, unless there are problems to read
        const auto press = [&](const std::vector<std::string>& files, bool problem) {
            manager.shown.clear();
            auto* p = new ProgressDialog("Test", nullptr);
            p->setAttribute(Qt::WA_DeleteOnClose, false);
            p->run([&] { for (auto& f : files) p->wrote(f); if (problem) p->problem("no"); });
            p->show();
            CHECK(until([&] { return p->finished(); }));
            auto* b = p->findChild<QPushButton*>("open_folder");
            CHECK(b->isVisible() == !files.empty());
            if (b->isVisible()) { b->click(); CHECK(until([&] { return manager.shown.size() == 1; }) && p->isVisible() == problem); }
            delete p;
            return manager.shown.isEmpty() ? QString() : QUrl(manager.shown[0]).toLocalFile();
        };
        CHECK(press({}, false).isEmpty());
        CHECK(press({std8(file)}, false) == file && press({std8(file)}, true) == file);
        CHECK(press({"/none/new/a/1.flac", "/none/new/a/2.flac"}, false) == "/none/new/a/1.flac");
        CHECK(press({"/none/new/a/1.flac", "/none/new/ab/x/2.flac"}, false) == "/none/new/a"); // the folder that has both
        CHECK(press({"/none/a.flac", "/other/b.flac"}, false) == "/none");
    }
    daemon.kill();
    daemon.waitForFinished();
    return 0;
}

class NotificationServer : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")

public:
    struct Note { uint replaces; QString title, text; bool picture; };
    std::vector<Note> notes;

public slots:
    uint Notify(const QString&, uint replaces, const QString&, const QString& title, const QString& text, const QStringList&, const QVariantMap& hints, int) {
        notes.push_back({replaces, title, text, hints.contains("image-data")});
        return replaces ? replaces : 7;
    }
};
static int notifications() {
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    {
        NotificationServer server;
        auto desktop = QDBusConnection::connectToBus(address, "notifications");
        CHECK(desktop.registerObject("/org/freedesktop/Notifications", &server, QDBusConnection::ExportAllSlots) && desktop.registerService("org.freedesktop.Notifications"));
        auto& notes = server.notes;
        auto c = open();
        Notifications n(c.get(), nullptr);
        const auto rest = [] { until([] { return false; }, 400); };
        CHECK(QDir(g_dir->path()).mkpath("covered"));
        QImage cover(300, 200, QImage::Format_RGB32);
        cover.fill(Qt::blue);
        CHECK(cover.save(qt(path("covered/cover.jpg"))));
        c->addFiles({wav("a & b.wav", 30), wav("covered/c.wav", 30)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 2; }));
        c->playItem(c->active(), 0);
        c->setVolume(-10);
        rest();
        CHECK(notes.empty()); // off at first

        c->settings().setValue("notify_song", true);
        c->playItem(c->active(), 1);
        CHECK(until([&] { return notes.size() == 2; })); // the cover comes after the name
        CHECK(notes[0].title == "c" && !notes[0].replaces && !notes[0].picture && notes[1].title == "c" && notes[1].replaces == 7 && notes[1].picture);
        c->playOrPause();
        c->setVolume(-20);
        rest();
        CHECK(notes.size() == 2);
        c->playOrPause();
        c->playItem(c->active(), 0);
        CHECK(until([&] { return notes.size() == 3; }) && notes[2].title == "a & b" && notes[2].replaces == 7);

        c->settings().setValue("notify_controls", true);
        c->playOrPause();
        CHECK(until([&] { return notes.size() == 4; }) && notes[3].title == "Paused" && notes[3].text == "a &amp; b");
        c->playOrPause();
        CHECK(until([&] { return notes.size() == 5; }) && notes[4].title == "Playing");
        for (int i = 0; i < 20; ++i) c->setVolume(-20 - i); // as a slider does
        rest();
        CHECK(notes.size() == 6 && notes[5].title == "Volume: -39.0 dB");
        c->setVolume(-100);
        rest();
        CHECK(notes.size() == 7 && notes[6].title == "Muted");
        c->setOrder(1);
        rest();
        CHECK(notes.size() == 7);
        c->stop();
        CHECK(until([&] { return notes.size() == 8; }) && notes[7].title == "Stopped");
        QDBusConnection::disconnectFromBus("notifications");
    }
    daemon.terminate();
    daemon.waitForFinished();
    return 0;
}

static int trayIcon(bool shown) { // shown: on a platform where Qt can show it, so also what the desktop gets
    QProcess daemon, watcher;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    const auto line = [&] { CHECK(until([&] { return watcher.canReadLine(); })); return QString::fromUtf8(watcher.readLine()).trimmed(); };
    if (shown) {
        watcher.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        auto e = QProcessEnvironment::systemEnvironment();
        e.insert("QT_QPA_PLATFORM", "offscreen"); // it shows nothing
        watcher.setProcessEnvironment(e);
        watcher.start(QCoreApplication::applicationFilePath(), {"tray_watcher", "-"});
        CHECK(line() == "ready");
    }
    {
        auto c = open();
        const auto w = std::make_unique<MainWindow>(c.get());
        int ends = 0;
        QObject::connect(w.get(), &MainWindow::finished, [&] { ++ends; });
        w->show();
        CHECK(!w->windowIcon().isNull() && !w->tray()->icon()->icon().isNull() && Tray::available() == shown);
        { // Its own icon, not that of another version which is installed
            CHECK(QDir(g_dir->path()).mkpath("icons/hicolor/32x32/apps"));
            QFile index(qt(path("icons/hicolor/index.theme")));
            CHECK(index.open(QIODevice::WriteOnly) && index.write("[Icon Theme]\nName=hicolor\nDirectories=32x32/apps\n[32x32/apps]\nSize=32\n") > 0);
            index.close();
            QImage old(32, 32, QImage::Format_RGB32);
            old.fill(Qt::blue);
            CHECK(old.save(qt(path("icons/hicolor/32x32/apps/test.installed.png"))));
            const auto paths = QIcon::themeSearchPaths();
            const auto id = QGuiApplication::desktopFileName();
            const auto theme = QIcon::themeName();
            QIcon::setThemeSearchPaths({qt(path("icons"))});
            QIcon::setThemeName("hicolor");
            QGuiApplication::setDesktopFileName("test.installed");
            CHECK(!QIcon::fromTheme("test.installed").isNull());
            w->tray()->showIcon();
            CHECK(w->tray()->icon()->icon().pixmap(32).toImage() == w->windowIcon().pixmap(32).toImage());
            QGuiApplication::setDesktopFileName(id);
            QIcon::setThemeSearchPaths(paths);
            QIcon::setThemeName(theme);
        }
        const auto item = [&](const QString& name) -> QAction* { for (auto* a : w->tray()->menu()->actions()) if (a->text() == name) return a; return nullptr; };
        c->addFiles({wav("a.wav", 30), wav("b.wav", 30)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 2; }));
        CHECK(w->tray()->icon()->toolTip() == APP_NAME);
        QStringList names;
        for (auto* a : w->tray()->menu()->actions()) names.append(a->isSeparator() ? "-" : a->text());
        CHECK(names.mid(1) == QStringList({"-", "", "-", "Stop", "Pause", "Play", "Previous", "Next", "Random", "-", "Preferences", "-", "Exit"}));
        auto *play = item("Play"), *pause = item("Pause");
        const auto marks = [&] { QString all; for (auto* a : {item("Stop"), pause, play}) if (a->isChecked()) all += a->text(); return all; }; // what goes on now
        CHECK(marks() == "Stop");
        item("Stop")->trigger();
        CHECK(marks() == "Stop"); // still
        pause->trigger();
        CHECK(marks() == "Stop" && c->state() == State::Stopped);
        auto* now = w->tray()->menu()->actions().at(2);
        CHECK(now->menu() && !now->isVisible() && !w->tray()->menu()->actions().at(3)->isVisible() && now->menu()->isEmpty());
        play->trigger();
        CHECK(c->state() == State::Playing && until([&] { return w->tray()->icon()->toolTip() == "a"; }));
        CHECK(marks() == "Play");
        play->trigger(); // from the start, as in the menu Playback
        CHECK(until([&] { return c->state() == State::Playing && marks() == "Play"; }));
        pause->trigger();
        CHECK(until([&] { return c->state() == State::Paused && marks() == "Pause"; }));
        pause->trigger();
        CHECK(until([&] { return c->state() == State::Playing && marks() == "Play"; }));
        pause->trigger();
        play->trigger();
        CHECK(until([&] { return c->state() == State::Playing && marks() == "Play"; }));
        item("Next")->trigger();
        CHECK(until([&] { return w->tray()->icon()->toolTip() == "b"; }));
        { // What can be done with it
            const auto entry = [&](const QString& name) -> QAction* { for (auto* a : now->menu()->actions()) if (a->text() == name) return a; return nullptr; };
            CHECK(now->isVisible() && now->text().startsWith("Now Playing: b") && now->text().endsWith(QString(2, QChar(0x00A0))));
            QStringList entries;
            for (auto* a : now->menu()->actions()) entries.append(a->isSeparator() ? "-" : a->text());
            CHECK(entries == QStringList({"Add to playback queue", "Play", "Open containing folder", "Tagging", "File Operations", "Convert", "Utilities", "ReplayGain", "Playback Statistics", "-", "Properties"}));
            for (auto* a : now->menu()->actions()) CHECK(a->isEnabled());
            entry("Add to playback queue")->trigger();
            CHECK(c->lists().queue().size() == 1 && c->lists().queue()[0].track->path == path("b.wav") && c->lists().queue()[0].list == c->active());
            const auto queue = [&] { return core::TitleFormat("%queue_index%/%queue_total%")(*c->track(), c->extra()); };
            CHECK(queue() == "1/1");
            c->lists().clearQueue();
            CHECK(queue() == "?/?");
            c->seek(20);
            CHECK(until([&] { return c->status().position >= 20; }));
            entry("Play")->trigger();
            CHECK(until([&] { return c->state() == State::Playing && c->status().position < 10; }) && c->lists().playing().index == 1);
            // Presets saved since are there when the menu opens
            const auto before = entry("Convert")->menu()->actions().size();
            c->settings().setValue("converter/presets", QByteArray(R"({"Mine":{"format":"flac"}})"));
            emit w->tray()->menu()->aboutToShow();
            CHECK(entry("Convert")->menu()->actions().size() > before && now->menu()->actions().size() == 11);
            entry("Properties")->trigger();
            auto* d = w->findChild<PropertiesDialog*>();
            CHECK(d && d->isVisible());
            d->close();
        }
        pause->trigger();
        CHECK(c->state() == State::Paused && w->tray()->icon()->toolTip() == "b (paused)");
        play->trigger();
        CHECK(c->state() == State::Playing);
        item("Stop")->trigger();
        CHECK(c->state() == State::Stopped && !now->isVisible() && now->menu()->isEmpty());
        play->trigger();
        CHECK(until([&] { return c->state() == State::Playing && now->isVisible(); }));

        CHECK(until([&] { return w->windowHandle()->isExposed(); }));
        w->showOrHide();
        CHECK(!w->isVisible() && c->state() == State::Playing && !ends);
        w->showOrHide();
        CHECK(w->isVisible() && until([&] { return w->windowHandle()->isExposed(); }));

        PreferencesDialog p(c.get(), w.get());
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        QObject::connect(&p, &PreferencesDialog::displayChanged, [&] { emit c->styleChanged(); });
        const auto choice = [&](const char* name) { auto* b = p.findChild<QRadioButton*>(name); CHECK(b); return b; };
        CHECK(choice("tray_always")->isChecked() && choice("hide_never")->isChecked() && choice("hide_minimize")->isEnabled());
        const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
        choice("hide_close")->setChecked(true);
        apply();
        CHECK(Tray::hiding(c->settings()) == "close" && w->tray()->hidesOn("close") == shown);
        if (shown) {
            const QString service = line();
            auto desktop = QDBusConnection::connectToBus(address, "desktop");
            const auto ask = [&](const QString& path, const QString& interface, const QString& method, const QVariantList& arguments) {
                auto m = QDBusMessage::createMethodCall(service, path, interface, method);
                m.setArguments(arguments);
                QDBusPendingCall call = desktop.asyncCall(m);
                CHECK(until([&] { return call.isFinished(); }));
                if (call.isError()) std::fprintf(stderr, "%s: %s\n", qPrintable(method), qPrintable(call.error().message()));
                CHECK(!call.isError());
                return call.reply().arguments().value(0);
            };
            const QString kItem = "org.kde.StatusNotifierItem";
            const auto get = [&](const QString& name) { return ask("/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get", {kItem, name}).value<QDBusVariant>().variant(); };
            CHECK(get("Status") == "Active");
            const auto click = [&](const QString& how) { ask("/StatusNotifierItem", kItem, how, {0, 0}); };
            // Closed, it plays on, and a click brings it back
            w->close();
            CHECK(!w->isVisible() && c->state() == State::Playing && !ends);
            click("Activate");
            CHECK(until([&] { return w->isVisible() && w->windowHandle()->isExposed(); }));
            click("Activate");
            CHECK(until([&] { return !w->isVisible(); }));
            click("SecondaryActivate");
            CHECK(until([&] { return c->state() == State::Paused; }));
            click("Activate");
            CHECK(until([&] { return w->isVisible(); }));
            // Without an icon there would be no way back
            choice("tray_hidden")->setChecked(true);
            choice("hide_minimize")->setChecked(true);
            apply();
            CHECK(!w->tray()->icon()->isVisible() && !w->tray()->hidesOn("close"));
            w->showMinimized();
            CHECK(until([&] { return !w->isVisible() && w->tray()->icon()->isVisible(); }) && item("Show window") && !ends);
            item("Show window")->trigger();
            CHECK(until([&] { return w->isVisible() && !w->isMinimized() && !w->tray()->icon()->isVisible(); }) && item("Hide window"));
            choice("tray_always")->setChecked(true);
            choice("hide_close")->setChecked(true);
            QImage red(32, 32, QImage::Format_RGB32);
            red.fill(Qt::red);
            CHECK(red.save(qt(path("red.png"))));
            p.findChild<QLineEdit*>("tray_icon")->setText(qt(path("red.png")));
            apply();
            CHECK(w->tray()->hidesOn("close") && w->tray()->icon()->isVisible() && w->tray()->icon()->icon().pixmap(32).toImage().pixelColor(16, 16) == QColor(Qt::red));
            watcher.kill(); // nor once the desktop has none any more
            watcher.waitForFinished();
            CHECK(until([&] { return !w->tray()->hidesOn("close"); }));
            QDBusConnection::disconnectFromBus("desktop");
        }

        // A second start shows the first one, which gets its files
        CHECK(!startElsewhere({}, {}));
        auto* mpris = new Mpris(c.get(), w.get());
        w->hide();
        bool taken = false;
        std::thread second([&, file = wav("c.wav", 1)] { taken = startElsewhere({file}, "token"); });
        CHECK(until([&] { return w->isVisible() && c->track() && c->track()->path == path("c.wav") && count(*c) == 1; })); // in a playlist of its own
        second.join();
        CHECK(taken && qgetenv("XDG_ACTIVATION_TOKEN") == "token");
        bridge::setEnvironment("XDG_ACTIVATION_TOKEN", nullptr);
        { // It can also ask for commands
            const auto ask = [&](const QStringList& arguments) {
                std::optional<Answer> a;
                std::atomic<bool> done = false;
                std::thread t([&] { a = askElsewhere(readRequest(arguments), {}); done = true; });
                CHECK(until([&] { return bool(done); }));
                t.join();
                CHECK(a);
                return *a;
            };
            CHECK(!ask({"--pause"}).failed && c->state() != State::Playing);
            CHECK(!ask({"--stop"}).failed && c->state() == State::Stopped);
            const Answer wrong = ask({"--command", "No such / Thing"});
            CHECK(wrong.failed && wrong.text.contains("No such / Thing"));
            CHECK(ask({"--list-commands"}).text.contains("--command \"Edit / Sort / Reverse\""));
        }
        delete mpris;
        CHECK(!askElsewhere(readRequest({"--stop"}), {}));

        w->close();
        CHECK(ends == 1 && !w->isVisible() && c->state() == State::Stopped);
        w->show();
        w->hide();
        item("Exit")->trigger(); // also while hidden
        CHECK(ends == 2);
    }
    daemon.kill();
    daemon.waitForFinished();
    return 0;
}

static void discs() { // " CD1" only if there are more
    auto c = open();
    const auto shown = [&](std::vector<std::pair<std::string, std::string>> tags) {
        core::Track t;
        t.path = "/x.flac";
        t.tags = {{"artist", "A"}, {"album", "B"}};
        for (auto& [name, value] : tags) t.tags.emplace_back(name, value);
        return core::TitleFormat(std8(loadColumns(c->settings())[1].format))(t);
    };
    const auto all = [&] {
        CHECK(shown({}) == "A - [B]" && shown({{"discnumber", "1"}}) == "A - [B]" && shown({{"discnumber", "1"}, {"totaldiscs", "1"}}) == "A - [B]");
        CHECK(shown({{"discnumber", "1"}, {"totaldiscs", "2"}}) == "A - [B CD1]" && shown({{"discnumber", "2"}}) == "A - [B CD2]" && shown({{"discnumber", "1/3"}}) == "A - [B CD1]");
    };
    all();
    auto columns = defaultColumns(); // saved by an earlier version
    columns[1].format = "[%album artist% - ]['['%album%[ CD%discnumber%]']']";
    saveColumns(c->settings(), columns);
    all();
    columns[1].format = "%album%[ CD%discnumber%]"; // the user's own stays
    saveColumns(c->settings(), columns);
    CHECK(shown({{"discnumber", "1"}}) == "B CD1");
}

static void groups() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    std::vector<core::TrackRef> tracks;
    CHECK(QDir(g_dir->path()).mkpath("one") && QDir(g_dir->path()).mkpath("two"));
    QImage red(40, 40, QImage::Format_RGB32);
    red.fill(Qt::red);
    CHECK(red.save(qt(path("one/folder.png"))));
    for (int i = 0; i < 5; ++i) { // two of the first album, three of the second
        core::Track t;
        t.path = path(i < 2 ? "one/" : "two/") + std::to_string(i) + ".flac";
        t.tags = {{"artist", "Artist"}, {"album", i < 2 ? "One" : "Two"}, {"date", "2001"}, {"title", std::to_string(i)}};
        t.info = {{"codec", "FLAC"}};
        tracks.push_back(std::make_shared<core::Track>(t));
    }
    c->lists().insert(c->active(), 0, tracks);
    c->edited();
    TrackView* v = w.playlist();
    TrackModel* m = v->model();
    CHECK(!m->grouped() && m->rowCount() == 5);
    v->setCurrentIndex(m->index(3, 0));
    const auto columns = loadColumns(c->settings());
    setPlaylistStyle(c.get(), columns, kAlbumHeader);
    CHECK(m->rowCount() == 7 && m->header(0) && m->header(3) && !m->header(1));
    CHECK(m->groupTitle(m->groups()[0]) == "Artist - [2001] One (FLAC)" && m->item(0) == SIZE_MAX && m->item(4) == 2 && m->row(4) == 6);
    CHECK(v->selection() == std::vector<size_t>{3} && v->currentIndex().row() == 5); // stays selected
    const auto names = [&] { QString s; for (auto& i : m->items()) s += qt(i.track->values("title")[0]); return s; };

    // A click on a header selects its tracks, and dropping on one puts tracks before its first
    const auto click = [&](int row) {
        const QPointF at = v->visualRect(m->index(row, 0)).center();
        QMouseEvent press(QEvent::MouseButtonPress, at, v->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, at, v->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(v->viewport(), &press);
        QApplication::sendEvent(v->viewport(), &release);
    };
    QApplication::processEvents();
    click(3);
    CHECK(v->selection() == (std::vector<size_t>{2, 3, 4}));
    std::unique_ptr<QMimeData> drag(m->mimeData({m->index(3, 0), m->index(6, 0)})); // a header is not a track
    m->dropMimeData(drag.get(), Qt::MoveAction, 0, 0, {});
    CHECK(names() == "40123" && m->groups().size() == 3 && m->rowCount() == 8);
    CHECK(c->lists().undo(c->active()));
    c->edited();
    v->selectAll();
    CHECK(v->selection().size() == 5);
    v->clearSelection();

    // Covers need rows of their own beside short albums
    c->settings().setValue("playlist_cover_grows", false); // see ui.default_columns for that
    auto covers = columns;
    covers.push_back({"Album cover", kCover, 120, false});
    setPlaylistStyle(c.get(), covers, "");
    CHECK(m->grouped() && m->groups().size() == 2 && !m->header(0) && m->groups()[0].rows > 3 && m->item(2) == SIZE_MAX);
    CHECK(m->index(2, 0).flags() == Qt::NoItemFlags && !m->index(2, 0).data().isValid());
    w.resize(1400, 700);
    const auto pixel = [&] {
        const QRect r = v->visualRect(m->index(0, m->coverColumn()));
        const QImage i = v->viewport()->grab().toImage();
        return i.pixelColor((QPointF(r.topLeft() + QPoint(60, 60)) * i.devicePixelRatio()).toPoint());
    };
    CHECK(until([&] { return pixel() == QColor(Qt::red); }));
    // but none beside an album without a cover, once that is known
    CHECK(until([&] { return m->groups()[1].rows == 3; }) && m->groups()[0].rows > 3 && m->rowCount() == m->groups()[0].rows + 3 && m->row(4) == m->rowCount() - 1);
    setPlaylistStyle(c.get(), covers, kAlbumHeader);
    CHECK(m->rowCount() == m->groups()[0].rows + 5 && m->header(m->groups()[1].row - 1));
    // Until a picture turns up
    CHECK(red.save(qt(path("two/cover.png"))));
    emit c->libraryChanged();
    v->viewport()->update();
    CHECK(until([&] { return m->groups()[1].rows == m->groups()[0].rows; }));

    { // As wide as the column, where the tracks are as high as that needs, and else as high as the column is wide; or all with the same room
        std::vector<core::TrackRef> shapes;
        const QSize sizes[] = {{60, 90}, {90, 90}, {90, 30}, {20, 200}, {60, 90}, {20, 200}};
        for (int i = 0; i < 6; ++i) {
            const std::string folder = "shape" + std::to_string(i);
            CHECK(QDir(g_dir->path()).mkpath(qt(folder)));
            QImage cover(sizes[i], QImage::Format_RGB32);
            cover.fill(Qt::blue);
            CHECK(cover.save(qt(path(folder + "/cover.png"))));
            for (int n = 0; n < (i < 4 ? 1 : 12); ++n) {
                core::Track t;
                t.path = path(folder + "/" + std::to_string(n) + ".flac");
                t.tags = {{"artist", "A"}, {"album", folder}, {"title", "s"}};
                shapes.push_back(std::make_shared<core::Track>(t));
            }
        }
        const uint64_t before = c->active(), list = c->lists().create("Shapes");
        c->lists().insert(list, 0, shapes);
        c->edited();
        c->setActive(list);
        w.resize(1400, 1500);
        const int width = m->coverSpace().width, row = m->coverSpace().row;
        const auto blue = [&](int g) { // what is painted beside that album
            const QImage i = v->viewport()->grab().toImage();
            const double ratio = i.devicePixelRatio();
            const QRect r = v->visualRect(m->index(m->groups()[size_t(g)].row, m->coverColumn()));
            const QRect all(int(r.x() * ratio), int(r.y() * ratio), int(r.width() * ratio), int(m->groups()[size_t(g)].rows * row * ratio));
            QRect found;
            for (int y = all.top(); y <= all.bottom(); ++y) for (int x = all.left(); x <= all.right(); ++x) if (i.valid(x, y) && i.pixelColor(x, y) == QColor(Qt::blue)) found |= QRect(x, y, 1, 1);
            return (QSizeF(found.size()) / ratio).toSize();
        };
        const auto rows = [&](int g) { return m->groups()[size_t(g)].rows; };
        const auto need = [&](double height) { return (int(std::ceil(height)) + 4 + row - 1) / row; };
        const auto is = [&](int g, double w, double h) { const QSize s = blue(g); return std::abs(s.width() - w) <= 1 && std::abs(s.height() - h) <= 1; };
        CHECK(width == 116 && until([&] { v->viewport()->update(); return is(0, width / 1.5, width) && is(1, width, width) && is(2, width, width / 3.0) && is(3, width / 10.0, width) && is(4, width, width * 1.5) && is(5, (12 * row - 4) / 10.0, 12 * row - 4); }));
        CHECK(rows(0) == need(width) && rows(1) == need(width) && rows(2) == need(width / 3.0) && rows(3) == need(width) && rows(2) < rows(1) && rows(4) == 12 && rows(5) == 12);
        for (auto& g : m->groups()) CHECK(m->row(g.first) == g.row && (g.row + g.rows == m->rowCount() || m->header(g.row + g.rows)));
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(v->grab().save(to + "/cover-shapes.png"));
        const auto press = [&] { QMenu menu; v->fillHeaderMenu(menu); for (auto* a : menu.actions()) if (a->text() == "Fit covers into a square") { const bool was = a->isChecked(); a->trigger(); return was; } CHECK(!"there"); return false; };
        CHECK(!press());
        CHECK(until([&] { v->viewport()->update(); return is(0, width / 1.5, width) && is(1, width, width) && is(2, width, width / 3.0) && is(3, width / 10.0, width) && is(4, width, width * 1.5); }));
        for (int g = 0; g < 6; ++g) CHECK(rows(g) == (g < 4 ? need(width) : 12));
        CHECK(press() && rows(2) == need(width / 3.0)); // still known
        // A wider column has the same shapes
        v->header()->resizeSection(m->coverColumn(), 204);
        CHECK(until([&] { v->viewport()->update(); return m->coverSpace().width == 200 && rows(0) == need(200) && rows(4) == 12 && is(0, 200 / 1.5, 200); }));
        setPlaylistStyle(c.get(), covers, kAlbumHeader);
        c->setActive(before);
        c->lists().remove(list);
        c->edited();
        w.resize(1400, 700);
    }

    // Single tracks without covers take one row each, and closing the gaps does not move the view
    std::vector<core::TrackRef> singles;
    CHECK(QDir(g_dir->path()).mkpath("none"));
    for (int i = 0; i < 300; ++i) {
        core::Track t;
        t.path = path("none/") + std::to_string(i) + ".flac";
        t.tags = {{"artist", "A"}, {"album", std::to_string(i)}, {"title", "s" + std::to_string(i)}};
        singles.push_back(std::make_shared<core::Track>(t));
    }
    const uint64_t list = c->lists().create("Singles");
    c->lists().insert(list, 0, singles);
    c->edited();
    c->setActive(list);
    CHECK(until([&] { return m->items().size() == 300; }));
    v->scrollTo(m->index(m->row(150) - 1, 0), QAbstractItemView::PositionAtTop);
    const auto top = [&] { return m->itemFrom(v->indexAt({0, 0}).row()); };
    CHECK(top() == 150);
    CHECK(until([&] { return m->groups()[150].rows == 1 && m->groups()[155].rows == 1; }) && top() == 150);
    m->setCover(path("none/0.flac"), 0);
    for (auto& g : m->groups()) CHECK(m->row(g.first) == g.row && m->item(g.row) == g.first && (g.row + g.rows == m->rowCount() || m->header(g.row + g.rows)));
    CHECK(m->groups()[299].row + m->groups()[299].rows == m->rowCount());
    v->scrollToTop();
    CHECK(until([&] { return m->groups()[10].rows == 1; }) && top() == 0);
    { // Artist and album apart and together again; the rest stays
        auto mine = defaultColumns();
        mine[4].width = 123;
        mine.push_back({"Codec", "%codec%", 60});
        setPlaylistStyle(c.get(), mine, kAlbumHeader);
        const auto press = [&](const QString& name) {
            QMenu m;
            w.playlist()->fillHeaderMenu(m);
            QAction* found = nullptr;
            for (auto* x : m.actions()) { if (x->text() == name) found = x; }
            CHECK(found);
            if (found) found->trigger();
            QStringList titles;
            for (auto& x : loadColumns(c->settings())) titles.append(x.title);
            return titles.join("|");
        };
        CHECK(press("Separate album && artist columns") == "Playing|Artist|Album|Track no|Title / track artist|Duration|Codec");
        CHECK(press("Combine album && artist columns") == "Playing|Artist/album|Track no|Title / track artist|Duration|Codec");
        CHECK(loadColumns(c->settings())[4].width == 123 && c->settings().value("playlist_group").toString() == kAlbumHeader);
        QMenu m;
        w.playlist()->fillHeaderMenu(m);
        QStringList entries;
        for (auto* x : m.actions()) if (!x->isSeparator()) entries.append(x->text());
        CHECK(entries.join("|") == "Columns|Grouping|Album cover|Fit columns to the window|Separate album && artist columns|Album art in playlist|Default playlist");
        CHECK(artistApart(withArtistApart({}, true)) && artistApart(withArtistApart({mine[0], mine[5]}, true)));
    }
    setPlaylistStyle(c.get(), columns, "");
    CHECK(!m->grouped() && m->rowCount() == 300);
}

// The empty rows that make room for a tall cover belong to no track
static void gaps() {
    struct View : TrackView {
        using TrackView::TrackView;
        int drags = 0;
        void startDrag(Qt::DropActions) override { ++drags; }
    };
    auto c = open();
    auto columns = defaultColumns();
    columns.insert(columns.begin(), {"Cover", "%album_cover%", 120});
    setPlaylistStyle(c.get(), columns, kAlbumHeader);
    std::vector<core::TrackRef> tracks;
    CHECK(QDir(g_dir->path()).mkpath("none"));
    for (int i = 0; i < 6; ++i) { // three albums of two
        core::Track t;
        t.path = path("none/") + std::to_string(i) + ".flac";
        t.tags = {{"artist", "A"}, {"album", std::to_string(i / 2)}, {"title", std::to_string(i)}};
        tracks.push_back(std::make_shared<core::Track>(t));
    }
    c->lists().insert(c->active(), 0, tracks);
    c->edited();
    View v(c.get(), true);
    v.setAttribute(Qt::WA_DontShowOnScreen);
    v.resize(800, 700);
    v.show();
    auto* m = v.model();
    CHECK(until([&] { return m->items().size() == 6 && m->groups().size() == 3 && m->groups()[2].rows == 2; })); // no covers
    for (const int first : {0, 2, 4}) m->setCover(path("none/") + std::to_string(first) + ".flac", 1);
    const int last = m->row(1), next = m->row(2) - 1; // of the first album, and the second one's header
    CHECK(next - last > 3 && m->header(next) && m->item(last + 1) == SIZE_MAX && m->item(next - 1) == SIZE_MAX);
    { // Keys go from track to track, over headers and empty rows
        const auto key = [&](int k, Qt::KeyboardModifiers keys = {}) { QTest::keyClick(&v, Qt::Key(k), keys); return v.selection(); };
        using Rows = std::vector<size_t>;
        v.setCurrentIndex(m->index(m->row(1), 0));
        CHECK(key(Qt::Key_Down) == Rows({2}) && key(Qt::Key_Up) == Rows({1}) && key(Qt::Key_End) == Rows({5}) && key(Qt::Key_Down) == Rows({5}));
        CHECK(key(Qt::Key_Home) == Rows({0}) && key(Qt::Key_Up) == Rows({0}) && key(Qt::Key_PageDown).size() == 1 && v.selection()[0] > 2 && key(Qt::Key_PageUp).size() == 1 && v.selection()[0] < 3);
        key(Qt::Key_Home);
        CHECK(key(Qt::Key_Down, Qt::ShiftModifier) == Rows({0, 1}) && key(Qt::Key_End, Qt::ShiftModifier) == Rows({0, 1, 2, 3, 4, 5}));
        key(Qt::Key_Home);
        const int row = v.currentIndex().row();
        CHECK(key(Qt::Key_Right) == Rows({0}) && key(Qt::Key_Tab) == Rows({0}) && v.currentIndex().row() == row); // not from cell to cell
        v.verticalScrollBar()->setValue(0);
        v.clearSelection();
    }
    const auto at = [&](int row, double part = 0.5) { const QRect r = v.visualRect(m->index(row, 3)); return QPoint(r.center().x(), r.y() + int(r.height() * part)); };
    { // The mouse is over a whole row, whose cells are one piece
        struct Spy : QProxyStyle {
            std::vector<std::pair<int, int>> over{};
            void drawControl(ControlElement what, const QStyleOption* o, QPainter* p, const QWidget* w) const override {
                if (const auto* i = qstyleoption_cast<const QStyleOptionViewItem*>(o); i && what == CE_ItemViewItem && i->state & State_MouseOver) const_cast<Spy*>(this)->over.push_back({i->index.row(), int(i->viewItemPosition)});
                QProxyStyle::drawControl(what, o, p, w);
            }
        } spy;
        v.setStyle(&spy);
        const int row = m->row(3);
        const QPointF p = v.visualRect(m->index(row, 3)).center();
        QHoverEvent over(QEvent::HoverMove, p, v.viewport()->mapToGlobal(p), {-1, -1});
        QApplication::sendEvent(v.viewport(), &over);
        v.viewport()->grab();
        int cells = 0, begins = 0, ends = 0;
        for (auto& [r, where] : spy.over) { CHECK(r == row); ++cells; begins += where == QStyleOptionViewItem::Beginning; ends += where == QStyleOptionViewItem::End; }
        CHECK(cells > 2 && begins == 1 && ends == 1);
        QHoverEvent off(QEvent::HoverLeave, {-1, -1}, {-1, -1}, p);
        QApplication::sendEvent(v.viewport(), &off);
        spy.over.clear();
        v.viewport()->grab();
        CHECK(spy.over.empty());
        v.setStyle(nullptr);
    }
    { // No stripes there
        const QImage seen = v.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
        const auto colour = [&](int row) { const QRect r = v.visualRect(m->index(row, 3)); return QColor(seen.pixel((QPointF(r.right() - 3, r.y() + 3) * seen.devicePixelRatio()).toPoint())); };
        for (const int row : {last + 1, last + 2, next}) CHECK(colour(row) == v.palette().color(QPalette::Active, QPalette::Base));
    }
    const auto mouse = [&](QEvent::Type type, QPoint p, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {}) {
        QMouseEvent e(type, p, v.viewport()->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, keys);
        QApplication::sendEvent(v.viewport(), &e);
    };
    const auto pull = [&](int row) { // press there and move
        v.drags = 0;
        mouse(QEvent::MouseButtonPress, at(row));
        for (int i = 1; i < 6; ++i) mouse(QEvent::MouseMove, at(row) + QPoint(10 * i, 0));
        mouse(QEvent::MouseButtonRelease, at(row) + QPoint(50, 0));
        return v.drags > 0;
    };
    const auto click = [&](int row, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {}) { mouse(QEvent::MouseButtonPress, at(row), button, keys); mouse(QEvent::MouseButtonRelease, at(row), button, keys); return v.selection(); };
    using Rows = std::vector<size_t>;
    CHECK(click(last) == Rows({1}) && pull(last));
    CHECK(click(last) == Rows({1}) && !pull(last + 2) && v.selection().empty());
    CHECK(click(last) == Rows({1}) && click(last + 2).empty());
    for (const auto key : {Qt::ControlModifier, Qt::ShiftModifier}) CHECK(click(last) == Rows({1}) && click(last + 2, Qt::LeftButton, key) == Rows({1})); // as below the list
    CHECK(click(last + 2, Qt::RightButton) == Rows({1})); // its menu is for the selection
    // From the window system, as newer versions of Qt do not extend a selection for events that are only sent
    const auto real = [&](int row, Qt::KeyboardModifiers keys) { QTest::mouseClick(v.windowHandle(), Qt::LeftButton, keys, v.viewport()->mapTo(&v, at(row))); QApplication::processEvents(); return v.selection(); };
    CHECK(real(last, {}) == Rows({1}) && real(m->row(3), Qt::ShiftModifier) == Rows({1, 2, 3}));
    click(last + 2);

    // A rectangle, from where there is no track
    {
        c->settings().setValue("playlist_cover_grows", false); // it would take the empty space
        const int right = v.header()->length() + 30, high = v.visualRect(m->index(0, 0)).height();
        const QSize narrow = v.size();
        v.resize(right + 150, narrow.height());
        QApplication::processEvents();
        CHECK(right + 60 < v.viewport()->width() && !v.indexAt(QPoint(right, high / 2)).isValid());
        const auto beside = [&](int row) { return QPoint(right, at(row).y()); };
        const auto draw = [&](QPoint from, std::vector<QPoint> to, Qt::KeyboardModifiers keys = {}) {
            v.drags = 0;
            mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, keys);
            for (auto& p : to) mouse(QEvent::MouseMove, p, Qt::LeftButton, keys);
            const Rows out = v.selection();
            mouse(QEvent::MouseButtonRelease, to.back(), Qt::LeftButton, keys);
            CHECK(!v.drags && v.selection() == out);
            return out;
        };
        CHECK(draw(beside(m->row(3)), {at(m->row(3))}) == Rows({3})); // to the left, and no further than that
        CHECK(draw(beside(m->row(1)), {at(m->row(2))}) == Rows({1, 2}) && draw(beside(m->row(4)), {at(m->row(3))}) == Rows({3, 4}));
        CHECK(draw(beside(m->row(1)), {at(m->row(4)), at(m->row(2))}) == Rows({1, 2})); // it can become smaller
        CHECK(v.currentIndex().row() == m->row(2));
        CHECK(draw(beside(m->row(1)), {QPoint(right + 50, at(m->row(4)).y())}).empty()); // beside them only
        CHECK(click(m->row(0)) == Rows({0}) && draw(beside(m->row(3)), {at(m->row(4))}, Qt::ControlModifier) == Rows({0, 3, 4}));
        CHECK(draw(at(last + 2), {at(m->row(3)) + QPoint(20, 0)}) == Rows({2, 3})); // from beside a cover
        const QPoint below(at(0).x(), v.visualRect(m->index(m->rowCount() - 1, 0)).bottom() + 2 * high);
        CHECK(below.y() < v.viewport()->height() && draw(below, {at(m->row(4))}) == Rows({4, 5}));

        const auto look = [&] { return v.viewport()->grab().toImage(); };
        click(last + 2);
        const QImage before = look();
        mouse(QEvent::MouseButtonPress, beside(m->row(1)));
        mouse(QEvent::MouseMove, QPoint(right + 50, at(m->row(4)).y()));
        CHECK(look() != before); // it is to be seen
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) { mouse(QEvent::MouseMove, at(m->row(2))); CHECK(look().save(to + "/band.png")); }
        mouse(QEvent::MouseButtonRelease, QPoint(right + 50, at(m->row(4)).y()));
        click(last + 2);
        CHECK(look() == before);

        // Held below a view that is too small, it goes on
        const QSize size = v.size();
        v.resize(size.width(), v.header()->height() + 6 * high);
        QApplication::processEvents();
        CHECK(v.verticalScrollBar()->value() == 0 && v.verticalScrollBar()->maximum() > 0);
        mouse(QEvent::MouseButtonPress, beside(1));
        mouse(QEvent::MouseMove, QPoint(at(1).x(), v.viewport()->height() + 30));
        CHECK(until([&] { return v.selection() == Rows({0, 1, 2, 3, 4, 5}); }));
        mouse(QEvent::MouseButtonRelease, QPoint(at(1).x(), v.viewport()->height() + 30));
        v.verticalScrollBar()->setValue(0);
        c->settings().remove("playlist_cover_grows");
        v.resize(narrow);
        QApplication::processEvents();
        click(last + 2);
    }

    // The line where something would be dropped, and where it then goes
    const auto picture = [&] { return v.viewport()->grab().toImage(); };
    const QImage none = picture();
    QMimeData files;
    files.setUrls({QUrl::fromLocalFile(wav("dropped.wav", 1))});
    const std::unique_ptr<QMimeData> own(m->mimeData({m->index(m->row(5), 0)}));
    for (QMimeData* what : {own.get(), &files}) {
        const auto over = [&](QPoint at) {
            // Later versions of Qt want QPointF
            const std::conditional_t<std::is_constructible_v<QDragMoveEvent, QPointF, Qt::DropActions, const QMimeData*, Qt::MouseButtons, Qt::KeyboardModifiers>, QPointF, QPoint> p(at);
            QDragEnterEvent enter(p, Qt::MoveAction | Qt::CopyAction, what, Qt::LeftButton, {});
            QApplication::sendEvent(v.viewport(), &enter);
            QDragMoveEvent move(p, Qt::MoveAction | Qt::CopyAction, what, Qt::LeftButton, {});
            QApplication::sendEvent(v.viewport(), &move);
            CHECK(move.isAccepted());
            return picture();
        };
        const QImage below = over(at(last, 0.8));
        CHECK(below != none && over(at(last, 0.2)) != below);
        for (int row = last + 1; row < next; ++row) for (const double part : {0.2, 0.8}) CHECK(over(at(row, part)) == below);
        CHECK(over(at(next, 0.2)) == below && over(at(next, 0.8)) != below);
        QDragLeaveEvent leave;
        QApplication::sendEvent(v.viewport(), &leave);
        CHECK(picture() == none);
        over(at(last + 3));
        QDropEvent drop(at(last + 3), what == &files ? Qt::CopyAction : Qt::MoveAction, what, Qt::LeftButton, {});
        QApplication::sendEvent(v.viewport(), &drop);
        const auto& items = c->lists().find(c->active())->items;
        CHECK(until([&] { return items.size() == (what == &files ? 7u : 6u) && items[2].track->path == (what == &files ? path("dropped.wav") : path("none/5.flac")); }));
        CHECK(c->lists().undo(c->active()));
        c->edited();
        CHECK(until([&] { return m->items().size() == 6 && m->items()[2].track->path == path("none/2.flac") && m->groups()[0].rows > 5; }) && until([&] { return picture() == none; }));
    }
}

static void visualisation() {
    // A tone at half of full scale is 6 dB down, in the band that holds its pitch and nowhere else
    std::vector<float> tone(kSpectrumFrames);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(0.5 * std::sin(2 * M_PI * 1000 * double(i) / 44100));
    const auto bands = spectrum(tone, 44100, 40);
    const size_t loudest = size_t(std::max_element(bands.begin(), bands.end()) - bands.begin());
    CHECK(loudest == size_t(40 * std::log(1000 / kLowest) / std::log(kHighest / kLowest)) && std::fabs(bands[loudest] + 6) < 1.5);
    CHECK(bands[loudest - 3] < -60 && bands[loudest + 3] < -60);
    CHECK(spectrum(tone, 8000, 40).back() == -200); // more than that rate can hold
    CHECK(spectrum({}, 44100, 3) == std::vector<double>(3, -200));
    for (const size_t frames : {size_t(2048), size_t(4096), size_t(16384), kMostFrames}) for (const Notes& notes : {Notes{}, Notes{20, false}, Notes{50, true}}) { // as loud, and at its place
        std::vector<float> t(frames);
        for (size_t i = 0; i < frames; ++i) t[i] = float(0.5 * std::sin(2 * M_PI * 3000 * double(i) / 44100));
        const auto all = spectrum(t, 44100, 40, notes);
        const size_t at = size_t(std::max_element(all.begin(), all.end()) - all.begin());
        CHECK(at == size_t(40 * notes.at(3000)) && std::fabs(all[at] + 6) < 1.5 && all[at + 3] < -50 && all[at - 3] < -50 && std::fabs(notes.hertz(notes.at(3000)) - 3000) < 1e-6);
    }
    CHECK(spectrum(std::vector<float>(3000), 44100, 2) == std::vector<double>(2, -200));
    { // The scale is beside the bars, and all gaps are the same
        auto c = open();
        for (const bool small : {false, true}) for (int width = 60; width < 1400; width += 37) {
            Spectrum v(c.get());
            if (small) v.beSmall();
            v.resize(small ? std::min(width, 92) : width, small ? 22 : 200);
            v.show();
            CHECK(until([&] { return !v.levels().empty(); }));
            const int count = int(v.levels().size());
            const double scale = v.devicePixelRatioF(), gap = (v.bar(1, 0).left() - v.bar(0, 0).right()) * scale;
            CHECK(gap > 0.999);
            for (int i = 0; i < count; ++i) {
                const QRectF b = v.bar(i, 0);
                CHECK(std::fabs(b.left() * scale - std::round(b.left() * scale)) < 1e-6 && b.right() <= v.area().right() + 0.5);
                if (i) CHECK(std::fabs((b.left() - v.bar(i - 1, 0).right()) * scale - gap) < 1e-6);
            }
            if (!small) CHECK(v.area().right() < v.width() - 20 && v.bar(count - 1, 0).right() > v.area().right() - 4);
        }
    }

    auto c = open();
    MainWindow w(c.get());
    w.show();
    CHECK(w.findChild<Spectrum*>());
    // A sine on the left alone: 0 dB is a full one, and a steady one starts where it rises
    audio::Player::Sound sine{44100, 2, 3, std::vector<float>(44100)};
    for (size_t i = 0; i < 22050; ++i) sine.samples[i * 2] = float(0.5 * std::sin(2 * M_PI * 441 * double(i) / 44100 + 1));
    const auto levels = measure(sine);
    CHECK(levels.size() == 2 && std::fabs(levels[0].loud + 6.02) < 0.05 && std::fabs(levels[0].peak + 6.02) < 0.05 && levels[1].loud == VuMeter::kSilent);
    const size_t start = steadyStart(sine, 1000);
    CHECK(sine.samples[start * 2 - 2] < 0 && sine.samples[start * 2] >= 0);
    CHECK(steadyStart({}, 5) == 0 && steadyStart(sine, 30000) == 0 && measure({}).empty());
    CHECK(channelNames(6, 0x3f) == QStringList({"L", "R", "C", "LFE", "BL", "BR"}) && channelNames(2, 0) == QStringList({"L", "R"}) && channelNames(1, 4) == QStringList({"M"}) && channelNames(3, 0).size() == 3);

    // The waveform looks as Qt draws it with a round pen, however steep it is
    std::vector<float> steep(300);
    for (size_t i = 0; i < steep.size(); ++i) steep[i] = i < 150 ? float(std::sin(double(i) / 12)) : float(double(i * 7919 % 200) / 100 - 1);
    for (const double thick : {1.3, 6.0}) for (const int width : {150, 900}) {
        QImage ours(width, 220, QImage::Format_RGB32), qt = ours;
        ours.fill(Qt::black);
        qt.fill(Qt::black);
        drawWave(ours, 10, 200, steep, thick, Qt::white);
        QPolygonF line;
        for (size_t i = 0; i < steep.size(); ++i) line.append(QPointF(double(i) * width / 299, 110 - 96 * double(steep[i])));
        {
            QPainter p(&qt);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::white, thick, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
            p.drawPolyline(line);
        }
        double off = 0, all = 0;
        for (int y = 0; y < 220; ++y) for (int x = 0; x < width; ++x) { off += std::abs(qGreen(ours.pixel(x, y)) - qGreen(qt.pixel(x, y))); all += qGreen(qt.pixel(x, y)); }
        const double most = thick < 2 ? 0.1 : 0.03;
        if (off >= most * all) std::printf("%d wide, %.1f thick: %.1f %% off\n", width, thick, 100 * off / all);
        CHECK(all > 0 && off < most * all);
    }

    { // The spectrogram: a tone is a line at its height, which moves at an even speed and stays when paused
        const auto file = path("tone1k.wav");
        std::vector<int16_t> pcm(44100 * 30);
        for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(16000 * std::sin(2 * M_PI * 1000 * double(i) / 44100));
        QFile f(qt(file));
        CHECK(f.open(QIODevice::WriteOnly));
        const uint32_t bytes = uint32_t(pcm.size() * 2), head[] = {0x46464952, bytes + 36, 0x45564157, 0x20746d66, 16, 0x00010001, 44100, 88200, 0x00100002, 0x61746164, bytes};
        f.write(reinterpret_cast<const char*>(head), sizeof head);
        f.write(reinterpret_cast<const char*>(pcm.data()), bytes);
        f.close();
        auto other = open();
        other->addFiles({qt(file)}, other->active(), 0);
        CHECK(until([&] { return count(*other) == 1; }));
        Spectrogram v(other.get());
        v.resize(400, 300);
        v.show();
        until([] { return false; }, 100);
        const QRgb quiet = v.palette().color(QPalette::Base).rgb();
        const auto columns = [&] { const QImage p = v.picture(); int n = 0; for (int x = 0; x < p.width(); ++x) { bool any = false; for (int y = 0; y < p.height(); ++y) any |= p.pixel(x, y) != quiet; n += any; } return n; };
        CHECK(v.picture().width() == v.area().width() && columns() == 0);
        other->playItem(other->active(), 0);
        CHECK(until([&] { return columns() > 20; }));
        QElapsedTimer t;
        t.start();
        const int before = columns();
        until([] { return false; }, 2000);
        const double speed = (columns() - before) / (double(t.elapsed()) / 1000);
        CHECK(std::fabs(speed - Spectrogram::kSpeed) < 8);
        const QImage p = v.picture();
        const int at = int(std::lround(p.height() * (1 - std::log(1000 / kLowest) / std::log(kHighest / kLowest))));
        for (const int x : {p.width() - 1, p.width() - 30}) CHECK(p.pixel(x, at) != quiet && p.pixel(x, at + 40) == quiet && p.pixel(x, at - 40) == quiet);
        CHECK(p.pixel(0, at) == quiet); // not there yet
        v.setOptions({{"even", 1}}); // begins anew, with the tone where it is then
        CHECK(until([&] { return columns() > 20; }) && columns() < 200);
        const QImage even = v.picture();
        const int there = int(std::lround(even.height() * (1 - Notes{50, true}.at(1000))));
        CHECK(even.pixel(even.width() - 1, there) != quiet && even.pixel(even.width() - 1, at) == quiet);
        v.setOptions({});
        CHECK(until([&] { return columns() > 120; }));
        other->playOrPause();
        until([] { return false; }, 150);
        const QImage still = v.picture();
        until([] { return false; }, 200);
        CHECK(v.picture() == still);
        v.resize(300, 200); // keeps what fits
        until([] { return false; }, 50);
        CHECK(v.picture().size() == v.area().size() && columns() > 100);
        QPalette dark = v.palette();
        dark.setColor(QPalette::Base, Qt::black);
        v.setPalette(dark);
        v.grab();
        CHECK(v.picture().pixel(0, 0) == QColor(Qt::black).rgb());
        if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) { // every option of both
            other->playItem(other->active(), 0);
            auto pictures = [&](const QJsonObject& o, const char* kind) {
                std::unique_ptr<Visualisation> one(Visualisation::make(kind, other.get()));
                one->setOptions(o);
                one->resize(420, 200);
                one->show();
                until([] { return false; }, 700);
                return one->grab().toImage();
            };
            const std::vector<std::pair<const char*, QJsonObject>> all{{"spectrum", {}}, {"spectrum", {{"style", 1}}}, {"spectrum", {{"style", 2}, {"detail", 2048}}}, {"spectrum", {{"even", 1}, {"detail", 32768}}}, {"spectrum", {{"scales", 0}, {"bars", 40}}},
                {"spectrum", {{"style", 1}, {"scales", 0}, {"from", 20}}}, {"spectrogram", {}}, {"spectrogram", {{"even", 1}}}, {"spectrogram", {{"detail", 2048}, {"range", 120}, {"from", 20}}}};
            QImage sheet(3 * 430, 3 * 210, QImage::Format_RGB32);
            sheet.fill(Qt::darkGreen);
            QPainter p(&sheet);
            for (size_t i = 0; i < all.size(); ++i) p.drawImage(int(i % 3) * 430, int(i / 3) * 210, pictures(all[i].second, all[i].first));
            p.end();
            CHECK(sheet.save(to + "/spectrums.png"));
        }
        other->stop();
    }

    { // In the toolbar the oscilloscope has room for one wave, of all channels, and the meters move
        const auto file = path("stereo.wav");
        std::vector<int16_t> pcm(2 * 44100 * 30);
        for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(16000 * std::sin(2 * M_PI * 440 * double(i / 2) / 44100));
        QFile f(qt(file));
        CHECK(f.open(QIODevice::WriteOnly));
        const uint32_t bytes = uint32_t(pcm.size() * 2), head[] = {0x46464952, bytes + 36, 0x45564157, 0x20746d66, 16, 0x00020001, 44100, 176400, 0x00100004, 0x61746164, bytes};
        f.write(reinterpret_cast<const char*>(head), sizeof head);
        f.write(reinterpret_cast<const char*>(pcm.data()), bytes);
        f.close();
        auto other = open();
        const int had = int(count(*other));
        other->addFiles({qt(file)}, other->active(), size_t(had));
        CHECK(until([&] { return int(count(*other)) == had + 1; }));
        std::vector<std::unique_ptr<Visualisation>> small;
        std::vector<QImage> silent;
        for (auto* kind : {"oscilloscope", "vu_meter", "peak_meter"}) {
            small.emplace_back(Visualisation::make(kind, other.get()));
            small.back()->beSmall();
            small.back()->resize(92, 22);
            small.back()->show();
            silent.push_back(small.back()->grab().toImage());
        }
        other->playItem(other->active(), size_t(had));
        const auto drawn = [&](int row) { const QImage i = small[0]->grab().toImage(); for (int x = 0; x < i.width(); ++x) if (i.pixel(x, row) != silent[0].pixel(x, row)) return true; return false; };
        CHECK(until([&] { return drawn(7) && drawn(14); }));
        for (const int row : {0, 1, 2, 3, 18, 19, 20, 21}) CHECK(!drawn(row));
        for (size_t i = 1; i < small.size(); ++i) CHECK(until([&] { return small[i]->grab().toImage() != silent[i]; }));
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) for (auto& v : small) v->grab().toImage().scaled(552, 132).save(to + "/small-" + v->objectName() + ".png");
        other->stop();
    }

    // Each kind works as a panel, and fills the screen from a double-click to the next, or to Escape
    c->addFiles({wav("long.wav", 60)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1; }));
    c->playItem(c->active(), 0);
    for (auto& kind : Visualisation::kinds()) {
        w.layout()->setLayout(QJsonObject{{"type", kind.id}});
        auto* v = w.layout()->findChild<Visualisation*>(kind.id);
        CHECK(v && !v->isFull());
        const auto click = [](QWidget* on) {
            QMouseEvent e(QEvent::MouseButtonDblClick, QPointF(5, 5), on->mapToGlobal(QPointF(5, 5)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(on, &e);
        };
        const auto full = [&]() -> Visualisation* { for (auto* x : w.findChildren<Visualisation*>()) if (x->isFull()) return x; return nullptr; };
        click(v);
        CHECK(full() && full()->objectName() == kind.id && full()->isFullScreen() && full()->size() == w.screen()->size());
        until([] { return false; }, 100);
        struct Paints : QObject { int count = 0; bool eventFilter(QObject*, QEvent* e) override { count += e->type() == QEvent::Paint; return false; } } behind, front;
        v->installEventFilter(&behind);
        full()->installEventFilter(&front);
        until([] { return false; }, 100);
        behind.count = front.count = 0;
        const bool drawn = until([&] { return front.count >= 12; });
        if (!drawn || behind.count > 2) std::printf("%s: painted %d, behind it %d\n", kind.id, front.count, behind.count);
        CHECK(drawn && behind.count <= 2); // only what can be seen is drawn, or once when the window's layout changes
        if (kind.id == std::string("spectrum")) { // the cursor hides only while the mouse rests
            const auto shape = [&] { return full()->cursor().shape(); };
            const auto move = [&](double x) {
                QMouseEvent e(QEvent::MouseMove, QPointF(x, 50), full()->mapToGlobal(QPointF(x, 50)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(full(), &e);
            };
            CHECK(shape() == Qt::ArrowCursor && until([&] { return shape() == Qt::BlankCursor; }, 2 * Visualisation::kCursorMs));
            move(40);
            CHECK(shape() == Qt::ArrowCursor);
            until([] { return false; }, Visualisation::kCursorMs * 2 / 3);
            move(41);
            until([] { return false; }, Visualisation::kCursorMs * 2 / 3);
            CHECK(shape() == Qt::ArrowCursor && until([&] { return shape() == Qt::BlankCursor; }, 2 * Visualisation::kCursorMs));
            move(41); // not a move at all
            CHECK(shape() == Qt::BlankCursor);
        }
        click(full());
        CHECK(until([&] { return !full(); }) && until([&] { return behind.count >= 5; }));
        click(v);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(full(), &escape);
        CHECK(until([&] { return !full(); }) && w.isVisible());
    }
    CHECK(until([&] { auto* m = w.layout()->findChild<VuMeter*>(); return m && m->levels().size() == 1 && std::fabs(m->levels()[0].peak - 20 * std::log10(257 / 32768.0)) < 0.1; }));
    c->stop();
    c->addFiles({wav("a.wav", 5)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2; }));
    c->playItem(c->active(), 0);
    uint32_t rate = 0;
    CHECK(until([&] { return c->heard(100, rate) == std::vector<float>(100, 257 / 32768.0f); }) && rate == 8000); // what wav() writes
    c->stop();
    CHECK(c->heard(3, rate) == std::vector<float>(3));
}

static void componentPages() {
    bridge::setEnvironment("LUVAR_FAKE_EARLY", path("early").c_str());
    bridge::setEnvironment("LUVAR_FAKE_LOG", path("heard").c_str());
    bridge::setEnvironment("LUVAR_FAKE_DROP", path("drop").c_str()); // whether something is dragged out of a library
    bridge::setEnvironment("LUVAR_FAKE_FILE", path("tone.wav").c_str());
    QImage green(700, 600, QImage::Format_RGB32);
    green.fill(Qt::green);
    CHECK(green.save(qt(path("afar.png"))));
    bridge::setEnvironment("LUVAR_FAKE_COVER", path("afar.png").c_str());
    writeDll("foo_fake.dll");
    QFile f(qt(path("foo_fake.dll")));
    const auto level = [](Controller& c) { uint32_t rate; const auto v = c.heard(50, rate); return v[0] == v[49] ? double(std::lround(double(v[0]) * 32768 * 100)) / 100 : -1; };
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.show();
        CHECK(c->offers().empty());
        c->installComponents({f.fileName(), qt(path("missing.zip"))});
        CHECK(c->examining());
        CHECK(Controller::fileTypes().contains("*.flac ") && !Controller::fileTypes().contains("*.fake"));
        CHECK(until([&] { return !c->examining(); }) && c->offers().size() == 1 && Controller::fileTypes().contains("*.fake ") && c->messages().size() == 1 && c->messages()[0].contains("missing.zip"));
        auto* list = p.findChild<QTreeWidget*>("components");
        CHECK(list->topLevelItemCount() == 2 + int(components::builtIn().dsps.size()) && list->topLevelItem(0)->text(0) == "Fake component" && list->topLevelItem(0)->text(1) == "1.2" && list->topLevelItem(0)->text(2) == "foo_fake" && list->topLevelItem(0)->toolTip(0).contains("DSP: Fake"));
        { // Ours come last, and stay
            const auto removable = [&] { for (auto* b : list->parentWidget()->findChildren<QPushButton*>()) if (b->text() == "Remove") return b->isEnabled(); return false; };
            CHECK(list->topLevelItem(1)->text(0) == "Fake extras" && list->topLevelItem(1)->text(1).isEmpty() && list->topLevelItem(1)->text(2) == "foo_fake"); // two in one file
            const auto* sox = list->findItems("Resampler (SoX) (Native)", Qt::MatchExactly).value(0);
            CHECK(sox && list->indexOfTopLevelItem(const_cast<QTreeWidgetItem*>(sox)) > 1 && !sox->text(1).isEmpty() && sox->text(2) == APP_NAME && sox->isDisabled());
            // Its menu, with what the component says about itself
            p.showPage("Components");
            const auto menu = [&](int row, bool canGo, const char* says) {
                QTimer::singleShot(50, [&, canGo] {
                    auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    CHECK(m && m->actions().size() == (canGo ? 6 : 2) && m->actions()[0]->text() == "About" && m->actions()[1]->text() == "Remove" && m->actions()[1]->isEnabled() == canGo);
                    m->actions()[0]->trigger();
                    m->close();
                });
                emit list->customContextMenuRequested(list->visualItemRect(list->topLevelItem(row)).center());
                QPointer<QDialog> about = p.findChild<QDialog*>("about_component");
                CHECK(about && about->findChild<QPlainTextEdit*>()->toPlainText().contains(says));
                about->close();
                CHECK(until([&] { return !about; }));
            };
            menu(0, true, "Fake component 1.2\nfoo_fake, 64-bit\n\nBy <nobody>\nFree");
            menu(list->indexOfTopLevelItem(const_cast<QTreeWidgetItem*>(sox)), false, "LGPL");
            { // What it may do with tags, once and for all
                const auto rule = [&](const char* text) {
                    QTimer::singleShot(50, [&, text] {
                        auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        CHECK(m);
                        for (auto* a : m->actions()) if (a->menu()) for (auto* b : a->menu()->actions()) if (b->text() == text) { CHECK(!b->isChecked()); b->trigger(); }
                        m->close();
                    });
                    emit list->customContextMenuRequested(list->visualItemRect(list->topLevelItem(0)).center());
                    return c->tagRule("foo_fake");
                };
                using Rule = Controller::TagRule;
                CHECK(rule("Never allow") == Rule::Never && list->topLevelItem(0)->toolTip(0).contains("May not change tags"));
                CHECK(rule("Always allow") == Rule::Always && rule("Ask me") == Rule::Ask && !list->topLevelItem(0)->toolTip(0).contains("change tags"));
            }
            { // Compiled for Linux, too: the user chooses which is used
                const auto folder = [&] { return QFileInfo(qt(c->offers()[0].component.path)).absolutePath(); };
                const QString so = folder() + "/foo_fake.so";
                QFile self(QCoreApplication::applicationFilePath()), f(so); // its header tells the kind of computer
                CHECK(self.open(QIODevice::ReadOnly) && f.open(QIODevice::WriteOnly));
                QByteArray header = self.read(64);
                header[16] = 3; // a library
                CHECK(f.write(header) == 64);
                f.close();
                const auto choose = [&](const char* text) {
                    c->examineComponents();
                    CHECK(until([&] { return !c->examining(); }));
                    CHECK(until([&] { return list->topLevelItemCount() > 1; }));
                    QTimer::singleShot(50, [&, text] {
                        auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        CHECK(m);
                        bool found = false;
                        for (auto* a : m->actions()) if (a->menu()) for (auto* b : a->menu()->actions()) if (b->text() == text) { CHECK(!b->isChecked()); b->trigger(); found = true; }
                        CHECK(found);
                        m->close();
                    });
                    emit list->customContextMenuRequested(list->visualItemRect(list->topLevelItem(0)).center());
                    CHECK(until([&] { return !c->examining(); }));
                    return c->offers()[0].component;
                };
                const auto now = choose("Native, without Wine");
                CHECK(now.kind == components::Kind::Native && qt(now.path) == so && list->topLevelItem(0)->text(0).endsWith(" (Native)"));
                CHECK(choose("For Windows, with Wine").kind == components::Kind::Wine64 && !list->topLevelItem(0)->text(0).contains("Native"));
                CHECK(QFile::remove(so));
                c->examineComponents();
                CHECK(until([&] { return !c->examining(); }) && !c->offers()[0].component.both);
            }
            list->setCurrentItem(nullptr);
            CHECK(!removable());
            list->setCurrentItem(list->topLevelItem(0));
            CHECK(removable());
        }

        // A click on a cell that is wider than the list does not move the list sideways, not even later
        p.showPage("Components");
        const QString provides = list->topLevelItem(0)->text(1);
        list->topLevelItem(0)->setText(1, QString(400, 'x'));
        CHECK(until([&] { return list->horizontalScrollBar()->maximum() > 0; }));
        for (const int x : {0, 1}) {
            list->horizontalScrollBar()->setValue(x);
            const QPointF at(list->header()->sectionViewportPosition(1) + 20, list->visualItemRect(list->topLevelItem(0)).center().y());
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent e(type, at, list->viewport()->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
                QApplication::sendEvent(list->viewport(), &e);
            }
            until([] { return false; }, QApplication::doubleClickInterval() + 300);
            CHECK(list->currentItem() == list->topLevelItem(0) && list->currentColumn() == 1 && list->horizontalScrollBar()->value() == x);
        }
        list->topLevelItem(0)->setText(1, provides);
        list->setCurrentItem(nullptr);

        // Its files are music now, here with three tracks each
        QFile song(qt(path("long.fake")));
        CHECK(song.open(QIODevice::WriteOnly));
        song.close();
        c->addFiles({song.fileName(), wav("tone.wav", 60)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 4; }));
        c->playItem(c->active(), 1);
        CHECK(until([&] { return level(*c) == 0.25 * 32768; }) && c->track()->subsong() == 1);

        // The status bar names the decoder and the output, and leads to their settings
        auto *decoder = w.findChild<QToolButton*>("decoder"), *output = w.findChild<QToolButton*>("output");
        CHECK(until([&] { return decoder->isVisible() && decoder->text().startsWith("Fake") && output->isVisible() && output->text() == "silence | 44.1 kHz" && output->toolTip().contains("Not bit-perfect: "); }));
        int opened = 0;
        const auto examined = QObject::connect(c.get(), &Controller::componentsChanged, [&] { ++opened; });
        decoder->click();
        CHECK(until([&] { return opened >= 2 && !c->examining(); })); // its window closed with a change
        QObject::disconnect(examined);
        { // The track goes on with what its decoder is set to now
            bridge::setEnvironment("LUVAR_FAKE_LOUD", path("loud").c_str());
            const auto again = [&] { return c->console().filter("Opening the track again").size(); };
            const auto change = [&](bool loud) {
                if (loud) { QFile f(qt(path("loud"))); CHECK(f.open(QIODevice::WriteOnly)); } else QFile::remove(qt(path("loud")));
                opened = 0;
                const auto looked = QObject::connect(c.get(), &Controller::componentsChanged, [&] { ++opened; });
                c->openComponentSettings("foo_fake");
                CHECK(until([&] { return opened >= 2 && !c->examining(); }));
                QObject::disconnect(looked);
            };
            CHECK(again() == 1); // the window above, just now
            CHECK(until([&] { return level(*c) == 0.25 * 32768 && c->status().position > 0.3; }));
            const double at = c->status().position;
            change(true);
            CHECK(again() == 2 && c->state() == State::Playing && c->track()->subsong() == 1 && c->status().position >= at);
            CHECK(until([&] { return level(*c) == 0.5 * 32768; }));
            c->playOrPause();
            const double paused = c->status().position;
            change(false);
            CHECK(again() == 3 && c->state() == State::Paused && c->track()->subsong() == 1 && std::abs(c->status().position - paused) < 0.2);
            until([] { return false; }, 200);
            CHECK(c->state() == State::Paused);
            c->playOrPause();
            CHECK(until([&] { return level(*c) == 0.25 * 32768; }));
            c->playItem(c->active(), 3); // one of the player's own
            CHECK(until([&] { return c->status().position > 0; }));
            change(true);
            CHECK(again() == 3 && c->state() == State::Playing);
            change(false);
            bridge::setEnvironment("LUVAR_FAKE_LOUD", nullptr);
            c->playItem(c->active(), 1);
            CHECK(until([&] { return level(*c) == 0.25 * 32768; }));
        }
        output->click();
        auto* shown = w.findChildren<PreferencesDialog*>().back();
        const auto page = [&] { return shown->findChild<QTreeWidget*>()->currentItem()->text(0); };
        CHECK(shown != &p && page() == "Output");
        // Asked for again, the same window comes back, at the page wanted
        const auto windows = w.findChildren<PreferencesDialog*>().size();
        shown->showPage("Display");
        shown->showMinimized();
        output->click();
        CHECK(w.findChildren<PreferencesDialog*>().size() == windows && page() == "Output" && !shown->isMinimized() && shown->isVisible());
        shown->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(w.findChildren<PreferencesDialog*>().size() == windows - 1);
        output->click(); // and a new one once it was closed
        CHECK(w.findChildren<PreferencesDialog*>().size() == windows);
        w.findChildren<PreferencesDialog*>().back()->reject();

        // Its preferences. The fake worker reports a change, so new workers take over; the music goes on
        auto* settings = p.findChild<QPushButton*>("component_settings");
        CHECK(!settings->isEnabled());
        list->setCurrentItem(list->topLevelItem(0));
        CHECK(settings->isEnabled());
        int swapped = 0;
        const auto counting = QObject::connect(c.get(), &Controller::componentsChanged, [&] { ++swapped; });
        settings->click();
        CHECK(until([&] { return swapped >= 2 && !c->examining(); }) && settings->isEnabled() && c->messages().size() == 1);
        QObject::disconnect(counting);
        // While its window is open, the button brings it to the front, on which this one closes
        bridge::setEnvironment("LUVAR_FAKE_HOLD", "1");
        settings->click();
        QElapsedTimer waited;
        waited.start();
        CHECK(until([&] { return waited.elapsed() > 500; }) && c->openWindows() == 1);
        settings->click();
        CHECK(until([&] { return !c->openWindows(); }) && c->messages().size() == 1);
        // Its pages are in the tree where it puts them, and so are the libraries that can be shown
        auto* tree = p.findChild<QTreeWidget*>();
        const auto at = [&](const QString& where) -> QTreeWidgetItem* {
            QTreeWidgetItem* i = tree->invisibleRootItem();
            for (auto& name : where.split('/')) {
                QTreeWidgetItem* next = nullptr;
                for (int n = 0; n < i->childCount(); ++n) if (i->child(n)->text(0) == name) { CHECK(!next); next = i->child(n); }
                if (!(i = next)) return nullptr;
            }
            return i;
        };
        const auto pagesOpened = [] { QFile f(qt(path("pages"))); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
        CHECK(at("Tools/Fake/More") && at("Media Library/Fake") && at("Media Library/Library viewers") && at("Playback/Output"));
        CHECK(at("Advanced/Tools/Fake") && tree->indexOfTopLevelItem(at("Advanced")) == tree->topLevelItemCount() - 1);
        CHECK(at("Tools")->isExpanded() && !at("Tools/Fake")->isExpanded());
        bridge::setEnvironment("LUVAR_FAKE_PAGE", path("pages").c_str());
        tree->setCurrentItem(at("Tools"));
        CHECK(!p.findChild<QPushButton*>("open_page")->isVisible());
        // Such a page is inside our window, as pictures from a worker, which is told what is done there
        tree->setCurrentItem(at("Media Library/Fake"));
        auto* openPage = p.findChild<QPushButton*>("open_page");
        auto* view = p.findChild<PageView*>();
        const auto noted = [&](const char* what) { return pagesOpened().contains(what); };
        CHECK(openPage->isVisible() && !view->isVisible());
        CHECK(until([&] { return view->isVisible() && view->picture().pixel(50, 50) == 0xFF0000FF; }) && noted("show2 "));
        CHECK(view->width() >= 300 && view->height() >= 200); // it has all the room there is
        const auto button = [&](Qt::MouseButton b, QPointF where) {
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent e(type, where, view->mapToGlobal(where), b, type == QEvent::MouseButtonPress ? b : Qt::NoButton, {});
                QApplication::sendEvent(view, &e);
            }
        };
        const auto type = [&](int k, Qt::KeyboardModifiers held, const QString& text) { QKeyEvent e(QEvent::KeyPress, k, held, text); QApplication::sendEvent(view, &e); };
        button(Qt::LeftButton, {30, 40});
        CHECK(until([&] { return view->picture().pixel(32, 42) == 0xFFFF0000; }) && view->picture().pixel(29, 42) == 0xFF0000FF && noted("press30,40 "));
        type(Qt::Key_A, {}, "a");
        type(Qt::Key_Tab, {}, "\t");
        type(Qt::Key_C, Qt::ControlModifier, "\x03");
        QGuiApplication::clipboard()->setText("pasted");
        type(Qt::Key_V, Qt::ControlModifier, "\x16");
        CHECK(until([&] { return noted("texta key9+0 key67+8 textpasted "); }));
        button(Qt::RightButton, {30, 40});
        const auto menu = [&] { return view->findChild<QMenu*>("page_choices"); };
        CHECK(until([&] { return menu() && menu()->isVisible(); }) && menu()->actions().size() == 2 && menu()->actions()[0]->isChecked());
        menu()->setActiveAction(menu()->actions()[1]);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(menu(), &enter);
        CHECK(until([&] { return noted("choice1 ") && !menu(); }));
        button(Qt::RightButton, {30, 40});
        CHECK(until([&] { return menu() && menu()->isVisible(); }));
        menu()->close();
        CHECK(until([&] { return noted("choice-1 "); }) && pagesOpened().count("choice") == 2);
        const auto picture = [&](const char* name) { if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(p.grab().save(to + "/" + name + ".png")); };
        picture("component-page");
        CHECK(!pagesOpened().contains("dark"));
        CHECK(until([&] { return noted("screen32768,32768 "); })); // ours is the only one
        CHECK(!noted("away"));
        emit qApp->focusWindowChanged(nullptr); // as with another program in front, on which windows of components go behind it, too
        CHECK(until([&] { return noted("away32768,32768 "); }));
        p.activateWindow(); // the menu had it
        emit qApp->focusWindowChanged(QGuiApplication::focusWindow());
        CHECK(until([&] { return pagesOpened().count("screen32768,32768 ") > 1; }));
        applyLook({"dark", {}, {}}); // which its window follows at once
        CHECK(until([&] { return noted("dark2105376 "); })); // 0x202020
        applyLook({"", {}, {}});
        // Reset page is for the one shown, also if it is a component's
        CHECK(!noted("reset"));
        p.findChild<QPushButton*>("reset_page")->click();
        CHECK(until([&] { return noted("reset "); }));
        // Another page is in the same worker, and all are applied at once
        p.showPage("Tools\nFake\nMore"); // as the component asks for it
        CHECK(tree->currentItem() == at("Tools/Fake/More"));
        at("Tools/Fake")->setExpanded(false);
        p.showPage("Tools\nFake"); // with all that is below it to be seen
        CHECK(tree->currentItem() == at("Tools/Fake") && at("Tools/Fake")->isExpanded());
        p.showPage("Tools\nFake\nMore");
        CHECK(until([&] { return noted("show0 ") && !view->picture().isNull(); }));
        int applied = 0;
        const auto afterwards = QObject::connect(c.get(), &Controller::componentsChanged, [&] { ++applied; });
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        CHECK(until([&] { return applied >= 2 && !c->examining(); }) && noted("apply ")); // which makes the tree anew
        QObject::disconnect(afterwards);
        CHECK(tree->currentItem() == at("Tools/Fake/More") && view->isVisible());
        CHECK(at("Tools/Fake")->isExpanded());
        // It can also be opened in the component's own window, but not in both places
        QFile::remove(qt(path("pages")));
        openPage->click();
        CHECK(!view->isVisible() && p.findChild<QLabel*>("page_text")->text().contains("window of their own"));
        const auto inWindow = [&] { return pagesOpened().replace("show0 ", "").replace("screen32768,32768 ", ""); }; // the worker for the place may still have had the first to do
        CHECK(until([&] { return inWindow() == "0 "; }));
        until([] { return false; }, 100); // so that we know its worker, too
        c->openComponentSettings("foo_fake", 3); // the open window turns to it, on which the fake one closes
        CHECK(until([&] { return !c->openWindows() && view->isVisible(); }) && inWindow() == "0 3 " && c->messages().size() == 1);
        bridge::setEnvironment("LUVAR_FAKE_PAGE", nullptr);
        // One that fails says so, and can be tried again
        {
            const QByteArray worker = qgetenv("LUVAR_WORKER");
            bridge::setEnvironment("LUVAR_WORKER", QByteArray(worker).replace(" gain", " exit"));
            PreferencesDialog other(c.get(), &w);
            other.setAttribute(Qt::WA_DeleteOnClose, false);
            other.show();
            auto* pages = other.findChild<QTreeWidget*>();
            for (auto* i : pages->findItems("More", Qt::MatchExactly | Qt::MatchRecursive)) pages->setCurrentItem(i);
            auto *again = other.findChild<QPushButton*>("page_again"), *open = other.findChild<QPushButton*>("open_page");
            CHECK(until([&] { return again->isVisible(); }) && open->isVisible() && !other.findChild<PageView*>()->isVisible() && other.findChild<QLabel*>("page_text")->text().contains("cannot be shown here"));
            bridge::setEnvironment("LUVAR_WORKER", worker);
            again->click();
            CHECK(until([&] { return other.findChild<PageView*>()->isVisible(); }) && !again->isVisible());
            other.reject();
        }
        p.showPage("Library viewers");
        auto* viewers = p.findChild<QTreeWidget*>("library_viewers");
        auto *activate = p.findChild<QPushButton*>("activate"), *addFolder = p.findChild<QPushButton*>("add_folder");
        CHECK(viewers->topLevelItemCount() == 2 && viewers->currentItem()->text(0) == "Album List" && addFolder->isHidden());
        int wanted = 0;
        QObject::connect(&p, &PreferencesDialog::albumListWanted, &p, [&] { ++wanted; });
        activate->click();
        CHECK(wanted == 1);
        viewers->setCurrentItem(viewers->topLevelItem(1));
        CHECK(viewers->currentItem()->text(0) == "Fake library" && viewers->currentItem()->text(1) == "foo_fake" && !addFolder->isHidden());
        picture("library-viewers");
        auto* folders = p.findChild<QListWidget*>("folders");
        const int foldersBefore = folders->count();
        for (int i = 0; i < 2; ++i) { // the second time it is there
            p.showPage("Library viewers");
            addFolder->click();
            CHECK(tree->currentItem() == at("Media Library") && folders->count() == foldersBefore + 1 && folders->currentItem()->text() == "fake://server");
        }
        delete folders->currentItem(); // so nothing is applied
        p.showPage("Components");

        // Each component has its own
        QFile::copy(f.fileName(), qt(path("foo_other.dll")));
        c->installComponents({qt(path("foo_other.dll"))});
        CHECK(until([&] { return !c->examining() && c->offers().size() == 2; }));
        for (const int i : {0, 2}) { list->setCurrentItem(list->topLevelItem(i)); settings->click(); } // the first file has two rows
        waited.restart();
        CHECK(until([&] { return waited.elapsed() > 500; }) && c->openWindows() == 2);
        settings->click();
        CHECK(until([&] { return c->openWindows() == 1; }));
        list->setCurrentItem(list->topLevelItem(0));
        settings->click();
        CHECK(until([&] { return !c->openWindows(); }) && c->messages().size() == 1);
        bridge::setEnvironment("LUVAR_FAKE_HOLD", nullptr);
        c->removeComponent("foo_other");
        CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
        CHECK(c->state() == State::Playing && c->track()->subsong() == 1);
        c->playItem(c->active(), 2);
        CHECK(until([&] { return level(*c) == 0.25 * 32768 && c->track()->subsong() == 2; }));

        // A library that the component shows is in the menu. The fake one makes a playlist and plays its second
        // track, both with addresses that only the component knows; it leaves the third to our own decoder
        CHECK(list->topLevelItem(0)->toolTip(0).contains("Library viewer: Fake library"));
        QAction* viewer = nullptr;
        viewers->setCurrentItem(viewers->topLevelItem(1));
        for (auto* a : w.findChildren<QAction*>()) if (a->text() == "Fake library") viewer = a;
        CHECK(viewer);
        const auto listsBefore = c->lists().all().size();
        const uint64_t activeBefore = c->active();
        activate->click();
        CHECK(until([&] { return c->lists().all().size() == listsBefore + 1 && c->active() == c->lists().all().back().id && c->state() == State::Playing && c->track()->path == "fake://song?2"; }));
        const auto made = [&]() -> const core::Playlist& { return c->lists().all().back(); };
        CHECK(made().name == "From afar" && made().items.size() == 3 && made().items[0].track->length == 7 && *made().items[1].track->values("title").data() == "Two");
        CHECK(made().items[1].track->tags.pack().find("replaygain_track_gain") != std::string::npos);
        CHECK(until([&] { return level(*c) == 0.25 * 32768; }));
        // The window heard of all that, and then renames the playlist
        CHECK(until([&] { return made().name == "Told"; }) && c->openWindows() == 1);
        c->playItem(c->active(), 2);
        CHECK(until([&] { return level(*c) == 257 && decoder->text() == "FFmpeg"; }));
        // Comes to the front, on which the fake one closes. Before that, a track is dragged out of it, to the first of the playlist
        const auto letGo = [&](std::function<void()> then) {
            bool came = false;
            const auto once = QObject::connect(c.get(), &Controller::tracksDropped, c.get(), [&] { came = true; then(); });
            viewer->trigger();
            CHECK(until([&] { return came && !c->openWindows(); }));
            QObject::disconnect(once);
            until([] { return false; }, 400);
        };
        QFile now(qt(path("drop")));
        CHECK(now.open(QIODevice::WriteOnly));
        w.show();
        CHECK(until([&] { return w.playlist()->isVisible(); }));
        w.setAttribute(Qt::WA_UnderMouse, false);
        const auto comeIn = [&] {
            const QPoint at = w.playlist()->viewport()->mapTo(&w, w.playlist()->viewport()->rect().center());
            QEnterEvent e(at, at, w.mapToGlobal(at));
            QCoreApplication::sendEvent(&w, &e);
        };
        letGo(comeIn);
        const auto withDragged = [&] { return std::count_if(made().items.begin(), made().items.end(), [](auto& i) { return i.track->values("title").size() && i.track->values("title")[0] == "Dragged"; }); };
        CHECK(made().items.size() == 4 && withDragged() == 1 && c->messages().size() == 1);
        // Let go elsewhere, and the mouse comes here later
        viewer->trigger();
        CHECK(until([&] { return c->lists().all().size() == listsBefore + 2 && made().name == "Told"; }));
        w.setAttribute(Qt::WA_UnderMouse, false);
        letGo([] {});
        comeIn();
        until([] { return false; }, 100);
        CHECK(made().items.size() == 3);
        c->lists().remove(made().id);
        c->edited();
        w.setAttribute(Qt::WA_UnderMouse, false);
        QFile::remove(qt(path("drop")));
        // It opens anew if the settings of its component change
        viewer->trigger();
        CHECK(until([&] { return c->lists().all().size() == listsBefore + 2 && made().name == "Told"; }));
        list->setCurrentItem(list->topLevelItem(0));
        settings->click();
        CHECK(until([&] { return c->lists().all().size() == listsBefore + 3 && c->openWindows() == 1 && !c->examining(); }));
        for (QAction* a : w.findChildren<QAction*>()) if (a->text() == "Fake library") viewer = a; // the menu is made anew
        CHECK(until([&] { return made().name == "Told"; }));
        // An open library outlives a newer version of its component, but then only the new worker reports what is played
        c->installComponents({f.fileName()});
        CHECK(until([&] { return !c->examining(); }) && c->openWindows() == 1);
        until([] { return false; }, 500);
        QFile log(qt(path("heard")));
        CHECK(log.open(QIODevice::ReadOnly));
        log.readAll();
        c->playItem(c->active(), 0);
        until([] { return false; }, 700);
        const auto news = log.readAll();
        CHECK(news.count("fake://song?1|One|7|0") == 1 && news.count("fake://song?1|One|7|1") == 1);
        for (QAction* a : w.findChildren<QAction*>()) if (a->text() == "Fake library") viewer = a;
        viewer->trigger();
        CHECK(until([&] { return !c->openWindows(); }) && c->messages().size() == 1);
        while (c->lists().all().size() > listsBefore) c->lists().remove(made().id);
        c->edited();
        c->setActive(activeBefore);
        c->addFiles({"other://x"}, c->active(), SIZE_MAX); // no component knows this
        CHECK(until([&] { return c->messages().size() == 2; }) && c->messages()[1].contains("other://x") && count(*c) == 4);

        // It wants to know what is played, so a worker is told of each track once. After its settings changed
        // another one takes over, and is not to report the same track again
        const auto heard = [&] { QFile log(qt(path("heard"))); return log.open(QIODevice::ReadOnly) ? log.readAll().split('\n') : QList<QByteArray>{}; };
        CHECK(list->topLevelItem(0)->toolTip(0).contains("Is told what is played"));
        until([] { return false; }, 500); // it may still hear of what was played before
        const auto before = heard().size(); // with an empty line at the end
        c->playItem(c->active(), 3);
        CHECK(until([&] { return heard().size() == before + 1; }));
        QByteArray last = heard()[before - 1];
        CHECK(last.startsWith("Z:\\") && last.contains("tone.wav|") && last.endsWith("|60|0"));
        c->playItem(c->active(), 3); // again is another time
        CHECK(until([&] { return heard().size() == before + 2; }));
        c->seek(20);
        c->restartOutput();
        until([] { return false; }, 300);
        CHECK(heard().size() == before + 2);
        list->setCurrentItem(list->topLevelItem(0));
        settings->click();
        CHECK(until([&] { return heard().size() == before + 3; }));
        last = heard()[before + 1];
        CHECK(last.contains("tone.wav|") && last.endsWith("|60|1"));
        CHECK(until([&] { return !c->examining() && !c->openWindows(); }) && c->messages().size() == 2);

        // A folder that only the component knows is in the library like any other, and plays
        bridge::setEnvironment("LUVAR_FAKE_DOWN", path("down").c_str());
        const auto libraryFiles = [&] { return library::countFiles(*c->library().tracks()); };
        const auto filesBefore = libraryFiles();
        CHECK(p.findChild<QPushButton*>("network"));
        CHECK_THROWS(c->library().addFolder("http://host/x"), library::Error);
        c->library().addFolder("fake://shelf/");
        CHECK(c->library().folders()[0] == "fake://shelf");
        c->rescan({false, {"fake://shelf"}, {}});
        CHECK(until([&] { return libraryFiles() == filesBefore + 3 && !c->scanning(); }));
        const auto afar = [&] { for (auto& t : *c->library().tracks()) if (t.path == "fake://shelf/Artist/2.mp3") return t; return core::Track{}; };
        CHECK(afar().values("title") == std::vector<std::string>{"Song 2"} && afar().length == 7 && afar().values("replaygain_track_gain").size() == 1);
        const auto items = count(*c);
        c->addFiles({"fake://shelf/Artist/2.mp3"}, c->active(), SIZE_MAX);
        CHECK(until([&] { return count(*c) == items + 1; }));
        c->playItem(c->active(), items);
        CHECK(until([&] { return c->track() && c->track()->path == "fake://shelf/Artist/2.mp3" && c->state() == Controller::State::Playing; }));
        CHECK(until([&] { const auto h = heard(); return h.size() > 1 && h[h.size() - 2] == "fake://shelf/Artist/2.mp3|Song 2|7|0"; }));
        { // Its cover comes from the component too
            ArtworkPanel art(c.get());
            Covers covers(c.get());
            const core::TrackRef track = c->track();
            CHECK(until([&] { return art.image().size() == QSize(700, 600); }) || (art.image().width() > 0 && art.image().width() < 700));
            CHECK(until([&] { const auto* p = covers.get(track, {70, 70}); return p && p->size() == QSize(70, 60); }));
        }
        c->stop();
        { // Going on after a start: its component may not be connected yet, and the tracks after it are not to be tried instead
            const auto keep = [&](bool paused) {
                const auto& entry = c->lists().find(c->active())->items[items];
                const QJsonObject o{{"list", QString::number(c->active())}, {"index", double(items)}, {"path", QString(QByteArray::fromStdString(entry.track->path.str()).toBase64())}, {"subsong", 0}, {"start", 0}, {"position", 1.5}, {"paused", paused}};
                c->settings().setValue("save_playback_state", true);
                c->settings().setValue("resume", QJsonDocument(o).toJson(QJsonDocument::Compact));
                std::ofstream(path("early")) << "x";
                c->resume();
            };
            c->addFiles({"fake://shelf/Artist/3.mp3"}, c->active(), SIZE_MAX);
            CHECK(until([&] { return count(*c) == items + 2; }));
            const auto said = c->messages().size();
            keep(false);
            until([] { return false; }, 1500);
            CHECK(c->state() == State::Stopped);
            CHECK(c->lists().playing().index == items);
            CHECK(c->messages().size() == said);
            std::filesystem::remove(path("early"));
            CHECK(until([&] { return c->state() == State::Playing && c->status().position >= 1.5; }));
            CHECK(c->track()->path == "fake://shelf/Artist/2.mp3" && c->messages().size() == said);
            c->stop();
            keep(false);
            c->stop(); // while it waits
            std::filesystem::remove(path("early"));
            until([] { return false; }, 1200);
            CHECK(c->state() == State::Stopped);
            keep(false);
            c->playItem(c->active(), 3); // so does another track
            std::filesystem::remove(path("early"));
            until([] { return false; }, 1200);
            CHECK(c->state() == State::Playing && c->lists().playing().index == 3);
            c->stop();
            c->settings().setValue("save_playback_state", false);
            c->lists().erase(c->active(), {items + 1});
        }
        { std::ofstream(path("down")) << "x"; } // what is there stays while the server cannot be reached
        c->rescan();
        CHECK(until([&] { return !c->scanning() && !c->messages().isEmpty() && c->messages().last().contains("server is down"); }) && libraryFiles() == filesBefore + 3);
        c->library().removeFolder("fake://shelf");
        CHECK(libraryFiles() == filesBefore);
        c->showFolders();

        // Adding a DSP is heard while playing, and cancelling takes it out again
        c->playItem(c->active(), 3);
        CHECK(until([&] { return level(*c) == 257 && decoder->text() == "FFmpeg"; }));
        auto *active = p.findChild<QTreeWidget*>("active_dsps"), *available = p.findChild<QTreeWidget*>("available_dsps");
        const auto fake = [&] { const auto all = available->findItems("Fake", Qt::MatchStartsWith); CHECK(all.size() == 1); return all[0]; }; // the rows are made anew each time
        CHECK(available->topLevelItemCount() == int(components::builtIn().dsps.size()) + 1 && fake() && active->topLevelItemCount() == 0);
        emit available->itemClicked(fake(), 1);
        CHECK(active->topLevelItemCount() == 1 && until([&] { return level(*c) == 128.5 && !c->status().bitPerfect; }));
        p.reject();
        CHECK(c->dsps().empty() && until([&] { return level(*c) == 257; }));

        emit available->itemClicked(fake(), 1);
        emit available->itemClicked(fake(), 1);
        CHECK(until([&] { return level(*c) == 128.5; }));
        // (the fake worker halves once, whatever it holds)
        // Its window; the fake one closes after two blocks of audio
        c->seek(1);
        emit active->itemClicked(active->topLevelItem(1), 1);
        CHECK(until([&] { return c->dsps()[1].preset == bridge::Bytes(20, 42); }) && c->dsps()[0].preset != c->dsps()[1].preset);
        // Cancelling takes back what that window changed, too
        PreferencesDialog again(c.get(), &w);
        again.setAttribute(Qt::WA_DeleteOnClose, false);
        auto changed = c->dsps();
        const auto kept = changed[1].preset;
        changed[1].preset = {1};
        c->setDsps(changed);
        again.reject();
        CHECK(c->dsps()[1].preset == kept);
        c->stop();
    }
    auto c = open(); // after a restart, without asking the component again
    CHECK(!c->examining() && c->offers().size() == 1 && c->dsps().size() == 2 && c->dsps()[1].preset == bridge::Bytes(20, 42));
    c->playItem(c->active(), 3); // waits for the DSPs
    CHECK(c->state() == State::Stopped);
    CHECK(until([&] { return c->state() == State::Playing && level(*c) == 128.5; }));
    c->removeComponent("foo_fake");
    CHECK(c->offers().empty() && c->dsps().size() == 2 && c->dsps()[0].component.path.empty()); // back when it is installed again
    CHECK(until([&] { return level(*c) == 257; }));
}

// A rate that the file is not to have: converted once, straight from the source's, which here means not at all
static void convertedOnce() {
    const uint32_t rate = 48000, frames = rate;
    QByteArray b;
    const auto number = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i))); };
    b.append("RIFF"); number(36 + frames * 2, 4); b.append("WAVEfmt "); number(16, 4); number(1, 2); number(1, 2);
    number(rate, 4); number(rate * 2, 4); number(2, 2); number(16, 2); b.append("data"); number(frames * 2, 4);
    uint32_t noise = 1; // which a filter could not leave alone
    for (uint32_t i = 0; i < frames; ++i) { noise = noise * 1664525 + 1013904223; number(uint32_t(int32_t(noise) >> 18), 2); }
    QFile f(qt(path("noise.wav")));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
    f.close();
    const auto track = library::readTracks(path("noise.wav")).at(0);
    const auto samples = [](const std::string& file) { QFile in(qt(file)); CHECK(in.open(QIODevice::ReadOnly)); const QByteArray all = in.readAll(); return all.mid(all.indexOf("data") + 8); };
    const auto to = [&](const std::string& name, uint32_t dspRate, uint32_t fileRate, const std::vector<core::Track>& tracks) {
        components::Dsp d{components::builtIn().component, components::resampler().guid, components::resampler().name, true, {}};
        audio::ResamplerSettings r;
        r.rate = dspRate;
        d.preset = r.preset();
        components::Chain chain({d}, true);
        convert::Settings s;
        s.encoding.format = "wav";
        s.rate = fileRate;
        convert::convert(tracks, path(name), s, [](const audio::Track& t) { return audio::openNative(t); }, &chain);
        return samples(path(name));
    };
    const QByteArray source = samples(path("noise.wav"));
    CHECK(source.size() == qsizetype(frames * 2));
    const QByteArray once = to("once.wav", 96000, 48000, {track});
    CHECK(once.size() == source.size());
    int most = 0; // dither, as it went through a DSP; a filter would take off the top of the noise
    for (qsizetype k = 0; k < source.size(); k += 2) { int16_t x, y; std::memcpy(&x, source.data() + k, 2); std::memcpy(&y, once.data() + k, 2); most = std::max(most, std::abs(x - y)); }
    CHECK(most <= 2);
    const QByteArray twice = to("changed.wav", 96000, 0, {track}); // it does work where the file may have that rate
    CHECK(twice.size() == source.size() * 2);
    // Joined, with the DSP going on from one track to the next, and also where it has to begin anew
    for (const uint32_t rate : {0u, 48000u}) {
        const std::string name = "joined" + std::to_string(rate) + ".wav";
        to(name, 96000, rate, {track, track, track});
        const auto parts = library::readTracks(path(name));
        CHECK(parts.size() == 3 && parts[0].length + parts[1].length + parts[2].length == 3);
        for (int i = 0; i < 3; ++i) CHECK(std::abs(parts[size_t(i)].start() - i) < 0.03);
    }
}

// Tracks from a server that a component knows
// Several files at once, each with DSPs of its own
static void convertDsps() {
    struct Shared { std::atomic<int> made{0}, there{0}, making{0}, busy{0}, most{0}; std::atomic<bool> mixed{false}; } all;
    struct Echo : bridge::Processor { // adds half of what was a moment ago, so it matters whose sound it heard before
        Shared& all;
        double last = 0;
        std::atomic<bool> used{false};
        explicit Echo(Shared& s) : all(s) { ++all.made; ++all.there; }
        ~Echo() override { --all.there; }
        bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t) override {
            if (used.exchange(true)) all.mixed = true;
            const int now = ++all.busy;
            for (int most = all.most; now > most && !all.most.compare_exchange_weak(most, now);) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            bridge::ProcessResult r{0, in};
            for (auto& c : r.chunks) for (auto& s : c.samples) last = s = 0.5 * s + 0.5 * last;
            --all.busy;
            used = false;
            return r;
        }
        void reset() override { last = 0; }
    };
    std::vector<core::Track> tracks;
    for (int i = 0; i < 12; ++i) tracks.push_back(library::readTracks(std8(wav("d" + std::to_string(i) + ".wav", 1 + i % 3, 44100, true)))[0]);
    convert::Encoding e;
    e.format = "wav";
    convert::Settings s;
    s.encoding = e;
    const convert::Open native = [](const audio::Track& t) { return audio::openNative(t); };
    const auto go = [&](const char* folder, const convert::Dsps& dsps, size_t threads, const std::atomic<bool>* cancel = nullptr, std::vector<std::string>* errors = nullptr) {
        return convert::run(convert::plan(tracks, path(folder), "%filename%", e, false), s, native, dsps, threads, [&](const convert::Progress& p) { if (errors && !p.error.empty()) errors->push_back(p.error); }, cancel);
    };
    const auto bytes = [&](const char* folder, int i) { QFile f(qt(path(folder) + "/d" + std::to_string(i) + ".wav")); CHECK(f.open(QIODevice::ReadOnly)); return f.readAll(); };
    const auto same = [&](const char* a, const char* b) { for (int i = 0; i < 12; ++i) if (bytes(a, i) != bytes(b, i)) return false; return true; };
    convert::Dsps dsps;
    dsps.make = [&] {
        CHECK(++all.making == 1); // one after the other
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        --all.making;
        return std::make_unique<Echo>(all);
    };
    CHECK(go("plain", {}, 1) && go("single", dsps, 1) && all.made == 1 && all.most == 1 && !same("plain", "single"));
    CHECK(go("several", dsps, 4) && all.made > 2 && all.made <= 5 && all.most > 1 && !all.mixed && !all.there && same("single", "several"));
    all.made = 0;
    dsps.most = 2;
    CHECK(go("two", dsps, 0) && all.made <= 2 && same("single", "two"));

    // The first that cannot start ends it, a later one does not
    dsps.make = []() -> std::unique_ptr<bridge::Processor> { throw std::runtime_error("no such DSP"); };
    std::string said;
    try { go("none", dsps, 4); } catch (const std::exception& e) { said = e.what(); }
    CHECK(said == "no such DSP" && !QFile::exists(qt(path("none/d0.wav"))));
    std::atomic<int> asked{0};
    dsps.make = [&]() -> std::unique_ptr<bridge::Processor> { if (asked++) throw std::runtime_error("only one"); return std::make_unique<Echo>(all); };
    std::vector<std::string> errors;
    CHECK(go("alone", dsps, 4, nullptr, &errors) && errors.empty() && asked > 1 && same("single", "alone"));
    const std::atomic<bool> cancel{true};
    asked = 0;
    CHECK(!go("stopped", dsps, 4, &cancel) && !asked);

    // In the window, with DSPs of our own
    auto c = open();
    MainWindow w(c.get());
    QStringList files;
    for (auto& t : tracks) files.append(qt(t.path));
    c->addFiles(files, c->active(), 0);
    CHECK(until([&] { return count(*c) == 12 && !c->unread(); }));
    audio::EqualizerBands bands{};
    bands.gains[3] = 6;
    c->setDsps({{components::builtIn().component, components::equalizer().guid, components::equalizer().name, true, bands.preset()}});
    Tracks chosen;
    for (auto& i : c->lists().find(c->active())->items) chosen.push_back(i.track);
    auto* p = convertTracks(c.get(), chosen, {{"format", "wav"}, {"folder", qt(path("window"))}, {"pattern", "%filename%"}, {"dsps", true}}, &w);
    CHECK(p);
    p->setAttribute(Qt::WA_DeleteOnClose, false);
    CHECK(until([&] { return p->finished(); }) && p->problems().isEmpty() && !same("plain", "window"));
    delete p;
}

static void convertAfar() {
    QImage green(300, 300, QImage::Format_RGB32);
    green.fill(Qt::green);
    CHECK(green.save(qt(path("afar.png"))));
    bridge::setEnvironment("LUVAR_FAKE_COVER", path("afar.png").c_str());
    writeDll("foo_fake.dll");
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return c->offers().size() == 1 && !c->examining(); }));
    QFile f(wav("served.wav", 3, 44100, true));
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray all = f.readAll();
    FileServer one(all, all.size()), two(all, all.size()), cut(all, all.size() / 2);
    const auto track = [&](const FileServer& s, const char* title, const char* number) {
        core::Track t;
        t.path = "fake://elsewhere" + std8(QString(s.address).replace("file.wav", "Artist/1/file.wav"));
        t.length = 3;
        t.tags = core::Fields::List{{"title", title}, {"artist", "Afar"}, {"album", "Shelf"}, {"tracknumber", number}};
        return std::make_shared<const core::Track>(t);
    };
    const std::vector<core::TrackRef> both{track(one, "Song/1", "1"), track(two, "Song 2", "2")};
    const auto convertMenu = [&](const std::vector<core::TrackRef>& tracks) {
        QMenu m;
        addContextPart(&m, c.get(), tracks, "convert", &w);
        CHECK(m.actions().size() == 1);
        return m.actions()[0]->isEnabled();
    };
    core::Track radio;
    radio.path = "http://127.0.0.1:1/live";
    CHECK(convertMenu(both) && !convertMenu({both[0], std::make_shared<const core::Track>(radio)}));

    ConverterDialog d(c.get(), both, &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *beside = d.findChild<QCheckBox*>("beside"), *others = beside;
    CHECK(!beside->isEnabled() && d.findChild<QLineEdit*>("folder")->isEnabled());
    QJsonObject o = d.current();
    o["folder"] = qt(path("fetched"));
    o["pattern"] = ""; // it has no name of its own
    o["beside"] = true; // from a preset, which cannot be for these
    d.show(o);
    CHECK(d.findChild<QLineEdit*>("folder")->isEnabled());
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); }, 30000)); const QString s = p->problems(); delete p; return s; };
    const QString problems = finish(convertTracks(c.get(), both, d.current(), &w));
    CHECK(problems.isEmpty());
    const auto made = library::readTracks(path("fetched/01. Song-1.flac"))[0];
    CHECK(made.values("title") == std::vector<std::string>{"Song/1"} && made.values("album") == std::vector<std::string>{"Shelf"} && std::fabs(made.length - 3) < 0.01);
    CHECK(QFile::exists(qt(path("fetched/02. Song 2.flac"))) && one.asked().size() == 1);
    const auto pictures = library::readPictures(path("fetched/01. Song-1.flac"));
    CHECK(pictures.size() == 1 && pictures[0].front() && QImage::fromData(QByteArray::fromStdString(pictures[0].bytes)).pixelColor(9, 9) == QColor(Qt::green));
    // Its sound is that of the server's file
    const auto samples = [](const std::string& file) { auto s = audio::openNative({file}); std::vector<double> v; for (audio::Block b; s->read(b); b = {}) v.insert(v.end(), b.samples.begin(), b.samples.end()); return v; };
    CHECK(samples(path("fetched/01. Song-1.flac")) == samples(path("served.wav")));

    // Together with a file, which goes beside its original
    CHECK(QDir(g_dir->path()).mkpath("here"));
    const std::vector<core::TrackRef> mixed{std::make_shared<core::Track>(library::readTracks(std8(wav("here/own.wav", 1)))[0]), both[1]};
    ConverterDialog m(c.get(), mixed, &w);
    m.setAttribute(Qt::WA_DeleteOnClose, false);
    others = m.findChild<QCheckBox*>("beside");
    o["pattern"] = "sub/%title%";
    m.show(o);
    CHECK(others->isEnabled() && m.findChild<QLineEdit*>("folder")->isEnabled());
    CHECK(finish(convertTracks(c.get(), mixed, m.current(), &w)).isEmpty());
    CHECK(QFile::exists(qt(path("fetched/sub/Song 2.flac"))) && QDir(qt(path("here"))).entryList(QDir::Files).size() == 2);

    // A connection that breaks leaves no file, and cancelling does not wait for the server
    ProgressDialog* p = convertTracks(c.get(), {track(cut, "Cut", "3")}, o, &w);
    CHECK(p && until([&] { return !cut.asked().empty(); }));
    until([] { return false; }, 300);
    QElapsedTimer taken;
    taken.start();
    p->setAttribute(Qt::WA_DeleteOnClose, false);
    p->findChild<QPushButton*>("cancel")->click();
    CHECK(until([&] { return p->finished(); }) && taken.elapsed() < 3000 && !QFile::exists(qt(path("fetched/sub/Cut.flac"))));
    delete p;
    CHECK(QDir(qt(path("fetched/sub"))).entryList(QDir::Files | QDir::Hidden).size() == 1);
    CHECK_THROWS(convert::plan({*both[0]}, "", "%title%", {}, false), audio::Error);

    // Copying them saves what the server has. What is there stays on it
    {
        QMenu files;
        addFileActions(&files, c.get(), both, &w);
        std::map<QString, bool> can;
        for (auto* a : files.actions()) can[a->text()] = a->isEnabled();
        CHECK(can.at("Copy to...") && !can.at("Move to...") && !can.at("Rename to..."));
        const auto allowed = [&](const std::vector<core::TrackRef>& tracks) { QMenu m; addContextPart(&m, c.get(), tracks, "files", &w); return m.actions().at(0)->isEnabled(); };
        CHECK(allowed(both) && allowed(mixed) && !allowed({std::make_shared<const core::Track>(radio)}));
    }
    const auto read = [](const std::string& file) { QFile in(qt(file)); CHECK(in.open(QIODevice::ReadOnly)); return in.readAll(); };
    const auto names = [](const std::string& folder) { return QDir(qt(folder)).entryList(QDir::Files | QDir::Hidden, QDir::Name); };
    const auto copy = [&](const std::vector<core::TrackRef>& tracks, const char* to, bool flat) {
        FileOperationsDialog f(c.get(), tracks, FileOperationsDialog::Kind::Copy, &w);
        f.setAttribute(Qt::WA_DeleteOnClose, false);
        f.show(QJsonObject{{"folder", qt(path(to))}, {"pattern", "%album%/%title%"}, {"flat", flat}});
        CHECK(f.findChild<QTreeWidget*>("preview")->topLevelItem(0)->text(1).startsWith("From the server: "));
        return f.start();
    };
    CHECK(finish(copy(both, "saved", false)).isEmpty());
    const auto isCover = [&](const std::string& file) { const QByteArray b = read(file); const QColor k = QImage::fromData(b).pixelColor(9, 9); return b.startsWith("\xFF\xD8\xFF") && k.green() > 240 && k.red() < 15 && k.blue() < 15; };
    CHECK(names(path("saved/Shelf")) == QStringList({"Song 2.wav", "Song-1.wav", "cover.jpg"}) && isCover(path("saved/Shelf/cover.jpg")) && read(path("saved/Shelf/Song-1.wav")) == all && read(path("saved/Shelf/Song 2.wav")) == all);
    CHECK(finish(copy({both[1], mixed[0]}, "flat", true)).isEmpty());
    CHECK(names(path("flat")) == QStringList({"2. Song 2.wav", "own.wav"}) || names(path("flat")) == QStringList({"02. Song 2.wav", "own.wav"}));
    { QFile mine(qt(path("saved/Shelf/cover.jpg"))); CHECK(mine.open(QIODevice::WriteOnly | QIODevice::Truncate) && mine.write("mine") == 4); }
    CHECK(!copy(both, "saved", false) && names(path("saved/Shelf")).size() == 3 && read(path("saved/Shelf/cover.jpg")) == "mine" && read(path("saved/Shelf/Song-1.wav")) == all); // a conflict, though the kind of file is not known yet
    // The destination itself: only if it has no other music. Tracks of several albums have no cover in common
    CHECK(!copy({both[1]}, "flat", true) && finish(copy({both[0]}, "flat", true)).isEmpty() && names(path("flat")).size() == 3);
    core::Track other = *both[0];
    other.tags = core::Fields::List{{"title", "Else"}, {"album", "Another"}, {"tracknumber", "9"}};
    CHECK(finish(copy({std::make_shared<const core::Track>(other), both[1]}, "several", true)).isEmpty() && names(path("several")).size() == 2);

    // Cancelled while the server is silent
    FileServer silent(all, all.size() / 2);
    ProgressDialog* stopped = copy({track(silent, "Silent", "4")}, "stopped", true);
    CHECK(stopped && until([&] { return !silent.asked().empty(); }));
    until([] { return false; }, 300);
    CHECK(names(path("stopped")).size() == 1); // so far under another name
    taken.start();
    stopped->setAttribute(Qt::WA_DeleteOnClose, false);
    stopped->findChild<QPushButton*>("cancel")->click();
    CHECK(until([&] { return stopped->finished(); }) && taken.elapsed() < 3000 && stopped->problems().isEmpty() && names(path("stopped")).isEmpty());
    delete stopped;

    // A connection that is lost goes on where it was
    audio::Network quick;
    quick.patience = 1;
    audio::setNetwork(quick);
    FileServer lost(all, all.size() / 2);
    CHECK(finish(copy({track(lost, "Lost", "5")}, "lost", true)).isEmpty());
    CHECK(names(path("lost")).size() == 2 && names(path("lost"))[1] == "cover.jpg" && read(path("lost") + "/" + std8(names(path("lost"))[0])) == all && lost.asked().size() > 1 && lost.asked().back() > 0);

    // A server that says what is wrong instead of sending the file
    const QByteArray error = "<?xml version=\"1.0\"?><subsonic-response status=\"failed\"/>";
    FileServer refusing(error, error.size());
    CHECK(finish(copy({track(refusing, "Refused", "6")}, "refused", true)).contains("the server sent no audio") && names(path("refused")).isEmpty());
    audio::setNetwork({});
}

// Changes of music files, taken back
static void undoFilesTest() {
    CHECK(QDir(g_dir->path()).mkpath("lib"));
    const auto a = path("lib/a.wav"), b = path("lib/b.wav");
    for (auto* n : {"lib/a.wav", "lib/b.wav"}) wav(n, 1);
    library::writeTags(a, {{"title", {"One"}}, {"artist", {"X", "Y"}}, {"tracknumber", {"3"}}, {"totaltracks", {"12"}}});
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({qt(a), qt(b)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    const auto tracks = [&] { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(c->active())->items) t.push_back(i.track); return t; };
    const auto copies = [&] { std::vector<core::Track> t; for (auto& i : tracks()) t.push_back(*i); return t; };
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };
    const auto undo = [&] { return finish(undoFiles(c.get(), true, &w)); };
    const auto redo = [&] { return finish(undoFiles(c.get(), false, &w)); };
    const auto next = [&](bool back) { const auto e = c->fileHistory().next(back); return e ? QString("%1 %2").arg(e->what).arg(e->files) : QString(); };
    auto *undoing = action(w, "Library", "Undo file changes..."), *redoing = action(w, "Library", "Redo file changes...");
    CHECK(undoing && redoing && !undoing->isEnabled() && !redoing->isEnabled() && !undoFiles(c.get(), true, &w));

    // Tags: exactly what was there, in the file and in the playlist
    const auto wasA = library::readTags(a), wasB = library::readTags(b);
    c->writeTags(copies(), {{"title", {"New"}}, {"artist", {}}, {"tracknumber", {"4"}}, {"mood", {"Calm; \xc3\xa9"}}});
    CHECK(until([&] { return next(true) == "Edit tags 2" && undoing->isEnabled(); }));
    CHECK(until([&] { return tracks()[0]->values("title") == std::vector<std::string>{"New"}; }));
    const auto isA = library::readTags(a), isB = library::readTags(b);
    CHECK(isA != wasA && isB != wasB);
    CHECK(undo().isEmpty() && library::readTags(a) == wasA && library::readTags(b) == wasB && tracks()[0]->values("artist").size() == 2);
    CHECK(until([&] { return !undoing->isEnabled() && redoing->isEnabled(); }));
    CHECK(redo().isEmpty() && library::readTags(a) == isA && library::readTags(b) == isB && next(true) == "Edit tags 2" && next(false).isEmpty());

    // A file that was changed since stays; the others go back
    library::writeTags(a, {{"title", {"Mine"}}});
    CHECK(undo().contains("changed since") && library::readTags(b) == wasB && library::readTracks(a)[0].values("title") == std::vector<std::string>{"Mine"});
    // Nothing could be done: it can be tried again, or forgotten
    QFile::rename(qt(b), qt(b + ".away"));
    CHECK(!redo().isEmpty() && next(false) == "Edit tags 2");
    QFile::rename(qt(b + ".away"), qt(b));
    CHECK(redo().contains("changed since") && library::readTags(b) == isB);
    askUndoFiles(c.get(), true, &w);
    auto* ask = w.findChild<QMessageBox*>("undo_files");
    CHECK(ask && ask->text().contains("\"Edit tags\" of 2 files"));
    for (auto* button : ask->buttons()) if (button->text().remove('&') == "Forget it") { button->click(); break; }
    CHECK(next(true).isEmpty() && next(false).isEmpty() && library::readTags(b) == isB);
    until([] { return false; }, 50);

    // A change that changes nothing is no step
    c->writeTags(copies(), {{"title", {}}, {"nothing", {}}});
    CHECK(until([&] { return next(true) == "Edit tags 2"; }));
    c->writeTags(copies(), {{"nothing", {}}});
    until([] { return false; }, 300);
    CHECK(next(true) == "Edit tags 2" && undo().isEmpty() && next(true).isEmpty());

    // Moves, with folders; and after a restart
    FileOperationsDialog m(c.get(), tracks(), FileOperationsDialog::Kind::Move, &w);
    m.setAttribute(Qt::WA_DeleteOnClose, false);
    m.show({{"folder", qt(path("other"))}, {"pattern", "new/%filename%"}});
    CHECK(finish(m.start()).isEmpty() && QFile::exists(qt(path("other/new/a.wav"))) && !QFile::exists(qt(path("lib"))));
    CHECK(next(true) == "Move files 2" && next(false).isEmpty()); // which took the place of the redo
    CHECK(undo().isEmpty() && QFile::exists(qt(a)) && QFile::exists(qt(b)) && !QFile::exists(qt(path("other"))) && tracks()[0]->path == a);
    CHECK(redo().isEmpty() && tracks()[1]->path == path("other/new/b.wav"));
    CHECK(QDir().mkpath(qt(path("lib"))) && QFile::copy(qt(path("other/new/a.wav")), qt(a))); // something else is there now
    CHECK(undo().contains("already exists") && QFile::exists(qt(path("other/new/a.wav"))) && QFile::exists(qt(b)));
    CHECK(redo().contains("already exists") && QFile::exists(qt(path("other/new/b.wav")))); // a, which never went back
    CHECK(next(true) == "Move files 2");
    {
        FileHistory again(path("undo"));
        CHECK(again.next(true) && again.next(true)->what == "Move files" && again.read(*again.next(true)).moved.size() == 2);
        // Stopped in the middle of a step
        const auto e = again.next(true)->path;
        CHECK(QFile::copy(e, qt(path("undo/77.open"))));
        QFile f(qt(path("undo/77.open")));
        CHECK(f.open(QIODevice::Append) && f.write("{\"path\":\"/ha") > 0);
        f.close();
        FileHistory third(path("undo"));
        CHECK(third.next(true)->number == 77 && third.next(true)->files == 2 && third.read(*third.next(true)).moved.size() == 2);
        third.forget(*third.next(true));
        // Only so many, whatever bytes a name has
        const std::string odd = path("lib/\xff\xe9.wav");
        for (int i = 0; i < FileHistory::kSteps + 5; ++i) third.begin(QString::number(i))->moved({{odd, "/x"}});
        CHECK(QDir(qt(path("undo"))).entryList(QDir::Files).size() == FileHistory::kSteps && third.next(true)->what == "24" && third.read(*third.next(true)).moved.begin()->first == odd);
        const auto open = third.begin("busy");
        CHECK(!third.next(true) && !third.next(false));
    }
}

// What a right-click on tracks offers, and the page that chooses it
static void contextMenu() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("b.wav", 1), wav("a.wav", 1), wav("c.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
    auto* view = w.playlist();
    const auto select = [&](std::vector<int> rows) { view->clearSelection(); for (int r : rows) view->selectionModel()->select(view->model()->index(r, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows); };
    const auto names = [&](QMenu& m) { QStringList out; for (auto* a : m.actions()) if (a->isVisible()) out.append((a->isSeparator() ? "-" : a->text()) + (a->isEnabled() || a->isSeparator() ? "" : " (off)")); return out; };
    const auto entries = [&](bool all = false) { QMenu m; view->fillMenu(&m, all); return names(m); };
    const auto run = [&](const QString& name) { QMenu m; view->fillMenu(&m, true); for (auto* a : m.actions()) if (a->text() == name) { CHECK(a->isEnabled()); a->trigger(); return; } CHECK(!"there"); };
    const auto titles = [&] { QString out; for (auto& i : c->lists().find(c->active())->items) out += QFileInfo(qt(i.track->path)).baseName(); return out; };
    const auto press = [&](int key) { QKeyEvent e(QEvent::KeyPress, key, Qt::ControlModifier); QApplication::sendEvent(view, &e); };
    QApplication::clipboard()->clear();

    select({0});
    CHECK(entries() == QStringList({"Play", "-", "Remove", "Crop", "Sort (off)", "-", "Cut", "Copy", "Paste (off)", "-", "Add to playback queue", "Open containing folder", "Tagging (off)", "File Operations", "Convert", "Utilities", "ReplayGain", "Playback Statistics", "-", "Properties"}) ||
          entries() == QStringList({"Play", "-", "Remove", "Crop", "Sort (off)", "-", "Cut", "Copy", "Paste (off)", "-", "Add to playback queue", "Open containing folder", "Tagging", "File Operations", "Convert", "Utilities", "ReplayGain", "Playback Statistics", "-", "Properties"}));
    CHECK(entries(true).contains("Copy names") && entries(true).contains("Send to new playlist"));
    {
        QMenu m;
        view->fillMenu(&m, false);
        CHECK(m.defaultAction() && m.defaultAction()->text() == "Play");
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { m.ensurePolished(); m.adjustSize(); m.grab().save(shot + "-menu.png"); }
    }

    // The queue
    select({0, 2});
    run("Add to playback queue");
    CHECK(c->lists().queue().size() == 2);
    select({1});
    CHECK(!entries().contains("Remove from playback queue") && entries().contains("Clear playback queue"));
    select({2});
    run("Remove from playback queue");
    CHECK(c->lists().queue().size() == 1 && c->lists().queue()[0].track->path == path("b.wav"));
    run("Clear playback queue");
    CHECK(c->lists().queue().empty());

    // Cut, copy and paste, by key and in another playlist
    const uint64_t first = c->active(), other = c->lists().create("Other");
    c->edited();
    select({0, 1});
    press(Qt::Key_C);
    CHECK(QApplication::clipboard()->mimeData()->urls().size() == 2 && entries().contains("Paste"));
    select({2});
    press(Qt::Key_V);
    CHECK(titles() == "bacba");
    select({0});
    press(Qt::Key_X);
    CHECK(titles() == "acba");
    c->setActive(other);
    press(Qt::Key_V);
    press(Qt::Key_V);
    CHECK(titles() == "bb");
    auto* files = new QMimeData; // from a file manager
    files->setUrls({QUrl::fromLocalFile(qt(path("c.wav")))});
    QApplication::clipboard()->setMimeData(files);
    run("Paste");
    CHECK(until([&] { return titles() == "bbc"; }));
    QApplication::clipboard()->setText("words");
    CHECK(!view->canPaste());
    c->setActive(first);

    // Sorting only what is selected
    select({0, 1, 2});
    QTimer::singleShot(100, [&] { auto* d = w.findChild<QInputDialog*>(); CHECK(d); d->setTextValue("%filename%"); d->accept(); });
    {
        QMenu m;
        view->fillMenu(&m, false);
        for (auto* a : m.actions()) if (a->text() == "Sort") a->menu()->actions()[0]->trigger();
    }
    CHECK(titles() == "abca");
    action(w, "Edit", "Sort")->menu()->actions()[2]->trigger(); // all, though three are selected
    CHECK(titles() == "acba");
    CHECK(c->lists().undo(first));
    c->edited();

    // The page
    {
        PreferencesDialog p(c.get(), &w);
        p.showPage("Context Menu");
        p.show();
        auto* tree = p.findChild<QTreeWidget*>("context_menu");
        const auto item = [&](const char* name) { const auto found = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive); CHECK(found.size() == 1); return found[0]; };
        const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
        CHECK(tree->isVisible() && item("Play")->checkState(0) == Qt::Checked && item("Copy names")->checkState(0) == Qt::Unchecked && item("ReplayGain")->checkState(0) == Qt::Checked);
        item("Play")->setCheckState(0, Qt::Unchecked);
        item("Copy names")->setCheckState(0, Qt::Checked);
        item("ReplayGain")->setCheckState(0, Qt::Unchecked); // with all its parts
        item("Move to...")->setCheckState(0, Qt::Unchecked);
        CHECK(item("File Operations")->checkState(0) == Qt::PartiallyChecked && entries().contains("Play"));
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { tree->expandAll(); p.grab().save(shot + "-page.png"); }
        apply();
        CHECK(!entries().contains("Play") && entries().contains("Copy names") && !entries().contains("ReplayGain") && entries(true).contains("Play") && entries(true).contains("ReplayGain"));
        QMenu m;
        view->fillMenu(&m, false);
        for (auto* a : m.actions()) if (a->text() == "File Operations") CHECK(names(*a->menu()).contains("Copy to...") && !names(*a->menu()).contains("Move to..."));
        // The playing track in the notification area
        c->playItem(c->active(), 0);
        CHECK(until([&] { return c->state() == State::Playing && w.tray()->menu()->actions().at(2)->isVisible(); }));
        emit w.tray()->menu()->aboutToShow();
        const auto now = names(*w.tray()->menu()->actions().at(2)->menu());
        CHECK(!now.contains("Play") && now.contains("Copy names") && !now.contains("ReplayGain") && now.contains("Properties"));
        c->stop();
        p.findChild<QPushButton*>("reset_page")->click();
        CHECK(item("Play")->checkState(0) == Qt::Checked && item("ReplayGain")->checkState(0) == Qt::Checked && item("Copy names")->checkState(0) == Qt::Unchecked);
        apply();
        CHECK(!c->settings().contains("context_menu") && entries().contains("ReplayGain"));
    }
}

namespace {
void mouse(QWidget* w, QEvent::Type type, Qt::MouseButton button, QPoint at) { QMouseEvent e(type, at, w->mapToGlobal(at), button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, {}); QApplication::sendEvent(w, &e); }
void click(QWidget* w, Qt::MouseButton button, QPoint at) { mouse(w, QEvent::MouseButtonPress, button, at); mouse(w, QEvent::MouseButtonRelease, button, at); }
void doubleClick(QWidget* w, QPoint at) { click(w, Qt::LeftButton, at); mouse(w, QEvent::MouseButtonDblClick, Qt::LeftButton, at); mouse(w, QEvent::MouseButtonRelease, Qt::LeftButton, at); }
void enter(QWidget* w) { for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) { QKeyEvent e(type, Qt::Key_Return, {}, "\r"); QApplication::sendEvent(w, &e); } }
} // namespace

// Workers that run
static std::set<int> workers() {
    std::set<int> out;
    for (auto& e : std::filesystem::directory_iterator("/proc")) {
        std::ifstream f(e.path() / "stat");
        std::string pid, name, state, parent;
        if (f >> pid >> name >> state >> parent && parent == std::to_string(getpid()) && name == "(fake-worker)" && state != "Z") out.insert(std::stoi(pid));
    }
    return out;
}

// Visualisations of components: in the layout, in windows of ours, and in one of the component
// What components do with tracks, from their menu
// Many tracks that a component puts into a playlist do not stay beside the same ones of the library
static void inserted() {
    bridge::setEnvironment("LUVAR_FAKE_MANY", "1500");
    writeDll("foo_fake.dll");
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    c->library().addFolder("fake://shelf");
    c->rescan({false, {"fake://shelf"}, {}});
    CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == 1500; }));
    c->openViewer("foo_fake", "Fake library");
    const auto list = [&]() -> const core::Playlist& { return *c->lists().find(c->active()); };
    CHECK(until([&] { return list().name == "From afar" && list().items.size() == 1500; }));
    const auto shared = [&](const std::vector<core::Item>& items) {
        const auto all = c->library().tracks();
        return items.size() == 1500 && std::all_of(items.begin(), items.end(), [&](auto& i) { return i.track.get() >= all->data() && i.track.get() < all->data() + all->size(); });
    };
    CHECK(until([&] { return shared(list().items); }));
    CHECK(shared(w.playlist()->model()->items())); // nor does what is shown hold on to them
    CHECK(list().items[7].track->has("title") && list().items[7].track->path.str().find("100000007") != std::string::npos);
    bridge::setEnvironment("LUVAR_FAKE_MANY", nullptr);
}

// What components have in the menus of the window
static void componentMenus() {
    writeDll("foo_fake.dll");
    bridge::setEnvironment("LUVAR_FAKE_PAGE", path("heard").c_str());
    const auto menu = [](MainWindow& w, const QString& name) { for (auto* a : w.findChild<QMenuBar*>()->actions()) if (a->text().remove('&') == name) return a->menu(); return static_cast<QMenu*>(nullptr); };
    const auto find = [](const QMenu* m, const QString& name) -> QAction* { for (auto* x : m->actions()) if (x->text() == name && x->isVisible()) return x; return nullptr; };
    const auto place = [](const QMenu* m, const QAction* a) { return m->actions().indexOf(const_cast<QAction*>(a)); };
    const QString keyed = "Playback / Fake tools / Fake switch", hidden = "Library / Fake for keys";
    const auto key = [](MainWindow& w, const QString& name) { for (auto& i : commands(&w)) if (i.name == name) return i.action->shortcut().toString(QKeySequence::PortableText); return QString("none"); };
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        QStringList messages;
        QObject::connect(c.get(), &Controller::message, [&](const QString& m) { messages.append(m); });
        CHECK(!find(menu(w, "Playback"), "Fake tools") && key(w, keyed) == "none");
        c->installComponents({qt(path("foo_fake.dll"))});
        CHECK(until([&] { return !c->examining() && !c->offers().empty() && c->offers()[0].main.size() == 4; }));
        const auto toggle = [&] { const auto* m = find(menu(w, "Playback"), "Fake tools"); CHECK(m && m->menu()->actions().size() == 1); return m->menu()->actions()[0]; };
        CHECK(toggle()->text() == "Switch it on" && !toggle()->isCheckable() && toggle()->statusTip() == "Turns it on and off.");
        const auto* file = menu(w, "File");
        const auto* save = find(file, "Save && close");
        CHECK(save && place(file, save) < place(file, find(file, "&Preferences")) && place(file, save) > place(file, find(file, "&Save playlist...")));
        CHECK(file->actions()[place(file, save) - 1]->isSeparator() && file->actions()[place(file, save) + 1]->isSeparator());
        CHECK(!find(menu(w, "Library"), "Fake for keys") && key(w, hidden).isEmpty()); // not in the menu, but it can have a key
        int windows = 0;
        for (auto* a : menu(w, "View")->actions()) windows += a->text() == "Fake window";
        for (auto* a : find(menu(w, "View"), "&Visualizations")->menu()->actions()) windows += a->text() == "Fake window";
        CHECK(windows == 1); // not once more as a command
        auto* const before = toggle();
        before->trigger();
        CHECK(until([&] { return toggle()->text() == "Switch it off"; }) && toggle()->isChecked() && toggle() == before);
        toggle()->trigger(); // the same worker
        CHECK(until([&] { return toggle()->text() == "Switch it on"; }) && !toggle()->isChecked());
        toggle()->trigger();
        CHECK(until([&] { return toggle()->text() == "Switch it off"; }));
        const_cast<QAction*>(save)->trigger();
        CHECK(until([&] { return messages.contains("Save & close: not now"); }));
        CHECK(!carryOut(readRequest({"--command", "playback/fake tools/fake switch"}), c.get(), &w).failed && until([&] { return toggle()->text() == "Switch it on"; }));
        toggle()->trigger();
        CHECK(until([&] { return toggle()->text() == "Switch it off" && !c->commandsRunning(); }));
        // One asks what is in the library, and hears what changes
        const QString music = qt(path("music"));
        CHECK(QDir().mkpath(music));
        const auto into = [&](const char* name) { CHECK(QFile::copy(wav(name, 1), music + "/" + name)); };
        const auto heard = [&](const QString& what) { return until([&] { QFile f(qt(path("heard"))); return f.open(QIODevice::ReadOnly) && QString::fromUtf8(f.readAll()).contains(what); }); };
        into("one.wav"); into("two.wav");
        c->library().addFolder(std8(music));
        c->rescan();
        CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == 2; }));
        CHECK(!carryOut(readRequest({"--command", hidden}), c.get(), &w).failed && heard("library2-0"));
        CHECK(until([&] { return QGuiApplication::clipboard()->text() == "copied by a component"; }));
        into("three.wav");
        CHECK(QFile::remove(music + "/one.wav"));
        c->rescan();
        CHECK(heard("library1-1"));
        // Keys
        ShortcutsPage page(c.get(), &w, nullptr);
        page.assign(keyed, QKeySequence("Ctrl+Alt+F"));
        page.assign(hidden, QKeySequence("Ctrl+Alt+K"));
        page.apply();
        CHECK(key(w, keyed) == "Ctrl+Alt+F" && key(w, hidden) == "Ctrl+Alt+K");
        // They outlast that it is away for a while, also if others are changed meanwhile
        c->removeComponent("foo_fake");
        CHECK(until([&] { return !c->examining() && c->offers().empty(); }));
        CHECK(!find(menu(w, "Playback"), "Fake tools") && !find(file, "Save && close") && key(w, keyed) == "none");
        ShortcutsPage other(c.get(), &w, nullptr);
        other.assign("Library / Search", QKeySequence("Ctrl+Alt+S"));
        other.apply();
        c->installComponents({qt(path("foo_fake.dll"))});
        CHECK(until([&] { return !c->examining() && !c->offers().empty() && c->offers()[0].main.size() == 4; }));
        CHECK(key(w, keyed) == "Ctrl+Alt+F" && key(w, "Library / Search") == "Ctrl+Alt+S");
        toggle()->trigger();
        CHECK(until([&] { return toggle()->text() == "Switch it off" && !c->commandsRunning(); }));
    }
    auto c = open(); // it is not asked again, and knows how they were
    MainWindow w(c.get());
    CHECK(!c->examining() && find(menu(w, "Playback"), "Fake tools")->menu()->actions()[0]->text() == "Switch it off" && key(w, keyed) == "Ctrl+Alt+F");
    bridge::setEnvironment("LUVAR_FAKE_PAGE", nullptr);
}

static void componentCommands() {
    writeDll("foo_fake.dll");
    const std::string a = std8(wav("a.wav", 1)), b = std8(wav("b.wav", 2));
    library::writeTags(a, {{"title", {"One"}}, {"comment", {"Gone"}}});
    const auto wasA = library::readTags(a);
    const auto find = [](const QMenu& m, const QString& name) -> QAction* { for (auto* x : m.actions()) if (x->text() == name) return x; return nullptr; };
    const auto run = [&](TrackView* view, const char* name) {
        QMenu m;
        view->fillMenu(&m, false);
        CHECK(find(m, "Fake tools"));
        QAction* x = find(*find(m, "Fake tools")->menu(), name);
        CHECK(x && x->isEnabled());
        x->trigger();
    };
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        QStringList messages;
        QObject::connect(c.get(), &Controller::message, [&](const QString& m) { messages.append(m); });
        c->addFiles({qt(a), qt(b)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
        auto* view = w.playlist();
        view->selectAll();
        { QMenu m; view->fillMenu(&m, false); CHECK(!find(m, "Fake tools")); }
        bridge::setEnvironment("LUVAR_FAKE_PAGE", path("answers").c_str());
        c->installComponents({qt(path("foo_fake.dll"))});
        CHECK(until([&] { return !c->offers().empty() && c->offers()[0].commands.size() == 4; }));
        {
            QMenu m, all;
            view->fillMenu(&m, false);
            view->fillMenu(&all, true);
            const auto* tools = find(m, "Fake tools")->menu();
            CHECK(find(*tools, "Measure && write")->toolTip() == "Writes down how long tracks are." && find(*find(*tools, "More")->menu(), "Crash"));
            CHECK(!find(*find(m, "Tagging")->menu(), "Seldom used") && find(*find(all, "Tagging")->menu(), "Seldom used")); // in the menu that is there
            int tagging = 0;
            for (auto* x : all.actions()) tagging += x->text() == "Tagging";
            CHECK(tagging == 1);
        }
        const auto values = [&](size_t row, const char* tag) { return c->lists().find(c->active())->items[row].track->values(tag); };
        const auto before = workers().size();
        // A menu that the component makes for the tracks: filled once its worker has started, or at once if one runs
        for (int round = 0; round < 2; ++round) {
            QMenu m;
            view->fillMenu(&m, false);
            auto* pick = find(*find(m, "Fake tools")->menu(), "Pick")->menu();
            CHECK(pick->actions().size() == 1 && !pick->actions()[0]->isEnabled());
            pick->popup({});
            if (!round) CHECK(pick->actions().size() == 1 && pick->actions()[0]->text() == "Loading...");
            else CHECK(pick->actions().size() == 4);
            CHECK(until([&] { return pick->actions().size() == 4; }) && !find(*pick, "Loading...") && pick->sizeHint() == pick->size());
            auto* first = find(*pick, "A && B");
            CHECK(first && first->isChecked() && first->actionGroup() && pick->actions()[1]->isSeparator() && !find(*pick, "Off")->isEnabled());
            const auto said = messages.size();
            if (round) find(*find(*pick, "More")->menu(), "2 tracks")->trigger();
            else first->trigger();
            CHECK(until([&] { return messages.size() > said; }) && messages.back() == (round ? "2 tracks: chosen 4 More 0 2 tracks" : "A & B: chosen 1 A & B"));
            CHECK(until([&] { return !c->commandsRunning(); }));
        }
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
        {
            QMenu m;
            view->fillMenu(&m, false);
            auto* pick = find(*find(m, "Fake tools")->menu(), "Pick")->menu();
            pick->popup({});
            CHECK(until([&] { return pick->actions()[0]->text() == "Nothing for these tracks"; }));
        }
        view->selectAll();
        // From the command line
        const auto ask = [&](const char* name) { const auto said = messages.size(); CHECK(!carryOut(readRequest({"--playlist-command", name}), c.get(), &w).failed); CHECK(until([&] { return messages.size() > said; })); return messages.back(); };
        CHECK(ask("fake tools/pick/more/2 tracks") == "2 tracks: chosen 4 More 0 2 tracks" && ask("Fake tools / Pick / Off") == "There is no command \"Fake tools / Pick / Off\" for these tracks");
        CHECK(carryOut(readRequest({"--list-commands"}), c.get(), &w).text.contains("\"Fake tools / Pick / ...\""));
        CHECK(until([&] { return !c->commandsRunning(); }));
        // Nothing is written until the user agrees. Asked again meanwhile, there is still one question
        const auto question = [&]() -> TagQuestion* { for (auto* d : w.findChildren<TagQuestion*>()) if (d->isVisible()) return d; return nullptr; };
        const auto told = [&] { QFile f(qt(path("answers"))); QByteArray out; if (f.open(QIODevice::ReadOnly)) for (auto& s : f.readAll().split(' ')) if (s.startsWith("tags")) out += s + " "; return out; };
        for (int i = 0; i < 2; ++i) {
            run(view, "Measure && write");
            CHECK(until([&] { return question() && !c->commandsRunning(); }));
        }
        CHECK(until([&] { const auto r = c->tagRequests("foo_fake"); return r.size() == 1 && r[0]->from.size() == 2; }) && w.findChildren<TagQuestion*>().size() == 1);
        auto* asked = question()->findChild<QTreeWidget*>();
        CHECK(asked->topLevelItemCount() == 6 && asked->findItems("GENRE", Qt::MatchExactly, 1)[0]->text(2) == "A; B" && asked->findItems("COMMENT", Qt::MatchExactly, 1)[0]->text(2) == "(removed)");
        CHECK(question()->findChild<QLabel*>()->text().contains("foo_fake") && question()->findChild<QLabel*>()->text().contains("2 files"));
        if (qEnvironmentVariableIsSet("LUVAR_PICTURES")) question()->grab().save(qEnvironmentVariable("LUVAR_PICTURES") + "/tag_question.png");
        CHECK(!until([&] { return !told().isEmpty() || library::readTags(a) != wasA; }, 300));
        question()->close(); // which is a no
        CHECK(until([&] { return told() == "tags1 tags1 "; }) && !question() && library::readTags(a) == wasA && values(0, "bpm").empty() && c->tagRequests("foo_fake").empty());
        const auto answer = [&](const char* name) { CHECK(until([&] { return question(); })); question()->findChild<QPushButton*>(name)->click(); CHECK(!question()); };
        run(view, "Measure && write");
        answer("once");
        CHECK(c->tagRule("foo_fake") == Controller::TagRule::Ask);
        CHECK(until([&] { return values(0, "bpm") == std::vector<std::string>{"7"} && values(1, "bpm") == std::vector<std::string>{"17"}; })); // from 0.3 s on
        CHECK(values(0, "genre") == (std::vector<std::string>{"A", "B"}) && values(0, "comment").empty() && values(0, "title") == std::vector<std::string>{"One"});
        CHECK(until([&] { return !c->commandsRunning(); }) && workers().size() == before + 1);
        // As one step that can be undone
        auto* undoing = action(w, "Library", "Undo file changes...");
        CHECK(until([&] { return undoing->isEnabled(); }) && c->fileHistory().next(true)->files == 2);
        auto* p = undoFiles(c.get(), true, &w);
        CHECK(p);
        p->setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(until([&] { return p->finished(); }) && library::readTags(a) == wasA);
        delete p;
        // The same worker does the next one. Another takes the place of one that crashed
        CHECK(until([&] { return told() == "tags1 tags1 tags0 "; }));
        run(view, "Measure && write");
        answer("always");
        CHECK(until([&] { return values(0, "bpm").size() == 1 && !c->commandsRunning(); }) && workers().size() == before + 1);
        // It does not ask again, until that is taken back
        CHECK(until([&] { return told().endsWith("tags0 tags0 "); }));
        c->writeTags({*c->lists().find(c->active())->items[0].track, *c->lists().find(c->active())->items[1].track}, {{"bpm", {}}});
        CHECK(until([&] { return values(0, "bpm").empty() && values(1, "bpm").empty(); }));
        run(view, "Measure && write");
        CHECK(until([&] { return values(0, "bpm").size() == 1; }) && !question());
        CHECK(until([&] { return told().count("tags0") == 3; }));
        c->setTagRule("foo_fake", Controller::TagRule::Ask);
        run(view, "Measure && write");
        CHECK(until([&] { return question(); }));
        c->setTagRule("foo_fake", Controller::TagRule::Never); // which answers that
        CHECK(until([&] { return told().count("tags1") == 3; }) && !question());
        run(view, "Measure && write");
        CHECK(until([&] { return told().count("tags1") == 4; }) && !question() && !c->commandsRunning());
        const auto said = messages.size();
        c->runCommand("foo_fake", "00000000000000000000000000000003", {});
        CHECK(until([&] { return messages.size() > said && !c->commandsRunning(); }) && messages.back().startsWith("Crash: "));
        c->runCommand("foo_fake", "00000000000000000000000000000002", {});
        CHECK(until([&] { return messages.back() == "Seldom used: not for these tracks" && !c->commandsRunning(); }));
        // What a server has cannot be changed here, and does not hold up the others
        core::Track afar;
        afar.path = "server://song/1.mp3";
        const auto steps = c->fileHistory().next(true)->files;
        c->writeTags({afar, *c->lists().find(c->active())->items[1].track}, {{"bpm", {"99"}}});
        CHECK(until([&] { return values(1, "bpm") == std::vector<std::string>{"99"}; }) && messages.back() == "Not changed, as it is no file here but on a server: server://song/1.mp3");
        CHECK(steps == 2 && c->fileHistory().next(true)->files == 1);
        // Which are shown is chosen in the preferences
        PreferencesDialog prefs(c.get(), &w);
        prefs.showPage("Context Menu");
        prefs.show();
        auto* tree = prefs.findChild<QTreeWidget*>("context_menu");
        const auto item = [&](const char* name) { const auto found = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive); CHECK(found.size() == 1); return found[0]; };
        CHECK(item("Commands of components")->checkState(0) == Qt::PartiallyChecked && item("Tagging / Seldom used")->checkState(0) == Qt::Unchecked);
        item("Tagging / Seldom used")->setCheckState(0, Qt::Checked);
        item("Fake tools / Measure & write")->setCheckState(0, Qt::Unchecked);
        prefs.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        QMenu m;
        view->fillMenu(&m, false);
        CHECK(find(*find(m, "Tagging")->menu(), "Seldom used") && !find(*find(m, "Fake tools")->menu(), "Measure && write"));
    }
    { // Pictures for components
        QImage big(3000, 1000, QImage::Format_RGB32);
        big.fill(Qt::red);
        CHECK(QDir(g_dir->path()).mkpath("art") && big.save(qt(path("art/cover.png"))));
        big = QImage(40, 40, QImage::Format_ARGB32);
        big.fill(QColor(0, 255, 0, 100));
        CHECK(big.save(qt(path("art/back.png"))));
        core::Track t;
        t.path = std8(wav("art/a.wav", 1));
        const auto get = [&](uint32_t which) { const auto b = artworkFile(t, nullptr, {}, which); return QImage::fromData(b.data(), int(b.size())); };
        CHECK(get(0).size() == QSize(1500, 500) && qRed(get(0).pixel(5, 5)) > 240 && get(1).hasAlphaChannel() && get(1).width() == 40 && get(2).isNull() && get(9).isNull());
    }
    auto c = open(); // it is remembered what there is
    CHECK(!c->examining() && c->offers().size() == 1 && c->offers()[0].commands.size() == 4 && c->offers()[0].commands[3].group && c->offers()[0].commands[2].menu.size() == 2 && !c->offers()[0].commands[1].usual);
}

// Panels of a component that has DSPs are not listed, as they are the settings of those
static void effectPanels() {
    bridge::setEnvironment("LUVAR_FAKE_NO_DSPS", nullptr);
    writeDll("foo_fake.dll");
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    CHECK(c->offers()[0].dsps.size() == 1 && c->offers()[0].visuals.size() == 3);
    CHECK(action(w, "View", "Visualizations")->menu()->actions().last()->text() == "Fake window");
    for (auto* m : w.findChildren<QMenu*>()) for (auto* a : m->actions()) CHECK(a->text() != "Fake words");
    QMenu elements;
    w.layout()->setEditing(true);
    w.layout()->fillMenu(&elements, {});
    CHECK(elements.actions()[2]->text() == "Replace UI element");
    for (auto* a : elements.actions()[2]->menu()->actions()) CHECK(a->text() != "Fake words");
}

static void componentVisuals() {
    constexpr char kPanel[] = "0123456789abcdef0123456789abcdef";
    writeDll("foo_fake.dll");
    bridge::setEnvironment("LUVAR_FAKE_NO_DSPS", "1");
    const QString dll = qt(path("foo_fake.dll"));
    bridge::setEnvironment("LUVAR_FAKE_PAGE", path("notes").c_str());
    const auto notes = [] { QFile f(qt(path("notes"))); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
    const auto noted = [&](const char* what) { return notes().contains(what); };
    const auto pause = [](int ms) { until([] { return false; }, ms); };
    const QJsonObject node{{"type", "component"}, {"component", "foo_fake"}, {"id", kPanel}, {"name", "Fake visualisation"}};
    const auto all = [](QWidget& in) { return in.findChildren<ComponentVisual*>(); };
    const auto text = [](ComponentVisual* v) { return v->findChild<QLabel*>("visual_text")->isHidden() ? QString() : v->findChild<QLabel*>("visual_text")->text(); };
    const auto shown = [&](ComponentVisual* v) { return text(v).isEmpty() && v->view()->isVisible() && v->view()->picture().size() == v->size() && v->view()->picture().pixel(20, 20) == 0xFF00FF00; };
    const auto key = [](QWidget* on, int k) { QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier); QApplication::sendEvent(on, &e); };
    const auto open_menu = [&](ComponentVisual* v) {
        click(v->view(), Qt::RightButton, {7, 9});
        QMenu* m = nullptr;
        CHECK(until([&] { return (m = v->view()->findChild<QMenu*>("page_menu")) && m->isVisible(); }));
        return m;
    };
    const auto visualisations = [](MainWindow& w) { return action(w, "View", "Visualizations")->menu(); };
    const auto entry = [&](MainWindow& w, const QString& name) -> QAction* { for (auto* a : visualisations(w)->actions()) if (a->text() == name) return a; return nullptr; };
    const auto picture = [&](QWidget& w, const char* name) { if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(w.grab().save(to + "/" + name + ".png")); };
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        LayoutView* l = w.layout();
        const auto usual = visualisations(w)->actions().size();
        // The component comes later
        l->setLayout(node);
        CHECK(all(*l).size() == 1 && until([&] { return text(all(*l)[0]).contains("foo_fake, which is not installed"); }) && l->layout() == node);
        // Places from an import wait for a panel, and have its settings
        const QJsonObject waiting{{"type", "vertical"}, {"children", QJsonArray{QJsonObject{{"type", "empty"}, {"wanted", "Seen elsewhere"}, {"id", kPanel}, {"settings", "BA=="}}, QJsonObject{{"type", "empty"}, {"wanted", "Never there"}, {"id", "00"}}}}};
        l->setLayout(waiting);
        CHECK(until([&] { return all(*l).empty(); }) && sameLayout(l->layout(), waiting));
        c->installComponents({dll});
        CHECK(until([&] { return all(*l).size() == 1 && shown(all(*l)[0]); }));
        const auto parts = l->layout()["children"].toArray();
        CHECK(parts[0].toObject() == QJsonObject({{"type", "component"}, {"component", "foo_fake"}, {"id", kPanel}, {"name", "Fake visualisation"}, {"settings", "BA=="}}) && parts[1].toObject()["wanted"] == "Never there");
        CHECK(all(*l)[0]->settings() == bridge::Bytes{4});
        c->removeComponent("foo_fake");
        l->setLayout(node);
        CHECK(until([&] { return c->offers().empty() && workers().empty(); }));
        QFile::remove(qt(path("notes")));
        picture(w, "visual-missing");
        c->installComponents({dll});
        CHECK(until([&] { return shown(all(*l)[0]); }) && noted("panel ") && l->layout() == node);
        CHECK(visualisations(w)->actions().size() == usual + 3 && entry(w, "Fake visualisation") && entry(w, "Fake window"));
        CHECK(!entry(w, "Fake words") && action(w, "View", "Fake words")); // it has a window, too
        auto* first = all(*l)[0];
        w.resize(900, 600);
        CHECK(until([&] { return shown(first); }) && noted(qPrintable(QString("size%1x%2 ").arg(first->width()).arg(first->height()))));

        // Another beside it, from the menu. The first goes on meanwhile
        const auto before = workers();
        l->setLayout({{"type", "horizontal"}, {"children", QJsonArray{node, QJsonObject{{"type", "empty"}}}}});
        CHECK(all(*l).size() == 1 && all(*l)[0] == first && workers() == before);
        {
            QMenu m;
            l->fillMenu(&m, {1});
            QAction* it = nullptr;
            for (auto* a : m.actions()) if (a->text() == "Replace UI element") for (auto* b : a->menu()->actions()) { CHECK(b->text() != "Fake window"); if (b->text() == "Fake visualisation") it = b; }
            CHECK(it);
            CHECK(m.actions()[2]->text() == "Replace UI element" && m.actions()[2]->menu()->actions().last()->text() == "Fake words"); // no visualisation, so after all others
            it->trigger();
        }
        CHECK(all(*l).size() == 2 && until([&] { return shown(all(*l)[0]) && shown(all(*l)[1]); }) && workers().size() == before.size() + 1);
        auto* second = all(*l)[all(*l)[0] == first];
        CHECK(notes().count("panel ") == 2);

        // It asked what is selected
        CHECK(until([&] { return notes().count("selected: ") == 2; }));

        // It is told when nobody sees it, and is there again at once
        CHECK(!noted("hidden "));
        first->hide();
        CHECK(until([&] { return notes().count("hidden ") == 1; }));
        first->show();
        CHECK(until([&] { return shown(first); }));

        // Its menu, with ours after it
        auto* m = open_menu(first);
        CHECK(m->actions().size() == 6 && m->actions()[0]->text() == "&Bars" && m->actions()[0]->isChecked() && m->actions()[1]->isSeparator() && !m->actions()[3]->isEnabled());
        auto* colours = m->actions()[2]->menu();
        CHECK(colours && colours->actions()[0]->isChecked() && colours->actions()[0]->actionGroup() && !colours->actions()[1]->isChecked());
        picture(*m, "visual-menu");
        m->close();
        CHECK(until([&] { return noted("choice-1 "); }) && first->settings().empty());
        m = open_menu(first);
        m->setActiveAction(m->actions()[0]);
        key(m, Qt::Key_Return);
        CHECK(until([&] { return first->settings() == bridge::Bytes{0}; }) && notes().count("choice") == 2);
        m = open_menu(first);
        m->actions()[2]->menu()->actions()[1]->trigger();
        m->close();
        CHECK(until([&] { return first->settings() == bridge::Bytes{4}; }) && second->settings().empty());
        pause(50);
        CHECK(notes().count("choice") == 3);

        // All of the sound arrives, and each picture is followed by another once it was seen
        c->addFiles({wav("long.wav", 60)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1; }));
        c->playItem(c->active(), 0);
        CHECK(until([&] { return notes().count("sound ") == 2; }));
        const auto corner = [&] { return first->view()->picture().pixel(1, 1); };
        const auto moves = [&] { const QRgb was = corner(); return until([&] { return corner() != was; }, 2000); };
        CHECK(moves() && moves());
        pause(1000);
        const auto settle = [&] { // right after a piece of sound, long before the next: they are 256 ms
            const auto end = [&] { const auto s = c->soundAfter(0); return s.from + double(s.sound.samples.size()) / 8000; };
            const double was = end();
            CHECK(until([&] { return end() > was; }));
            pause(60);
        };
        settle();
        const auto gaps = notes().count("gap ");
        c->seek(30);
        pause(500);
        CHECK(notes().count("gap ") <= gaps + 2); // one for each panel: a slow computer may not have sent the last piece. A pause below always leaves one, as this output drops what it had
        c->playOrPause();
        pause(300);
        const QRgb still = corner();
        pause(200);
        CHECK(corner() == still);
        c->playOrPause();
        CHECK(moves());
        // Double-clicks are for the component
        doubleClick(first->view(), {30, 30});
        CHECK(!first->findChild<QWidget*>("visual_full") && until([&] { return noted("press30,30 "); }));

        key(first->view(), Qt::Key_ScrollLock);
        CHECK(until([&] { return noted("key145 "); }));

        // The whole screen
        const QSize inside = first->size();
        key(first->view(), Qt::Key_F11);
        QPointer<QWidget> full = first->findChild<QWidget*>("visual_full");
        CHECK(full && full->isFullScreen() && until([&] { return first->view()->picture().size() == full->size(); }) && moves());
        key(first->view(), Qt::Key_Escape);
        CHECK(until([&] { return !full && shown(first); }) && first->size() == inside && w.isVisible());

        // Hidden behind another tab it rests, and then goes on
        const auto settings = first->settings();
        l->setLayout({{"type", "tabs"}, {"children", QJsonArray{l->element({0}), QJsonObject{{"type", "empty"}}}}});
        CHECK(until([&] { return all(*l) == QList<ComponentVisual*>{first}; }) && first->settings() == settings && moves());
        CHECK(until([&] { return workers().size() == before.size() + 1; })); // the one of the second is gone, and one hears what is played
        auto* tabs = l->findChild<QTabWidget*>();
        tabs->setCurrentIndex(1);
        pause(100);
        const QRgb hidden = corner();
        pause(400);
        CHECK(corner() == hidden && !first->isVisible());
        tabs->setCurrentIndex(0);
        CHECK(moves());

        // While the layout is edited, the right button is not for the component
        l->setEditing(true);
        const auto menus = notes().count("choice");
        click(first->view(), Qt::RightButton, {7, 9});
        pause(100);
        CHECK(!first->view()->findChild<QMenu*>("page_menu") && notes().count("choice") == menus);
        l->setEditing(false);

        // A crash is told, and it is only started again when asked to
        for (const int pid : workers()) kill(pid, SIGKILL);
        auto* again = first->findChild<QPushButton*>("visual_again");
        CHECK(until([&] { return again->isVisible(); }) && text(first).contains("its worker stopped") && !first->view()->isVisible());
        picture(w, "visual-crashed");
        const auto started = notes().count("panel");
        pause(700);
        CHECK(again->isVisible() && notes().count("panel") == started);
        again->click();
        CHECK(until([&] { return shown(first); }) && !again->isVisible() && noted("panel4 ") && moves());
        // One that cannot even start
        const QByteArray worker = qgetenv("LUVAR_WORKER");
        kill(*workers().rbegin(), SIGKILL);
        CHECK(until([&] { return again->isVisible(); }));
        bridge::setEnvironment("LUVAR_WORKER", QByteArray(worker).replace(" gain", " exit"));
        again->click();
        CHECK(until([&] { return !again->isVisible(); }) && until([&] { return again->isVisible(); }));
        bridge::setEnvironment("LUVAR_WORKER", worker);
        again->click();
        CHECK(until([&] { return shown(first); }));

        // Other settings of the component are for new workers
        const auto shows = notes().count("panel4 ");
        c->openComponentSettings("foo_fake");
        CHECK(until([&] { return notes().count("panel4 ") == shows + 1 && !c->examining() && shown(first); }));
        c->stop();
        w.close();
    }
    CHECK(until([&] { return workers().empty(); }));
    QFile::remove(qt(path("notes")));
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        CHECK(!c->examining()); // it is remembered
        auto* panel = all(*w.layout()).value(0);
        CHECK(panel && panel->settings() == bridge::Bytes{4} && until([&] { return shown(panel); }) && noted("panel4 "));

        // A window of ours, with settings of its own
        const auto window = [&]() -> QDialog* { for (auto* d : w.findChildren<QDialog*>()) if (d->windowTitle() == "Fake visualisation") return d; return nullptr; };
        entry(w, "Fake visualisation")->trigger();
        CHECK(window() && until([&] { return shown(all(*window())[0]); }) && noted("panel "));
        auto* m = open_menu(all(*window())[0]);
        m->actions()[0]->trigger();
        m->close();
        CHECK(until([&] { return all(*window())[0]->settings() == bridge::Bytes{0}; }));
        picture(*window(), "visual-window");
        window()->close();
        CHECK(until([&] { return !window(); }));
        entry(w, "Fake visualisation")->trigger();
        CHECK(until([&] { return shown(all(*window())[0]); }) && noted("panel0 ") && panel->settings() == bridge::Bytes{4});

        // One that opens a window itself. Asked for again it comes to the front, on which the fake one closes
        entry(w, "Fake window")->trigger();
        CHECK(until([&] { return noted("visual-fedc "); }) && c->openWindows() == 1);
        QApplication::processEvents(); // the player hears of its worker just before that, but perhaps after until() looked
        entry(w, "Fake window")->trigger();
        CHECK(until([&] { return !c->openWindows(); }) && c->messages().isEmpty());
        entry(w, "Fake window")->trigger();
        CHECK(until([&] { return notes().count("visual-fedc ") == 2; }));

        // A newer version replaces all of them, and without the component they are gone. The layout keeps its place
        const auto shows = notes().count("panel");
        QFile f(dll);
        CHECK(f.open(QIODevice::ReadWrite) && f.setFileTime(QDateTime::currentDateTime().addSecs(5), QFileDevice::FileModificationTime));
        f.close();
        c->installComponents({dll});
        CHECK(until([&] { return !c->examining() && notes().count("panel") == shows + 2 && notes().count("visual-fedc ") == 3 && shown(panel) && shown(all(*window())[0]); }));
        c->removeComponent("foo_fake");
        CHECK(until([&] { return !window() && !c->openWindows() && workers().empty(); }) && text(panel).contains("not installed") && !entry(w, "Fake visualisation"));
        CHECK(w.layout()->layout()["id"].isString() || w.layout()->element({0})["settings"] == "BA==");
        c->installComponents({dll});
        CHECK(until([&] { return shown(panel); }) && entry(w, "Fake visualisation"));
        entry(w, "Fake window")->trigger();
        CHECK(until([&] { return notes().count("visual-fedc ") == 4; }));
        w.close(); // with all of them open
    }
    CHECK(until([&] { return workers().empty(); }));
    { // What is selected in the playlist, and keys that are for text
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->setActive(c->lists().create("Chosen", SIZE_MAX));
        c->addFiles({wav("sel1.wav", 1), wav("sel2.wav", 1), wav("sel3.wav", 1)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 3; }));
        w.layout()->setLayout({{"type", "vertical"}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}, node}}});
        CHECK(until([&] { return all(*w.layout()).size() == 1 && shown(all(*w.layout())[0]); }));
        auto* list = w.layout()->findChild<TrackView*>();
        QFile::remove(qt(path("notes")));
        const auto choose = [&](std::initializer_list<int> rows) {
            QItemSelection s;
            for (const int r : rows) s.select(list->model()->index(r, 0), list->model()->index(r, list->model()->columnCount() - 1));
            list->selectionModel()->select(s, QItemSelectionModel::ClearAndSelect);
        };
        choose({0, 2});
        CHECK(until([&] { return noted("selected:0sel1.wav,2sel3.wav, "); }));
        choose({1});
        CHECK(until([&] { return noted("selected:1sel2.wav, "); }));
        CHECK(c->lists().erase(c->active(), {0})); // it is another entry now, and is told again
        c->edited();
        CHECK(until([&] { return noted("selected:0sel2.wav, "); }));
        choose({});
        CHECK(until([&] { return noted("selected: "); }));

        PageView* view = all(*w.layout())[0]->view();
        const auto taken = [&](int k, Qt::KeyboardModifiers held = Qt::NoModifier, const QString& text = {}) {
            QKeyEvent e(QEvent::ShortcutOverride, k, held, text);
            e.ignore();
            QApplication::sendEvent(view, &e);
            return e.isAccepted();
        };
        CHECK(!taken(Qt::Key_Delete) && !taken(Qt::Key_A, Qt::ControlModifier) && !taken(Qt::Key_X, {}, "x"));
        key(view, Qt::Key_T);
        CHECK(until([&] { return taken(Qt::Key_Delete); }));
        CHECK(taken(Qt::Key_A, Qt::ControlModifier) && taken(Qt::Key_X, {}, "x") && taken(Qt::Key_X, Qt::ShiftModifier, "X") && taken(Qt::Key_Q, Qt::ControlModifier | Qt::AltModifier, "@"));
        CHECK(!taken(Qt::Key_P, Qt::ControlModifier) && !taken(Qt::Key_F5) && !taken(Qt::Key_Escape) && !taken(Qt::Key_X, Qt::AltModifier, "x"));
        key(view, Qt::Key_U);
        CHECK(until([&] { return !taken(Qt::Key_Delete); }));
    }
    bridge::setEnvironment("LUVAR_FAKE_PAGE", nullptr);
}

// DSPs that are in the chain but off, as set in the list or in their own window
static void dspSwitches() {
    writeDll("foo_fake.dll");
    const auto level = [](Controller& c) { uint32_t rate; const auto v = c.heard(50, rate); return v[0] == v[49] ? double(std::lround(double(v[0]) * 32768 * 100)) / 100 : -1; };
    {
        auto c = open();
        MainWindow w(c.get());
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.showPage("DSP Manager");
        p.show();
        c->installComponents({qt(path("foo_fake.dll"))});
        CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
        c->addFiles({wav("tone.wav", 60)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1; }));
        c->playItem(c->active(), 0);
        const auto& d = c->offers()[0].dsps[0];
        const auto swap = components::builtIn("swap-stereo");
        const components::Dsp fake{c->offers()[0].component, d.guid, d.name, d.hasConfig, d.defaultPreset}, ours{components::builtIn().component, swap.guid, swap.name, swap.hasConfig, swap.defaultPreset};
        auto* rows = p.findChild<QTreeWidget*>("active_dsps");
        const auto row = [&](int i) { return rows->topLevelItem(i); };
        const auto active = [&] { for (auto& n : c->bitPerfectNeeds("null", false)) if (n.what == "No active DSPs") return !*n.met; return false; };

        // In the list
        bridge::setEnvironment("LUVAR_FAKE_SWITCH", "1");
        c->setDsps({fake});
        CHECK(until([&] { return level(*c) == 128.5; }));
        CHECK(row(0)->checkState(0) == Qt::Checked && until(active));
        const auto black = row(0)->foreground(0);
        row(0)->setCheckState(0, Qt::Unchecked);
        CHECK(until([&] { return c->dsps()[0].off; }) && row(0)->checkState(0) == Qt::Unchecked && row(0)->foreground(0) != black && rows->currentItem() == row(0));
        CHECK(until([&] { return level(*c) == 257 && c->status().why != "DSPs are active"; }) && !active());
        QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, " ");
        QApplication::sendEvent(rows, &space);
        CHECK(until([&] { return !c->dsps()[0].off && level(*c) == 128.5; }) && row(0)->checkState(0) == Qt::Checked);

        // What cannot be looked at again, as another component changed, is as it was
        const QByteArray worker = qgetenv("LUVAR_WORKER");
        bridge::setEnvironment("LUVAR_WORKER", QByteArray(worker).replace(" gain", " exit"));
        c->settingsApplied("/other.dll", true, "");
        CHECK(until([&] { return !c->examining(); }) && !c->console().filter("Component foo_fake: ").isEmpty());
        CHECK(c->offers().size() == 1 && c->offers()[0].problem.empty() && c->offers()[0].dsps.size() == 1);
        until([] { return false; }, 300);
        CHECK(c->dsps()[0].component.path == fake.component.path && level(*c) == 128.5);
        bridge::setEnvironment("LUVAR_WORKER", worker);

        // In its window, which stays open; the fake one closes after two blocks of audio
        c->setDsps({ours, fake});
        const auto starts = [&] { return c->console().filter("Starting DSPs").size(); };
        CHECK(until([&] { return level(*c) == 128.5 && c->console().filter("The DSPs are ready").size() == starts(); }));
        const auto before = starts();
        c->configureDsp(1);
        CHECK(until([&] { return c->dsps()[1].off; }) && row(1)->checkState(0) == Qt::Unchecked && !c->dsps()[0].off);
        CHECK(until([&] { return level(*c) == 257 && c->dsps()[1].preset == bridge::Bytes(20, 42); }) && c->dsps()[1].off);
        c->configureDsp(1); // though it is off
        CHECK(until([&] { return !c->dsps()[1].off && level(*c) == 128.5; }) && row(1)->checkState(0) == Qt::Checked && starts() == before);
        // The list changes just as the window closes: what it says goes to its own DSP, wherever that is now, and not to the one in that place
        c->setDsps({ours, fake});
        CHECK(until([&] { return level(*c) == 128.5 && c->console().filter("The DSPs are ready").size() == starts(); }));
        c->configureDsp(1);
        std::this_thread::sleep_for(std::chrono::seconds(3)); // the answer waits meanwhile
        c->setDsps({fake, ours});
        CHECK(until([&] { return level(*c) == 128.5 && c->console().filter("The DSPs are ready").size() == starts(); }));
        CHECK(until([&] { return c->dsps()[0].preset == bridge::Bytes(20, 42); }) && c->dsps()[1].guid == swap.guid && c->dsps()[1].preset == swap.defaultPreset);
        // The only one: then nothing goes through the worker, until it is switched on again
        c->setDsps({fake});
        CHECK(until([&] { return level(*c) == 128.5 && c->console().filter("The DSPs are ready").size() == starts(); }));
        c->configureDsp(0);
        CHECK(until([&] { return c->dsps()[0].off && level(*c) == 257 && c->status().why != "DSPs are active"; }));
        bridge::setEnvironment("LUVAR_FAKE_SWITCH", nullptr);

        // Those of ours, and cancelling
        const auto& e = components::equalizer();
        audio::EqualizerBands loud;
        loud.gains.fill(6);
        components::Dsp equalizer{components::builtIn().component, e.guid, e.name, true, loud.preset()};
        c->setDsps({equalizer});
        CHECK(until([&] { return std::abs(level(*c)) > 257 || level(*c) == -1; }));
        equalizer.off = true;
        PreferencesDialog other(c.get(), &w);
        other.setAttribute(Qt::WA_DeleteOnClose, false);
        c->setDsps({equalizer, fake});
        CHECK(until([&] { return level(*c) == 128.5; }));
        other.reject();
        CHECK(c->dsps().size() == 1 && !c->dsps()[0].off);
        c->setDsps({equalizer, fake});
        c->stop();
    }
    auto c = open();
    CHECK(c->dsps().size() == 2 && c->dsps()[0].off && !c->dsps()[1].off);
    EqualizerWindow window(c.get());
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* enabled = window.findChild<QCheckBox*>("enabled");
    CHECK(!enabled->isChecked());
    enabled->click();
    CHECK(enabled->isChecked() && c->dsps().size() == 2 && !c->dsps()[0].off);
}

// The pages that change what lists of the library show and do, what other programs open, and going back to how it was
// How often tracks were played, and their ratings
static void statisticsOfTracks() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto field = [&](const core::Track& t, const char* f) { return core::TitleFormat(f)(t); };
    const std::vector<QString> files{wav("a.wav", 1), wav("b.wav", 1), wav("c.wav", 3)};
    for (auto& f : files) library::writeTags(std8(f), {{"title", {std8(QFileInfo(f).baseName())}}, {"artist", {"X"}}});
    c->library().addFolder(g_dir->path().toStdString());
    c->rescan();
    CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == 3; }));
    const uint64_t mine = c->active(), often = c->lists().create("Played"), rated = c->lists().create("Rated");
    c->lists().setQuery(often, "%play_count% GREATER 0 SORT BY %title%", true);
    c->lists().setQuery(rated, "%rating% GREATER 3", false);
    c->refreshLists();
    c->edited();
    c->addFiles({files[0], files[1], files[2]}, mine, 0);
    CHECK(until([&] { return count(*c) == 3 && !c->unread(); }));
    const auto item = [&](size_t i) { return c->lists().find(mine)->items[i].track; };
    const auto size = [&](uint64_t id) { return c->lists().find(id)->items.size(); };
    CHECK(size(often) == 0 && field(*item(0), "%play_count%") == "0");

    // Two are heard to their end. The third is left early
    int told = 0;
    QObject::connect(c.get(), &Controller::statisticsChanged, [&] { ++told; });
    c->playItem(mine, 0);
    CHECK(until([&] { return c->track() == item(2) && c->status().position > 0.5; }));
    c->stop();
    CHECK(until([&] { return size(often) == 2; }) && told >= 1);
    CHECK(field(*item(0), "%play_count%") == "1" && field(*item(1), "%play_count%") == "1" && field(*item(2), "%play_count%") == "0" && field(*item(2), "[%last_played%]").empty());
    const auto age = time(nullptr) - core::statistics().get(*item(0)).last;
    CHECK(age >= 0 && age < 30);
    // Jumping to its end does not count, as it was not heard; listening as long as was set does
    c->playItem(mine, 2);
    CHECK(until([&] { return c->status().position > 0.1; }));
    c->seek(2.7);
    CHECK(until([&] { return c->state() == Controller::State::Stopped; }));
    CHECK(field(*item(2), "%play_count%") == "0");
    c->settings().setValue("advanced/played_after", 1);
    c->playItem(mine, 2);
    CHECK(until([&] { return field(*item(2), "%play_count%") == "1"; }) && c->status().position < 2.5);
    CHECK(until([&] { return c->state() == Controller::State::Stopped; }) && field(*item(2), "%play_count%") == "1"); // once each time

    // Ratings, from the menu of tracks
    const auto run = [&](const core::TrackRef& t, const QString& name) {
        QMenu m;
        addContextPart(&m, c.get(), {t}, "statistics", &w);
        CHECK(m.actions().size() == 1 && m.actions()[0]->isEnabled());
        auto all = m.actions()[0]->menu()->actions() + m.actions()[0]->menu()->actions()[0]->menu()->actions();
        for (auto* a : all) if (a->text() == name) { CHECK(a->isEnabled()); const bool on = a->isChecked(); a->trigger(); return on; }
        CHECK(!"there");
        return false;
    };
    const QString four(4, QChar(0x2605));
    CHECK(!run(item(1), four) && until([&] { return size(rated) == 1; }) && run(item(1), four));
    CHECK(field(*item(1), "%rating%|%rating_stars%") == "4|\u2605\u2605\u2605\u2605\u2606");
    const auto lines = [&](const core::TrackRef& t) { QStringList out; for (auto& s : details({t})) for (auto& p : s.all) out.append(p.name + "=" + p.value); return out; };
    CHECK(lines(item(1)).contains("Played=once") && lines(item(1)).contains("Rating=" + four + QChar(0x2606)));
    // An album list by them follows
    {
        c->settings().setValue("album_list/views", QStringList{"r", "$if2(%rating%,none)|%title%"});
        AlbumList a(c.get());
        a.QWidget::show();
        const auto groups = [&] {
            const auto* m = a.tree()->model();
            const QModelIndex top = allMusic(&a);
            QStringList out;
            for (int i = 0; i < m->rowCount(top); ++i) out.append(m->index(i, 0, top).data().toString());
            return out.join('|');
        };
        CHECK(until([&] { return groups().startsWith("4") && groups().contains("none"); }));
        c->rate({item(0)}, 2);
        CHECK(until([&] { return groups().startsWith("2"); }));
        c->rate({item(0)}, 0);
    }

    // With the tags changed here, they stay
    c->writeTags({*item(1)}, {{"title", {"other"}}});
    CHECK(until([&] { return field(*item(1), "%title%") == "other" && !c->scanning(); }) && field(*item(1), "%play_count% %rating%") == "1 4");
    // Into tags, and back
    run(item(1), "Write to file tags");
    CHECK(until([&] { return item(1)->has("rating") && !c->scanning(); }));
    const auto tags = library::readTracks(std8(files[1]))[0];
    CHECK(tags.values("play_count") == std::vector<std::string>{"1"} && tags.values("rating") == std::vector<std::string>{"4"} && tags.values("last_played")[0] == field(*item(1), "%last_played%"));
    const auto before = core::statistics().get(*item(1));
    QTimer::singleShot(50, &w, [&] { auto* ask = w.findChild<QMessageBox*>("forget_statistics"); CHECK(ask); for (auto* b : ask->buttons()) if (b->text() == "Forget") b->click(); });
    run(item(1), "Reset...");
    CHECK(until([&] { return core::statistics().get(*item(1)).empty(); }) && until([&] { return size(often) == 2; }));
    CHECK(field(*item(1), "%rating%") == "4"); // the file's own
    run(item(1), "Read from file tags");
    CHECK(core::statistics().get(*item(1)) == before);
    // and what foobar2000 wrote
    c->writeTags({*item(1)}, {{"play_count", {"7"}}, {"first_played", {}}, {"last_played", {}}, {"first_played_timestamp", {"131033416121521000"}}, {"last_played_timestamp", {"133487317358187961"}}});
    CHECK(until([&] { return item(1)->has("last_played_timestamp") && !c->scanning(); }));
    c->changeStatistics({item(1)}, [](core::Statistic& s, auto&) { s = {}; });
    run(item(1), "Read from file tags");
    CHECK((core::statistics().get(*item(1)) == core::Statistic{7, 1458868012, 1704258135, 4}));
    c->writeTags({*item(1)}, {{"first_played_timestamp", {"1400000000"}}, {"last_played_timestamp", {"999999999999999999"}}}); // the other form, and nonsense
    CHECK(until([&] { return item(1)->has("last_played_timestamp") && item(1)->values("first_played_timestamp")[0] == "1400000000" && !c->scanning(); }));
    run(item(1), "Read from file tags");
    CHECK((core::statistics().get(*item(1)) == core::Statistic{7, 1400000000, 1704258135, 4}));
    c->rate({item(1)}, 5);

    // They are there again at the next start
    w.close();
}
static void statisticsKept() { // a program of its own would be the same
    statisticsOfTracks();
    core::statistics().load({});
    auto c = open();
    size_t n = 0;
    for (auto& p : c->lists().all()) for (auto& i : p.items) if (core::statistics().get(*i.track).rating == 5) ++n;
    CHECK(n >= 1);
}

static void albumSections() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 600);
    w.show();
    const auto fill = [&](const std::string& folder, int albums, int64_t from) { // two tracks each; from: which album is starred
        library::ScanOptions options;
        options.list = [&](const std::string&, const auto&) {
            std::vector<core::Track> tracks;
            for (int i = 0; i < albums * 2; ++i) {
                core::Track t;
                t.tags = core::Fields{{"artist", "Artist"}, {"album", "Album " + std::to_string(i / 2)}, {"title", i % 2 ? "b" : "a"}, {"tracknumber", std::to_string(i % 2 + 1)}};
                if (i == from * 2 + 1) t.tags = core::Fields{{"artist", "Artist"}, {"album", "Album " + std::to_string(i / 2)}, {"title", "b"}, {"tracknumber", "2"}, {"navidrome_starred", "1"}};
                t.path = folder + "/" + std::to_string(i) + ".flac";
                t.modified = 1;
                t.length = 1;
                tracks.push_back(t);
            }
            return tracks;
        };
        c->library().addFolder(folder);
        c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
        emit c->libraryChanged();
    };
    AlbumList* a = albums(w);
    CHECK(a);
    auto* tree = a->tree();
    auto* model = tree->model();
    const auto top = [&] {
        CHECK(until([&] { return !a->busy(); }));
        QStringList out;
        for (int i = 0; i < model->rowCount(); ++i) out.append(model->index(i, 0).data().toString());
        return out.join('|');
    };
    const auto row = [&](const QString& name) -> QModelIndex { for (int i = 0; i < model->rowCount(); ++i) if (const QModelIndex t = model->index(i, 0); t.data().toString().startsWith(name)) return t; return {}; };
    const auto child = [&](const QModelIndex& i, int n) { return model->index(n, 0, i); };
    const auto inside = [&](const QModelIndex& i) { CHECK(i.isValid()); tree->expand(i); QStringList out; for (int n = 0; n < model->rowCount(i); ++n) out.append(model->index(n, 0, i).data().toString()); return out; };
    CHECK(top() == "All Music (0)" || top().startsWith("All Music")); // without a server, as ever
    CHECK(AlbumList::sections(c->settings()).size() == 5); // on at first, and seen once there is something in them
    c->settings().setValue("album_list/sections", "none"); // as 0.2.1 stored it without being asked
    CHECK(AlbumList::sections(c->settings()).size() == 5);
    fill("fake://server", 120, 3);
    // Nothing was played yet. The albums are not counted again below
    CHECK(top() == "Starred (1)|Recently Added (200)|Random Albums (200)|All Music (240)");
    CHECK(inside(row("Starred")) == QStringList{"Artist - Album 3 (1)"} && inside(child(row("Starred"), 0)) == QStringList{"02. b"});
    CHECK(model->hasChildren(row("Random")) && inside(row("Random")).size() == 100);
    const QStringList random = inside(row("Random"));
    CHECK(QSet<QString>(random.begin(), random.end()).size() == 100);

    const auto track = [&](int album, int n) { for (auto& t : *c->library().tracks()) if (t.path == "fake://server/" + std::to_string(album * 2 + n) + ".flac") return core::TrackRef(c->library().tracks(), &t); CHECK(!"there"); return core::TrackRef(); };
    const auto play = [&](int album, int64_t plays, int64_t last) { c->changeStatistics({track(album, 0)}, [=](core::Statistic& s, auto&) { s.plays = plays; s.last = last; }); };
    inside(row("Random"))[0];
    tree->selectionModel()->select(child(row("Random"), 0), QItemSelectionModel::Select);
    const QString chosen = child(row("Random"), 0).data().toString();
    play(5, 3, 1000);
    play(7, 9, 500);
    CHECK(until([&] { return top() == "Starred (1)|Recently Added (200)|Most Played (4)|Recently Played (4)|Random Albums (200)|All Music (240)"; }));
    CHECK((inside(row("Most")) == QStringList{"Artist - Album 7 (2)", "Artist - Album 5 (2)"}));
    CHECK((inside(row("Recently Played")) == QStringList{"Artist - Album 5 (2)", "Artist - Album 7 (2)"}));
    CHECK((inside(child(row("Most"), 0)) == QStringList{"01. a", "02. b"}));
    // The rest stayed as it was
    CHECK(inside(row("Random")) == random && tree->selectionModel()->selectedRows().size() == 1 && tree->selectionModel()->selectedRows()[0].data().toString() == chosen && tree->isExpanded(row("Starred")));
    CHECK(a->selectedTracks().size() == 2);
    play(5, 10, 1000);
    CHECK(until([&] { return inside(row("Most"))[0] == "Artist - Album 5 (2)"; }) && tree->isExpanded(row("Most")));

    // All Music stays closed when the library changes, until something else is looked for
    const auto changed = [&] { emit c->libraryChanged(); CHECK(top().endsWith("All Music (240)")); };
    CHECK(tree->isExpanded(row("All Music")));
    changed();
    CHECK(tree->isExpanded(row("All Music")));
    tree->collapse(row("All Music"));
    changed();
    changed();
    CHECK(!tree->isExpanded(row("All Music")) && tree->isExpanded(row("Most")));
    tree->expand(row("All Music"));
    changed();
    CHECK(tree->isExpanded(row("All Music")) && model->rowCount(row("All Music")) == 120);
    tree->collapse(row("All Music"));

    // While it is hidden it holds nothing of a library that changed, and then it is as it was
    a->hide();
    emit c->libraryChanged();
    CHECK(a->busy() && !model->rowCount());
    emit c->libraryChanged();
    a->setVisible(true);
    CHECK(top().endsWith("All Music (240)") && !tree->isExpanded(row("All Music")) && tree->isExpanded(row("Most")) && !tree->isExpanded(child(row("Most"), 0)) && tree->isExpanded(child(row("Most"), 1)));

    a->findChild<QLineEdit*>("album_filter")->setText("ALL");
    CHECK(until([&] { return !a->busy(); }) && tree->isExpanded(row("All Music")));
    a->findChild<QLineEdit*>("album_filter")->clear();

    // It is each track once, also along with a section
    tree->clearSelection();
    tree->selectionModel()->select(row("All Music"), QItemSelectionModel::Select);
    CHECK(a->selectedTracks().size() == 240);
    tree->selectionModel()->select(row("Most"), QItemSelectionModel::Select);
    CHECK(a->selectedTracks().size() == 240);
    tree->clearSelection();
    tree->selectionModel()->select(child(row("Most"), 0), QItemSelectionModel::Select);
    CHECK(a->selectedTracks().size() == 2 && a->selectedTracks()[0]->path == "fake://server/10.flac");

    // The filter is for them, too
    auto* filter = a->findChild<QLineEdit*>("album_filter");
    filter->setText("album IS \"Album 7\"");
    CHECK(until([&] { return top() == "Recently Added (2)|Most Played (2)|Recently Played (2)|Random Albums (2)|All Music (2)"; }));
    filter->clear();
    CHECK(until([&] { return top().endsWith("Random Albums (200)|All Music (240)"); }) && inside(row("Random")) == random);
    if (const QString s = qEnvironmentVariable("LUVAR_PICTURES"); !s.isEmpty()) w.grab().save(s + "/sections.png");

    // Which are shown
    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    QObject::connect(&p, &PreferencesDialog::displayChanged, [&] { emit c->styleChanged(); });
    p.resize(960, 700);
    p.show();
    p.showPage("Album List");
    if (const QString s = qEnvironmentVariable("LUVAR_PICTURES"); !s.isEmpty()) p.grab().save(s + "/sections_page.png");
    const auto box = [&](const char* id) { auto* b = p.findChild<QCheckBox*>(QString("album_section_") + id); CHECK(b); return b; };
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    apply();
    CHECK(!c->settings().contains("album_list/sections"));
    for (auto* id : {"starred", "added", "most", "random"}) { CHECK(box(id)->isChecked()); box(id)->setChecked(false); }
    apply();
    CHECK(until([&] { return top() == "Recently Played (4)|All Music (240)"; }));
    box("recent")->setChecked(false);
    apply();
    CHECK(until([&] { return top() == "All Music (240)"; }) && AlbumList::sections(c->settings()).isEmpty() && c->settings().value("album_list/sections") == "off");
    p.findChild<QPushButton*>("reset_page")->click();
    apply();
    CHECK(until([&] { return top().startsWith("Starred (1)|"); }) && !c->settings().contains("album_list/sections"));

    // Hidden while a large library is being sorted: that does not bring anything back
    fill("fake://many", 1600, 3);
    CHECK(top().endsWith("All Music (3440)"));
    tree->expand(row("Most"));
    emit c->libraryChanged();
    emit c->libraryChanged(); // perhaps of use again, so that it is only put together anew
    fill("fake://more", 1600, 3);
    a->hide();
    emit c->libraryChanged();
    until([] { return false; }, 1500);
    CHECK(a->busy() && !model->rowCount());
    a->setVisible(true);
    CHECK(top().endsWith("All Music (6640)") && tree->isExpanded(row("Most")));
}

static void preferences() {
    const auto write = [](const QString& file, const QByteArray& text) { CHECK(QDir().mkpath(QFileInfo(file).path())); QFile f(file); CHECK(f.open(QIODevice::WriteOnly) && f.write(text) == text.size()); };
    const auto read = [](const QString& file) { QFile f(file); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
    for (auto& [name, folder] : {std::pair{"XDG_CONFIG_HOME", "config"}, {"XDG_DATA_HOME", "data"}, {"XDG_CONFIG_DIRS", "etc"}, {"XDG_DATA_DIRS", "share"}}) bridge::setEnvironment(name, QByteArray::fromStdString(path(folder)));
    bridge::setEnvironment("XDG_DATA_DIRS", qgetenv("XDG_DATA_DIRS") + ":/usr/local/share:/usr/share"); // what Qt knows of file types may be there
    bridge::setEnvironment("XDG_CURRENT_DESKTOP", "KDE");
    QGuiApplication::setDesktopFileName("org.example.player");
    const QString lists = qt(path("config/mimeapps.list"));

    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 600);
    w.show();
    library::ScanOptions options;
    options.list = [](const std::string&, const auto&) {
        std::vector<core::Track> tracks;
        for (int i = 0; i < 4; ++i) {
            core::Track t;
            t.tags = core::Fields{{"artist", i < 3 ? "Abe" : "Zed"}, {"album", i < 2 ? "One" : "Two"}, {"title", std::string(1, char('a' + i))}, {"genre", "Pop"}};
            t.path = "fake://few/" + std::to_string(i) + ".flac";
            t.modified = 1;
            t.length = 1;
            tracks.push_back(t);
        }
        return tracks;
    };
    c->library().addFolder("fake://few");
    c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
    emit c->libraryChanged();
    w.layout()->setLayout(QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "album_list"}}, QJsonObject{{"type", "facets"}}, QJsonObject{{"type", "playlist"}}}}});
    QApplication::processEvents();
    AlbumList* a = albums(w);
    auto* f = w.layout()->findChild<Facets*>();
    const auto entries = [&] {
        CHECK(until([&] { return !a->busy(); }));
        const auto* m = a->tree()->model();
        QStringList out;
        const QModelIndex top = allMusic(a);
        for (int i = 0; i < m->rowCount(top); ++i) out.append(m->index(i, 0, top).data().toString());
        return top.data().toString() + ": " + out.join("|");
    };
    const uint64_t mine = c->active();
    const auto lists_ = [&] { QStringList out; for (auto& p : c->lists().all()) out.append(qt(p.name) + "=" + QString::number(p.items.size())); return out.join("|"); };
    const QString first = lists_().section('=', 0, 0);

    PreferencesDialog p(c.get(), &w);
    p.setAttribute(Qt::WA_DeleteOnClose, false);
    QObject::connect(&p, &PreferencesDialog::displayChanged, [&] { emit c->styleChanged(); });
    p.resize(960, 700);
    p.show();
    const auto apply = [&] { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    auto* one = p.findChild<QPushButton*>("reset_page");
    const auto table = [&](const char* name) { auto* t = p.findChild<QTableWidget*>(name); CHECK(t); return t; };
    const auto press = [&](const char* list, const QString& text) { for (auto* b : table(list)->parentWidget()->findChildren<QPushButton*>()) if (b->text() == text) return b->click(); CHECK(!"a button"); };
    const auto pick = [&](const char* name, const QString& id) { auto* b = p.findChild<QComboBox*>(name); CHECK(b && b->findData(id) >= 0); b->setCurrentIndex(b->findData(id)); };
    const auto box = [&](const char* name) { auto* b = p.findChild<QCheckBox*>(name); CHECK(b); return b; };
    const auto radio = [&](const char* name) { auto* b = p.findChild<QRadioButton*>(name); CHECK(b); return b; };
    const auto shot = [&](const char* name) { if (const QString s = qEnvironmentVariable("LV_SHOT"); !s.isEmpty()) p.grab().save(s + name); };
    const auto before = [&] { QMap<QString, QVariant> all; for (auto& k : c->settings().allKeys()) all[k] = c->settings().value(k); return all; };

    // Applying pages that nobody changed changes nothing that shows
    apply();
    CHECK(entries() == "All Music (4): Abe - One (2)|Abe - Two (1)|Zed - Two (1)" && a->tree()->expandsOnDoubleClick() && f->fields() == Facets::usual());
    const auto usual = before();
    CHECK(!usual.contains("album_list/views") && !usual.contains("facets/columns") && !usual.contains("shell/open"));
    p.showPage("Components");
    CHECK(!one->isEnabled());

    // The album list
    p.showPage("Album List");
    CHECK(one->isEnabled() && table("album_views")->rowCount() == 6 && table("album_views")->item(5, 1)->text() == AlbumList::kFolders);
    c->settings().setValue("album_list/view", 0);
    press("album_views", "Add");
    table("album_views")->item(6, 0)->setText("by letter");
    table("album_views")->item(6, 1)->setText("$left(%artist%,1)|%title%");
    table("album_views")->setCurrentCell(6, 0);
    for (int i = 0; i < 6; ++i) press("album_views", "Up");
    box("album_counts")->setChecked(false);
    shot("-album.png");
    apply();
    auto* view = a->findChild<QComboBox*>();
    CHECK(view->count() == 7 && view->itemText(0) == "by letter" && view->currentText() == "by artist/album"); // what it showed
    CHECK(entries() == "All Music: Abe - One|Abe - Two|Zed - Two" && c->settings().value("album_list/view").toInt() == 1);
    view->setCurrentIndex(0);
    CHECK(entries() == "All Music: A|Z");
    // Clicks
    const auto select = [&](int i) { a->tree()->setCurrentIndex(a->tree()->model()->index(i, 0, allMusic(a))); };
    const auto at = [&](int i) { return a->tree()->visualRect(a->tree()->model()->index(i, 0, allMusic(a))).center(); };
    pick("album_list/double_click", "send");
    pick("album_list/middle_click", "new");
    apply();
    select(0);
    emit a->tree()->doubleClicked(a->tree()->currentIndex());
    CHECK(lists_() == first + "=3" && !a->tree()->expandsOnDoubleClick());
    click(a->tree()->viewport(), Qt::MiddleButton, at(1));
    CHECK(lists_() == first + "=3|Z=1" && c->active() != mine);
    c->setActive(mine);
    doubleClick(a->tree()->viewport(), at(1));
    CHECK(lists_() == first + "=1|Z=1");
    select(0);
    enter(a->tree());
    CHECK(lists_() == first + "=3|Z=1");
    // The playlist for what is selected
    box("album_list/playlist")->setChecked(true);
    box("album_list/playlist_show")->setChecked(false);
    pick("album_list/double_click", "");
    apply();
    select(1);
    CHECK(until([&] { return lists_() == first + "=3|Z=1|Library view=1"; }) && c->active() == mine);
    p.findChild<QLineEdit*>("album_list/playlist_name")->setText("Z");
    box("album_list/playlist_show")->setChecked(true);
    apply();
    select(0);
    CHECK(until([&] { return lists_() == first + "=3|Z=3|Library view=1" && c->active() != mine; }));
    enter(a->tree()); // opens it
    CHECK(a->tree()->isExpanded(a->tree()->currentIndex()));
    one->click();
    apply();
    CHECK(entries() == "All Music (4): Abe - One (2)|Abe - Two (1)|Zed - Two (1)" && view->count() == 6);
    auto now = before();
    now.remove("playlist");
    auto then = usual;
    then.remove("playlist");
    then["album_list/view"] = 0;
    CHECK(now == then);

    // Facets
    c->setActive(mine);
    p.showPage("Facets");
    CHECK(table("facet_columns")->rowCount() == 3 && box("facets/playlist")->isChecked());
    table("facet_columns")->setCurrentCell(0, 0);
    press("facet_columns", "Remove");
    p.findChild<QLineEdit*>("facets/playlist_name")->setText("Chosen");
    pick("facets/middle_click", "add");
    shot("-facets.png");
    apply();
    CHECK(f->fields().size() == 2 && f->fields()[0].title == "Album artist" && until([&] { return !f->busy() && f->column(0)->model()->rowCount() == 3; }));
    box("facets/playlist")->setChecked(false);
    pick("facets/double_click", "send");
    apply();
    const auto spot = [&](int row) { return f->column(0)->visualRect(f->column(0)->model()->index(row, 0)).center(); };
    click(f->column(0)->viewport(), Qt::MiddleButton, spot(2)); // Zed
    CHECK(count(*c) == 4);
    doubleClick(f->column(0)->viewport(), spot(1));
    CHECK(until([&] { return count(*c) == 3; }) && !lists_().contains("Chosen"));
    box("facets/playlist")->setChecked(true);
    pick("facets/double_click", "");
    apply();
    f->column(0)->setCurrentIndex(f->column(0)->model()->index(2, 0));
    CHECK(until([&] { return lists_().contains("Chosen=1"); }));
    f->setFields({{"Genre", "%genre%"}}); // by its own menu
    emit c->styleChanged();
    CHECK(f->fields().size() == 1);
    one->click();
    apply();
    CHECK(f->fields() == Facets::usual());

    // The playlist
    p.showPage("Playlist View");
    auto *group = p.findChild<QLineEdit*>("group");
    auto* grouping = p.findChild<QComboBox*>("grouping");
    CHECK(grouping->currentText() == "None" && table("columns")->rowCount() == 5);
    grouping->setCurrentIndex(1);
    emit grouping->activated(1);
    CHECK(group->text() == kAlbumHeader && table("columns")->rowCount() == 6); // with covers
    grouping->setCurrentIndex(0);
    emit grouping->activated(0);
    CHECK(group->text().isEmpty() && table("columns")->rowCount() == 5);
    group->setText("%genre%");
    CHECK(grouping->currentText() == "Custom");
    table("columns")->setCurrentCell(0, 0);
    press("columns", "Remove");
    shot("-playlist.png");
    apply();
    CHECK(c->settings().value("playlist_group") == "%genre%" && loadColumns(c->settings()).size() == 4);
    one->click();
    CHECK(grouping->currentText() == "None" && table("columns")->rowCount() == 5);
    apply();

    // Files from other programs
    const QStringList files{wav("x.wav", 3), wav("y.wav", 3)};
    c->setActive(mine);
    const size_t had = count(*c);
    CHECK(QDir().mkpath(qt(path("empty"))));
    c->openFromOutside({qt(path("empty"))});
    until([] { return false; }, 200);
    CHECK(c->active() == mine && !lists_().contains("Opened files"));
    p.showPage("Shell Integration");
    CHECK(radio("open_playlist")->isChecked() && p.findChild<QTreeWidget*>("file_types")->isHidden()); // no menu entry
    shot("-shell-none.png");
    radio("open_add")->setChecked(true);
    apply();
    CHECK(!c->openFromOutside(files) && until([&] { return count(*c) == had + 2; }) && c->state() == State::Stopped);
    one->click();
    apply();
    CHECK(c->openFromOutside(files) && until([&] { return c->state() == State::Playing && count(*c) == 2; }) && c->active() != mine && lists_().contains("Opened files=2"));
    CHECK(c->lists().find(mine)->items.size() == had + 2);
    c->openFromOutside({qt(path("empty"))});
    until([] { return false; }, 200);
    CHECK(count(*c) == 2);
    c->setActive(mine);
    radio("open_replace")->setChecked(true);
    apply();
    CHECK(c->openFromOutside({files[1]}) && until([&] { return count(*c) == 1 && c->active() == mine && c->track() && c->track()->path == std8(files[1]); }));
    c->stop();

    // Everything at once
    p.findChild<QCheckBox*>("keep_awake")->setChecked(true);
    p.findChild<QLineEdit*>("window_title")->setText("%title%");
    radio("viewers_playing")->setChecked(true);
    box("check_certificates")->setChecked(false);
    p.findChild<QLineEdit*>("exclude")->setText("*.ogg");
    apply();
    CHECK(c->settings().value("window_title") == "%title%");
    const auto answer = [&](QMessageBox::StandardButton b) { QTimer::singleShot(50, &p, [&p, b] { auto* ask = p.findChild<QMessageBox*>("ask_reset"); CHECK(ask); ask->button(b)->click(); }); p.findChild<QPushButton*>("reset_all")->click(); };
    answer(QMessageBox::Cancel);
    CHECK(radio("open_replace")->isChecked());
    answer(QMessageBox::Yes);
    CHECK(radio("open_playlist")->isChecked() && c->settings().value("window_title") == "%title%"); // not applied yet
    apply();
    now = before();
    for (const auto& [key, value] : usual.asKeyValueRange())
        if (key != "playlist" && key != "device" && now.value(key) != value) { std::fprintf(stderr, "%s: %s, was %s\n", qPrintable(key), qPrintable(now.value(key).toString()), qPrintable(value.toString())); CHECK(!"as it was"); }
    CHECK(c->library().folders().size() == 1);
    p.reject();

    // Which files open with the player
    write(qt(path("data/applications/org.example.player.desktop")), "[Desktop Entry]\nMimeType=inode/directory;audio/flac;audio/x-flac;audio/mpeg;audio/x-wav;audio/wav;\n");
    write(qt(path("share/applications/other.desktop")), "[Desktop Entry]\n");
    write(qt(path("share/applications/mimeapps.list")), "[Default Applications]\naudio/flac=other.desktop\n");
    const QByteArray mineOnly = "# mine\n[Added Associations]\naudio/mpeg=gone.desktop;\n\n[Default Applications]\ntext/plain=kate.desktop\naudio/mpeg=gone.desktop;other.desktop;\n\n[Removed Associations]\nimage/png=x.desktop;\n";
    write(lists, mineOnly);
    PreferencesDialog q(c.get(), &w);
    q.setAttribute(Qt::WA_DeleteOnClose, false);
    q.resize(960, 700);
    q.showPage("Shell Integration");
    q.show();
    auto* types = q.findChild<QTreeWidget*>("file_types");
    if (QFile::exists("/.flatpak-info")) { // where this is built as a Flatpak, too
        CHECK(types->isHidden() && whyNoFileTypes().contains("Flatpak"));
        return;
    }
    const auto confirm = [&] { q.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); };
    CHECK(types->isVisible() && types->topLevelItemCount() == 3); // no folders, and each once
    const auto checked = [&] { int n = 0; for (int i = 0; i < 3; ++i) n += types->topLevelItem(i)->checkState(0) == Qt::Checked; return n; };
    confirm();
    CHECK(checked() == 0 && read(lists) == mineOnly);
    const auto all = [&](const QString& text) { for (auto* b : q.findChildren<QPushButton*>()) if (b->text() == text && b->isVisible()) b->click(); };
    all("All");
    if (const QString s = qEnvironmentVariable("LV_SHOT"); !s.isEmpty()) q.grab().save(s + "-shell.png");
    confirm();
    const QByteArray ours = read(lists);
    CHECK(checked() == 3 && ours.contains("\naudio/mpeg=org.example.player.desktop;gone.desktop;other.desktop;\n") && ours.contains("\naudio/flac=org.example.player.desktop;\n") && ours.contains("\naudio/wav=org.example.player.desktop;\n"));
    CHECK(ours.startsWith("# mine\n[Added Associations]\naudio/mpeg=gone.desktop;\n\n[Default Applications]\n") && ours.endsWith("\n[Removed Associations]\nimage/png=x.desktop;\n") && ours.contains("\ntext/plain=kate.desktop\n"));
    all("None");
    confirm();
    CHECK(checked() == 0 && read(lists) == mineOnly); // as it was before
    CHECK(QFile::remove(lists));
    setFileTypes({"audio/flac"}, {});
    CHECK(read(lists) == "[Default Applications]\naudio/flac=org.example.player.desktop;\n");
}

static void files() {
    convertedOnce();
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("one.wav", 1), wav("two.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2; }));
    const auto tracks = [&] { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(c->active())->items) t.push_back(i.track); return t; };

    ConverterDialog d(c.get(), tracks(), &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    CHECK(d.current()["format"] == "flac");
    QJsonObject o = d.current();
    o["folder"] = qt(path("converted"));
    o["pattern"] = "new/%filename%";
    d.show(o);
    CHECK(d.current() == o);
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };
    CHECK(finish(convertTracks(c.get(), tracks(), o, &w)).isEmpty());
    CHECK(*library::readTracks(path("converted/new/two.flac"))[0].information("codec") == "FLAC");
    CHECK(finish(convertTracks(c.get(), tracks(), o, &w)).count("exists") == 2); // nothing is replaced unasked
    { // FLAC's level, which presets keep
        auto *level = d.findChild<QSpinBox*>("level");
        auto *format = d.findChild<QComboBox*>("format");
        auto *presets = d.findChild<PresetList*>();
        CHECK(!level->isHidden() && level->value() == 8 && o["level"] == 8);
        level->setValue(0);
        presets->save("Fast");
        QJsonObject fast = QJsonDocument::fromJson(c->settings().value("converter/presets").toByteArray()).object()["Fast"].toObject();
        CHECK(fast["level"] == 0);
        fast["pattern"] = "fast/%filename%";
        CHECK(finish(convertTracks(c.get(), tracks(), fast, &w)).isEmpty());
        CHECK(QFileInfo(qt(path("converted/fast/one.flac"))).size() > QFileInfo(qt(path("converted/new/one.flac"))).size());
        fast.remove("level"); // from before there were levels
        d.show(fast);
        CHECK(level->value() == 8);
        presets->load();
        CHECK(level->value() == 0);
        format->setCurrentIndex(format->findData("alac"));
        CHECK(level->isHidden());
        d.show(o);
        CHECK(!level->isHidden() && d.current() == o);
        c->settings().remove("converter/presets");
    }
    { // Lossy to lossy: a note in the window, and a question before it starts
        const auto lossy = [](const char* codec, const char* encoding = "lossy") { auto t = std::make_shared<core::Track>(); t->path = path("one.wav"); t->info = core::Fields::List{{"codec", codec}, {"encoding", encoding}}; return core::TrackRef(t); };
        const core::TrackRef mp3 = lossy("MP3"), wave = tracks()[0];
        CHECK(lossySources({mp3, wave, lossy("AAC"), mp3, lossy("DTS", "lossless"), lossy("USF"), lossy("WMA Lossless")}) == (std::map<QString, size_t>{{"MP3", 2}, {"AAC", 1}}));
        std::vector<size_t> went;
        const auto ask = [&](const std::vector<core::TrackRef>& t, const QJsonObject& how, const char* button) {
            went.clear();
            confirmConversion(t, how, &w, [&](const auto& these) { went.push_back(these.size()); });
            QPointer<QMessageBox> box = w.findChild<QMessageBox*>("lossy_again");
            if (!box) return false;
            CHECK(went.empty() && box->defaultButton() == box->button(QMessageBox::Cancel));
            bool there = false;
            for (auto* b : box->buttons()) if (b->text().remove('&') == button) { there = true; b->click(); break; }
            if (!there) box->reject();
            CHECK(until([&] { return !box; }));
            return there;
        };
        const QJsonObject opus{{"format", "opus"}};
        CHECK(!ask({mp3}, {{"format", "flac"}}, "") && went.size() == 1 && !ask({wave}, opus, "") && went.size() == 1);
        CHECK(ask({mp3}, opus, "Cancel") && went.empty() && ask({mp3, wave}, opus, "Convert anyway") && went == std::vector<size_t>{2});
        CHECK(ask({mp3, wave}, opus, "Only the lossless ones") && went == std::vector<size_t>{1});
        CHECK(!ask({mp3}, opus, "Only the lossless ones") && !ask({mp3, wave}, {{"format", "opus"}, {"join", 2}}, "Only the lossless ones") && went.empty());
        CHECK(ask({mp3}, {{"format", "custom"}, {"command", "mpcenc - %d"}, {"extension", "mpc"}}, "Cancel") && !ask({mp3}, {{"format", "custom"}, {"command", "wavpack - %d"}, {"extension", "wv"}}, ""));
        ConverterDialog again(c.get(), {mp3, wave}, &w);
        again.setAttribute(Qt::WA_DeleteOnClose, false);
        auto* note = again.findChild<QLabel*>("lossy_note");
        auto* format = again.findChild<QComboBox*>("format");
        format->setCurrentIndex(format->findData("flac"));
        CHECK(note->isHidden());
        format->setCurrentIndex(format->findData("mp3"));
        CHECK(!note->isHidden() && note->text().contains("MP3"));
        again.QDialog::show();
        const auto before = c->settings().value("converter/last");
        for (auto* b : again.findChildren<QPushButton*>()) if (b->text().remove('&') == "Convert") b->click();
        auto* box = again.findChild<QMessageBox*>("lossy_again");
        CHECK(box && again.isVisible());
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) { QApplication::processEvents(); CHECK(again.grab().save(to + "/lossy_note.png") && box->grab().save(to + "/lossy_question.png")); }
        box->reject();
        CHECK(again.isVisible() && c->settings().value("converter/last") == before);
        again.close();
        format = d.findChild<QComboBox*>("format");
        format->setCurrentIndex(format->findData("mp3"));
        CHECK(d.findChild<QLabel*>("lossy_note")->isHidden()); // only WAV files
        d.show(o);
    }
    { // MP3's profiles
        auto *profile = d.findChild<QComboBox*>("profile"), *format = d.findChild<QComboBox*>("format");
        auto* bitrate = d.findChild<QSpinBox*>("bitrate");
        const auto choose = [&](const QString& name) { const int i = profile->findText(name, Qt::MatchStartsWith); CHECK(i >= 0); profile->setCurrentIndex(i); return d.current(); };
        CHECK(profile->isHidden());
        format->setCurrentIndex(format->findData("mp3"));
        CHECK(!profile->isHidden() && bitrate->isHidden() && profile->currentText().startsWith("V0 ") && d.current()["quality"] == 0 && d.current()["bitrate"] == 0);
        std::map<QString, qint64> size;
        const std::vector<core::TrackRef> noise{std::make_shared<core::Track>(library::readTracks(std8(wav("noise.wav", 3, 44100, true)))[0])}; // lower rates cannot have the highest bitrates
        for (const QString name : {"V0", "V2", "V6", "320", "128"}) {
            QJsonObject one = choose(name);
            CHECK(one["bitrate"].toInt() == (name[0] == 'V' ? 0 : name.toInt()) && one["quality"].toInt() == (name[0] == 'V' ? name.mid(1).toInt() : 0));
            one["pattern"] = name + "/%filename%";
            CHECK(finish(convertTracks(c.get(), noise, one, &w)).isEmpty());
            const QString made = qt(path("converted/")) + name + "/noise.mp3";
            size[name] = QFileInfo(made).size();
            if (name[0] != 'V') CHECK(std::abs(std::stoi(std::string(*library::readTracks(std8(made))[0].information("bitrate"))) - name.toInt()) <= name.toInt() / 20);
            choose("V4");
            d.show(one);
            CHECK(d.current() == one && bitrate->isHidden());
            QMenu menu;
            c->settings().setValue("converter/last", QJsonDocument(one).toJson());
            addConvertActions(&menu, c.get(), tracks(), &w);
            CHECK(menu.actions()[0]->text() == "Quick convert (MP3 " + name + (name[0] == 'V' ? ")" : " CBR)"));
        }
        CHECK(size["V6"] < size["V2"] && size["V2"] <= size["V0"] && size["V0"] < size["320"] && size["128"] < size["320"]);
        CHECK(choose("Other")["bitrate"] == 192 && !bitrate->isHidden());
        QJsonObject old = d.current(); // from before there were profiles
        old.remove("quality");
        for (const auto& [kbits, name] : std::vector<std::pair<int, QString>>{{0, "V0"}, {192, "192"}, {200, "Other"}}) {
            old["bitrate"] = kbits;
            d.show(old);
            CHECK(profile->currentText().startsWith(name) && d.current()["bitrate"] == kbits && bitrate->isHidden() == (kbits != 200));
        }
        format->setCurrentIndex(format->findData("opus"));
        CHECK(profile->isHidden() && !bitrate->isHidden() && !d.current().contains("quality"));
        c->settings().remove("converter/last");
        d.show(o);
        CHECK(profile->isHidden() && bitrate->isHidden() && d.current() == o);
    }
    { // The official programs, with the same settings
        auto *encoder = d.findChild<QComboBox*>("encoder"), *format = d.findChild<QComboBox*>("format"), *profile = d.findChild<QComboBox*>("profile");
        CHECK(!encoder->isHidden() && encoder->currentIndex() == 0 && encoder->itemText(1).startsWith("flac (") && o["official"] == false); // FFmpeg at first
        format->setCurrentIndex(format->findData("aac"));
        CHECK(encoder->isHidden() && !d.current().contains("official"));
        format->setCurrentIndex(format->findData("mp3"));
        CHECK(!encoder->isHidden() && encoder->itemText(1).startsWith("lame ("));
        encoder->setCurrentIndex(1);
        CHECK(!profile->isHidden());
        profile->setCurrentIndex(profile->findData(2));
        QJsonObject one = d.current();
        CHECK(one["official"] == true && one["quality"] == 2);
        // A stand-in, which writes down how it was called
        const QByteArray before = qgetenv("PATH");
        CHECK(QDir().mkpath(qt(path("programs"))));
        QFile lame(qt(path("programs/lame")));
        CHECK(encoder->itemText(1).contains("not installed") == QStandardPaths::findExecutable("lame").isEmpty());
        CHECK(lame.open(QIODevice::WriteOnly) && lame.write("#!/bin/sh\necho \"$1 $2 $3\" > \"$0.called\"\ncp \"$4\" \"$5\"\n") > 0);
        lame.close();
        CHECK(lame.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        bridge::setEnvironment("PATH", QByteArray::fromStdString(path("programs")) + ":" + before);
        one["pattern"] = "official/%filename%";
        CHECK(finish(convertTracks(c.get(), {tracks()[0]}, one, &w)).isEmpty() && QFile::exists(qt(path("converted/official/one.mp3"))));
        QFile called(qt(path("programs/lame.called")));
        CHECK(called.open(QIODevice::ReadOnly) && called.readAll() == "--quiet -V 2\n");
        d.show(o);
        CHECK(encoder->currentIndex() == 0);
        d.show(one);
        CHECK(d.current() == one && encoder->currentIndex() == 1 && encoder->itemText(1) == "lame (official program)");
        bridge::setEnvironment("PATH", before);
        c->settings().setValue("converter/last", QJsonDocument(one).toJson());
        QMenu menu;
        addConvertActions(&menu, c.get(), tracks(), &w);
        CHECK(menu.actions()[0]->text() == "Quick convert (MP3 V2, lame)");
        c->settings().remove("converter/last");
        d.show(o);
        CHECK(d.current() == o);
    }
    { // Several at once, each with its own progress and speed
        std::vector<core::TrackRef> many;
        for (int i = 0; i < 6; ++i) many.push_back(std::make_shared<core::Track>(library::readTracks(std8(wav("long" + std::to_string(i) + ".wav", 240, 44100, true)))[0]));
        QJsonObject one = o;
        one["pattern"] = "many/%filename%";
        ProgressDialog* p = convertTracks(c.get(), many, one, &w);
        CHECK(p);
        p->setAttribute(Qt::WA_DeleteOnClose, false);
        const auto labels = [&] { QStringList all; for (auto* l : p->findChildren<QLabel*>()) all += l->text(); return all; };
        size_t most = 0; // of the lines with a name, a part that is done, and a speed
        bool whole = false;
        const std::string picture = qEnvironmentVariable("LUVAR_PICTURES").toStdString();
        CHECK(until([&] {
            size_t now = 0;
            for (auto* bar : p->findChildren<QProgressBar*>("file")) now += bar->isVisible() && bar->value() > 0 && bar->value() < 1000;
            const QStringList texts = labels();
            if (now > most && !picture.empty()) p->grab().save(qt(picture + "/converting.png"));
            if (texts.filter(QRegularExpression("^long\\d\\.flac$")).size() >= qsizetype(now) && texts.filter(QRegularExpression("^[\\d.]+x realtime$")).size() >= qsizetype(now)) most = std::max(most, now);
            whole |= !texts.filter(QRegularExpression("^\\d of 6 tracks, [\\d.]+x realtime, [\\d:]+ left$")).isEmpty();
            return p->finished();
        }, 60000));
        CHECK(whole && most >= std::min<size_t>(2, std::thread::hardware_concurrency()));
        CHECK(p->problems().isEmpty() && !labels().filter(QRegularExpression("^Done: 24:00 of sound in [\\d:]+, [\\d.]+x realtime$")).isEmpty());
        for (auto* bar : p->findChildren<QProgressBar*>("file")) CHECK(!bar->isVisible());
        delete p;
        CHECK(finish(convertTracks(c.get(), many, one, &w)).count("exists") == 6);
        for (int i = 0; i < 6; ++i) CHECK(QFile::remove(qt(path("long" + std::to_string(i) + ".wav"))));
    }
    { // Beside the originals, which stay whatever is chosen
        auto* beside = d.findChild<QCheckBox*>("beside");
        auto* folder = d.findChild<QLineEdit*>("folder");
        CHECK(!beside->isChecked() && folder->isEnabled() && o["beside"] == false);
        beside->setChecked(true);
        const QJsonObject next = d.current();
        CHECK(!folder->isEnabled() && next["beside"] == true && next["folder"] == o["folder"]);
        CHECK(finish(convertTracks(c.get(), tracks(), next, &w)).isEmpty() && QFile::exists(qt(path("one.flac"))) && QFile::exists(qt(path("two.flac"))));
        const auto content = [&](const char* name) { QFile f(qt(path(name))); CHECK(f.open(QIODevice::ReadOnly)); return f.readAll(); };
        const QByteArray one = content("one.wav"), two = content("two.wav");
        QJsonObject over = next;
        over["format"] = "wav";
        over["bits"] = 24;
        over["overwrite"] = true;
        CHECK(finish(convertTracks(c.get(), tracks(), over, &w)).count("would replace an original") == 2);
        over["pattern"] = "$if($strcmp(%filename%,one),two,three)"; // the first would replace the other's
        CHECK(finish(convertTracks(c.get(), tracks(), over, &w)).count("would replace an original") == 1 && QFile::exists(qt(path("three.wav"))));
        CHECK(content("one.wav") == one && content("two.wav") == two);
        for (const char* made : {"one.flac", "two.flac", "three.wav"}) CHECK(QFile::remove(qt(path(made))));
        d.show(o);
        CHECK(!beside->isChecked() && folder->isEnabled() && d.current() == o);
    }
    { // Joined into one file, which still has the tracks
        auto *join = d.findChild<QComboBox*>("join"), *format = d.findChild<QComboBox*>("format");
        auto *each = d.findChild<QLineEdit*>("pattern"), *one = d.findChild<QLineEdit*>("joined_pattern");
        CHECK(!each->isHidden() && one->isHidden());
        join->setCurrentIndex(2);
        CHECK(each->isHidden() && !one->isHidden() && one->text().contains("%album%") && format->currentIndex() == 0);
        one->setText("whole");
        const QJsonObject whole = d.current();
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) { d.QDialog::show(); CHECK(d.grab().save(to + "/converter.png")); d.hide(); }
        CHECK(whole["pattern"] == "new/%filename%" && finish(convertTracks(c.get(), tracks(), whole, &w)).isEmpty());
        const auto parts = library::readTracks(path("converted/whole.flac"));
        CHECK(parts.size() == 2 && std::abs(parts[1].start() - 1) < 0.001 && std::abs(parts[1].length - 1) < 0.001);
        join->setCurrentIndex(0);
        CHECK(!each->isHidden() && d.current()["joined_pattern"] == "whole");
    }

    { // A program as the encoder. Its settings stay while another format is looked at
        auto *format = d.findChild<QComboBox*>("format");
        auto *command = d.findChild<QLineEdit*>("command"), *extension = d.findChild<QLineEdit*>("extension"), *each = d.findChild<QLineEdit*>("pattern");
        const QJsonObject before = d.current();
        CHECK(command->isHidden() && extension->isHidden() && !before.contains("command"));
        format->setCurrentIndex(format->findData("custom"));
        CHECK(!command->isHidden() && !extension->isHidden());
        each->setText("by %filename%");
        const auto known = d.findChild<QPushButton*>("examples")->menu()->actions();
        CHECK(known.size() > 4);
        for (auto* a : known) {
            a->trigger();
            convert::Encoding e;
            e.format = "custom";
            e.command = d.current()["command"].toString().toStdString();
            e.extension = d.current()["extension"].toString().toStdString();
            CHECK(convert::extension(e) == "." + e.extension); // it would work
        }
        command->setText("sh -c 'cat > \"$0\"' %d");
        extension->setText("wav");
        const QJsonObject custom = d.current();
        if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) { d.QDialog::show(); CHECK(d.grab().save(to + "/converter_command.png")); d.hide(); }
        CHECK(finish(convertTracks(c.get(), tracks(), custom, &w)).isEmpty() && library::readTracks(path("converted/by one.wav"))[0].length == 1);
        c->settings().setValue("converter/last", QJsonDocument(custom).toJson());
        QMenu menu;
        addConvertActions(&menu, c.get(), tracks(), &w);
        CHECK(menu.actions()[0]->text() == "Quick convert (sh)");
        d.show(before);
        CHECK(command->isHidden() && d.current() == before);
        format->setCurrentIndex(format->findData("custom"));
        CHECK(command->text() == custom["command"].toString());
        d.show(custom);
        CHECK(d.current() == custom);
        d.show(before);
        c->settings().remove("converter/last");
    }

    c->settings().setValue("file_operations/move/others", false); // the test's own files
    // Moving: the preview says what happens, and playlists follow
    FileOperationsDialog m(c.get(), tracks(), FileOperationsDialog::Kind::Move, &w);
    m.setAttribute(Qt::WA_DeleteOnClose, false);
    m.findChild<QLineEdit*>("folder")->setText("");
    m.findChild<QLineEdit*>("pattern")->setText("x/%filename%");
    m.preview();
    CHECK(!m.start());
    { // The files are listed before there is a folder, too
        auto* l = m.findChild<QTreeWidget*>("preview");
        CHECK(l->topLevelItemCount() == 2 && l->topLevelItem(1)->text(0) == "Not yet" && l->topLevelItem(1)->text(1) == qt(path("two.wav")) && l->topLevelItem(1)->text(2) == "Choose a destination folder.");
    }
    CHECK(QDir(g_dir->path()).mkpath("moved/x") && QFile::copy(qt(path("one.wav")), qt(path("moved/x/two.wav"))));
    m.findChild<QLineEdit*>("folder")->setText(qt(path("moved")));
    m.preview();
    auto* rows = m.findChild<QTreeWidget*>("preview");
    CHECK(rows->topLevelItemCount() == 2 && rows->topLevelItem(0)->text(0) == "Move" && rows->topLevelItem(1)->text(0) == "Conflict");
    { // which keeps all from running
        const auto says = [&](const QString& what) { for (auto* l : m.findChildren<QLabel*>()) if (l->text().contains(what)) return true; return false; };
        QPushButton* run = nullptr;
        for (auto* b : m.findChildren<QPushButton*>()) if (b->text() == "Run") run = b;
        CHECK(run && !run->isEnabled() && !m.start() && says("file conflict") && QFile::exists(qt(path("one.wav"))));
        m.findChild<QLineEdit*>("pattern")->setText("x/same"); // as each other
        m.preview();
        CHECK(!run->isEnabled() && rows->topLevelItem(1)->text(0) == "Conflict" && !m.start());
        m.findChild<QLineEdit*>("pattern")->setText("x/%filename%");
        CHECK(QFile::remove(qt(path("moved/x/two.wav"))));
        m.preview();
        CHECK(run->isEnabled() && !says("file conflict"));
    }
    CHECK(finish(m.start()).isEmpty());
    CHECK(tracks()[0]->path == path("moved/x/one.wav") && tracks()[1]->path == path("moved/x/two.wav"));
    CHECK(QFile::exists(qt(path("moved/x/one.wav"))) && !QFile::exists(qt(path("one.wav"))));

    // Copying only the files, whatever the pattern says
    FileOperationsDialog f(c.get(), tracks(), FileOperationsDialog::Kind::Copy, &w);
    f.setAttribute(Qt::WA_DeleteOnClose, false);
    f.findChild<QLineEdit*>("folder")->setText(qt(path("flat")));
    f.findChild<QCheckBox*>("flat")->setChecked(true);
    CHECK(!f.findChild<QLineEdit*>("pattern")->isEnabled());
    const auto wrote = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->toShow(); CHECK(p->findChild<QPushButton*>("open_folder")->isHidden() == s.isEmpty()); delete p; return s; };
    CHECK(wrote(f.start()).startsWith(qt(path("flat/"))) && QFile::exists(qt(path("flat/one.wav"))) && QFile::exists(qt(path("flat/two.wav"))));
    {
        const QJsonObject o{{"format", "wav"}, {"folder", qt(path("shown"))}, {"pattern", "%filename%"}};
        CHECK(wrote(convertTracks(c.get(), tracks(), o, &w)).startsWith(qt(path("shown/"))));
        CHECK(wrote(convertTracks(c.get(), tracks(), o, &w)).isEmpty()); // they exist, so nothing is written
    }

    FileOperationsDialog r(c.get(), tracks(), FileOperationsDialog::Kind::Rename, &w);
    r.setAttribute(Qt::WA_DeleteOnClose, false);
    r.findChild<QLineEdit*>("pattern")->setText("%filename%/x");
    r.preview();
    CHECK(!r.start());
    { // All files are listed, also those that have their name already
        const auto list = [&](const char* pattern) {
            r.findChild<QLineEdit*>("pattern")->setText(pattern);
            r.preview();
            QStringList out;
            auto* l = r.findChild<QTreeWidget*>("preview");
            for (int i = 0; i < l->topLevelItemCount(); ++i) out.append(l->topLevelItem(i)->text(0) + " " + QFileInfo(l->topLevelItem(i)->text(1)).fileName());
            return out;
        };
        CHECK(list("$if($strcmp(%filename%,two),2,%filename%)") == QStringList({"Rename two.wav", "Unchanged one.wav"}));
        CHECK(list("%filename%") == QStringList({"Unchanged one.wav", "Unchanged two.wav"}) && !r.start());
        CHECK(r.findChild<QTreeWidget*>("preview")->topLevelItem(0)->text(2) == "Already matches, not moving or overwriting this file");
    }
    r.findChild<QLineEdit*>("pattern")->setText("%filename% again");
    r.preview();
    CHECK(finish(r.start()).isEmpty() && tracks()[0]->path == path("moved/x/one again.wav") && tracks()[1]->path == path("moved/x/two again.wav"));

    // Presets
    const auto names = [](QDialog& of) { QStringList n; auto* l = of.findChild<QListWidget*>("presets"); for (int i = 0; i < l->count(); ++i) n.append(l->item(i)->text()); return n; };
    const auto choose = [](QDialog& of, int i) { of.findChild<QListWidget*>("presets")->setCurrentRow(i); return of.findChild<PresetList*>(); };
    {
        FileOperationsDialog p(c.get(), tracks(), FileOperationsDialog::Kind::Copy, &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(names(p).isEmpty() && p.current()["pattern"].toString().contains("%title%") && !p.current()["others"].toBool());
        const QJsonObject phone{{"folder", qt(path("phone"))}, {"pattern", "a/%filename%"}, {"flat", false}, {"others", false}, {"portable", true}};
        p.show(phone);
        CHECK(p.current() == phone && p.findChild<QLineEdit*>("pattern")->isEnabled());
        p.findChild<PresetList*>()->save("Phone & car");
        p.findChild<QLineEdit*>("pattern")->setText("b/%filename%");
        p.findChild<PresetList*>()->save("Another");
        CHECK(names(p) == QStringList({"Another", "Phone & car"}));
        p.QDialog::show();
        CHECK(p.findChild<QListWidget*>("presets")->viewport()->height() > 3 * p.fontMetrics().height()); // room for some
        choose(p, 1)->load();
        CHECK(p.current() == phone && p.findChild<QTreeWidget*>("preview")->topLevelItem(0)->text(2) == qt(path("phone/a/one again.wav")));
        p.findChild<QCheckBox*>("flat")->setChecked(true);
        choose(p, 1)->save("Phone & car"); // in its place
        CHECK(names(p).size() == 2);
        choose(p, 0)->remove();
        CHECK(names(p) == QStringList("Phone & car"));
        p.findChild<PresetList*>()->remove(); // nothing is chosen
        CHECK(names(p).size() == 1);
    }
    {
        FileOperationsDialog other(c.get(), tracks(), FileOperationsDialog::Kind::Move, &w);
        other.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(names(other).isEmpty()); // each kind has its own
        FileOperationsDialog rename(c.get(), tracks(), FileOperationsDialog::Kind::Rename, &w);
        rename.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(!rename.current().contains("folder"));
    }
    {
        QMenu menu;
        addFileActions(&menu, c.get(), tracks(), &w);
        QStringList entries;
        for (auto* a : menu.actions()) if (!a->isSeparator()) entries.append(a->text());
        CHECK(entries == QStringList({"Copy to...", "Move to...", "Rename to...", "Delete files...", "Copy: Phone && car..."}));
        menu.actions().last()->trigger();
        FileOperationsDialog* opened = nullptr;
        for (auto* x : w.findChildren<FileOperationsDialog*>()) if (x->isVisible()) opened = x;
        CHECK(opened && opened->current()["folder"] == qt(path("phone")) && opened->current()["flat"].toBool() && !QFile::exists(qt(path("phone"))));
        CHECK(finish(opened->start()).isEmpty() && QFile::exists(qt(path("phone/two again.wav"))));
        opened->close();
    }
    { // Those of the converter, also from before
        c->settings().setValue("converter/presets", QByteArray(R"({"Car":{"format":"mp3","bitrate":192,"folder":"/car","pattern":"%title%"}})"));
        ConverterDialog p(c.get(), tracks(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(names(p) == QStringList("Car"));
        choose(p, 0)->load();
        CHECK(p.current()["format"] == "mp3" && p.current()["bitrate"] == 192 && p.current()["folder"] == "/car");
        p.findChild<PresetList*>()->save("Opus");
        QMenu menu;
        addConvertActions(&menu, c.get(), tracks(), &w);
        QStringList entries;
        for (auto* a : menu.actions()) entries.append(a->text());
        CHECK(entries.contains("Car") && entries.contains("Opus"));
    }
}

static void rendering() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({wav("one.wav", 2), wav("two.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2; }));
    std::vector<core::TrackRef> tracks;
    for (auto& i : c->lists().find(c->active())->items) tracks.push_back(i.track);
    const auto box = [](QWidget& d, const char* name) { return d.findChild<QComboBox*>(name); };
    const auto choose = [](QComboBox* b, const QVariant& v) { const int i = b->findData(v); CHECK(i >= 0); b->setCurrentIndex(i); };
    const auto finish = [](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };

    RenderDialog d(c.get(), tracks, &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    QJsonObject o = d.current();
    CHECK(o["kind"] == "spectrum" && o["width"] == 1920 && o["rate"] == 60 && o["codec"] == "h264" && o["options"].toObject()["bars"] == 0);
    choose(box(d, "bars"), 40);
    choose(box(d, "size"), QSize(1280, 720));
    CHECK(d.current()["options"].toObject()["bars"] == 40);
    choose(box(d, "kind"), "vu_meter");
    CHECK(!box(d, "bars") && d.current()["options"].toObject().isEmpty());
    choose(box(d, "kind"), "spectrogram");
    choose(box(d, "speed"), 100);
    choose(box(d, "encoder"), "software");
    d.findChild<QLineEdit*>("folder")->setText(qt(path("videos")));
    o = d.current();
    RenderDialog again(c.get(), tracks, &w);
    again.setAttribute(Qt::WA_DeleteOnClose, false);
    again.show(o);
    CHECK(again.current() == o);

    // The window goes on meanwhile
    o["width"] = 320;
    o["height"] = 180;
    int turns = 0;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] { ++turns; });
    timer.start(1);
    auto* made = renderTracks(c.get(), tracks, o, &w);
    made->setAttribute(Qt::WA_DeleteOnClose, false);
    CHECK(until([&] { return made->finished(); }));
    const QString said = made->findChild<QLabel*>()->text();
    if (!QRegularExpression("^Done: 0:0[34] of video in [\\d:]+, [\\d.]+x realtime, with \\w+$").match(said).hasMatch()) { std::fprintf(stderr, "said: %s\n", qPrintable(said)); CHECK(false); }
    CHECK(made->toShow() == qt(path("videos/one.mp4")));
    CHECK(finish(made).isEmpty() && turns > 3);
    const auto one = library::readTracks(path("videos/one.mp4"));
    CHECK(one.size() == 1 && std::abs(one[0].length - 2) < 0.1 && QFile::exists(qt(path("videos/two.mp4"))));
    CHECK(finish(renderTracks(c.get(), tracks, o, &w)).count("exists") == 2); // nothing is replaced unasked
    o["overwrite"] = true;
    o["file"] = "mkv";
    CHECK(finish(renderTracks(c.get(), tracks, o, &w)).isEmpty() && QFile::exists(qt(path("videos/two.mkv"))));

    // Stopped: nothing half done stays
    c->addFiles({wav("long.wav", 300)}, c->active(), 2);
    CHECK(until([&] { return count(*c) == 3; }));
    o["width"] = 1920;
    o["height"] = 1080;
    auto* p = renderTracks(c.get(), {c->lists().find(c->active())->items[2].track}, o, &w);
    CHECK(until([&] { return QFile::exists(qt(path("videos/long.unfinished.mkv"))); }));
    { // How far it is, how fast it goes and how long it takes
        const QRegularExpression all("^long\\.mkv\n[\\d:]+ of 5:00, \\d+ pictures, \\d+ a second \\([\\d.]+x realtime\\)\n[\\d:]+ elapsed, [\\d:]+ left$");
        CHECK(until([&] { for (auto* l : p->findChildren<QLabel*>()) if (all.match(l->text()).hasMatch()) return true; return false; }, 30000));
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) p->grab().save(shot + "-making.png");
    }
    p->findChild<QPushButton*>("cancel")->click();
    finish(p);
    CHECK(!QFile::exists(qt(path("videos/long.unfinished.mkv"))) && !QFile::exists(qt(path("videos/long.mkv"))) && QFile::exists(qt(path("long.wav"))));
    p = renderTracks(c.get(), {c->lists().find(c->active())->items[2].track}, o, &w); // closed with its window
    CHECK(until([&] { return QFile::exists(qt(path("videos/long.unfinished.mkv"))); }));
    delete p;
    CHECK(!QFile::exists(qt(path("videos/long.unfinished.mkv"))));

    QMenu menu;
    addConvertActions(&menu, c.get(), tracks, &w);
    CHECK(menu.actions().last()->text() == "Video of a visualization...");

    // Those of components are drawn by their workers
    writeDll("foo_fake.dll");
    bridge::setEnvironment("LUVAR_FAKE_NO_DSPS", "1");
    bridge::setEnvironment("LUVAR_FAKE_PAGE", path("notes").c_str());
    c->installComponents({qt(path("foo_fake.dll"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    const QString kind = "component/foo_fake/0123456789abcdef0123456789abcdef";
    const std::string blob = "\x07";
    c->settings().setValue("visualisations/foo_fake/0123456789abcdef0123456789abcdef", QByteArray(blob.data(), 1));
    RenderDialog other(c.get(), tracks, &w);
    other.setAttribute(Qt::WA_DeleteOnClose, false);
    choose(box(other, "kind"), kind);
    choose(box(other, "encoder"), "software");
    other.findChild<QLineEdit*>("folder")->setText(qt(path("videos")));
    QJsonObject foreign = other.current();
    CHECK(foreign["kind"] == kind && foreign["options"].toObject().isEmpty());
    foreign["width"] = 320;
    foreign["height"] = 180;
    foreign["overwrite"] = true;
    CHECK(finish(renderTracks(c.get(), tracks, foreign, &w)).isEmpty());
    const auto film = library::readTracks(path("videos/one.mp4"));
    CHECK(film.size() == 1 && std::abs(film[0].length - 2) < 0.1);
    QFile f(qt(path("notes")));
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray notes = f.readAll();
    CHECK(notes.count("film60") == 2 && notes.contains("panel7") && !notes.contains("gap") && !notes.contains("late"));
    bridge::setEnvironment("LUVAR_FAKE_FILM_ENDS", "1"); // it crashes
    CHECK(finish(renderTracks(c.get(), {tracks[0]}, foreign, &w)).contains("one.mp4") && !QFile::exists(qt(path("videos/one.unfinished.mp4"))));
    bridge::setEnvironment("LUVAR_FAKE_FILM_ENDS", nullptr);
    { // Set up first, and the same worker makes both videos
        CHECK(QFile::remove(qt(path("notes"))));
        const auto noted = [&] { QFile f(qt(path("notes"))); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
        RenderDialog set(c.get(), tracks, &w);
        set.setAttribute(Qt::WA_DeleteOnClose, false);
        CHECK(set.findChild<Visualisation*>() && !set.findChild<ComponentVisual*>()); // ours
        choose(box(set, "kind"), "oscilloscope");
        choose(box(set, "ms"), 100);
        CHECK(set.findChild<Visualisation*>()->options()["ms"] == 100);
        set.show(foreign);
        set.QDialog::show();
        auto* shown = set.findChild<ComponentVisual*>();
        CHECK(shown && !set.findChild<Visualisation*>() && set.findChild<QPushButton*>("play")->isVisible());
        CHECK(until([&] { return !shown->view()->picture().isNull(); }));
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) set.grab().save(shot + "-set-up.png");
        choose(box(set, "size"), QSize(1080, 1920));
        CHECK(std::abs(shown->width() * 1920 - shown->height() * 1080) < 3000);
        CHECK(finish(renderTracks(c.get(), tracks, foreign, &w, shown)).isEmpty() && !shown->take());
        const QByteArray n = noted();
        CHECK(n.count("panel7") == 1 && n.count("film60") == 1 && !n.contains("gap") && !n.contains("late"));
        for (const char* f : {"videos/one.mp4", "videos/two.mp4"}) CHECK(library::readTracks(path(f)).size() == 1);
        bridge::setEnvironment("LUVAR_FAKE_FILM_ENDS", "1"); // it crashes in the first, and the second gets a new one
        RenderDialog crash(c.get(), tracks, &w);
        crash.setAttribute(Qt::WA_DeleteOnClose, false);
        crash.show(foreign);
        crash.QDialog::show();
        shown = crash.findChild<ComponentVisual*>();
        CHECK(until([&] { return !shown->view()->picture().isNull(); }));
        bridge::setEnvironment("LUVAR_FAKE_FILM_ENDS", nullptr);
        const QString problems = finish(renderTracks(c.get(), tracks, foreign, &w, shown));
        CHECK(problems.contains("one.mp4") && !problems.contains("two.mp4"));
    }
    p = renderTracks(c.get(), {c->lists().find(c->active())->items[2].track}, foreign, &w); // stopped while Wine starts
    until([] { return false; }, 30);
    delete p;
    CHECK(until([&] { return !QFile::exists(qt(path("videos/long.unfinished.mp4"))); })); // in the background
}

static void places() {
    bridge::setEnvironment("XDG_DATA_HOME", QByteArray::fromStdString(path("data")));
    CHECK(QDir(g_dir->path()).mkpath("gvfs/smb-share:server=nas,share=my%20music,user=me/Al bum") && QDir(g_dir->path()).mkpath("gvfs/sftp:host=box,user=me"));
    const QString gvfs = qt(path("gvfs"));
    const QByteArray mounts = "/dev/sda1 / ext4 rw 0 0\n//Server/Data /mnt/my\\040data cifs rw 0 0\n//server/deep/in/side /mnt/deep smb3 rw 0 0\n";
    const auto at = [&](const char* url) { return mountedPath(QUrl(url), gvfs, mounts); };
    CHECK(at("smb://NAS/My%20Music/Al%20bum/1%23.usf") == gvfs + "/smb-share:server=nas,share=my%20music,user=me/Al bum/1#.usf");
    CHECK(at("smb://me@nas/my%20music") == gvfs + "/smb-share:server=nas,share=my%20music,user=me");
    CHECK(at("sftp://box/home/a.flac") == gvfs + "/sftp:host=box,user=me/home/a.flac");
    CHECK(at("smb://server/data/a%20b.flac") == "/mnt/my data/a b.flac");
    CHECK(at("smb://server/deep/in/side/a.flac") == "/mnt/deep/a.flac" && at("smb://server/deep/in/sideways/a.flac").isEmpty());
    CHECK(at("smb://other/data/a.flac").isEmpty() && at("smb://nas/").isEmpty() && at("http://nas/a.flac").isEmpty());

    // Dropped from a file manager, which gives addresses
    CHECK(QDir(g_dir->path()).mkpath("run/gvfs/smb-share:server=nas,share=music"));
    CHECK(QFile::copy(wav("net.wav", 1), qt(path("run/gvfs/smb-share:server=nas,share=music/net 1.wav"))));
    bridge::setEnvironment("XDG_RUNTIME_DIR", QByteArray::fromStdString(path("run")));
    bridge::setEnvironment("DBUS_SESSION_BUS_ADDRESS", "disabled:"); // nobody is asked in tests, nor is a bus started
    auto c = open();
    TrackModel m(c.get(), nullptr);
    m.setItems({}, c->active());
    QMimeData drop;
    drop.setUrls({QUrl("smb://nas/music/net%201.wav"), QUrl("smb://nas/other/x.wav")});
    m.dropMimeData(&drop, Qt::CopyAction, 0, 0, {});
    CHECK(until([&] { return count(*c) == 1 && !c->messages().isEmpty(); }));
    CHECK(c->lists().find(c->active())->items[0].track->path == path("run/gvfs/smb-share:server=nas,share=music/net 1.wav"));
    CHECK(c->messages()[0].contains("smb://nas/other/x.wav"));

    // KDE's folder has another name each time. What is remembered leads there anyway
    const auto mount = [&](const char* name) { const QString at = qt(path("run/")) + name + "/smb/me@nas:445/my music"; CHECK(QDir().mkpath(at + "/Al bum")); CHECK(QFile::copy(wav("net.wav", 1), at + "/Al bum/1#.wav")); return at; };
    const QString first = mount("kio-fuse-aaaaaa"), kept = lasting(first + "/Al bum/1#.wav");
    CHECK(kept.endsWith("/shares/smb me@nas%3A445 my%20music/Al bum/1#.wav") && QFileInfo::exists(kept) && lasting(kept) == kept);
    CHECK(lasting(first) + "/Al bum/1#.wav" == kept && bringBack(kept));
    CHECK(lasting("/music/a.flac") == "/music/a.flac" && bringBack("/music/a.flac")); // whether that is there is not its matter
    const QString servers = qt(path("run/kio-fuse-aaaaaa/smb/me@nas:445"));
    CHECK(lasting(servers) == servers);
    CHECK(QDir(qt(path("run/kio-fuse-aaaaaa"))).removeRecursively());
    CHECK(!bringBack(kept) && !QFileInfo::exists(kept)); // nobody to ask
    const QString second = mount("kio-fuse-bbbbbb");
    CHECK(lasting(second + "/Al bum/1#.wav") == kept && QFileInfo::exists(kept) && bringBack(kept));

    // After its version 5.1.1 the folder is always the same. What was remembered before leads there, and stays the only path
    CHECK(QDir(qt(path("run/kio-fuse-bbbbbb"))).removeRecursively());
    const QString direct = qt(path("run/kio-fuse/smb/me@nas:445/my music/Al bum/1#.wav"));
    CHECK(!bringBack(direct));
    CHECK(mount("kio-fuse") + "/Al bum/1#.wav" == direct && lasting(direct) == kept && QFileInfo::exists(kept) && bringBack(kept) && bringBack(direct));
    const QString others = qt(path("run/kio-fusion/smb/me@nas/my music/1.wav"));
    CHECK(lasting(others) == others && bringBack(others) && whyNotLasting(direct).isEmpty()); // which is not a share
}

// By hand, on a desktop that has the share SHARE, such as smb://nas/music/song.wav, through kio-fuse or gvfs.
// First it is remembered; with LV_KEPT=path, it is brought back, after the desktop let go of it.
static void shares() {
    if (const QString kept = qEnvironmentVariable("LV_KEPT"); !kept.isEmpty()) {
        CHECK(!QFileInfo::exists(kept));
        auto c = open();
        c->addFiles({kept}, c->active(), 0);
        const bool there = until([&] { return count(*c) == 1 || !c->messages().isEmpty(); });
        if (!c->messages().isEmpty()) std::printf("%s\n", qUtf8Printable(c->messages()[0]));
        CHECK(there && count(*c) == 1);
        c->playItem(c->active(), 0);
        CHECK(until([&] { return c->state() == State::Playing && c->status().position > 0.1; }, 30000));
        CHECK(QFileInfo::exists(kept));
        return;
    }
    const QString at = localPath(QUrl(qEnvironmentVariable("LV_SHARE")));
    CHECK(QFileInfo::exists(at));
    std::printf("%s\n", qUtf8Printable(at));
}

// Quitting while files are being moved: what was moved is known afterwards.
static void gain() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto tone = [](const std::string& name, int level) { // a square wave of 1 kHz
        const QString file = wav(name, 2);
        QFile f(file);
        QByteArray samples;
        for (int i = 0; i < 2 * 8000; ++i) { const int v = i % 8 < 4 ? level : -level; samples.append(char(v)); samples.append(char(v >> 8)); }
        CHECK(f.open(QIODevice::ReadWrite) && f.seek(44) && f.write(samples) == samples.size());
        return file;
    };
    c->addFiles({tone("loud.wav", 16384), tone("quiet.wav", 1638)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2; }));
    const auto tracks = [&] { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(c->active())->items) t.push_back(i.track); return t; };
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };
    const auto value = [&](size_t i, const char* name) { const auto v = tracks()[i]->values(name); return v.empty() ? std::string() : v[0]; };
    const auto results = [&] { return w.findChild<GainDialog*>(); };

    // Nothing is written before it is wanted
    CHECK(finish(scanReplayGain(c.get(), tracks(), convert::Albums::One, &w)).isEmpty() && results());
    auto* list = results()->findChild<QTreeWidget*>("results");
    CHECK(list->topLevelItemCount() == 2 && list->topLevelItem(0)->text(1).endsWith(" dB") && list->topLevelItem(0)->text(3) == "0.500000");
    CHECK(list->topLevelItem(0)->text(2) == list->topLevelItem(1)->text(2) && list->topLevelItem(1)->text(4) == "0.500000");
    CHECK(!library::readTracks(path("loud.wav"))[0].has("replaygain_track_gain"));
    const std::string shown = list->topLevelItem(1)->text(1).toStdString();
    CHECK(finish(results()->save()).isEmpty());
    CHECK(value(1, "replaygain_track_gain") == shown && value(1, "replaygain_album_peak") == "0.500000" && value(0, "replaygain_album_gain") == value(1, "replaygain_album_gain"));
    CHECK(library::readTracks(path("quiet.wav"))[0].values("replaygain_track_gain") == std::vector{shown});
    CHECK(std::fabs(std::stod(value(1, "replaygain_track_gain")) - std::stod(value(0, "replaygain_track_gain")) - 20) < 0.05);
    delete results();

    // One file at a time leaves the album's values alone; a file that cannot be read does not hold up the others
    const std::string album = value(0, "replaygain_album_gain");
    auto more = tracks();
    core::Track gone = *more[0];
    gone.path = path("gone.wav");
    more.push_back(std::make_shared<const core::Track>(gone));
    CHECK(finish(scanReplayGain(c.get(), more, convert::Albums::None, &w)).contains("gone.wav") && results());
    CHECK(results()->findChild<QTreeWidget*>("results")->topLevelItemCount() == 2);
    CHECK(finish(results()->save()).isEmpty() && value(0, "replaygain_album_gain") == album);
    delete results();

    QMenu menu;
    addGainActions(&menu, c.get(), tracks(), &w);
    CHECK(menu.actions().size() == 5 && menu.actions().back()->isEnabled());
    CHECK(finish(removeReplayGain(c.get(), tracks(), &w)).isEmpty());
    CHECK(!convert::hasGain(*tracks()[0]) && !convert::hasGain(library::readTracks(path("loud.wav"))[0]));
    CHECK(!removeReplayGain(c.get(), tracks(), &w));

    // Cancelled, or the program closed: no results
    auto* p = scanReplayGain(c.get(), tracks(), convert::Albums::None, &w);
    delete p;
    CHECK(!results());
}

static void quitWhileMoving() {
    auto c = open();
    {
        MainWindow w(c.get());
        w.show();
        c->addFiles({wav("quit.wav", 1)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 3; }));
        FileOperationsDialog m(c.get(), {c->lists().find(c->active())->items[0].track}, FileOperationsDialog::Kind::Rename, &w);
        m.setAttribute(Qt::WA_DeleteOnClose, false);
        m.findChild<QLineEdit*>("pattern")->setText("%filename% moved");
        m.preview();
        CHECK(m.start());
    }
    const std::string now = c->lists().find(c->active())->items[0].track->path;
    CHECK(QFile::exists(qt(now)));
}

static void shortcuts() {
    {
        auto c = open();
        MainWindow w(c.get());
        QAction *console = action(w, "View", "Console"), *load = action(w, "File", "Open...");
        CHECK(load->shortcut() == QKeySequence("Ctrl+O") && console->shortcut().isEmpty());
        ShortcutsPage p(c.get(), &w);
        p.assign("View / Console", QKeySequence("Ctrl+O")); // taken from the other
        p.assign("Edit / Sort / Reverse", QKeySequence("Ctrl+Shift+R"));
        CHECK(load->shortcut() == QKeySequence("Ctrl+O"));
        p.apply();
        CHECK(console->shortcut() == QKeySequence("Ctrl+O") && load->shortcut().isEmpty());
    }
    auto c = open();
    MainWindow w(c.get());
    CHECK(action(w, "View", "Console")->shortcut() == QKeySequence("Ctrl+O") && action(w, "File", "Open...")->shortcut().isEmpty());
    CHECK(action(w, "Edit", "Search")->shortcut() == QKeySequence("Ctrl+F"));
    // Those without an entry in a menu
    w.show();
    w.activateWindow();
    CHECK(QTest::qWaitForWindowActive(&w));
    c->addFiles({wav("a.wav", 1), wav("b.wav", 1)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    const uint64_t list = c->active();
    ShortcutsPage p(c.get(), &w);
    p.assign("File / Restore removed playlist", QKeySequence("Ctrl+Shift+W"));
    p.assign("Selection / Crop", QKeySequence("Ctrl+K"));
    p.assign("Playback / Mute", QKeySequence("Ctrl+M"));
    p.apply();
    w.playlist()->setFocus();
    w.playlist()->setCurrentIndex(w.playlist()->model()->index(1, 0));
    QTest::keyClick(&w, Qt::Key_K, Qt::ControlModifier);
    CHECK(count(*c) == 1);
    QTest::keyClick(&w, Qt::Key_M, Qt::ControlModifier);
    CHECK(c->volume() <= -100);
    QTest::keyClick(&w, Qt::Key_W, Qt::ControlModifier);
    CHECK(!c->lists().find(list));
    QTest::keyClick(&w, Qt::Key_W, Qt::ControlModifier | Qt::ShiftModifier);
    CHECK(c->active() == list && count(*c) == 1);
    CHECK(action(w, "View", "Always on Top")->shortcut() == QKeySequence("Alt+A"));
}

// Colours and fonts of one's own
static void looks() {
    CHECK(loadLook(open()->settings()) == Look{});
    const QPalette system = QApplication::palette();
    const QFont font = QApplication::font();
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->addFiles({wav("a.wav", 1), wav("b.wav", 1)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 2; }));
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        QObject::connect(&p, &PreferencesDialog::displayChanged, [&] { emit c->styleChanged(); });
        p.showPage("Colours and fonts");
        p.show();
        auto* apply = p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
        const auto button = [&](const char* name) { auto* b = p.findChild<QPushButton*>(name); CHECK(b); return b; };
        const auto answer = [&](const char* name, auto* kind, auto say) { // to the question that pressing it asks
            using Dialog = std::remove_pointer_t<decltype(kind)>;
            bool asked = false;
            QTimer::singleShot(0, &p, [&] { auto* d = qobject_cast<Dialog*>(QApplication::activeModalWidget()); CHECK(d); say(d); asked = true; d->accept(); });
            button(name)->click();
            CHECK(asked);
        };
        const auto pick = [&](const char* name, const char* colour) { answer(name, (QColorDialog*)nullptr, [&](QColorDialog* d) { d->setCurrentColor(QColor(colour)); }); };
        const auto write = [&](const char* name, int size) { answer(name, (QFontDialog*)nullptr, [&](QFontDialog* d) { QFont f = font; f.setPointSize(size); d->setCurrentFont(f); }); };
        const auto now = [](QPalette::ColorRole role, QPalette::ColorGroup group = QPalette::Active) { return QApplication::palette().color(group, role).name(); };
        auto *tree = albums(w)->tree();
        auto *tabs = w.findChild<PlaylistTabs*>();
        const auto row = [&] { QApplication::processEvents(); return w.playlist()->visualRect(w.playlist()->model()->index(1, 0)).height(); };
        const auto size = [](QWidget* w) { return w->font().pointSize(); };
        const int usual = row();

        // Quick setup changes nothing that was not changed here
        saveLook(c->settings(), {"light", {}, {}});
        apply->click();
        QApplication::processEvents(); // fonts arrive a little later
        CHECK(loadLook(c->settings()).theme == "light");
        saveLook(c->settings(), {});

        CHECK(!button("no_background")->isEnabled() && button("background")->text() == "The theme's");
        pick("background", "#102030");
        CHECK(button("no_background")->isEnabled() && button("background")->text() == "#102030" && QApplication::palette() == system); // not before it is applied
        pick("text", "#ffeedd");
        pick("selection", "#ffee00");
        write("playlist", 20);
        write("album_list", 15);
        write("tabs", 17);
        apply->click();
        QApplication::processEvents(); // fonts arrive a little later
        CHECK(now(QPalette::Base) == "#102030" && now(QPalette::Text) == "#ffeedd" && now(QPalette::Highlight) == "#ffee00" && now(QPalette::HighlightedText) == "#000000");
        CHECK(now(QPalette::Window) == system.color(QPalette::Window).name() && now(QPalette::Text, QPalette::Disabled) != "#ffeedd");
        CHECK(size(w.playlist()) == 20 && size(tree) == 15 && size(tabs) == 17 && size(&w) == font.pointSize());
        CHECK(row() > usual * 1.5 && row() == QFontMetrics(w.playlist()->font()).height() + 4);
        write("general", 12);
        button("no_album_list")->click();
        apply->click();
        QApplication::processEvents(); // fonts arrive a little later
        CHECK(size(w.playlist()) == 20 && size(tree) == 12 && size(tabs) == 17 && size(&w) == 12 && size(w.statusBar()) == 12);

        // Quick setup keeps them, until other colours are chosen there
        const Look mine = loadLook(c->settings());
        QuickSetup q(c.get(), w.layout(), &w);
        q.setAttribute(Qt::WA_DeleteOnClose, false);
        q.show();
        auto* colours = q.findChild<QListWidget*>("colours");
        CHECK(colours->count() == 4 && colours->currentRow() == 3);
        colours->setCurrentRow(2);
        CHECK(now(QPalette::Base) == "#181818" && size(w.playlist()) == 20);
        colours->setCurrentRow(3);
        CHECK(now(QPalette::Base) == "#102030");
        q.accept();
        CHECK(loadLook(c->settings()) == mine);
        p.reject();
    }
    { // after a restart
        auto c = open();
        const Look mine = loadLook(c->settings());
        CHECK(mine.colours.size() == 3 && mine.fonts.size() == 3);
        applyLook({});
        CHECK(QApplication::palette() == system && QApplication::font() == font);
        applyLook(mine);
        MainWindow w(c.get());
        w.show();
        QApplication::processEvents();
        CHECK(w.playlist()->font().pointSize() == 20 && albums(w)->tree()->font().pointSize() == 12 && QApplication::palette().color(QPalette::Base) == QColor("#102030"));
        applyLook({"dark", {{"text", "nonsense"}}, {{"playlist", "?"}, {"unknown", "x"}}});
        CHECK(QApplication::palette().color(QPalette::Text) == QColor("#e0e0e0"));
        applyLook({});
        QApplication::processEvents();
        CHECK(w.playlist()->font().pointSize() == font.pointSize());
    }
}

struct Bound { QString id; QVariantMap about; };
static QDBusArgument& operator<<(QDBusArgument& a, const Bound& s) { a.beginStructure(); a << s.id << s.about; a.endStructure(); return a; }
static const QDBusArgument& operator>>(const QDBusArgument& a, Bound& s) { a.beginStructure(); a >> s.id >> s.about; a.endStructure(); return a; }
// The part of a desktop that watches keys for programs
struct Desktop : QDBusVirtualObject {
    QDBusConnection bus;
    QStringList calls; // of the player, on the connection it has for this. Qt may ask on others
    QMap<QString, QStringList> early; // by who asked, until one makes a session
    QMap<QString, QString> programs;
    QString player, session, request;
    QMap<QString, QVariantMap> asked; // by the program
    uint answer = 0;     // to the next question
    bool hold = false;   // the user has not answered yet
    bool known = true;   // offers it at all
    static constexpr char kPath[] = "/org/freedesktop/portal/desktop", kShortcuts[] = "org.freedesktop.portal.GlobalShortcuts";

    explicit Desktop(const QString& address) : bus(QDBusConnection::connectToBus(address, "stand-in")) {
        CHECK(bus.registerVirtualObject(kPath, this, QDBusConnection::SubPath));
        CHECK(bus.registerService("org.freedesktop.portal.Desktop"));
    }
    ~Desktop() override { bus.unregisterService("org.freedesktop.portal.Desktop"); bus.unregisterObject(kPath, QDBusConnection::UnregisterTree); }
    QString introspect(const QString&) const override { return {}; }
    static QVariant list(const QMap<QString, QString>& keys) { // a(sa{sv})
        QDBusArgument a;
        a.beginArray(qMetaTypeId<Bound>());
        for (auto i = keys.begin(); i != keys.end(); ++i) a << Bound{i.key(), {{"trigger_description", i.value()}}};
        a.endArray();
        return QVariant::fromValue(a);
    }
    void emitFrom(const QString& path, const char* interface, const char* name, const QVariantList& arguments) {
        auto m = QDBusMessage::createSignal(path, interface, name);
        m.setArguments(arguments);
        CHECK(bus.send(m));
    }
    void respond(const QVariantMap& what) { emitFrom(request, "org.freedesktop.portal.Request", "Response", {answer, what}); }
    void bindAll() {
        QMap<QString, QString> keys;
        for (auto i = asked.begin(); i != asked.end(); ++i) keys[i.key()] = i.value()["preferred_trigger"].toString().isEmpty() ? "" : "Press " + i.value()["preferred_trigger"].toString();
        respond({{"shortcuts", list(keys)}});
    }
    void press(const QString& id, const QString& in = {}) {
        emitFrom(kPath, kShortcuts, "Activated", {QVariant::fromValue(QDBusObjectPath(in.isEmpty() ? session : in)), id, qulonglong(1), QVariantMap()});
    }
    bool handleMessage(const QDBusMessage& m, const QDBusConnection&) override {
        const auto a = m.arguments();
        const QString name = m.member();
        if (name == "CreateSession" && player != m.service()) { player = m.service(); calls = early[player]; }
        (m.service() == player ? calls : early[m.service()]).append(name);
        if (name == "Register") { programs[m.service()] = a[0].toString(); bus.send(m.createReply()); return true; }
        if (!known) return false;
        const auto path = [&](const char* kind, const QVariantMap& options, const char* token) { return QString(kPath) + "/" + kind + "/" + m.service().mid(1).replace('.', '_') + "/" + options[token].toString(); };
        if (name == "Get") bus.send(m.createReply(QVariant::fromValue(QDBusVariant(2u))));
        else if (name == "CreateSession") {
            const auto options = qdbus_cast<QVariantMap>(a[0]);
            session = path("session", options, "session_handle_token");
            request = path("request", options, "handle_token");
            bus.send(m.createReply(QVariant::fromValue(QDBusObjectPath(request))));
            emitFrom(request, "org.freedesktop.portal.Request", "Response", {0u, QVariantMap{{"session_handle", session}}});
        } else if (name == "BindShortcuts") {
            CHECK(m.signature() == "oa(sa{sv})sa{sv}" && a[0].value<QDBusObjectPath>().path() == session);
            asked.clear();
            const auto all = a[1].value<QDBusArgument>();
            for (all.beginArray(); !all.atEnd();) {
                Bound b;
                all.beginStructure();
                all >> b.id >> b.about;
                all.endStructure();
                asked[b.id] = b.about;
            }
            all.endArray();
            request = path("request", qdbus_cast<QVariantMap>(a[3]), "handle_token");
            bus.send(m.createReply(QVariant::fromValue(QDBusObjectPath(request))));
            if (!hold) bindAll();
        } else bus.send(m.createReply());
        return true;
    }
};
struct Wrapped { QDBusObjectPath session; QByteArray parameters, value; QString type; };
static QDBusArgument& operator<<(QDBusArgument& a, const Wrapped& s) { a.beginStructure(); a << s.session << s.parameters << s.value << s.type; a.endStructure(); return a; }
static const QDBusArgument& operator>>(const QDBusArgument& a, Wrapped& s) { a.beginStructure(); a >> s.session >> s.parameters >> s.value >> s.type; a.endStructure(); return a; }
// The desktop's password store
struct PasswordStore : QDBusVirtualObject {
    using Attributes = QMap<QString, QString>;
    struct Item { Attributes attributes; QByteArray secret; };
    QDBusConnection bus;
    QMap<QString, Item> items; // by path
    QStringList calls;
    bool locked = false, refuses = false, holds = false; // holds: the user has not answered yet
    bool empty = false; // has no collection yet
    int made = 0;
    QDBusMessage asked; // Prompt
    static constexpr char kPath[] = "/org/freedesktop/secrets", kName[] = "org.freedesktop.secrets", kBox[] = "/org/freedesktop/secrets/collection/box";

    explicit PasswordStore(const QString& address) : bus(QDBusConnection::connectToBus(address, "passwords")) {
        CHECK(bus.registerVirtualObject(kPath, this, QDBusConnection::SubPath));
        offer();
    }
    ~PasswordStore() override { bus.unregisterService(kName); bus.unregisterObject(kPath, QDBusConnection::UnregisterTree); }
    void offer() { CHECK(bus.registerService(kName)); }
    void leave() { CHECK(bus.unregisterService(kName)); }
    QString introspect(const QString&) const override { return {}; }
    static QVariant path(const QString& p) { return QVariant::fromValue(QDBusObjectPath(p)); }
    static QVariant paths(const QStringList& all) { QList<QDBusObjectPath> l; for (auto& p : all) l.append(QDBusObjectPath(p)); return QVariant::fromValue(l); }
    void answer() { // by the user
        if (!refuses) { locked = false; empty = false; }
        auto m = QDBusMessage::createSignal(asked.path(), "org.freedesktop.Secret.Prompt", "Completed");
        m << refuses << QVariant::fromValue(QDBusVariant(asked.path().endsWith("make") ? path(kBox) : paths({kBox})));
        CHECK(bus.send(m));
    }
    bool handleMessage(const QDBusMessage& m, const QDBusConnection&) override {
        const auto a = m.arguments();
        const QString name = m.member(), at = m.path();
        calls.append(name);
        const auto reply = [&](const QVariantList& what = {}) { return bus.send(m.createReply(what)); };
        const auto denied = [&] { return bus.send(m.createErrorReply("org.freedesktop.Secret.Error.IsLocked", "locked")); };
        if (name == "OpenSession") { CHECK(m.signature() == "sv" && a[0] == "plain"); return reply({QVariant::fromValue(QDBusVariant("")), path(QString(kPath) + "/session/1")}); }
        if (name == "Close") return reply();
        if (name == "ReadAlias") return reply({path(empty ? "/" : kBox)});
        if (name == "CreateCollection") return reply({path("/"), path(QString(kPath) + "/prompt/make")});
        if (name == "SearchItems") {
            CHECK(m.signature() == "a{ss}");
            const auto wanted = qdbus_cast<Attributes>(a[0]);
            QStringList found;
            for (auto i = items.begin(); i != items.end(); ++i) if (std::all_of(wanted.keyBegin(), wanted.keyEnd(), [&](auto& k) { return i->attributes.value(k) == wanted[k]; })) found.append(i.key());
            return reply({paths(locked ? QStringList() : found), paths(locked ? found : QStringList())});
        }
        if (name == "Unlock") { CHECK(m.signature() == "ao"); return locked ? reply({paths({}), path(QString(kPath) + "/prompt/unlock")}) : reply({a[0], path("/")}); }
        if (name == "Prompt") { asked = m; reply(); if (!holds) answer(); return true; }
        if (name == "CreateItem") {
            CHECK(m.signature() == "a{sv}(oayays)b" && at == kBox && a[2].toBool() && !empty);
            if (locked) return denied();
            const auto about = qdbus_cast<QVariantMap>(a[0]);
            const auto its = qdbus_cast<Attributes>(about["org.freedesktop.Secret.Item.Attributes"]);
            CHECK(!about["org.freedesktop.Secret.Item.Label"].toString().isEmpty());
            QString to;
            for (auto i = items.begin(); i != items.end(); ++i) if (i->attributes == its) to = i.key();
            if (to.isEmpty()) to = QString("%1/%2").arg(kBox).arg(++made);
            items[to] = {its, qdbus_cast<Wrapped>(a[1]).value};
            return reply({path(to), path("/")});
        }
        if (!items.contains(at)) return false;
        if (name == "GetSecret") return locked ? denied() : reply({QVariant::fromValue(Wrapped{a[0].value<QDBusObjectPath>(), {}, items[at].secret, "text/plain"})});
        if (name == "Get") return reply({QVariant::fromValue(QDBusVariant(QVariant::fromValue(locked ? Attributes() : items[at].attributes)))});
        if (name == "Delete") { if (locked) return denied(); items.remove(at); return reply({path("/")}); }
        return false;
    }
};
static int secrets() {
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    qDBusRegisterMetaType<PasswordStore::Attributes>();
    qDBusRegisterMetaType<Wrapped>();
    const auto used = [] { return audio::networkNow().proxy.value_or("-"); };
    const auto rest = [] { until([] { return false; }, 200); };
    const auto written = [&](Controller& c, const char* what) { c.settings().sync(); QFile f(qt(path("settings.ini"))); CHECK(f.open(QIODevice::ReadOnly)); return f.readAll().contains(what); };
    const auto told = [](Controller& c, const char* what) { return (c.console() + c.messages()).join('\n').contains(what); };
    struct Pages {
        PreferencesDialog p;
        QLineEdit *server = p.findChild<QLineEdit*>("proxy_server"), *user = p.findChild<QLineEdit*>("proxy_user"), *password = p.findChild<QLineEdit*>("proxy_password");
        QLabel *note = p.findChild<QLabel*>("proxy_note"), *about = p.findChild<QLabel*>("passwords_note");
        QTreeWidget* list = p.findChild<QTreeWidget*>("saved_passwords");
        QPushButton *remove = p.findChild<QPushButton*>("remove_password"), *unlock = p.findChild<QPushButton*>("unlock_passwords");
        explicit Pages(Controller& c) : p(&c, nullptr) { p.setAttribute(Qt::WA_DeleteOnClose, false); p.show(); }
        void apply() { p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click(); }
        void picture(const char* name) { if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(p.grab().save(to + "/" + name + ".png")); }
    };
    {
        auto store = std::make_unique<PasswordStore>(address);
        store->empty = true;
        {
            auto c = open();
            Pages p(*c);
            rest();
            CHECK(store->calls.isEmpty()); // nobody is asked for nothing
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.about->text().startsWith("No passwords"); }) && !p.remove->isEnabled() && !p.unlock->isVisible());
            p.p.showPage("Networking");
            CHECK(p.password->echoMode() == QLineEdit::Password && !p.password->isEnabled() && !p.note->isVisible());
            p.p.findChild<QRadioButton*>("proxy_http")->setChecked(true);
            p.server->setText("127.0.0.1");
            p.user->setText("m:e");
            p.password->setText("s3cret@%\u00e9");
            p.apply();
            CHECK(used() == "m%3Ae:s3cret%40%25%C3%A9@127.0.0.1:8080"); // at once
            CHECK(until([&] { return store->items.size() == 1; }) && store->items.first().secret == "s3cret@%\u00e9" && store->items.first().attributes["user"] == "m:e");
            rest();
            CHECK(p.note->text().isEmpty() && !written(*c, "s3cret") && !told(*c, "s3cret"));
            p.picture("networking");
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.list->topLevelItemCount() == 1; }) && p.list->topLevelItem(0)->text(0) == "HTTP proxy 127.0.0.1:8080" && p.list->topLevelItem(0)->text(1) == "m:e");
            p.picture("saved-passwords");
        }
        audio::setNetwork({});
        { // after a restart
            store->calls.clear();
            auto c = open();
            Pages p(*c);
            CHECK(p.password->text().isEmpty());
            p.apply(); // before it is known: that does not remove it
            CHECK(until([&] { return used() == "m%3Ae:s3cret%40%25%C3%A9@127.0.0.1:8080"; }) && until([&] { return p.password->text() == "s3cret@%\u00e9"; }));
            CHECK(store->calls.count("GetSecret") == 1 && !store->calls.contains("CreateItem") && !told(*c, "s3cret"));
            p.user->setText("you"); // the password goes along, and the old entry goes
            p.apply();
            CHECK(until([&] { return store->items.size() == 1 && store->items.first().attributes["user"] == "you"; }) && store->items.first().secret == "s3cret@%\u00e9");
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.list->topLevelItemCount() == 1 && p.list->topLevelItem(0)->text(1) == "you"; }));
            p.list->setCurrentItem(p.list->topLevelItem(0));
            p.remove->click();
            CHECK(until([&] { return store->items.isEmpty() && !p.list->topLevelItemCount(); }) && p.password->text().isEmpty() && used() == "you:@127.0.0.1:8080");
            p.password->setText("other");
            p.apply();
            CHECK(until([&] { return store->items.size() == 1; }));
            p.password->clear();
            p.apply();
            CHECK(until([&] { return store->items.isEmpty(); }));
            p.password->setText("s3cret");
            p.apply();
            CHECK(until([&] { return store->items.size() == 1; }));
            rest();
        }
        { // locked: whoever wants a server waits for the user, the window does not
            Radio station;
            store->locked = store->holds = true;
            auto c = open();
            Pages p(*c);
            c->addFiles({wav("a.wav", 1), station.address + "list.pls"}, c->active(), 0);
            CHECK(until([&] { return store->asked.type() == QDBusMessage::MethodCallMessage; }));
            rest();
            CHECK(c->messages().isEmpty() && count(*c) == 0 && used() == "you:@127.0.0.1:8080");
            store->answer();
            CHECK(until([&] { return used() == "you:s3cret@127.0.0.1:8080" && !c->messages().isEmpty(); })); // there is no proxy
            CHECK(p.password->text() == "s3cret" && !p.note->isVisible());
        }
        { // refused
            store->locked = store->refuses = true;
            store->holds = false;
            store->calls.clear();
            auto c = open();
            Pages p(*c);
            p.p.showPage("Networking");
            CHECK(until([&] { return p.note->text() == "The password store stayed locked, so the proxy's password is not known."; }) && p.note->isVisible());
            p.apply();
            rest();
            CHECK(store->calls.count("Prompt") == 1 && store->items.size() == 1); // not again and again
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.unlock->isVisible(); }) && !p.list->topLevelItemCount() && store->calls.count("Prompt") == 1);
            p.password->setText("n3w");
            p.apply();
            CHECK(until([&] { return p.note->text().contains("only kept until"); }) && used() == "you:n3w@127.0.0.1:8080" && !written(*c, "n3w") && store->items.first().secret == "s3cret");
        }
        {
            store->refuses = false;
            store->holds = true;
            auto c = open();
            Pages p(*c);
            CHECK(until([&] { return store->calls.count("Prompt") == 3; }));
            store->refuses = true;
            store->answer();
            CHECK(until([&] { return !p.note->text().isEmpty(); }));
            store->refuses = store->holds = false;
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.unlock->isVisible(); }));
            p.unlock->click();
            CHECK(until([&] { return p.list->topLevelItemCount() == 1 && p.password->text() == "s3cret"; }) && !p.unlock->isVisible() && p.note->text().isEmpty() && used() == "you:s3cret@127.0.0.1:8080");
        }
        // As an older version had it. It stays in the settings until the store has it
        const auto old = [] { QSettings s(qt(path("settings.ini")), QSettings::IniFormat); s.remove("proxy_user"); s.setValue("proxy_server", "me:0ld%40:x@localhost"); };
        old();
        store->items.clear();
        store->leave();
        {
            auto c = open();
            Pages p(*c);
            CHECK(used() == "me:0ld%40%3Ax@localhost:8080" && p.server->text() == "localhost" && p.user->text() == "me" && p.password->text() == "0ld@:x");
            CHECK(until([&] { return p.note->text() == "There is no password store here, so the proxy's password is still in the settings file."; }));
            p.apply();
            CHECK(written(*c, "0ld") && !told(*c, "0ld"));
            p.p.showPage("Saved Passwords");
            CHECK(until([&] { return p.about->text().startsWith("There is no password store"); }) && !p.unlock->isVisible());
        }
        store->offer();
        {
            auto c = open();
            CHECK(until([&] { return store->items.size() == 1; }) && store->items.first().secret == "0ld@:x" && store->items.first().attributes["server"] == "localhost:8080");
            CHECK(until([&] { return c->settings().value("proxy_server") == "localhost"; }) && c->settings().value("proxy_user") == "me" && !written(*c, "0ld"));
            CHECK(used() == "me:0ld%40%3Ax@localhost:8080" && c->messages().isEmpty());
        }
        // No service: for this session only
        store->leave();
        {
            auto c = open();
            Pages p(*c);
            CHECK(until([&] { return !p.note->text().isEmpty(); }));
            p.password->setText("s3ssion");
            p.apply();
            CHECK(until([&] { return p.note->text() == "There is no password store here, so the proxy's password is only kept until " APP_NAME " is closed."; }) && used() == "me:s3ssion@localhost:8080");
            CHECK(!written(*c, "s3ssion") && !told(*c, "s3ssion") && !c->messages().isEmpty()); // also seen when OK closed the window
        }
        // It ends while the user is asked
        store->offer();
        store->locked = store->holds = true;
        store->asked = {};
        auto c = open();
        CHECK(until([&] { return store->asked.type() == QDBusMessage::MethodCallMessage; }));
        store.reset();
        QDBusConnection::disconnectFromBus("passwords");
        CHECK(until([&] { return !c->proxyNote().isEmpty(); }));
    }
    daemon.kill();
    daemon.waitForFinished();
    return 0;
}
static int globalKeys() {
    using Keys = GlobalKeys::State;
    for (auto& [key, want] : {std::pair{"Ctrl+Alt+P", "CTRL+ALT+p"}, {"Meta+Shift+Right", "SHIFT+LOGO+Right"}, {"F9", "F9"}, {"Media Next", "XF86AudioNext"}, {"Ctrl+.", "CTRL+period"}, {"Alt+7", "ALT+7"},
                              {"X", ""}, {"Shift+X", ""}, {"Space", ""}, {"Ctrl+K, Ctrl+C", ""}, {"", ""}}) // what one types with is not taken from other programs
        CHECK(GlobalKeys::written(QKeySequence(key)) == want);
    QProcess daemon;
    const QString address = startBus(daemon);
    if (address.isEmpty()) return 77;
    qDBusRegisterMetaType<Bound>();
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        GlobalKeys* g = w.globalKeys();
        auto desktop = std::make_unique<Desktop>(address);
        const auto rest = [] { QElapsedTimer t; t.start(); while (t.elapsed() < 150) QApplication::processEvents(QEventLoop::AllEvents, 10); };
        auto other = QDBusConnection::connectToBus(address, "other"); // another program, or Qt itself on its own connection
        auto hello = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", Desktop::kPath, "org.freedesktop.host.portal.Registry", "Register");
        hello << QString("other") << QVariantMap();
        other.asyncCall(hello);
        rest();
        CHECK(g->state() == Keys::Off && desktop->player.isEmpty() && desktop->early.contains(other.baseService())); // nobody is asked for nothing

        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.showPage("Keyboard Shortcuts");
        p.show();
        auto* page = p.findChild<ShortcutsPage*>();
        auto* list = p.findChild<QTreeWidget*>("shortcuts");
        auto *says = p.findChild<QLabel*>("desktop");
        auto *ask = p.findChild<QPushButton*>("ask"), *apply = p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
        const auto row = [&](const char* command) { const auto found = list->findItems(command, Qt::MatchExactly); CHECK(found.size() == 1); return found[0]; };
        CHECK(!ask->isVisible());
        page->assign("Playback / Volume down", QKeySequence("Ctrl+Alt+D"));
        for (auto* n : {"Playback / Volume down", "Playback / Mute"}) row(n)->setCheckState(2, Qt::Checked);
        desktop->hold = true;
        apply->click();
        CHECK(g->state() == Keys::Asking && until([&] { return desktop->calls.contains("BindShortcuts"); }));
        CHECK(desktop->calls[0] == "Register" && desktop->programs[desktop->player] == QGuiApplication::desktopFileName()); // before anything else
        CHECK(desktop->asked.size() == 2 && desktop->asked["playback___volume_down"]["preferred_trigger"] == "CTRL+ALT+d" && desktop->asked["playback___volume_down"]["description"] == "Playback / Volume down");
        CHECK(!desktop->asked["playback___mute"].contains("preferred_trigger") && g->state() == Keys::Asking);
        desktop->bindAll();
        CHECK(until([&] { return g->state() == Keys::On; }));
        CHECK(row("Playback / Volume down")->text(2) == "Press CTRL+ALT+d" && row("Playback / Mute")->text(2) == "no key yet" && row("Playback / Next")->text(2).isEmpty());
        CHECK(until([&] { return ask->isVisible(); }));
        ask->click();
        CHECK(until([&] { return desktop->calls.contains("ConfigureShortcuts"); }));

        // Pressed
        c->setVolume(0);
        desktop->press("playback___volume_down", "/org/freedesktop/portal/desktop/session/other/one");
        desktop->press("playback___next");
        rest();
        CHECK(c->volume() == 0);
        desktop->press("playback___volume_down");
        CHECK(until([&] { return c->volume() < 0 && c->volume() > -5; }));
        desktop->press("playback___mute");
        CHECK(until([&] { return c->volume() == -100; }));
        desktop->press("playback___mute");
        CHECK(until([&] { return c->volume() < 0 && c->volume() > -5; }));

        // Changed in the desktop's settings
        desktop->emitFrom(Desktop::kPath, Desktop::kShortcuts, "ShortcutsChanged", {QVariant::fromValue(QDBusObjectPath(desktop->session)), Desktop::list({{"playback___mute", "Press F5"}})});
        CHECK(until([&] { return row("Playback / Mute")->text(2) == "Press F5"; }));

        // Applying the same again asks nothing; another key does, and ends what was
        desktop->calls.clear();
        desktop->hold = false;
        apply->click();
        rest();
        CHECK(desktop->calls.isEmpty());
        page->assign("Playback / Mute", QKeySequence("Ctrl+Alt+M"));
        apply->click();
        CHECK(until([&] { return g->state() == Keys::On && g->key("Playback / Mute") == "Press CTRL+ALT+m"; }));
        CHECK(desktop->calls == (QStringList{"Close", "CreateSession", "BindShortcuts"}));

        // The service starts anew
        desktop.reset();
        CHECK(until([&] { return g->state() != Keys::On; }));
        desktop = std::make_unique<Desktop>(address);
        CHECK(until([&] { return g->state() == Keys::On; }) && desktop->calls[0] == "Register");

        // Turned down
        desktop->answer = 1;
        row("Playback / Next")->setCheckState(2, Qt::Checked);
        apply->click();
        CHECK(until([&] { return g->state() == Keys::Refused; }) && says->text().contains("turned down") && ask->isVisible() && row("Playback / Mute")->text(2).isEmpty());
        desktop->answer = 0;
        ask->click();
        CHECK(until([&] { return g->state() == Keys::On; }));
        desktop->emitFrom(desktop->session, "org.freedesktop.portal.Session", "Closed", {QVariantMap()});
        CHECK(until([&] { return g->state() == Keys::Refused; }));
        // Not offered
        desktop->known = false;
        ask->click();
        CHECK(until([&] { return g->state() == Keys::Unavailable; }) && says->text().contains("playerctl"));
        desktop->known = true;
        desktop->calls.clear();
        p.reject();
    }
    { // after a restart
        Desktop desktop(address);
        auto c = open();
        MainWindow w(c.get());
        CHECK(until([&] { return w.globalKeys()->state() == Keys::On; }) && desktop.asked.size() == 3);
        c->settings().setValue("global_shortcuts", QStringList());
        w.globalKeys()->update();
        CHECK(w.globalKeys()->state() == Keys::Off && until([&] { return desktop.calls.last() == "Close"; }));
    }
    daemon.terminate();
    daemon.waitForFinished();
    return 0;
}

static QString shape(const QJsonObject& o) { // such as horizontal(album_list,playlist)
    QStringList inside;
    for (auto c : o["children"].toArray()) inside.append(shape(c.toObject()));
    return o["type"].toString() + (inside.isEmpty() ? "" : "(" + inside.join(',') + ")");
}

// The album list is not filled again for each layout
static void sameAlbumList() {
    CHECK(QDir(g_dir->path()).mkpath("kept"));
    for (auto* n : {"kept/1.wav", "kept/2.wav"}) wav(n, 1);
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->library().addFolder(path("kept"));
    c->rescan();
    CHECK(until([&] { return !c->scanning(); }));
    AlbumList* a = albums(w);
    const QPersistentModelIndex top = allMusic(a);
    CHECK(top.data().toString() == "All Music (2)");
    int resets = 0;
    QObject::connect(a->tree()->model(), &QAbstractItemModel::modelReset, &w, [&] { ++resets; });
    LayoutView* l = w.layout();
    const QJsonObject list{{"type", "album_list"}}, empty{{"type", "empty"}};
    const auto with = [](const char* type, QJsonArray children) { return QJsonObject{{"type", type}, {"children", children}}; };
    const auto shown = [&](const QJsonObject& layout) {
        l->setLayout(layout);
        QApplication::processEvents();
        return a->isVisible() && a->width() > 50 && !resets && top.isValid() && allMusic(a) == top && l->isAncestorOf(a);
    };
    for (auto& p : presets()) {
        const bool has = shape(p.layout).contains("album_list");
        const bool visible = shown(p.layout);
        CHECK(l->findChildren<AlbumList*>().size() == 1 && albums(w) == a && (has || !visible));
        if (has && !shape(p.layout).contains("tabs(album_list") && !p.name.contains("tabs")) CHECK(visible);
    }
    CHECK(shown(list) && shown(with("horizontal", {empty, list})) && shown(list)); // also as the only panel
    CHECK(!shown(with("tabs", {empty, list})) && shown(with("vertical", {list, empty}))); // from a tab behind another
    l->setLayout(empty);
    w.hide();
    w.show(); // the spare one stays out of sight
    QApplication::processEvents();
    CHECK(!a->isVisible() && shown(with("tabs", {list, empty})));
    // With two, one is kept
    l->setLayout(with("horizontal", {list, list}));
    CHECK(l->findChildren<AlbumList*>().size() == 2);
    l->setLayout(empty);
    until([] { return false; }, 50);
    CHECK(l->findChildren<AlbumList*>().size() == 1);
    CHECK(until([&] { return true; }) && l->undo() && l->findChildren<AlbumList*>().size() == 2);
}

static void layout() {
    QByteArray saved;
    {
        auto c = open();
        MainWindow w(c.get());
        w.show();
        LayoutView* l = w.layout();
        const auto now = [&] { return shape(l->layout()); };
        CHECK(now() == "horizontal(album_list,playlist_tabs(playlist))" && !l->canUndo());
        l->replace({0}, "vertical"); // the album list goes into it
        CHECK(now() == "horizontal(vertical(album_list,empty),playlist_tabs(playlist))");
        l->replace({0, 1}, "artwork");
        l->add({0}, "properties");
        CHECK(now() == "horizontal(vertical(album_list,artwork,properties),playlist_tabs(playlist))");
        l->move({0, 2}, -1);
        l->move({0, 0}, -1); // nowhere to go
        CHECK(now() == "horizontal(vertical(album_list,properties,artwork),playlist_tabs(playlist))");
        l->replace({0}, "tabs"); // other container, same contents
        l->renameTab({0, 1}, "About & more");
        CHECK(now() == "horizontal(tabs(album_list,properties,artwork),playlist_tabs(playlist))");
        CHECK(l->findChild<QTabWidget*>()->tabText(1) == "About && more" && l->findChild<QTabWidget*>()->tabText(0) == "Album List");
        l->remove({0, 0});
        l->remove({0, 1});
        CHECK(now() == "horizontal(tabs(properties),playlist_tabs(playlist))" && l->findChild<QTabWidget*>()->tabText(0) == "About && more");
        l->remove({0}); // a splitter with one part left goes away
        CHECK(now() == "playlist_tabs(playlist)");
        CHECK(l->undo() && now() == "horizontal(tabs(properties),playlist_tabs(playlist))");
        l->remove({});
        CHECK(now() == "empty");

        // The menus work without a playlist view too
        c->addFiles({wav("a.wav", 1)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1; }) && w.playlist()->model()->rowCount() == 1);
        action(w, "Edit", "Select all")->trigger();
        CHECK(w.playlist()->selection().size() == 1);

        // Editing mode: clicks go to the layout and not to the panels
        l->setLayout(presets()[0].layout);
        QApplication::processEvents();
        QWidget* list = w.playlist()->viewport();
        const auto click = [&] {
            const QPointF at(20, 5);
            QMouseEvent press(QEvent::MouseButtonPress, at, list->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, at, list->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(list, &press);
            QApplication::sendEvent(list, &release);
            return w.playlist()->selection().size();
        };
        auto* bar = w.findChild<QWidget*>("editing_bar");
        QAction* mode = nullptr;
        for (auto* a : w.findChildren<QAction*>()) if (a->text() == "Enable layout editing mode") mode = a;
        CHECK(mode);
        w.show();
        CHECK(!bar->isVisible());
        mode->trigger();
        CHECK(l->editing() && bar->isVisible() && bar->y() < l->y());
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { QApplication::processEvents(); w.grab().save(shot + "-editing.png"); }
        w.findChild<QPushButton*>("editing_done")->click();
        CHECK(!l->editing() && !bar->isVisible() && !mode->isChecked());
        mode->trigger();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(list, &escape);
        CHECK(!l->editing() && !bar->isVisible() && !mode->isChecked());
        l->setEditing(true);
        CHECK(bar->isVisible() && mode->isChecked());
        w.playlist()->clearSelection();
        CHECK(click() == 0);
        QMenu menu;
        CHECK(l->at(list) == (LayoutView::Path{1, 0}));
        l->fillMenu(&menu, l->at(list));
        CHECK(menu.actions()[0]->text() == "Playlist view");
        // One opened with the mouse, choosing "Remove" from it
        QTimer::singleShot(300, [] {
            auto* open = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            CHECK(open);
            for (auto* a : open->actions()) if (a->text() == "Remove") { a->trigger(); open->close(); return; }
            CHECK(false);
        });
        QContextMenuEvent right(QContextMenuEvent::Mouse, {20, 5}, list->mapToGlobal(QPoint(20, 5)));
        QApplication::sendEvent(list, &right);
        CHECK(until([&] { return now() == "horizontal(album_list,playlist_tabs(empty))"; }));
        l->undo();
        l->setEditing(false);
        QApplication::processEvents();
        list = w.playlist()->viewport();
        CHECK(click() == 1);

        // Quick setup: cancelling brings everything back
        const QJsonObject asItWas = l->layout();
        auto* q = new QuickSetup(c.get(), l, &w);
        q->show();
        const QString before = now();
        // Until something is chosen, all stays as it is, also as the lists get the focus
        const auto untouched = [&](int layout, int style) {
            auto *layouts = q->findChild<QListWidget*>("layouts"), *styles = q->findChild<QListWidget*>("styles");
            const auto all = l->layout();
            q->activateWindow();
            for (auto* list : {styles, q->findChild<QListWidget*>("colours"), layouts}) { list->setFocus(); QFocusEvent e(QEvent::FocusIn, Qt::TabFocusReason); QApplication::sendEvent(list, &e); QApplication::processEvents(); }
            CHECK(layouts->currentRow() == layout && styles->currentRow() == style && l->layout() == all);
        };
        const int own = int(presets().size());
        untouched(0, 1);
        for (int i = 0; i < int(presets().size()); ++i) {
            q->findChild<QListWidget*>("layouts")->setCurrentRow(i);
            QApplication::processEvents();
            CHECK(now() == shape(presets()[size_t(i)].layout));
        }
        q->findChild<QListWidget*>("colours")->setCurrentRow(2);
        CHECK(QApplication::palette().color(QPalette::Base) == QColor("#181818"));
        q->reject();
        CHECK(now() == before && QApplication::palette().color(QPalette::Base) != QColor("#181818"));
        // One of those on offer is found again, and keeps its sizes
        q = new QuickSetup(c.get(), l, &w);
        q->show();
        q->findChild<QListWidget*>("layouts")->setCurrentRow(3);
        q->findChild<QListWidget*>("styles")->setCurrentRow(2);
        q->accept();
        l->findChild<QSplitter*>()->setSizes({500, 600});
        QApplication::processEvents();
        q = new QuickSetup(c.get(), l, &w);
        q->show();
        untouched(3, 2);
        CHECK(q->findChild<QListWidget*>("layouts")->count() == own);
        const auto sizes = l->findChild<QSplitter*>()->sizes();
        q->findChild<QListWidget*>("layouts")->setCurrentRow(0);
        q->findChild<QListWidget*>("layouts")->setCurrentRow(3);
        QApplication::processEvents();
        CHECK(std::abs(l->findChild<QSplitter*>()->sizes()[0] - sizes[0]) < 5);
        q->accept();
        l->replace({0}, "artwork"); // now it is none of them
        QApplication::processEvents();
        setPlaylistStyle(c.get(), defaultColumns(), "%album%");
        q = new QuickSetup(c.get(), l, &w);
        q->show();
        untouched(own, int(playlistStyles().size()));
        CHECK(q->findChild<QListWidget*>("layouts")->currentItem()->text() == "Your current layout");
        q->accept();
        setPlaylistStyle(c.get(), defaultColumns(), "");
        l->setLayout(readLayout(writeLayout(asItWas)));
        QApplication::processEvents();

        l->findChild<QSplitter*>()->setSizes({400, 700});
        QApplication::processEvents();
        saved = writeLayout(l->layout());
        w.close();
    }
    auto c = open(); // after a restart
    MainWindow w(c.get());
    w.show();
    QApplication::processEvents();
    CHECK(shape(w.layout()->layout()) == "horizontal(album_list,playlist_tabs(playlist))" && !w.layout()->canUndo());
    CHECK(std::abs(w.layout()->findChild<QSplitter*>()->sizes()[0] - readLayout(saved)["sizes"].toArray().at(0).toInt()) < 5);

    // Damaged and foreign files
    for (auto* bad : {"", "[]", "{", "{\"version\":1}", "{\"version\":2,\"layout\":{}}"}) CHECK_THROWS(readLayout(bad), std::runtime_error);
    const auto shapeOf = [](const char* text) { return shape(readLayout(QByteArray("{\"version\":1,\"layout\":") + text + "}")); };
    CHECK(shapeOf("{}") == "empty" && shapeOf("{\"type\":\"tabs\"}") == "tabs(empty)" && shapeOf("{\"type\":\"horizontal\",\"children\":[1,{\"type\":\"playlist\"}],\"sizes\":[5]}") == "horizontal(empty,playlist)");
    QJsonObject deep{{"type", "playlist"}};
    for (int i = 0; i < 500; ++i) deep = QJsonObject{{"type", "tabs"}, {"children", QJsonArray{deep}}};
    w.layout()->setLayout(deep);
    CHECK(shape(w.layout()->layout()).endsWith("empty" + QString(25, ')')));
    const QJsonObject foreign{{"type", "from_the_future"}, {"bands", 80}};
    w.layout()->setLayout(foreign);
    CHECK(w.layout()->layout() == foreign); // kept for a version that knows it
}

static void panels() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    w.layout()->setLayout(readLayout(R"({"version":1,"layout":{"type":"vertical","children":[{"type":"artwork"},{"type":"properties"},{"type":"spectrum"},{"type":"playlist"}]}})"));
    CHECK(QDir(g_dir->path()).mkpath("art"));
    const QString a = wav("a.wav", 30), b = wav("art/b.wav", 1);
    QImage red(40, 30, QImage::Format_RGB32);
    red.fill(Qt::red);
    CHECK(red.save(qt(path("art/Cover.PNG"))));
    c->addFiles({a, b}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2; }));
    auto* art = w.layout()->findChild<ArtworkPanel*>();
    auto* info = w.layout()->findChild<PropertiesPanel*>();
    const auto value = [&](const QString& name) { for (int i = 0; i < info->rowCount(); ++i) if (info->item(i, 0)->text() == name) return info->item(i, 1)->text(); return QString(); };
    w.playlist()->setCurrentIndex(w.playlist()->model()->index(1, 0));
    CHECK(until([&] { return art->image().size() == QSize(40, 30) && value("File name") == "b.wav"; }));
    w.playlist()->selectAll();
    CHECK(until([&] { return value("Tracks") == "2"; }));
    c->settings().setValue("viewers_follow_playback", true);
    emit c->styleChanged();
    c->playItem(c->active(), 0); // has no picture, and playing goes before the selection
    CHECK(until([&] { return art->image().isNull(); }));
    c->stop();

    w.layout()->setLayout(presets()[presets().size() - 2].layout); // with the playlist manager
    auto* lists = w.layout()->findChild<PlaylistManager*>();
    const uint64_t other = c->lists().create("Other");
    c->edited();
    CHECK(lists->count() == 2 && lists->item(0)->text() == "Default (2)" && lists->item(1)->text() == "Other (0)");
    lists->setCurrentRow(1);
    CHECK(c->active() == other && w.playlist()->model()->rowCount() == 0);
    CHECK(lists->model()->moveRow({}, 1, {}, 0));
    CHECK(until([&] { return c->lists().all()[0].id == other; }) && lists->item(0)->text() == "Other (0)" && c->active() == other);

    // The same in a window, of which there is one
    auto* entry = action(w, "View", "Playlist Manager");
    entry->trigger();
    entry->trigger();
    CHECK(w.findChildren<PlaylistManager*>().size() == 2);
    for (auto* m : w.findChildren<PlaylistManager*>()) if (m->window() != &w) { CHECK(m->isVisible() && m->count() == 2); m->setCurrentRow(1); }
    CHECK(c->active() != other && lists->currentRow() == 1);
    // Always on top and the layout stand apart
    QString sections;
    for (auto* a : entry->associatedObjects()) if (auto* m = qobject_cast<QMenu*>(a)) {
        for (auto* x : m->actions()) sections += x->isSeparator() ? '-' : '.';
        if (const QString shot = qEnvironmentVariable("LV_SHOT"); !shot.isEmpty()) { m->ensurePolished(); m->adjustSize(); m->grab().save(shot); }
    }
    CHECK(sections == ".-.....-.");
}

static void arrows() { // Breeze itself is not there in most tests, so its name does
    makeRoomForArrows();
    const auto width = [](const char* style, bool longer, bool key) {
        QApplication::setStyle(QStyleFactory::create("fusion"));
        QApplication::style()->setObjectName(style);
        QMenu menu;
        menu.addAction(longer ? "A much longer entry than the other one" : "Short");
        if (key) menu.actions()[0]->setShortcut(QKeySequence("Ctrl+Shift+F12"));
        menu.addMenu("Visualisations")->addAction("x");
        int out = 0;
        for (int again = 0; again < 3; ++again) { menu.popup({0, 0}); CHECK(!out || out == menu.width()); out = menu.width(); menu.hide(); }
        return out;
    };
    CHECK(width("breeze", false, false) > width("fusion", false, false));
    CHECK(width("breeze", true, false) == width("fusion", true, false) && width("breeze", false, true) == width("fusion", false, true));
}

// By hand, with Wine: LUVAR_WORKERS is the folder of the worker, LV_COMPONENT a component, of which it tells how often each
// panel draws, and what is in the console. With the fixture's foo_dsp_fixture.dll it checks more: its panels are as blue as
// what is heard is loud. LV_PANEL picks some. The screen has to be larger than the window
static void realVisuals() {
    const QString file = wav("steps.wav", 20);
    QFile f(file);
    CHECK(f.open(QIODevice::ReadWrite) && f.seek(44));
    QByteArray b;
    const bool fixture = qEnvironmentVariable("LV_COMPONENT").contains("fixture");
    for (int i = 0; i < 20 * 8000; ++i) { // another level every 2 s, or a beat with some tones, as most draw nothing without a wave
        const double t = i / 8000.0, beat = std::exp(-8 * std::fmod(t, 0.5));
        const int v = fixture ? (i / 8000 % 4 < 2 ? 8192 : 16384) : int(9000 * beat * std::sin(440 * t) + 5000 * std::sin(2764 * t) + 3000 * std::sin(6000 * t + 3 * std::sin(5 * t)));
        b.append(char(v & 255)).append(char(v >> 8));
    }
    CHECK(f.write(b) == b.size() && f.flush());
    QImage cover(600, 600, QImage::Format_RGB32); // for those that show it
    for (int y = 0; y < 600; ++y) for (int x = 0; x < 600; ++x) cover.setPixel(x, y, (x / 100 + y / 100) % 2 ? 0xFFFF40FF : 0xFFFFFF00);
    CHECK(cover.save(qt(path("cover.png"))));
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qEnvironmentVariable("LV_COMPONENT")});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }, 120000));
    c->addFiles({qEnvironmentVariable("LV_MUSIC", file)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1 && !c->unread(); }));
    if (const QString guid = qEnvironmentVariable("LV_PLACE"); !guid.isEmpty()) { // as in a theme of the original: its panel has to be found by that
        const auto bytes = fcl::Guid::of(guid.toUtf8().constData()).bytes;
        w.layout()->setLayout({{"type", "empty"}, {"wanted", "A panel"}, {"id", QString(QByteArray(reinterpret_cast<const char*>(bytes.data()), 16).toHex())}});
        CHECK(w.layout()->layout()["type"] == "component" && until([&] { auto* p = w.layout()->findChild<ComponentVisual*>(); return p && !p->view()->picture().isNull(); }, 60000));
        std::printf("the place has %s\n", qPrintable(w.layout()->layout()["name"].toString()));
        return;
    }
    if (const auto& o = c->offers()[0]; o.visuals.empty()) { std::printf("no visualisations: %s\n", o.problem.c_str()); CHECK(false); }
    bool good = true;
    for (auto& v : c->offers()[0].visuals) {
        if (!v.panel || !qt(v.name).contains(qEnvironmentVariable("LV_PANEL"))) continue;
        QElapsedTimer clock;
        clock.start();
        w.layout()->setLayout(QJsonObject{{"type", "component"}, {"component", qt(c->offers()[0].component.name)}, {"id", qt(v.id)}, {"name", qt(v.name)}});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // the one before
        auto* panel = w.layout()->findChild<ComponentVisual*>();
        CHECK(panel);
        const bool shown = until([&] { return !panel->view()->picture().isNull(); }, 60000);
        const auto first = clock.elapsed();
        c->playItem(c->active(), 0);
        int pictures = 0;
        QObject counter;
        QObject::connect(panel->view(), &PageView::drawn, &counter, [&] { ++pictures; });
        const auto save = [&](const QString& more) { if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) w.grab().save(to + "/real-" + qt(v.name).remove(' ') + more + ".png"); };
        if (c->offers()[0].component.name != "foo_dsp_fixture") { // only looks whether it goes on
            std::printf("%s: first picture after %lld ms, then in each second", v.name.c_str(), first);
            for (int n = 0; n < 15; ++n) {
                const int before = pictures;
                until([] { return false; }, 1000);
                std::printf(" %d", pictures - before);
                if (n % 7 == 0) save(QString("-%1").arg(n));
                if (const QStringList sizes = qEnvironmentVariable("LV_SIZES").split(' ', Qt::SkipEmptyParts); n >= 2 && n - 2 < sizes.size()) { // as if dragged there
                    const QStringList wanted = sizes[n - 2].split('x');
                    const QSize from = w.size(), by = QSize(wanted[0].toInt(), wanted[1].toInt()) - from;
                    for (int i = 1; i <= 20; ++i) { w.resize(from + by * i / 20); until([] { return false; }, 15); }
                    std::printf(" [%dx%d]", panel->view()->width(), panel->view()->height());
                }
                if (n == 4 && qEnvironmentVariableIsSet("LV_MENU")) { // what its menu has, and that entry of it
                    click(panel->view(), Qt::RightButton, panel->view()->rect().center());
                    QMenu* m = nullptr;
                    if (!until([&] { return (m = panel->view()->findChild<QMenu*>("page_menu")) && m->isVisible(); })) { std::printf(" [no menu]"); continue; }
                    QAction* wanted = nullptr;
                    const std::function<void(QMenu*)> look = [&](QMenu* in) {
                        for (auto* a : in->actions()) {
                            if (a->menu()) look(a->menu());
                            else if (!a->isSeparator()) std::printf(" [%s]", qPrintable(a->text()));
                            if (!wanted && a->text().contains(qEnvironmentVariable("LV_MENU"))) wanted = a;
                        }
                    };
                    look(m);
                    if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) m->grab().save(to + "/real-menu.png");
                    if (wanted && !qEnvironmentVariable("LV_MENU").isEmpty()) wanted->trigger();
                    m->close();
                    until([] { return false; }, 3000);
                    std::fflush(stdout);
                    if (std::system("xwininfo -root -tree 2>/dev/null | grep '\"' | head -12")) std::printf(" [no xwininfo]");
                }
                if (n == 4 && qEnvironmentVariableIsSet("LV_DOUBLE")) {
                    const QPointF at(panel->view()->rect().center());
                    for (const auto kind : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
                        QMouseEvent e(kind, at, panel->view()->mapToGlobal(at), Qt::LeftButton, kind == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                        QCoreApplication::sendEvent(panel->view(), &e);
                    }
                }
            }
            std::printf("\n%s\n", qPrintable(c->console().join("\n")));
            c->stop();
            continue;
        }
        const auto blue = [&] { const QImage i = panel->view()->picture(); return i.isNull() ? -1 : qBlue(i.pixel(i.width() / 2, i.height() / 2)); };
        double late[2] = {-1, -1};
        for (int n = 0; n < 2; ++n) if (until([&] { return std::abs(blue() - (n ? 64 : 128)) < 6; }, 8000)) late[n] = c->status().position - 2 * (n + 1);
        const double seconds = c->status().position;
        const bool ok = shown && std::fabs(late[0]) < 0.25 && std::fabs(late[1]) < 0.25;
        good &= ok;
        std::printf("%s: %s, first picture after %lld ms, %.0f pictures a second, %.0f and %.0f ms after what is heard, %dx%d\n", v.name.c_str(), ok ? "good" : "BAD", first, pictures / std::max(0.1, seconds), late[0] * 1000, late[1] * 1000, panel->view()->picture().width(), panel->view()->picture().height());
        std::fflush(stdout);
        save("");
        c->stop();
    }
    CHECK(good);
}

// foo_bpm itself, from LV_COMPONENT. By hand, with xdotool on an X server
static void realBpm() {
    const auto beats = [](const char* name, double bpm) {
        const QString file = wav(name, 40);
        QFile f(file);
        CHECK(f.open(QIODevice::ReadWrite) && f.seek(44));
        QByteArray b;
        for (int i = 0; i < 40 * 8000; ++i) {
            const double since = std::fmod(i / 8000.0, 60 / bpm);
            const int v = int(20000 * std::exp(-30 * since) * std::sin(1200 * since));
            b.append(char(v & 255)).append(char(v >> 8));
        }
        CHECK(f.write(b) == b.size());
        return file;
    };
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->installComponents({qEnvironmentVariable("LV_COMPONENT")});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }, 120000));
    for (auto& x : c->offers()[0].commands) {
        std::string menu;
        for (auto& m : x.menu) menu += m + " / ";
        std::printf("%s%s%s\n", menu.c_str(), x.name.c_str(), x.usual ? "" : " (hidden)");
    }
    c->addFiles({beats("a.wav", 120), beats("b.wav", 96)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 2 && !c->unread(); }));
    const auto tracks = [&] { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(c->active())->items) t.push_back(i.track); return t; };
    const auto bpm = [&](size_t n) { const auto v = tracks()[n]->values("bpm"); return v.empty() ? 0 : std::atof(v[0].c_str()); };
    const auto run = [&](const char* part) {
        for (auto& x : c->offers()[0].commands) if (qt(x.name).contains(part)) return c->runCommand(qt(c->offers()[0].component.name), qt(x.id), tracks());
        CHECK(!"there");
    };
    const auto press = [&](const char* window, const char* key) { // once it is there
        QElapsedTimer t;
        t.start();
        const QString find = QString("w=$(xdotool search --onlyvisible --name '%1' 2>/dev/null | head -1); [ -n \"$w\" ]").arg(window);
        CHECK(until([&] { return std::system(qPrintable(find)) == 0; }, 60000));
        std::printf("%s after %lld ms\n", window, t.elapsed());
        if (const QString to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty() && std::system(qPrintable(find + " && sleep 0.5 && import -window $w " + to + "/bpm-" + QString(window).remove(' ') + ".png")) != 0) {}
        CHECK(until([&] { return std::system(qPrintable(find + QString(" && xdotool windowfocus $w key --window $w %1").arg(key))) != 0; }, 10000)); // until it is closed
    };
    const auto said = [&] { return qPrintable(c->console().join("\n")); };
    run("Automatically");
    press("BPM Analysis Results", "Return");
    if (!until([&] { return bpm(0) > 0 && bpm(1) > 0 && !c->commandsRunning(); }, 20000)) { std::printf("%s\n", said()); CHECK(false); }
    std::printf("120: %.2f, 96: %.2f\n", bpm(0), bpm(1));
    const double was = bpm(0);
    CHECK(std::fabs(was - 120) < 2 && std::fabs(bpm(1) - 96) < 2);
    QElapsedTimer t;
    t.start();
    run("Double");
    CHECK(until([&] { return std::fabs(bpm(0) - 2 * was) < 0.1; }, 20000));
    std::printf("doubled after %lld ms\n", t.elapsed());
    run("Halve");
    CHECK(until([&] { return std::fabs(bpm(0) - was) < 0.1 && !c->commandsRunning(); }, 20000));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Playing; }));
    run("Manually");
    press("Manual BPM Calculation", "Escape");
    CHECK(until([&] { return !c->commandsRunning(); }, 10000));
    std::printf("%s\n", said());
}

// Windows that a component describes. The component is tests/fake_worker.cpp
struct Describing {
    DescribedLink link;
    std::shared_ptr<bridge::WorkerClient> worker;
    QStringList seen;
    explicit Describing(const std::string& program, bool wait = false) {
        QFile::remove(log());
        bridge::setEnvironment("LUVAR_FAKE_PAGE", log().toUtf8());
        bridge::WorkerOptions o;
        o.command = {program, "gain"};
        o.native = true;
        worker = std::make_shared<bridge::WorkerClient>(o, nullptr, nullptr, bridge::PageCallbacks{}, nullptr, nullptr, link.handler());
        if (!wait) start();
    }
    void start() {
        link.start({[w = worker](const std::string& id) { return w->openDescribed("/x/foo_described.so", id); }, [w = worker](const bridge::ViewInput& i) { w->send(i); }});
    }
    static QString log() { return qt(path("described.log")); }
    static QStringList told() { QFile f(log()); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).split(' ', Qt::SkipEmptyParts) : QStringList(); }
    static bool heard(const QString& what, int ms = 10000) { return until([&] { return told().contains(what); }, ms); }
};
static void click(const QWidget* w, const QPoint& at, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {}) { QTest::mouseClick(w->window()->windowHandle(), button, keys, w->mapTo(w->window(), at)); }
static void click(const QWidget* w) { click(w, w->rect().center()); }
static void keys(QWidget* w, const QString& text) { for (const QChar c : text) QTest::keyClick(w->window()->windowHandle(), c.toLatin1()); }
static void key(QWidget* w, Qt::Key k, Qt::KeyboardModifiers m = {}) { QTest::keyClick(w->window()->windowHandle(), k, m); }
template <class W> static W* field(const QWidget& in, const char* id) { auto* w = in.findChild<W*>(QString("described_") + id); CHECK(w); return w; }
static void inBothColours(QWidget& w, const char* name) { // if pictures are wanted
    const QString to = qEnvironmentVariable("LUVAR_PICTURES");
    if (to.isEmpty()) return;
    const QPalette before = QApplication::palette();
    for (const char* theme : {"light", "dark"}) {
        applyLook({theme, {}, {}});
        until([] { return false; }, 100);
        CHECK(w.grab().save(to + "/" + name + "-" + theme + ".png"));
    }
    applyLook({});
    until([] { return false; }, 50);
}

// The same in the player: its pages in the preferences, its tree and its texts in menus and in the layout
static void describedComponent() {
    { // as much of a library for Linux as is looked at
        std::string so("\x7f" "ELF\x02\x01\x01", 7);
        so.resize(16);
        so += std::string("\x03\x00", 2) + char(QSysInfo::buildCpuArchitecture() == "arm64" ? 0xB7 : 0x3E) + std::string(200, '\0');
        std::ofstream(path("foo_described.so"), std::ios::binary) << so;
    }
    QFile::remove(Describing::log());
    bridge::setEnvironment("LUVAR_FAKE_PAGE", Describing::log().toUtf8());
    const auto told = [](const QString& what) { return Describing::told().count(what); };
    auto c = open();
    c->installComponents({qt(path("foo_described.so"))});
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    const auto same = [&] {
        const auto& o = c->offers()[0];
        CHECK(o.problem.empty() && o.component.kind == components::Kind::Native && o.described.size() == 4 && o.describedPage(0) && !o.describedPage(1));
        CHECK(o.settings == std::vector<bridge::SettingsPage>({{"Tools", "Fake server"}}) && o.viewers.back() == "Fake browser" && o.describedAs("a3") && !o.describedAs("zz"));
    };
    same();
    const std::string so = c->offers()[0].component.path;
    c.reset();
    c = open(); // it is known from the last time
    CHECK(c->offers().size() == 1 && !c->examining());
    same();
    c->addFiles({wav("a.wav", 30)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1 && !c->unread(); }));
    MainWindow w(c.get());
    w.show();

    // Preferences
    c->openComponentSettings("foo_described");
    PreferencesDialog* p = nullptr;
    CHECK(until([&] { return (p = w.findChild<PreferencesDialog*>()) && p->isVisible(); }));
    const auto page = [&] { for (auto* d : p->findChildren<DescribedPage*>()) if (d->isVisible() && d->filled()) return d; return static_cast<DescribedPage*>(nullptr); };
    CHECK(until([&] { return page(); }) && !p->findChild<QPushButton*>("open_page")->isVisible());
    auto* server = field<QLineEdit>(*page(), "server");
    server->setFocus();
    server->selectAll();
    keys(server, "other");
    CHECK(until([&] { return page()->changed() && Describing::told().contains("server=other"); }));
    auto* apply = p->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
    apply->click();
    CHECK(until([&] { return told("applied-other") == 1 && !page()->changed(); }) && until([&] { return !c->examining(); }));
    apply->click(); // there is nothing new
    until([] { return false; }, 200);
    CHECK(told("applied-other") == 1);
    auto* button = field<QPushButton>(*page(), "dialog");
    button->click();
    DescribedDialog* dialog = nullptr;
    CHECK(until([&] { for (auto* d : QApplication::topLevelWidgets()) if (auto* one = qobject_cast<DescribedDialog*>(d); one && one->isVisible()) dialog = one; return dialog; }));
    const QPointer<QWidget> gone = dialog;
    dialog->reject();
    CHECK(until([&] { return !gone; }));
    p->reject();
    CHECK(until([&] { return Describing::told().filter("close").size() >= 2; }));

    // Menus: the tree is a library
    const auto entry = [&](const char* text) { for (auto* a : w.findChildren<QAction*>()) if (a->text() == text) return a; return static_cast<QAction*>(nullptr); };
    CHECK(entry("Fake browser") && entry("Fake lyrics") && entry("Fake biography"));
    const auto shown = [&]<class T>(T*) { T* one = nullptr; for (auto* t : w.findChildren<T*>()) if (t->isVisible()) one = t; return one; };
    entry("Fake browser")->trigger();
    DescribedTree* tree = nullptr;
    CHECK(until([&] { return (tree = shown(static_cast<DescribedTree*>(nullptr))) && tree->tree()->model()->rowCount() == 5; }));
    entry("Fake browser")->trigger(); // it is there
    until([] { return false; }, 100);
    CHECK(w.findChildren<DescribedTree*>().size() == 1);
    tree->tree()->expand(tree->tree()->model()->index(0, 0));
    CHECK(until([&] { return tree->tree()->model()->rowCount(tree->tree()->model()->index(0, 0)) == 30; }));
    tree->tree()->setCurrentIndex(tree->tree()->model()->index(3, 0, tree->tree()->model()->index(0, 0)));
    until([] { return false; }, 200);
    tree->window()->close();
    CHECK(until([&] { return w.findChildren<DescribedTree*>().isEmpty(); }));
    entry("Fake browser")->trigger(); // the next one begins there
    CHECK(until([&] { return (tree = shown(static_cast<DescribedTree*>(nullptr))) && tree->tree()->currentIndex().data() == "Album 4"; }));
    tree->window()->close();
    CHECK(until([&] { return w.findChildren<DescribedTree*>().isEmpty(); }));

    // A text goes with what plays
    entry("Fake lyrics")->trigger();
    DescribedText* text = nullptr;
    CHECK(until([&] { return (text = shown(static_cast<DescribedText*>(nullptr))); }));
    CHECK(text->due() == -1);
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Playing; }));
    c->seek(12.5);
    CHECK(until([&] { return text->due() == 5; }));

    // As its settings change it gets another worker, and the panel with it
    const QPointer<DescribedText> before = text;
    c->settingsApplied(so, true, "");
    CHECK(until([&] { return !before && (text = shown(static_cast<DescribedText*>(nullptr))) && text->due() > 4; }));
    text->window()->close();

    // In the layout, where it waits for the component if that is missing
    auto* layout = w.findChild<LayoutView*>();
    layout->setLayout({{"type", "component"}, {"component", "foo_described"}, {"id", "a4"}, {"name", "Fake biography"}});
    CHECK(until([&] { return layout->findChild<DescribedText*>() && layout->findChild<DescribedText*>()->isVisible(); }));
    CHECK(until([&] { return !c->examining(); }));

    // There is a version for Windows, too. The preferences stay open while the user goes from one to the other and back
    {
        writeDll("foo_described.dll");
        std::filesystem::copy_file(path("foo_described.dll"), std::filesystem::path(so).replace_extension(".dll"));
        PreferencesDialog d(c.get(), &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        d.show();
        const auto use = [&](bool native) {
            c->setNative("foo_described", native);
            CHECK(until([&] { return !c->examining() && (c->offers()[0].component.kind == components::Kind::Native) == native; }) && c->offers()[0].problem.empty());
        };
        const auto drawn = [&] { auto* v = d.findChild<PageView*>(); return v->isVisible() && !v->picture().isNull(); };
        const auto described = [&] { for (auto* one : d.findChildren<DescribedPage*>()) if (one->isVisible() && one->filled()) return true; return false; };
        c->setNative("foo_described", true); // which it is so far, as there was no other
        use(false);
        for (const bool open : {true, false}) { // the page is the one that is shown meanwhile, or is clicked afterwards
            for (const bool native : {true, false, true, false}) {
                if (!open) d.showPage("Components");
                use(native);
                d.showPage("Tools\nFake server");
                CHECK(until([&] { return native ? described() : drawn(); }));
                CHECK(native ? !drawn() : !described());
                CHECK(d.findChild<QLabel*>("report_to_us")->isVisible() == native); // problems of the other one are for its author
                d.findChild<QPushButton*>("reset_page")->click();
                d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
                CHECK(until([&] { return !c->examining(); }));
            }
        }
        use(true);
        d.reject();
    }
    { // Turned off: nothing of it runs or is shown, until it is on again
        const auto workers = [&] { // processes of ours that have a component
            int n = 0;
            for (auto& e : std::filesystem::directory_iterator("/proc")) {
                std::ifstream stat(e.path() / "stat"), line(e.path() / "cmdline");
                std::string pid, name, state, parent, command;
                if (stat >> pid >> name >> state >> parent && parent == std::to_string(getpid()) && state != "Z" && std::getline(line, command) && command.find("fake-worker") != command.npos) ++n;
            }
            return n;
        };
        PreferencesDialog d(c.get(), &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        d.show();
        d.showPage("Tools\nFake server");
        CHECK(until([&] { for (auto* one : d.findChildren<DescribedPage*>()) if (one->isVisible() && one->filled()) return true; return false; }));
        CHECK(entry("Fake browser") && workers() > 0);
        const auto row = [&]() -> QTreeWidgetItem* { for (auto* t : d.findChildren<QTreeWidget*>()) for (auto* i : t->findItems("foo_described", Qt::MatchExactly, 2)) return i; return nullptr; };
        const auto says = [&](const char* what) { for (auto* l : layout->findChildren<QLabel*>()) if (l->isVisible() && l->text().contains(what)) return true; return false; };
        d.showPage("Components");
        CHECK(row() && row()->checkState(0) == Qt::Checked);
        row()->setCheckState(0, Qt::Unchecked);
        CHECK(until([&] { return c->turnedOff(c->offers()[0].component) && workers() == 0; }));
        CHECK(row() && row()->checkState(0) == Qt::Unchecked && row()->text(0).endsWith("(turned off)") && !entry("Fake browser") && !entry("Fake lyrics") && says("turned off"));
        CHECK(c->offers().size() == 1 && c->offers()[0].settings.empty() && !c->offers()[0].listens && c->offers()[0].component.both);
        inBothColours(d, "component-off");
        c->examineComponents(); // also then it is left alone
        CHECK(until([&] { return !c->examining(); }) && workers() == 0 && !entry("Fake browser") && c->offers()[0].problem.empty());
        c->playItem(c->active(), 0); // and when something new plays
        until([] { return false; }, 500);
        CHECK(workers() == 0);
        {
            auto again = open(); // the next time, too, without looking at it
            CHECK(!again->examining() && again->offers().size() == 1 && again->turnedOff(again->offers()[0].component) && again->offers()[0].viewers.empty());
        }
        row()->setCheckState(0, Qt::Checked);
        CHECK(until([&] { return !c->turnedOff(c->offers()[0].component) && !c->examining() && entry("Fake browser"); }));
        same();
        CHECK(until([&] { return layout->findChild<DescribedText*>() && layout->findChild<DescribedText*>()->isVisible(); }));
        d.showPage("Tools\nFake server");
        CHECK(until([&] { for (auto* one : d.findChildren<DescribedPage*>()) if (one->isVisible() && one->filled()) return true; return false; }));
        d.reject();
    }
    c->removeComponent("foo_described");
    CHECK(until([&] { return !layout->findChild<DescribedText*>(); }));
    CHECK(until([&] { for (auto* l : layout->findChildren<QLabel*>()) if (l->isVisible() && l->text().contains("not installed")) return true; return false; }));
}

// foo_navidrome without Wine, as it comes with the player: tests/navidrome_player_test.py has the server for it
static void navidrome() {
    const QStringList given = qEnvironmentVariable("LUVAR_NAVIDROME").split('\n');
    CHECK(given.size() == 6);
    const size_t songs = given[3].toULongLong();
    const bool before = given[4] == "1";
    const auto workers = [] { // that run now
        std::vector<pid_t> out;
        for (auto& e : std::filesystem::directory_iterator("/proc")) {
            const pid_t id = pid_t(QString::fromStdString(e.path().filename().string()).toInt());
            if (!id) continue;
            std::ifstream f(e.path() / "stat");
            const std::string line{std::istreambuf_iterator<char>(f), {}};
            if (line.find("(luvar-host)") == line.npos) continue;
            std::istringstream rest(line.substr(line.rfind(')') + 2));
            char state;
            pid_t parent;
            rest >> state >> parent;
            if (parent == getpid() && state != 'Z') out.push_back(id);
        }
        return out;
    };
    auto c = open();
    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
    const auto offer = [&]() -> const components::Offer& { return c->offers().at(0); };
    CHECK(offer().component.kind == components::Kind::Native && offer().component.included && offer().problem.empty());
    MainWindow w(c.get());
    w.show();
    if (!before) { // It does nothing until it is set up
        CHECK(offer().decoders.empty() && offer().commands.empty() && offer().viewers.empty() && !offer().listens && !offer().settings.empty());
        c->addFiles({wav("a.wav", 3)}, c->active(), 0);
        CHECK(until([&] { return count(*c) == 1 && !c->unread(); }));
        c->playItem(c->active(), 0);
        CHECK(until([&] { return c->state() == State::Playing; }) && until([&] { return workers().empty(); }));
        c->stop();
        c->openComponentSettings("foo_navidrome");
        PreferencesDialog* p = nullptr;
        CHECK(until([&] { return (p = w.findChild<PreferencesDialog*>()) && p->isVisible(); }));
        const auto page = [&] { for (auto* d : p->findChildren<DescribedPage*>()) if (d->isVisible() && d->filled()) return d; return static_cast<DescribedPage*>(nullptr); };
        CHECK(until([&] { return page(); }));
        const auto* report = p->findChild<QLabel*>("report_to_us");
        CHECK(report->isVisible() && report->text().contains("/issues") && report->geometry().bottom() < page()->geometry().top());
        inBothColours(*p, "navidrome-page");
        for (auto [id, text] : {std::pair{"url", given[0]}, {"user", given[1]}, {"password", given[2]}}) {
            auto* f = field<QLineEdit>(*page(), id);
            f->setFocus(); // and the one before loses it
            f->selectAll();
            f->insert(text);
            until([] { return false; }, 300);
        }
        field<QPushButton>(*page(), "test")->setFocus();
        until([] { return false; }, 1300); // it only answers the first of these. All stay as they were typed
        for (auto [id, text] : {std::pair{"url", given[0]}, {"user", given[1]}, {"password", given[2]}}) CHECK(field<QLineEdit>(*page(), id)->text() == text);
        CHECK(until([&] { return page()->changed(); }));
        field<QPushButton>(*page(), "test")->click();
        CHECK(until([&] { return field<QLabel>(*page(), "test_status")->text().contains("onnect") && !field<QLabel>(*page(), "test_status")->text().contains("..."); }));
        std::printf("test: %s\n", qPrintable(field<QLabel>(*page(), "test_status")->text()));
        p->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        c->lists().replace(c->active(), {});
        c->edited();
    }
    CHECK(until([&] { return !c->examining() && offer().listens; }));
    CHECK(offer().folder == "navidrome://" && !offer().decoders.empty() && !offer().commands.empty());

    // The library
    c->library().addFolder("navidrome://server/");
    c->rescan();
    CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == songs; }, 20000));
    size_t named = 0;
    for (auto& t : *c->library().tracks()) named += !t.values("title").empty() && !t.values("artist").empty() && t.length > 0;
    CHECK(named > songs * 9 / 10);

    // Playing, with a cover, and on to the next one
    Tracks some; // short ones, by the address of the library. Those of its browser play, too
    for (auto& t : *c->library().tracks()) if (some.size() < 3 && t.length >= 5 && t.length < 7 && qt(t.path).endsWith(".flac")) some.push_back(std::make_shared<core::Track>(t));
    CHECK(some.size() == 3);
    for (auto& t : *c->library().tracks()) if (t.length >= 12 && qt(t.path).endsWith(".flac")) { some[1] = std::make_shared<core::Track>(t); break; } // the next one is only at hand once all of this is
    CHECK(some[1]->length >= 12);
    c->lists().insert(c->active(), 0, some);
    c->edited();
    c->addFiles({"navidrome://track/" + given[5]}, c->active(), 3);
    CHECK(until([&] { return count(*c) == 4 && !c->unread(); }));
    ArtworkPanel art(c.get());
    std::vector<float> sound;
    uint32_t rate = 0;
    const auto loud = [&] { sound = c->heard(512, rate); return std::any_of(sound.begin(), sound.end(), [](float s) { return std::fabs(s) > 0.01f; }); };
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->state() == State::Playing && loud(); }));
    CHECK(!c->track()->values("title").empty());
    CHECK(until([&] { return art.image().width() > 0; }));
    CHECK(until([&] { return c->lists().playing().index == 1 && loud(); }, 30000));

    // Its worker dies: another one takes over, and what plays next is heard
    auto now = workers();
    CHECK(now.size() == 1); // one for all of it
    kill(now[0], SIGKILL);
    CHECK(until([&] { return workers() != now; }));
    c->playItem(c->active(), 2);
    const bool next = until([&] { return c->state() == State::Playing && c->lists().playing().index == 2 && c->status().position > 0.5 && loud(); }, 20000);
    if (!next) for (auto& m : c->messages()) std::printf("%s\n", qPrintable(m));
    CHECK(next);

    // Its windows
    for (auto& d : offer().described) {
        if (d.kind == bridge::Described::Page) continue;
        emit c->describedWanted("foo_navidrome", qt(d.id));
        CHECK(until([&] { for (auto* v : w.findChildren<ComponentVisual*>()) if (v->isVisible() && v->id() == qt(d.id) && (v->findChild<DescribedTree*>() || v->findChild<DescribedText*>())) return true; return false; }));
        if (d.kind != bridge::Described::Tree) continue;
        auto* tree = w.findChild<DescribedTree*>();
        CHECK(until([&] { return tree->tree()->model()->rowCount() > 3; }));
        inBothColours(*tree, "navidrome-tree");
    }
    CHECK(until([&] { return workers().size() == 1; })); // they share it
    CHECK(until([&] { return c->lists().playing().index == 3 && c->track()->path == ("navidrome://track/" + given[5]).toStdString() && c->status().position > 0.5 && loud(); }, 30000)); // what was played before is reported
    c->stop();

    // Its commands in the menus of the window: what is in the playlist goes to the server, and comes back into another one
    for (auto& m : offer().main) { std::string in; for (auto& part : m.menu) in += part + " > "; std::printf("%s%s%s\n", in.c_str(), m.text.c_str(), m.flags & bridge::MenuEntry::Hidden ? " (only for keys)" : ""); }
    const auto choose = [&](const QString& name) { for (auto& i : commands(&w)) if (i.name == name) return i.action->trigger(); CHECK(!"there"); };
    const auto restored = [&]() -> const core::Playlist* { for (auto& p : c->lists().all()) if (p.name == "Navidrome Play Queue") return &p; return nullptr; };
    QStringList inLibrary; // in a submenu there, and nothing of it in File
    for (auto* m : w.findChildren<QMenu*>()) if (m->title() == "Navidrome") for (auto* a : m->actions()) inLibrary << a->text();
    CHECK(inLibrary == QStringList({"Bookmark Current Position", "Save Play Queue to Navidrome", "Restore Play Queue from Navidrome", "AudioMuse-AI"}));
    for (auto& i : commands(&w)) CHECK(!(i.name.startsWith("File") && i.name.contains("Navidrome")));
    for (auto* m : w.findChildren<QMenu*>()) for (auto* a : m->actions()) CHECK(a->text() != "Open Navidrome Browser"); // it is Library > Navidrome Browser
    choose("Library / Navidrome / Save Play Queue to Navidrome");
    QDialog* said = nullptr; // how many there were
    CHECK(until([&] { for (auto* d : QApplication::topLevelWidgets()) if (auto* q = qobject_cast<QDialog*>(d); q && q->isVisible() && q->windowTitle() == "Save Play Queue") said = q; return said; }));
    said->close();
    CHECK(until([&] { return !c->commandsRunning(); }) && !restored());
    choose("Library / Navidrome / Restore Play Queue from Navidrome");
    CHECK(until([&] { return restored() && restored()->items.size() == 4 && c->state() == State::Playing && loud(); }, 20000));
    c->stop();
    for (auto& m : c->messages()) std::printf("%s\n", qPrintable(m));
}

static void describedPage(const std::string& program) {
    { // Typing, while answers to what was typed before come
        Describing d(program, true);
        DescribedPage p(d.link.open("a1"));
        p.resize(640, 640);
        p.show();
        CHECK(p.findChild<QLabel*>("described_text")->isVisible() && !p.filled());
        d.start();
        CHECK(until([&] { return p.filled(); }) && !p.changed());
        auto* server = field<QLineEdit>(p, "server");
        CHECK(server->text() == "music.example" && field<QLineEdit>(p, "word")->echoMode() == QLineEdit::Password && field<QCheckBox>(p, "https")->isChecked());
        CHECK(field<QDoubleSpinBox>(p, "number")->text() == "320 kbit/s" && field<QComboBox>(p, "format")->currentText() == "Opus");
        inBothColours(p, "page");
        click(server);
        CHECK(server->hasFocus());
        key(server, Qt::Key_Home);
        for (int i = 0; i < 25; ++i) {
            keys(server, QString(QChar('a' + i)));
            until([] { return false; }, 25);
            CHECK(server->text() == QString("abcdefghijklmnopqrstuvwxy").left(i + 1) + "music.example" && server->cursorPosition() == i + 1);
        }
        CHECK(d.heard("server=abcdefghijklmnopqrstuvwxymusic.example") && until([&] { return p.changed(); }));
        const auto sent = d.told().filter("server=").size();
        CHECK(sent >= 3 && sent < 12); // not each key
        // A selection stays, too, and so does what is in between as others change
        server->setSelection(2, 5);
        until([] { return false; }, 200);
        field<QCheckBox>(p, "https")->toggle();
        CHECK(d.heard("https=0"));
        until([] { return false; }, 100);
        CHECK(!field<QCheckBox>(p, "https")->isChecked() && server->selectedText() == "cdefg");
        const auto others = [&] { return static_cast<QGroupBox*>(field<QTreeView>(p, "table")->parentWidget()); }; // a group follows, too
        CHECK(until([&] { return !others()->isEnabled() && others()->title() == "Other servers, without https"; }));
        click(field<QCheckBox>(p, "https"), {8, field<QCheckBox>(p, "https")->height() / 2});
        CHECK(d.heard("https=1") && field<QCheckBox>(p, "https")->isChecked());
        CHECK(until([&] { return others()->isEnabled() && others()->title() == "Other servers"; }));
        // What was typed goes before a button, in this order, and the button brings a field that was not there
        click(server);
        key(server, Qt::Key_End);
        keys(server, "z");
        CHECK(!p.findChild<QWidget*>("described_extra"));
        click(field<QPushButton>(p, "test"));
        CHECK(d.heard("pressed-test") && d.told().indexOf("server=abcdefghijklmnopqrstuvwxymusic.examplez") == d.told().indexOf("pressed-test") - 1);
        CHECK(until([&] { return p.findChild<QWidget*>("described_extra"); }) && field<QLabel>(p, "status")->text() == "The server does not know this password");
        CHECK(field<QLineEdit>(p, "server") == server && server->text().endsWith("examplez"));
        inBothColours(p, "page-problem");
        // The same while its focus is in a field, which the keyboard does
        click(server);
        key(server, Qt::Key_End);
        QTest::keyClick(server->window()->windowHandle(), Qt::Key_Left);
        field<QPushButton>(p, "test")->click();
        CHECK(until([&] { return !p.findChild<QWidget*>("described_extra"); }) && server->hasFocus() && server->cursorPosition() == server->text().size() - 1);
        // Several lines
        auto* tags = field<QPlainTextEdit>(p, "tags");
        click(tags->viewport());
        key(tags, Qt::Key_End, Qt::ControlModifier);
        key(tags, Qt::Key_Return);
        keys(tags, "Folk");
        CHECK(until([&] { return d.told().join(' ').contains("tags=Rock\nJazz\nFolk"); }) && tags->toPlainText() == "Rock\nJazz\nFolk" && tags->textCursor().position() == 14);
        // A number, by keys, and not by the wheel on the way through the page
        auto* number = field<QDoubleSpinBox>(p, "number");
        QWheelEvent wheel(QPointF(5, 5), number->mapToGlobal(QPointF(5, 5)), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(number, &wheel);
        CHECK(number->value() == 320);
        number->setFocus();
        key(number, Qt::Key_Up);
        CHECK(d.heard("number=328"));
        auto* format = field<QComboBox>(p, "format");
        format->setFocus();
        key(format, Qt::Key_Up);
        CHECK(d.heard("format=0") && until([&] { return !number->isEnabled(); }));
        // A folder is typed or picked
        auto* folder = field<QLineEdit>(p, "folder");
        CHECK(folder->text() == "/tmp" && folder->actions().size() == 1);
        QTimer::singleShot(200, [&] { auto* w = p.findChild<QFileDialog*>(); CHECK(w); w->setDirectory(QDir::rootPath()); w->findChild<QLineEdit*>("fileNameEdit")->setText(QDir::homePath()); QMetaObject::invokeMethod(w, "accept"); });
        folder->actions().first()->trigger();
        CHECK(folder->text() == QDir::homePath() && d.heard(("folder=" + QDir::homePath().toStdString()).c_str()));
        // Defaults, also of the field that has the focus
        server->setFocus();
        keys(server, "more");
        p.reset();
        CHECK(d.heard("defaults") && until([&] { return server->text() == "music.example"; }) && number->isEnabled() && number->value() == 320 && tags->toPlainText() == "Rock\nJazz");
        // Apply has what was typed just before, and says why it does not work
        QString problem = "none";
        server->selectAll();
        key(server, Qt::Key_Delete);
        p.apply([&](const QString& s) { problem = s; });
        CHECK(until([&] { return problem != "none"; }) && problem == "It needs an address" && p.findChild<QLabel*>("described_problem")->isVisible() && p.changed());
        keys(server, "now");
        p.apply([&](const QString& s) { problem = s; });
        CHECK(until([&] { return problem.isEmpty(); }) && d.told().last() == "applied-now" && until([&] { return !p.changed(); }) && !p.findChild<QLabel*>("described_problem")->isVisible());
        const auto before = d.told().filter("applied").size();
        p.apply(); // there is nothing to
        until([] { return false; }, 50);
        CHECK(d.told().filter("applied").size() == before && !d.told().join(' ').contains("secret"));
    }
    { // The table: checks, editing while something changes, selection
        Describing d(program);
        DescribedPage p(d.link.open("a1"));
        p.resize(640, 700);
        p.show();
        CHECK(until([&] { return p.filled(); }));
        auto* table = field<QTreeView>(p, "table");
        const auto* m = table->model();
        const auto cell = [&](int row, int column) { return table->visualRect(m->index(row, column)); };
        CHECK(m->rowCount() == 3 && m->index(1, 0).data(Qt::CheckStateRole) == Qt::Unchecked && !field<QPushButton>(p, "remove")->isEnabled());
        p.findChild<QScrollArea*>()->ensureWidgetVisible(table);
        click(table->viewport(), cell(1, 0).center());
        CHECK(d.heard("table=1") && until([&] { return field<QPushButton>(p, "remove")->isEnabled(); }));
        click(table->viewport(), {cell(1, 0).left() + 9, cell(1, 0).center().y()});
        CHECK(d.heard("checked-table1:1") && until([&] { return m->index(1, 0).data(Qt::CheckStateRole) == Qt::Checked; }));
        QTest::mouseDClick(p.windowHandle(), Qt::LeftButton, {}, table->viewport()->mapTo(&p, cell(2, 1).center()));
        QPointer<QLineEdit> editor;
        CHECK(until([&] { return (editor = table->viewport()->findChild<QLineEdit*>()); }));
        keys(editor, "10.1");
        field<QPushButton>(p, "add")->click(); // a row comes above it
        CHECK(until([&] { return m->rowCount() == 4; }) && editor && editor->text() == "10.1" && editor->hasFocus());
        keys(editor, ".1.1");
        key(editor, Qt::Key_Return);
        CHECK(d.heard("edited-table3,1:10.1.1.1") && until([&] { return m->index(3, 1).data() == "10.1.1.1"; }) && m->index(3, 0).data() == "Garden");
        CHECK(table->selectionModel()->selectedRows().size() == 1 && table->selectionModel()->isRowSelected(3, {}));
        // Apply takes what is still in the editor
        table->edit(m->index(0, 0));
        editor = table->viewport()->findChild<QLineEdit*>();
        CHECK(editor);
        editor->setText("Cellar");
        bool done = false;
        p.apply([&](const QString&) { done = true; });
        CHECK(until([&] { return done; }) && d.told().indexOf("edited-table0,0:Cellar") > 0 && d.told().indexOf("edited-table0,0:Cellar") < d.told().indexOf("applied-music.example"));
    }
    { // A dialog, which stays open until it works
        Describing d(program);
        QPointer<DescribedDialog> dialog;
        d.link.onDialog = [&](std::unique_ptr<DescribedView> view, const QString& title) { dialog = new DescribedDialog(std::move(view), title); };
        DescribedPage p(d.link.open("a1"));
        p.resize(640, 640);
        p.show();
        CHECK(until([&] { return p.filled(); }));
        const auto open = [&] {
            field<QPushButton>(p, "dialog")->click();
            CHECK(until([&] { return dialog && dialog->isVisible(); }) && dialog->windowTitle() == "New playlist");
        };
        open();
        auto* name = field<QLineEdit>(*dialog, "server");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        CHECK(name->hasFocus());
        click(buttons->button(QDialogButtonBox::Ok));
        CHECK(until([&] { return dialog->findChild<QLabel*>("described_problem")->isVisible(); }) && buttons->button(QDialogButtonBox::Ok)->isEnabled());
        inBothColours(*dialog, "dialog");
        name->setFocus();
        keys(name, "Mine");
        key(name, Qt::Key_Return);
        CHECK(until([&] { return !dialog; }) && d.told().contains("applied-Mine"));
        open();
        click(dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel));
        CHECK(until([&] { return !dialog; }) && until([&] { return d.told().filter("close").size() >= 1; }));
        // The worker ends while both are open
        open();
        name = field<QLineEdit>(p, "server");
        QString why;
        QObject::connect(&p, &DescribedPage::closed, [&](const QString& s) { why = s; });
        name->setText("die");
        CHECK(until([&] { return !why.isEmpty(); }) && p.findChild<QPushButton*>("described_again")->isVisible() && p.findChild<QLabel*>("described_text")->text().contains(why));
        CHECK(dialog && dialog->isVisible() && !dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->isEnabled());
        inBothColours(p, "page-ended");
        QString late;
        p.apply([&](const QString& s) { late = s; }, true);
        CHECK(!late.isEmpty());
        dialog->reject();
        CHECK(until([&] { return !dialog; }));
    }
    { // It goes at once after OK: what is applied still arrives, and who asked hears of it
        Describing d(program);
        auto p = std::make_unique<DescribedPage>(d.link.open("a1"));
        CHECK(until([&] { return p->filled(); }));
        field<QLineEdit>(*p, "server")->setText("");
        QString problem;
        p->apply([&](const QString& s) { problem = s; });
        p.reset();
        CHECK(!d.link.idle() && until([&] { return !problem.isEmpty(); }) && problem == "It needs an address" && d.link.idle() && d.heard("close1"));
        // One that never opened
        p = std::make_unique<DescribedPage>(d.link.open("nothing"));
        CHECK(until([&] { return p->findChild<QLabel*>("described_text")->text().contains("there is no such window"); }));
    }
    { // The link first, and then what is left of the page
        auto d = std::make_unique<Describing>(program);
        DescribedPage p(d->link.open("a1"));
        CHECK(until([&] { return p.filled(); }));
        d.reset();
        field<QLineEdit>(p, "server")->setText("x");
        until([] { return false; }, 200);
    }
}

static void describedTree(const std::string& program) {
#ifdef __SANITIZE_ADDRESS__
    const int rowsOfMany = 5000; // it takes most of a minute for the others
#else
    const int rowsOfMany = 200000;
#endif
    bridge::setEnvironment("LUVAR_FAKE_ROWS", QByteArray::number(rowsOfMany));
    { // as bytes, since it goes through a file
        QImage cover(300, 200, QImage::Format_RGB32);
        cover.fill(QColor("#3070b0"));
        CHECK(cover.save(qt(path("described.png"))));
        bridge::setEnvironment("LUVAR_FAKE_COVER", QByteArray::fromStdString(path("described.png")));
    }
    struct Got { Tracks tracks; QString name; int times = 0; };
    const auto into = [](Got& g) { return [&g](const Tracks& t, const QString& name) { g = {t, name, g.times + 1}; }; };
    const auto find = [](const DescribedTree& t, const QString& text, const QModelIndex& in = {}) {
        const auto* m = t.tree()->model();
        for (int i = 0; i < m->rowCount(in); ++i) if (m->index(i, 0, in).data() == text) return m->index(i, 0, in);
        return QModelIndex();
    };
    const auto wait = [](int ms) { until([] { return false; }, ms); };
    {
        Describing d(program);
        Got played, added, fresh;
        DescribedTree t(d.link.open("a2"), {into(played), into(added), into(fresh), {}});
        t.resize(420, 520);
        t.show();
        auto* v = t.tree();
        const auto* m = v->model();
        const auto at = [&](const QModelIndex& i) { v->scrollTo(i); return v->visualRect(i).center(); };
        const auto twice = [&](const QModelIndex& i) { const QPoint p = v->viewport()->mapTo(&t, at(i)); QTest::mouseClick(t.windowHandle(), Qt::LeftButton, {}, p); QTest::mouseDClick(t.windowHandle(), Qt::LeftButton, {}, p); QTest::mouseRelease(t.windowHandle(), Qt::LeftButton, {}, p); };
        CHECK(m->rowCount() == 1 && m->index(0, 0).data() == "Loading...");
        CHECK(until([&] { return m->rowCount() == 5; }) && find(t, "Radio").isValid());
        // By keys alone
        t.search()->setFocus();
        key(v, Qt::Key_Down);
        CHECK(v->hasFocus() && v->currentIndex() == m->index(0, 0));
        key(v, Qt::Key_Right);
        const QPersistentModelIndex albums = find(t, "Albums");
        CHECK(until([&] { return m->rowCount(albums) == 30; }) && d.heard("selected-albums"));
        CHECK(until([&] { return d.told().filter("picture-").size() >= 5; }));
        wait(300);
        const auto pictures = d.told().filter("picture-").size();
        CHECK(pictures < 25 && d.told().contains("picture-cover0@28") && !d.told().contains("picture-cover29@28")); // those that are seen
        CHECK(v->grab().toImage().pixelColor(v->mapTo(v, v->viewport()->mapTo(v, QPoint(v->visualRect(m->index(0, 0, albums)).left() + 4 + 14, v->visualRect(m->index(0, 0, albums)).center().y())))) == QColor("#3070b0"));
        const auto album = [&](int i) { return m->index(i, 0, albums); };
        v->setExpanded(album(4), true);
        CHECK(until([&] { return m->rowCount(album(4)) == 9; }));
        v->scrollToTop();
        inBothColours(t, "tree");
        // Double click plays, on what does not open. Enter as well
        twice(m->index(2, 0, album(4)));
        CHECK(until([&] { return played.times == 1; }) && played.tracks.size() == 1 && played.tracks[0]->path == "fake://album4/2" && played.name == "3. A Song");
        key(v, Qt::Key_Down);
        key(v, Qt::Key_Return);
        CHECK(until([&] { return played.times == 2; }) && played.tracks[0]->path == "fake://album4/3");
        // The menu: ours, then those of the component
        const auto menu = [&](const QModelIndex& i) {
            const QPoint p = at(i);
            QContextMenuEvent e(QContextMenuEvent::Mouse, p, v->viewport()->mapToGlobal(p));
            click(v->viewport(), p);
            QApplication::sendEvent(v->viewport(), &e);
            CHECK(until([&] { return QApplication::activePopupWidget(); }));
            return static_cast<QMenu*>(QApplication::activePopupWidget());
        };
        const auto entry = [](QMenu* in, const QString& text) { for (auto* a : in->actions()) if (a->text() == text) return a; CHECK(!"there"); return static_cast<QAction*>(nullptr); };
        QMenu* open = menu(album(5));
        CHECK(open->actions().size() == 7 && open->actions()[0]->text() == "Play" && open->actions()[1]->text() == "Add to current playlist" && open->actions()[2]->text() == "Add to new playlist" && open->actions()[3]->isSeparator() && open->actions()[4]->text() == "Star && keep");
        QTest::mouseClick(open->windowHandle(), Qt::LeftButton, {}, open->actionGeometry(open->actions()[2]).center());
        CHECK(until([&] { return fresh.times == 1; }) && fresh.tracks.size() == 9 && fresh.name == "Album 6" && played.times == 2);
        // Several, one of them in another that is selected
        v->selectionModel()->select(QItemSelection(album(3), album(4)), QItemSelectionModel::ClearAndSelect);
        v->selectionModel()->select(m->index(0, 0, album(4)), QItemSelectionModel::Select);
        open = menu(album(6)); // and this alone, as elsewhere
        entry(open, "Add to current playlist")->trigger();
        open->close();
        CHECK(until([&] { return added.times == 1; }) && added.tracks.size() == 9 && d.told().contains("tracks-album6"));
        v->selectionModel()->select(QItemSelection(album(3), album(4)), QItemSelectionModel::ClearAndSelect);
        v->selectionModel()->select(m->index(0, 0, album(4)), QItemSelectionModel::Select);
        v->setFocus();
        QContextMenuEvent byKey(QContextMenuEvent::Keyboard, {}, {});
        QApplication::sendEvent(v->viewport(), &byKey);
        CHECK(until([&] { return QApplication::activePopupWidget(); }));
        open = static_cast<QMenu*>(QApplication::activePopupWidget());
        entry(open, "Add to current playlist")->trigger();
        open->close();
        CHECK(until([&] { return added.times == 2; }) && added.tracks.size() == 18 && added.name == "Albums" && d.told().contains("tracks-album3,album4"));
        // What goes wrong is said
        twice(find(t, "Broken"));
        CHECK(until([&] { return m->rowCount(find(t, "Broken")) == 1 && m->index(0, 0, find(t, "Broken")).data().toString().startsWith("The server does not answer."); }));
        const auto asked = d.told().filter("rows-broken").size();
        twice(m->index(0, 0, find(t, "Broken")));
        CHECK(until([&] { return d.told().filter("rows-broken").size() == asked + 1; }));
        open = menu(album(2));
        entry(open, "Play")->trigger();
        open->close();
        CHECK(until([&] { return t.findChild<QLabel*>("described_note")->text() == "The server does not answer"; }) && played.times == 2);
        inBothColours(t, "tree-problem");
        // Closed before it was there
        v->expand(find(t, "Slow"));
        CHECK(d.heard("rows-slow"));
        CHECK(m->index(0, 0, find(t, "Slow")).data() == "Loading...");
        v->collapse(find(t, "Slow"));
        CHECK(d.heard("gaveup-slow") && !d.told().contains("gaveup"));
        // Others: what is open, selected and at the top stays
        v->setCurrentIndex(m->index(1, 0, album(4)));
        v->selectionModel()->select(album(8), QItemSelectionModel::Select);
        const QPersistentModelIndex eight = album(8), song = m->index(1, 0, album(4));
        const int rows = int(d.told().filter("rows-").size());
        open = menu(m->index(1, 0, album(4)));
        v->selectionModel()->select(eight, QItemSelectionModel::Select);
        entry(entry(open, "Server")->menu(), "Read again")->trigger();
        open->close();
        CHECK(until([&] { return m->rowCount() == 6 && m->rowCount(albums) == 29; }) && m->index(0, 0).data() == "Fresh" && albums.isValid() && albums.row() == 1);
        CHECK(until([&] { return d.told().filter("rows-").size() == rows + 4; })); // the outermost, albums, album4 and what went wrong, and not what is closed
        CHECK(eight.isValid() && eight.row() == 7 && song.isValid() && v->currentIndex() == song && v->selectionModel()->isSelected(song) && v->selectionModel()->isSelected(eight) && v->isExpanded(song.parent()));
        // Search: what was open is so again afterwards
        t.search()->setFocus();
        keys(t.search(), "Radio");
        CHECK(until([&] { return m->rowCount() == 2; }) && m->index(1, 0).data() == "Found Radio" && d.told().filter("?R").size() == 1); // not at each key
        inBothColours(t, "tree-found");
        key(t.search(), Qt::Key_Escape);
        CHECK(t.search()->text().isEmpty() && until([&] { return m->rowCount() == 6 && m->rowCount(find(t, "Albums")) == 29 && m->rowCount(m->index(3, 0, find(t, "Albums"))) == 9; }));
        keys(t.search(), "zzz");
        CHECK(until([&] { return m->rowCount() == 1 && m->index(0, 0).data() == "Found zzz"; }));
        key(t.search(), Qt::Key_Escape);
        CHECK(until([&] { return m->rowCount() == 6; }));

        // Many
        const QPersistentModelIndex many = find(t, "Many");
        QElapsedTimer clock;
        clock.start();
        v->expand(many);
        CHECK(until([&] { return m->rowCount(many) == rowsOfMany; }, 30000));
        const auto opened = clock.restart();
        v->scrollTo(m->index(rowsOfMany - 1, 0, many));
        v->grab();
        const auto scrolled = clock.restart();
        v->setFocus();
        v->setCurrentIndex(m->index(0, 0, many));
        QTest::keyClick(t.windowHandle(), Qt::Key_End, Qt::ShiftModifier);
        const auto selected = clock.restart();
        wait(150);
        CHECK(until([&] { return !d.told().filter("selected-m0,m1,m2,..").isEmpty(); }));
        clock.restart();
        click(v->viewport(), at(m->index(100, 0, many)));
        const auto clicked = clock.restart();
        v->collapse(albums);
        const auto closed = clock.elapsed();
        std::printf("%d rows: %lld ms until they were there, %lld to scroll and draw, %lld to select all, %lld for a click, %lld to close another\n", rowsOfMany, (long long)opened, (long long)scrolled, (long long)selected, (long long)clicked, (long long)closed);
        CHECK(opened < 10000 && scrolled < 1000 && selected < 2000 && clicked < 1000);
        // Where the user was, and keys
        {
            Describing other(program);
            Got more;
            DescribedTree u(other.link.open("a2"), {into(played), into(more), {}, {}});
            std::vector<std::vector<std::string>> places;
            QObject::connect(&u, &DescribedTree::placeChanged, [&](const std::vector<std::string>& now) { places.push_back(now); });
            u.goTo({"albums", "album20", "album20/2"});
            u.resize(420, 300);
            u.show();
            auto* uv = u.tree();
            const auto* um = uv->model();
            const auto* note = u.findChild<QLabel*>("described_note");
            const auto there = [&] { const QModelIndex i = uv->currentIndex(); return i.data() == "3. A Song" && i.parent().data() == "Album 21" && uv->selectionModel()->isSelected(i) && uv->viewport()->rect().intersects(uv->visualRect(i)); };
            CHECK(until(there));
            CHECK(until([&] { return note->isVisible() && note->text() == "5 sections"; }));
            wait(200);
            CHECK(places.empty()); // it is known
            inBothColours(u, "tree-place");
            uv->setFocus();
            key(uv, Qt::Key_Return, Qt::ShiftModifier);
            CHECK(until([&] { return more.times == 1; }) && more.tracks.size() == 1 && note->text() == "5 sections");
            // A search, and back
            key(uv, Qt::Key_F, Qt::ControlModifier);
            CHECK(u.search()->hasFocus());
            keys(u.search(), "Album");
            CHECK(until([&] { return note->text() == "1 &lt;found&gt;"; }) && until([&] { return um->rowCount() == 2 && um->rowCount(find(u, "Albums")) == 30; }));
            inBothColours(u, "tree-groups");
            uv->setCurrentIndex(um->index(1, 0, find(u, "Albums")));
            wait(200);
            CHECK(places.empty());
            u.search()->setFocus();
            key(u.search(), Qt::Key_Escape);
            CHECK(until(there));
            // Another place
            uv->setFocus();
            key(uv, Qt::Key_Down);
            CHECK(until([&] { return places.size() == 1; }) && places[0] == std::vector<std::string>({"albums", "album20", "album20/3"}));
            // Read anew
            const auto asked = other.told().count("rows-");
            uv->setFocus();
            key(uv, Qt::Key_F5);
            CHECK(until([&] { return other.told().count("rows-") == asked + 1; }));
            u.search()->setFocus();
            key(u.search(), Qt::Key_F5);
            CHECK(until([&] { return other.told().count("rows-") == asked + 2; }));
            wait(200);
            CHECK(uv->currentIndex().data() == "4. A Song");
            // No longer there, and a user who is quicker
            uv->setCurrentIndex(find(u, "Radio"));
            u.goTo({"albums", "gone", "x"});
            wait(200);
            CHECK(uv->currentIndex() == find(u, "Radio"));
            u.goTo({"slow", "x"});
            uv->setCurrentIndex(find(u, "Many"));
            wait(200);
            CHECK(places.back() == std::vector<std::string>({"many"}));
        }
        // It ends
        QString why;
        QObject::connect(&t, &DescribedTree::closed, [&](const QString& s) { why = s; });
        d.link.fail("It was stopped");
        CHECK(why == "It was stopped" && t.findChild<QPushButton*>("described_again")->isVisible() && !v->isEnabled());
    }
}

// Really dragged, which needs a platform that can: xcb, on a server of its own. Tracks of album 2 take a while, so they are let go before
// anybody knows them, and those of album 3 cannot be had
static void describedDrag(const std::string& program) {
    const auto wait = [](int ms) { until([] { return false; }, ms); };
    auto c = open();
    const uint64_t list = c->lists().create("Dragged into");
    c->setActive(list);
    c->edited();
    TrackView playlist(c.get(), true);
    for (const int which : {5, 1, 2}) {
        Describing d(program);
        QWidget both;
        auto* side = new QHBoxLayout(&both);
        auto* t = new DescribedTree(d.link.open("a2"), {});
        side->addWidget(t);
        side->addWidget(&playlist);
        both.resize(900, 500);
        both.show();
        CHECK(QTest::qWaitForWindowExposed(&both));
        auto* v = t->tree();
        const auto* m = v->model();
        CHECK(until([&] { return m->rowCount() == 5; }));
        v->expand(m->index(0, 0));
        CHECK(until([&] { return m->rowCount(m->index(0, 0)) == 30; }));
        const QModelIndex row = m->index(which, 0, m->index(0, 0));
        const size_t before = c->lists().find(list)->items.size();
        const QPoint from = v->viewport()->mapTo(&both, v->visualRect(row).center()), to = playlist.mapTo(&both, playlist.rect().center());
        QWindow* w = both.windowHandle();
        QTest::mousePress(w, Qt::LeftButton, {}, from);
        int step = 0;
        QTimer mouse; // the drag has an event loop of its own
        QObject::connect(&mouse, &QTimer::timeout, [&] {
            if (++step < 6) QTest::mouseMove(w, to + QPoint(step * 3, 0));
            else { mouse.stop(); QTest::mouseRelease(w, Qt::LeftButton, {}, to + QPoint(15, 0)); }
        });
        mouse.start(30);
        for (int i = 1; i < 6 && !step; ++i) QTest::mouseMove(w, from + QPoint(i * 5, 0)); // it begins in here
        CHECK(until([&] { return step >= 6; }));
        const auto now = [&] { return c->lists().find(list)->items.size(); };
        if (which == 1) CHECK(now() == before); // not yet
        if (which == 2) { CHECK(until([&] { return t->findChild<QLabel*>("described_note")->text() == "The server does not answer"; }) && now() == before); }
        else CHECK(until([&] { return now() == before + 9; }) && c->lists().find(list)->items.back().track->path == "fake://album" + std::to_string(which) + "/8");
        CHECK(d.told().filter("tracks-").size() == 1);
        wait(50);
        CHECK(now() == before + (which == 2 ? 0 : 9)); // and once only
        playlist.setParent(nullptr);
    }
}

static void describedText(const std::string& program) {
    const auto wait = [](int ms) { until([] { return false; }, ms); };
    struct Still : QProxyStyle { // for those who want nothing to move
        int styleHint(StyleHint h, const QStyleOption* o, const QWidget* w, QStyleHintReturn* r) const override { return h == SH_Widget_Animation_Duration ? 0 : QProxyStyle::styleHint(h, o, w, r); }
    } still;
    Describing d(program);
    DescribedText t(d.link.open("a3")); // a line every 2 seconds, from 2 on
    t.resize(380, 420);
    t.show();
    auto* lines = t.findChild<QAbstractScrollArea*>("described_lines");
    auto* bar = lines->verticalScrollBar();
    CHECK(until([&] { return bar->maximum() > 0; }) && t.due() == -1 && bar->value() == 0);
    double sought = -1;
    QObject::connect(&t, &DescribedText::seekWanted, [&](double s) { sought = s; });
    t.setPosition(1, false);
    CHECK(t.due() == -1);
    t.setPosition(50, false);
    CHECK(t.due() == 24);
    wait(400);
    CHECK(bar->value() > 0);
    // It is in the middle: a click there is one on it
    click(lines->viewport());
    CHECK(sought == 50);
    inBothColours(t, "text");
    // It goes on by itself, and smoothly
    const int before = bar->value();
    std::set<int> places;
    const auto watch = QObject::connect(bar, &QScrollBar::valueChanged, [&](int v) { places.insert(v); });
    QElapsedTimer clock;
    clock.start();
    t.setPosition(51.7, true);
    CHECK(t.due() == 24 && until([&] { return t.due() == 25; }) && clock.elapsed() >= 280 && clock.elapsed() < 600);
    wait(400);
    CHECK(places.size() > 3 && *places.begin() >= before && bar->value() > before && bar->value() == *places.rbegin());
    t.setPosition(52.5, false);
    places.clear();
    lines->setStyle(&still);
    t.setPosition(54, false);
    CHECK(t.due() == 26 && places.size() == 1);
    lines->setStyle(QApplication::style());
    QObject::disconnect(watch);
    // The user looks at another place, and is left alone there for a while
    QWheelEvent wheel(QPointF(50, 50), lines->viewport()->mapToGlobal(QPointF(50, 50)), {}, {0, 1200}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(lines->viewport(), &wheel);
    CHECK(until([&] { return !t.follows(); }));
    wait(100);
    const int there = bar->value();
    CHECK(there < before);
    t.setPosition(56, false);
    wait(400);
    CHECK(t.due() == 27 && bar->value() == there);
    CHECK(until([&] { return t.follows(); }, 6000));
    wait(400);
    CHECK(bar->value() > before);
    // By keys as well. A click on a line ends it
    lines->setFocus();
    key(lines, Qt::Key_PageUp);
    CHECK(!t.follows());
    click(lines->viewport());
    CHECK(t.follows() && sought > 2 && sought < 56);
    t.setPosition(sought, false);
    CHECK(t.due() == int(sought / 2) - 1);
    t.setPosition(1e6, true);
    CHECK(t.due() == 59);
    wait(400);
    CHECK(bar->value() == bar->maximum());
    t.setPosition(-1, false);
    CHECK(t.due() == -1);
    // The menu, and then the same without times
    t.setPosition(50, false);
    wait(400);
    QContextMenuEvent e(QContextMenuEvent::Mouse, lines->viewport()->rect().center(), lines->viewport()->mapToGlobal(lines->viewport()->rect().center()));
    QApplication::sendEvent(lines->viewport(), &e);
    CHECK(until([&] { return QApplication::activePopupWidget(); }));
    auto* menu = static_cast<QMenu*>(QApplication::activePopupWidget());
    CHECK(menu->actions().size() == 4 && menu->actions()[3]->text() == "Other lyrics");
    menu->actions()[0]->trigger();
    CHECK(QGuiApplication::clipboard()->text().startsWith("Line 25 "));
    menu->actions()[3]->trigger();
    menu->close();
    CHECK(d.heard("command-other") && until([&] { return t.due() == -1; }));
    sought = -1;
    click(lines->viewport());
    CHECK(sought == -1 && !t.follows());
    { // Without times from the beginning
        DescribedText plain(d.link.open("a4"));
        plain.resize(380, 420);
        plain.show();
        auto* b = plain.findChild<QAbstractScrollArea*>("described_lines")->verticalScrollBar();
        CHECK(until([&] { return b->maximum() > 0; }));
        plain.setPosition(50, true);
        CHECK(plain.due() == -1 && b->value() == 0);
        inBothColours(plain, "text-plain");
    }
    CHECK(d.heard("close2"));
    QString why;
    QObject::connect(&t, &DescribedText::closed, [&](const QString& s) { why = s; });
    d.link.fail("It was stopped");
    CHECK(why == "It was stopped" && t.findChild<QLabel*>("described_note")->isVisible() && lines->isVisible());
}

int main(int argc, char** argv) {
    CHECK(argc >= 3);
    // The same on every desktop: its plugins would bring its looks, and connect to its bus before a test has one of its own
    if (!QByteArray(argv[1]).contains("picture")) {
        for (auto* name : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_VERSION", "GNOME_DESKTOP_SESSION_ID", "QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE"}) bridge::setEnvironment(name, nullptr);
        if (QByteArray(argv[1]) != "tray_watcher" && QByteArray(argv[1]) != "card_switch" && QByteArray(argv[1]) != "shares" && QByteArray(argv[1]) != "on_top_client") bridge::setEnvironment("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    }
    QApplication app(argc, argv);
    QTemporaryDir dir;
    g_dir = &dir;
    const std::string t = argv[1];
    if (t != "navidrome" && !qEnvironmentVariableIsSet("LUVAR_INCLUDED_COMPONENTS")) bridge::setEnvironment("LUVAR_INCLUDED_COMPONENTS", ""); // or each would start them, whenever that is
    if (argc == 4 && (t == "unread" || t == "components" || t == "quiet_decoder" || t == "decoding" || t == "waveform" || t == "component_visuals" || t == "rendering" || t == "component_commands" || t == "component_menus" || t == "inserted" || t == "background" || t == "effect_panels" || t == "dsp_switches" || t == "convert_afar" || t == "described_component")) { // the stand-in for Wine and its worker
        bridge::setEnvironment("LUVAR_WORKER", QByteArray(argv[3]) + " gain");
        bridge::setEnvironment("LUVAR_WINEPREFIX", QByteArray::fromStdString(path("wine")));
    }
    if (t == "unread") { unread(); unreadable(); }
    else if (t == "network") network();
    else if (t == "ask_servers") askServers();
    else if (t == "web_parts") webParts();
    else if (t == "navidrome") navidrome();
    else if (t == "described_component") describedComponent();
    else if (t == "described_page") describedPage(argv[3]);
    else if (t == "described_tree") describedTree(argv[3]);
    else if (t == "described_text") describedText(argv[3]);
    else if (t == "described_drag") describedDrag(argv[3]);
    else if (t == "secrets") return secrets();
    else if (t == "real_visuals") realVisuals();
    else if (t == "real_bpm") realBpm();
    else if (t == "advanced") advancedPage();
    else if (t == "tagging") tagging();
    else if (t == "foreign_playlist") foreignPlaylist();
    else if (t == "look") looks();
    else if (t == "global_keys") return globalKeys();
    else if (t == "on_top") return onTop();
    else if (t == "on_top_client") return onTopClient(argv[2]);
    else if (t == "menus") menus(argv[2]);
    else if (t == "arrows") arrows();
    else if (t == "radio") radio();
    else if (t == "stations") stations();
    else if (t == "resuming") resuming();
    else if (t == "awake") return awake();
    else if (t == "equalizer") equalizerWindow();
    else if (t == "components_picture") { auto c = open(); ComponentsPage p(c.get()); p.resize(620, 300); p.show(); CHECK(p.grab().save(argv[2])); }
    else if (t == "crossfader_picture") { auto c = open(); const auto o = components::builtIn("crossfader"); c->setDsps({{components::builtIn().component, o.guid, o.name, true, o.defaultPreset}}); DspWindow d(c.get(), 0); d.show(); CHECK(d.grab().save(argv[2])); }
    else if (t == "native_picture") {
        auto c = open();
        const auto& d = *native::findDsp(argv[3]);
        auto s = native::Settings(d.settings);
        if (argc > 4) s.set(d.settings[0], argv[4]);
        c->setDsps({{components::builtIn().component, d.id, d.name, true, s.preset()}});
        NativeDspWindow w(c.get(), 0);
        w.show();
        CHECK(w.grab().save(argv[2]));
    }
    else if (t == "resampler_picture") { auto c = open(); const auto& o = components::resampler(); c->setDsps({{components::builtIn().component, o.guid, o.name, true, o.defaultPreset}}); ResamplerWindow r(c.get(), 0); r.show(); CHECK(r.grab().save(argv[2])); }
    else if (t == "output_picture") { // ui-test output_picture OUT: the page, and the toolbar while it is forced
        auto c = open(); MainWindow w(c.get()); w.resize(1000, 500); w.show();
        PreferencesDialog p(c.get(), nullptr); p.resize(900, 760); p.showPage("Output"); p.show(); CHECK(p.grab().save(argv[2]));
        c->setBitPerfect(true); CHECK(w.grab().save(QString(argv[2]) + ".main.png"));
    }
    else if (t == "equalizer_picture") { auto c = open(); EqualizerWindow e(c.get()); e.setAttribute(Qt::WA_DeleteOnClose, false); e.show({}); e.findChildren<QSlider*>()[5]->setValue(7); CHECK(e.grab().save(argv[2])); }
    else if (t == "stations_picture") { // of the real list: ui-test stations_picture OUT
        auto c = open();
        RadioWindow r(c.get());
        r.setAttribute(Qt::WA_DeleteOnClose, false);
        r.QDialog::show();
        auto *land = r.findChild<FuzzyBox*>("country"), *tag = r.findChild<FuzzyBox*>("tag");
        until([&] { return land->filled() && tag->filled(); }, 30000);
        for (const char* t : {"uk", "usa", "germny", "swiz"}) { std::printf("%s:", t); const auto s = land->suggestions(t); for (size_t i = 0; i < s.size() && i < 4; ++i) std::printf(" [%s]", qPrintable(s[i].text)); std::puts(""); }
        for (const char* t : {"jaz", "drum bass", "clasical", "80"}) { std::printf("%s:", t); const auto s = tag->suggestions(t); for (size_t i = 0; i < s.size() && i < 6; ++i) std::printf(" [%s]", qPrintable(s[i].text)); std::puts(""); }
        land->choose("norwy");
        tag->choose("jazz");
        until([&] { return r.findChild<QLabel*>("note")->text().endsWith(" stations") && !r.findChild<QLabel*>("note")->text().contains("popular"); }, 30000);
        CHECK(r.grab().save(argv[2]));
        std::puts(qPrintable(c->console().join("\n")));
    }
    else if (t == "playlists") playlists();
    else if (t == "removed_lists") removedLists();
    else if (t == "opening") opening();
    else if (t == "filtering") filtering();
    else if (t == "playback") playback();
    else if (t == "output_failure") outputFailure();
    else if (t == "folders") folders();
    else if (t == "typing") typing();
    else if (t == "toolbar") toolbar();
    else if (t == "playing_time") playing_time();
    else if (t == "more_toolbars") moreToolbars();
    else if (t == "toolbar_header") toolbarHeader();
    else if (t == "attached") attached();
    else if (t == "format_help") formatHelp();
    else if (t == "own_buttons") ownButtons();
    else if (t == "counts") counts();
    else if (t == "same_album_list") sameAlbumList();
    else if (t == "album_sections") albumSections();
    else if (t == "facets") facets();
    else if (t == "more_panels") morePanels();
    else if (t == "library") media();
    else if (t == "layout") layout();
    else if (t == "panels") panels();
    else if (t == "quiet_decoder") quietDecoder();
    else if (t == "decoding") decoding();
    else if (t == "mpris") return mpris();
    else if (t == "tray") return trayIcon(false);
    else if (t == "notifications") return notifications();
    else if (t == "tray_shown") return trayIcon(true); // needs a display, X11 or Wayland
    else if (t == "tray_watcher") return trayWatcher();
    else if (t == "groups") { discs(); groups(); }
    else if (t == "components") componentPages();
    else if (t == "component_visuals") componentVisuals();
    else if (t == "component_commands") componentCommands();
    else if (t == "component_menus") componentMenus();
    else if (t == "inserted") inserted();
    else if (t == "background") background();
    else if (t == "gaps") gaps();
    else if (t == "effect_panels") effectPanels();
    else if (t == "dsp_switches") dspSwitches();
    else if (t == "convert_afar") convertAfar();
    else if (t == "convert_dsps") convertDsps();
    else if (t == "files") { files(); quitWhileMoving(); }
    else if (t == "undo_files") undoFilesTest();
    else if (t == "device_options") deviceOptions();
    else if (t == "card_switch") cardSwitch();
    else if (t == "waveform") waveform();
    else if (t == "shares") shares();
    else if (t == "context_menu") contextMenu();
    else if (t == "renamed") renamed();
    else if (t == "utilities") utilities();
    else if (t == "statistics") statisticsKept();
    else if (t == "preferences") preferences();
    else if (t == "gain") gain();
    else if (t == "shortcuts") shortcuts();
    else if (t == "places") places();
    else if (t == "rendering") rendering();
    else if (t == "containing_folder") return containing_folder();
    else if (t == "visualisation") visualisation();
    else if (t == "menu_pictures") { // in the style of the desktop: ui-test menu_pictures OUT
        auto c = open();
        MainWindow w(c.get());
        w.show();
        int n = 0;
        for (auto* m : w.findChildren<QMenu*>()) {
            m->popup({0, 0});
            for (auto* action : m->actions()) if (action->menu()) m->setActiveAction(action);
            until([] { return false; }, 50);
            CHECK(m->grab().save(QString("%1/menu-%2.png").arg(argv[2]).arg(++n)));
            std::printf("%d %s: %d wide, style %s\n", n, qPrintable(m->title()), m->width(), qPrintable(QApplication::style()->objectName()));
            m->hide();
        }
    }
    else if (t == "picture") { // of a filled window: ui-test picture OUT FILE...
        auto c = open();
        if (qEnvironmentVariableIsSet("LUVAR_DEVICE")) c->settings().setValue("device", qEnvironmentVariable("LUVAR_DEVICE")); // to show more than silence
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
        applyLook({"dark", {}, {}});
        w.layout()->setLayout(presets()[1].layout);
        setPlaylistStyle(c.get(), playlistStyles()[0].columns, playlistStyles()[0].group);
        w.resize(1300, 800);
        until([] { return false; }, 1500);
        CHECK(w.grab().save(QString(argv[2]) + "/dark.png"));
        for (auto& kind : Visualisation::kinds()) { // as on a full screen
            auto* v = Visualisation::make(kind.id, c.get(), &w)->showFullScreen();
            until([] { return false; }, 1200);
            v->resize(1920, 1080);
            CHECK(v->grab().save(QString(argv[2]) + "/full-" + kind.id + ".png"));
            v->resize(3840, 2160);
            QImage onto(v->size(), QImage::Format_RGB32);
            v->render(&onto);
            QElapsedTimer t;
            t.start();
            for (int i = 0; i < 20; ++i) v->render(&onto);
            std::printf("%s: %.1f ms a picture at 3840 x 2160\n", kind.id, double(t.nsecsElapsed()) / 2e7);
            v->close();
        }
        w.layout()->setLayout(QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "oscilloscope"}}, QJsonObject{{"type", "vu_meter"}}, QJsonObject{{"type", "vertical"}, {"children", QJsonArray{QJsonObject{{"type", "vu_meter"}}, QJsonObject{{"type", "spectrum"}}, QJsonObject{{"type", "spectrogram"}}}}}}}, {"sizes", QJsonArray{500, 150, 500}}});
        until([] { return false; }, 6000);
        CHECK(w.grab().save(QString(argv[2]) + "/panels.png"));
        {
            uint32_t rate = 0;
            const auto samples = c->heard(kSpectrumFrames, rate);
            QElapsedTimer t;
            t.start();
            for (int i = 0; i < 100; ++i) spectrum(samples, rate, 2160);
            std::printf("spectrum of 2160 bands: %.2f ms\n", double(t.nsecsElapsed()) / 1e8);
        }
        applyLook({"", {}, {}});
        QuickSetup q(c.get(), w.layout(), &w);
        q.setAttribute(Qt::WA_DeleteOnClose, false);
        q.show();
        CHECK(q.grab().save(QString(argv[2]) + "/setup.png"));
        PropertiesDialog d(c.get(), {c->track()}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        d.show();
        CHECK(d.grab().save(QString(argv[2]) + "/properties.png"));
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.show();
        CHECK(p.grab().save(QString(argv[2]) + "/preferences.png"));
        for (auto* name : {"Components", "DSP Manager", "FFmpeg", "Keyboard Shortcuts", "Media Library", "Networking", "Advanced", "Background and Notifications", "Colours and fonts", "Default User Interface", "Playlist View", "Album List", "Facets", "Shell Integration"}) {
            p.showPage(name);
            CHECK(p.grab().save(QString(argv[2]) + "/" + QString(name).section(' ', 0, 0).toLower() + ".png"));
        }
        std::vector<core::TrackRef> all;
        for (auto& i : c->lists().find(c->active())->items) all.push_back(i.track);
        ConverterDialog convert(c.get(), all, &w);
        convert.setAttribute(Qt::WA_DeleteOnClose, false);
        convert.QDialog::show();
        CHECK(convert.grab().save(QString(argv[2]) + "/converter.png"));
        c->settings().setValue("file_operations/copy_presets", QByteArray(R"({"Phone":{},"Car stick":{},"Backup":{}})"));
        FileOperationsDialog move(c.get(), all, FileOperationsDialog::Kind::Copy, &w);
        move.setAttribute(Qt::WA_DeleteOnClose, false);
        move.QDialog::show();
        CHECK(move.grab().save(QString(argv[2]) + "/copy.png"));
        FileOperationsDialog rename(c.get(), all, FileOperationsDialog::Kind::Rename, &w);
        rename.setAttribute(Qt::WA_DeleteOnClose, false);
        rename.QDialog::show();
        CHECK(rename.grab().save(QString(argv[2]) + "/rename.png"));
        all.assign(1, std::make_shared<core::Track>());
        std::const_pointer_cast<core::Track>(all[0])->path = "/tmp/a.mp3";
        TagTypesDialog types(c.get(), all, &w);
        types.setAttribute(Qt::WA_DeleteOnClose, false);
        types.show();
        CHECK(types.grab().save(QString(argv[2]) + "/tag_types.png"));
        p.showPage("Output");
        CHECK(p.grab().save(QString(argv[2]) + "/output.png"));
    }
    else if (t == "wine") { // real components: ui-test wine OUT MUSIC COMPONENT...
        QElapsedTimer clock;
        const auto lap = [&](const char* what) { std::printf("%s: %lld ms\n", what, clock.restart()); std::fflush(stdout); };
        const auto slowly = [](auto&& done) { return until(done, 180000); };
        clock.start();
        {
            auto c = open();
            MainWindow w(c.get());
            w.show();
            QStringList files;
            for (int i = 4; i < argc; ++i) files.append(argv[i]);
            c->installComponents(files);
            CHECK(slowly([&] { return !c->examining(); }));
            lap("installed and examined");
            for (auto& m : c->messages()) std::printf("message: %s\n", qPrintable(m));
            std::vector<components::Dsp> dsps;
            for (auto& o : c->offers()) {
                std::printf("%s (%s) %s\n", o.component.name.c_str(), components::nameOf(o.component.kind), o.problem.c_str());
                for (auto& d : o.dsps) { std::printf("  DSP %s\n", d.name.c_str()); dsps.push_back({o.component, d.guid, d.name, d.hasConfig, d.defaultPreset}); }
                for (auto& d : o.decoders) std::printf("  decoder %s\n", d.c_str());
                for (auto& e : o.extensions) std::printf("    .%s\n", e.c_str());
            }
            c->addFiles({argv[3]}, c->active(), 0);
            CHECK(slowly([&] { return count(*c) > 0; }));
            clock.restart();
            c->playItem(c->active(), 0);
            CHECK(slowly([&] { return c->state() == State::Playing && c->status().position > 0.2; }));
            lap("playing");
            c->setDsps(dsps);
            CHECK(slowly([&] { return !c->status().bitPerfect && c->status().position > 0.5; }));
            lap("with all DSPs");
            const double from = c->status().position;
            until([] { return false; }, 3000);
            std::printf("after 3 s: position %+.2f s, dropouts %u\n", c->status().position - from, c->status().underruns);
            PreferencesDialog p(c.get(), &w);
            p.setAttribute(Qt::WA_DeleteOnClose, false);
            p.show();
            for (auto* name : {"Components", "DSP Manager"}) { p.showPage(name); CHECK(p.grab().save(QString(argv[2]) + "/wine-" + QString(name).section(' ', 0, 0).toLower() + ".png")); }
            const auto o = QJsonObject{{"format", "flac"}, {"folder", qt(path("converted"))}, {"dsps", true}};
            clock.restart();
            auto* job = convertTracks(c.get(), {c->lists().find(c->active())->items[0].track}, o, &w);
            job->setAttribute(Qt::WA_DeleteOnClose, false);
            CHECK(slowly([&] { return job->finished(); }));
            std::printf("converted: %s\n", qPrintable(job->problems()));
            lap("conversion with DSPs");
            c->configureDsp(0);
            until([] { return false; }, 3000);
            std::printf("window open, still %s\n", c->state() == State::Playing ? "playing" : "NOT playing");
            clock.restart();
        }
        lap("quit with a component's window open");
        auto c = open();
        clock.restart();
        c->playItem(c->active(), 0);
        CHECK(slowly([&] { return c->state() == State::Playing && !c->status().bitPerfect; }));
        lap("playing with all DSPs after a restart");
    }
    else if (t == "wine_pages") { // the pages of a real component inside ours: ui-test wine_pages OUT COMPONENT X,Y..., where to click
        const auto slowly = [](auto&& done) { return until(done, 180000); };
        std::printf("platform %s\n", qPrintable(QGuiApplication::platformName()));
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->installComponents({argv[3]});
        CHECK(slowly([&] { return !c->examining() && c->offers().size() == 1; }) && !c->offers()[0].settings.empty());
        PreferencesDialog p(c.get(), &w);
        p.setAttribute(Qt::WA_DeleteOnClose, false);
        p.show();
        auto* pages = p.findChild<QTreeWidget*>();
        auto* view = p.findChild<PageView*>();
        int n = 0;
        for (auto& place : c->offers()[0].settings) {
            for (auto* i : pages->findItems(qt(place.back()), Qt::MatchExactly | Qt::MatchRecursive))
                if (qt(place[0]) == [&] { auto* top = i; while (top->parent()) top = top->parent(); return top->text(0); }()) pages->setCurrentItem(i);
            QElapsedTimer clock;
            clock.start();
            CHECK(slowly([&] { return view->isVisible() && !view->picture().isNull(); }));
            std::printf("page %d after %lld ms: %d x %d\n", n, clock.elapsed(), view->width(), view->height());
            until([] { return false; }, 700);
            CHECK(p.grab().save(QString("%1/page-%2.png").arg(argv[2]).arg(n)));
            for (int i = 4; i < argc && !n; ++i) {
                const auto where = QString(argv[i]).split(',');
                const QPointF at(where[0].toInt(), where[1].toInt());
                const QImage before = view->picture();
                clock.restart();
                for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                    QMouseEvent e(type, at, view->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
                    QApplication::sendEvent(view, &e);
                }
                const auto menu = [&] { return view->findChild<QMenu*>("page_choices"); };
                CHECK(until([&] { return menu() || view->picture() != before; }));
                if (!menu()) { until([] { return false; }, 400); view->picture().save(QString("%1/click-%2.png").arg(argv[2]).arg(i)); }
                std::printf("click at %s: %s after %lld ms\n", argv[i], menu() ? "choices" : "a change", clock.elapsed());
                if (menu()) {
                    until([] { return false; }, 300);
                    for (auto* a : menu()->actions()) std::printf("  %s\n", qPrintable(a->text()));
                    menu()->actions().last()->trigger();
                    menu()->close();
                    CHECK(until([&] { return view->picture() != before; }));
                }
                until([] { return false; }, 300);
            }
            CHECK(p.grab().save(QString("%1/page-%2-after.png").arg(argv[2]).arg(n++)));
        }
        if (const auto look = qEnvironmentVariable("LUVAR_LOOK"); !look.isEmpty()) CHECK(std::system(qPrintable(look)) == 0);
        p.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        CHECK(slowly([&] { return c->examining(); }) && slowly([&] { return !c->examining(); }));
        std::printf("applied, messages: %s\n", qPrintable(c->messages().join(" | ")));
    }
    else if (t == "scan") { // ui-test scan FOLDER: adds it, then starts again with it there
        for (int start = 0; start < 3; ++start) {
            QElapsedTimer clock, beat;
            clock.start();
            auto c = open();
            const qint64 made = clock.elapsed();
            MainWindow w(c.get());
            w.show();
            QApplication::processEvents();
            std::printf("start %d: ready in %lld ms, window shown in %lld ms\n", start + 1, made, clock.elapsed());
            qint64 worst = 0;
            QTimer pulse;
            QObject::connect(&pulse, &QTimer::timeout, [&] { worst = std::max(worst, beat.restart()); });
            beat.start();
            pulse.start(5);
            if (!start) { c->library().addFolder(argv[2]); c->watchFolders(); }
            CHECK(until([&] { return c->libraryLoaded(); }));
            std::printf("  library loaded after %lld ms\n", clock.elapsed());
            c->rescan();
            qint64 first = 0;
            QObject::connect(c.get(), &Controller::scanProgress, [&](qulonglong, qulonglong total) { if (total && !first) first = clock.elapsed(); });
            CHECK(until([&] { return !c->scanning(); }, 600000));
            const qint64 done = clock.elapsed();
            until([] { return false; }, 1500); // the album list
            std::printf("  scanned after %lld ms (reading from %lld), %zu tracks, %lld messages, longest hang %lld ms\n", done, first, c->library().tracks()->size(), (long long)c->messages().size(), worst);
            std::fflush(stdout);
        }
    }
    else if (t == "memory") { // ui-test memory COUNT: what a library of that size takes
        const int n = QString(argv[2]).toInt();
        const auto now = [](const char* what) {
            std::ifstream f("/proc/self/status");
            long rss = 0, peak = 0;
            for (std::string l; std::getline(f, l);) { if (l.rfind("RssAnon:", 0) == 0) rss = std::atol(l.c_str() + 8); if (l.rfind("VmHWM:", 0) == 0) peak = std::atol(l.c_str() + 6); }
            size_t used = 0; // of it by objects; the rest is free, but in pieces that cannot be given back
#ifdef __GLIBC__
            const auto m = mallinfo2();
            used = m.uordblks + m.hblkhd;
#endif
            std::printf("%-30s %5.1f MB, in use %5.1f MB, highest with libraries %4ld MB\n", what, double(rss) / 1024, double(used) / 1048576, peak / 1024);
            std::fflush(stdout);
        };
        if (argc > 4) { // ui-test memory COUNT server WORKER: a server has them, which only a component knows
            bridge::setEnvironment("LUVAR_WORKER", QByteArray(argv[4]) + " gain");
            bridge::setEnvironment("LUVAR_FAKE_MANY", std::to_string(n).c_str());
            writeDll("foo_fake.dll");
            for (int start = 1; start <= 2; ++start) { // the second time all is known
                auto c = open();
                MainWindow w(c.get());
                w.show();
                if (start == 1) {
                    c->installComponents({qt(path("foo_fake.dll"))});
                    CHECK(until([&] { return !c->examining() && c->offers().size() == 1; }));
                    now("program started");
                    c->library().addFolder("fake://shelf");
                } else { until([] { return false; }, 3000); now("started again"); }
                c->rescan({false, {"fake://shelf"}, {}});
                CHECK(until([&] { return !c->scanning() && c->library().tracks()->size() == size_t(n); }, 120000));
                until([] { return false; }, 3000);
                now("server scanned");
                if (start == 1) {
                    albums(w)->tree()->selectAll();
                    sendToCurrent(c.get(), albums(w)->selectedTracks(), "");
                    until([] { return false; }, 1500);
                    now("all in a playlist");
                    c->save();
                }
                c->playItem(c->active(), 5);
                until([] { return false; }, 3000);
                now("playing one");
                c->stop();
                until([] { return false; }, 1500);
                now("stopped");
#ifdef __GLIBC__
                malloc_trim(0);
                now("(all free memory given back)");
#endif
                if (start == 1) continue;
                const auto step = [&](const char* what) {
                    until([] { return false; }, 2000);
                    now(what);
                };
                w.playlist()->selectAll(); step("everything selected");
                w.playlist()->clearSelection(); step("nothing selected");
                c->settings().setValue("playlist_group", "%album artist% - %album%"); emit c->styleChanged(); step("grouped");
                c->openViewer("foo_fake", "Fake library"); // there, all are put into a new playlist
                CHECK(until([&] { return c->lists().find(c->active())->name == "From afar"; }, 60000));
                until([] { return false; }, 5000);
                now("again in another, by the component");
                CHECK(c->lists().find(c->active())->items.size() == size_t(n));
                c->lists().replace(c->active(), {}); c->edited(); step("emptied");
                CHECK(c->lists().undo(c->active()) && c->lists().find(c->active())->items.size() == size_t(n)); c->edited(); step("undone");
                c->lists().replace(c->active(), {}); c->edited(); step("emptied again");
            }
            return 0;
        }
        for (int i = 0; i < n; ++i) {
            const std::string folder = "large/Some Artist " + std::to_string(i / 120) + "/2001 - An Album Title " + std::to_string(i / 12);
            if (i % 12 == 0) CHECK(QDir(g_dir->path()).mkpath(qt(folder)));
            CHECK(QFile(qt(path(folder + "/" + std::to_string(i % 12 + 1) + " - A Song With Some Title " + std::to_string(i) + ".flac"))).open(QIODevice::WriteOnly));
        }
        std::atomic<int> round{0};
        const library::Reader reader = [&](const std::string& p) {
            const std::string name = p.substr(p.rfind('/') + 1), a = p.substr(0, p.rfind('/'));
            const int i = std::atoi(name.substr(name.rfind(' ') + 1).c_str());
            const std::string artist = "Some Artist " + std::to_string(i / 120), album = "An Album Title " + std::to_string(i / 12);
            core::Track t;
            t.path = p;
            t.length = 200;
            t.tags = {{"artist", artist}, {"album artist", artist}, {"album", album}, {"title", "A Song With Some Title " + std::to_string(i)}, {"tracknumber", std::to_string(i % 12 + 1)}, {"totaltracks", "12"}, {"discnumber", "1"}, {"date", "2001-05-14"}, {"genre", "Alternative Rock"}, {"comment", "Exact Audio Copy, round " + std::to_string(round)},
                      {"label", "Some Record Label"}, {"catalognumber", "ABC-12345"}, {"musicbrainz_trackid", "0a8f3c1e-56d8-4b44-9d5a-0c1e2f3a4b5c"}, {"musicbrainz_albumid", "1b8f3c1e-56d8-4b44-9d5a-0c1e2f3a4b5c"}, {"musicbrainz_artistid", "2c8f3c1e-56d8-4b44-9d5a-0c1e2f3a4b5c"}, {"encoder", "reference libFLAC 1.3.2 20170101"}, {"isrc", "USABC0112345"}};
            t.info = {{"codec", "FLAC"}, {"encoding", "lossless"}, {"bitrate", std::to_string(900 + i % 100)}, {"samplerate", "44100"}, {"channels", "2"}, {"bitspersample", "16"}, {"replaygain_track_gain", "-7.25 dB"}, {"replaygain_track_peak", "0.988312"}, {"replaygain_album_gain", "-7.90 dB"}, {"replaygain_album_peak", "1.000000"}};
            return std::vector{t};
        };
        { auto c = open(); } // sets up memory as the program does
        now("empty");
        if (argc > 3) { // and a folder: real files, read again and again
            std::vector<std::string> files;
            for (auto& e : std::filesystem::recursive_directory_iterator(argv[3])) if (library::isAudioFile(e.path().string())) files.push_back(e.path().string());
            for (int again = 1; again <= 5; ++again) {
                std::atomic<size_t> next{0};
                std::vector<std::thread> threads;
                for (int i = 0; i < 8; ++i) threads.emplace_back([&] { for (size_t k; (k = next++) < files.size() * 5;) { library::readTracks(files[k % files.size()]); if (k % 5 == 0) findArtwork(library::readTracks(files[k % files.size()])[0]); } });
                for (auto& t : threads) t.join();
                now(("real files read, " + std::to_string(again)).c_str());
            }
            { auto c = open(); c->giveBackMemory(); }
            now("free memory given back");
            return 0;
        }
        auto c = open();
        MainWindow w(c.get());
        w.show();
        QApplication::processEvents();
        now("program started");
        c->library().addFolder(path("large"));
        c->library().scan(reader);
        now("library scanned");
        const auto settle = [&] { emit c->libraryChanged(); until([] { return false; }, 1500); };
        settle();
        now("album list filled");
        albums(w)->tree()->selectAll();
        sendToCurrent(c.get(), albums(w)->selectedTracks(), "");
        until([] { return false; }, 500);
        now("all in a playlist");
        c->lists().refresh(std::make_shared<const std::vector<core::Track>>(*c->library().tracks()), 0);
        settle();
        now("(tracks alone, twice)");
        c->refreshLists();
        settle();
        now("(once again)");
        for (round = 1; round <= 8; ++round) { // every tenth file changes, as after tagging
            for (int i = 0; i < n; i += 10) {
                const std::string folder = "large/Some Artist " + std::to_string(i / 120) + "/2001 - An Album Title " + std::to_string(i / 12);
                std::filesystem::last_write_time(path(folder + "/" + std::to_string(i % 12 + 1) + " - A Song With Some Title " + std::to_string(i) + ".flac"), std::filesystem::file_time_type::clock::now() + std::chrono::seconds(round * 10));
            }
            c->lists().erase(c->active(), {0}); // can be undone
            const std::weak_ptr<const std::vector<core::Track>> old = c->library().tracks();
            c->library().scan(reader);
            c->refreshLists();
            c->edited();
            settle();
            CHECK(until([&] { return old.expired(); }, 20000)); // nothing holds on to it
            now(("scan again, " + std::to_string(round)).c_str());
        }
    }
    else if (t == "frames") { // how long each picture of the visualisations takes to draw, with loud music
        auto c = open();
        for (const uint32_t rate : {44100u, 192000u}) {
            const std::string file = path("loud" + std::to_string(rate) + ".wav");
            std::vector<int16_t> samples(size_t(rate) * 2 * 20);
            uint32_t seed = 1;
            double low[2] = {};
            for (size_t i = 0; i < samples.size(); ++i) { // about as much treble as in rock
                seed = seed * 1664525 + 1013904223;
                low[i % 2] += (double(int32_t(seed)) / 2147483648.0 - low[i % 2]) * 0.4 * 44100 / rate;
                samples[i] = int16_t(std::clamp(low[i % 2] * 1.6 + 0.3 * std::sin(double(i / 2) * 2 * M_PI * 80 / rate), -1.0, 1.0) * 32000);
            }
            std::ofstream f(file, std::ios::binary);
            const auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
            const uint32_t bytes = uint32_t(samples.size() * 2);
            f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u32(1 | 2 << 16); u32(rate); u32(rate * 4); u32(4 | 16 << 16); f << "data"; u32(bytes);
            f.write(reinterpret_cast<const char*>(samples.data()), bytes);
            f.close();
            const auto before = count(*c);
            c->addFiles({QString::fromStdString(file)}, c->active(), 0);
            CHECK(until([&] { return count(*c) > before; }));
            c->playItem(c->active(), 0);
            until([] { return false; }, 700);
            for (auto& kind : Visualisation::kinds()) for (const QSize size : {QSize(400, 200), QSize(1920, 1080), QSize(2560, 1440), QSize(3840, 2160)}) {
                const std::unique_ptr<Visualisation> panel(Visualisation::make(kind.id, c.get()));
                panel->show();
                Visualisation* v = size.width() > 1000 ? panel->showFullScreen() : panel.get();
                QImage image(size, QImage::Format_RGB32);
                double sum = 0, most = 0;
                const int rounds = 12;
                for (int i = 0; i < rounds; ++i) {
                    until([] { return false; }, 40);
                    v->resize(size);
                    CHECK(v->size() == size);
                    QElapsedTimer clock;
                    clock.start();
                    v->render(&image);
                    const double ms = double(clock.nsecsElapsed()) / 1e6;
                    sum += ms;
                    most = std::max(most, ms);
                }
                std::printf("%6u Hz %-13s %4dx%-4d %7.1f ms, at most %.1f\n", rate, kind.id, size.width(), size.height(), sum / rounds, most);
                std::fflush(stdout);
                if (argc > 2) image.save(QString("%1/%2-%3-%4.png").arg(argv[2], kind.id).arg(size.width()).arg(rate));
            }
            c->stop();
        }
    }
    else if (t == "filter") { // ui-test filter COUNT: how long after typing the album list shows it, with tags as a server gives them
        const int n = QString(argv[2]).toInt();
        std::vector<core::Track> tracks;
        const char* words[] = {"Night", "River", "Golden", "Café", "Silence", "Machine", "Summer", "Blue", "Ghost", "Señor", "Paper", "Stone", "Echo"};
        const auto name = [&](int i) { return std::string(words[i % 13]) + " " + words[i / 13 % 13] + " " + std::to_string(i); };
        for (int i = 0; i < n; ++i) {
            core::Track track;
            track.path = "fake://home/" + name(i / 120) + "/" + name(i / 12) + "/" + std::to_string(i % 12 + 1) + " " + name(i) + ".flac";
            track.length = 200;
            track.modified = 1;
            track.tags = {{"artist", name(i / 120)}, {"album artist", name(i / 120)}, {"album", name(i / 12)}, {"title", name(i)}, {"tracknumber", std::to_string(i % 12 + 1)}, {"discnumber", "1"}, {"date", std::to_string(1960 + i / 12 % 60)}, {"genre", words[i / 120 % 13]}};
            tracks.push_back(std::move(track));
        }
        auto c = open();
        MainWindow w(c.get());
        w.show();
        c->library().addFolder("fake://home");
        library::ScanOptions options;
        options.list = [&](const std::string&, const auto&) { return tracks; };
        c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
        auto* filter = w.findChild<QLineEdit*>("album_filter");
        const auto topText = [&] { return allMusic(albums(w)).data().toString(); };
        QElapsedTimer clock;
        clock.start();
        emit c->libraryChanged();
        CHECK(until([&] { return topText() == QString("All Music (%1)").arg(n); }, 60000));
        std::printf("all shown: %lld ms\n", clock.elapsed());
        const auto type = [&](const QString& text, bool letters) {
            until([] { return false; }, 300);
            const QString was = topText();
            qint64 hang = 0, last = 0;
            clock.restart();
            if (letters) for (int i = 1; i <= text.size(); ++i) { filter->setText(text.left(i)); until([] { return false; }, 120); }
            else filter->setText(text);
            const qint64 typed = clock.elapsed();
            last = typed;
            until([&] { hang = std::max(hang, clock.elapsed() - last); last = clock.elapsed(); return topText() != was && !albums(w)->busy(); }, 60000);
            std::printf("%-24s %5lld ms after the last letter, hanging for %3lld ms, %s\n", qPrintable(text + (letters ? " (typed)" : "")), clock.elapsed() - typed, hang, qPrintable(topText()));
            std::fflush(stdout);
        };
        for (const bool letters : {false, true}) for (const char* text : {"night river", "artist HAS golden", "zzz", "cafe", ""}) type(text, letters && *text);
    }
    else if (t == "edits") { // ui-test edits COUNT: how long each change to a large playlist holds up the window
        const size_t n = size_t(QString(argv[2]).toInt());
        auto c = open();
        MainWindow w(c.get());
        w.resize(1200, 800);
        w.show();
        std::vector<core::TrackRef> tracks;
        for (size_t i = 0; i < n; ++i) { // each on its own, as those of a component are
            core::Track track;
            track.path = "http://server/" + std::to_string(i);
            track.length = 200;
            track.tags = {{"artist", "Artist " + std::to_string(i / 120)}, {"album", "Album " + std::to_string(i / 12)}, {"title", "Song " + std::to_string(i)}, {"tracknumber", std::to_string(i % 12 + 1)}, {"date", "1999"}};
            tracks.push_back(std::make_shared<const core::Track>(std::move(track)));
        }
        std::vector<core::TrackRef> apart(n); // as the albums of a real one: together in the playlist, but not in memory
        std::shuffle(tracks.begin(), tracks.end(), std::mt19937(1));
        for (auto& t : tracks) { auto copy = std::make_shared<const core::Track>(*t); apart[size_t(std::stoul(t->path.str().substr(14)))] = std::move(copy); }
        tracks = std::move(apart);
        const uint64_t list = c->active();
        c->lists().insert(list, 0, tracks);
        c->edited();
        QElapsedTimer clock;
        const auto lap = [&](const char* what, auto change) {
            double list = 0, shown = 0, after = 0;
            constexpr int kTimes = 5;
            for (int i = 0; i < kTimes; ++i) {
                until([] { return false; }, 200);
                clock.start();
                change(i);
                list += double(clock.nsecsElapsed()) / 1e6 / kTimes;
                clock.start();
                c->edited();
                shown += double(clock.nsecsElapsed()) / 1e6 / kTimes;
                double most = 0; // the longest that the window stands still in the time after it
                QElapsedTimer all;
                for (all.start(); all.elapsed() < 400;) { clock.start(); QApplication::processEvents(); most = std::max(most, double(clock.nsecsElapsed()) / 1e6); }
                after += most / kTimes;
            }
            std::printf("  %-22s list %6.1f ms, shown %6.1f ms, afterwards %6.1f ms\n", what, list, shown, after);
            std::fflush(stdout);
        };
        auto& lists = c->lists();
        lists.play(list, 5);
        for (auto [name, order] : std::initializer_list<std::pair<const char*, core::Order>>{{"default", core::Order::Default}, {"shuffle tracks", core::Order::ShuffleTracks}, {"shuffle albums", core::Order::ShuffleAlbums}}) {
            lists.order = order;
            clock.start();
            lists.choose(false);
            std::printf("what plays next, %s: %.1f ms\n", name, double(clock.nsecsElapsed()) / 1e6);
        }
        lists.order = core::Order::Default;
        for (const int style : {1, 0}) {
            setPlaylistStyle(c.get(), playlistStyles()[size_t(style)]);
            std::printf("%s\n", qPrintable(playlistStyles()[size_t(style)].name));
            w.playlist()->setCurrentIndex(w.playlist()->model()->index(20, 0));
            lap("add one at the end", [&](int) { lists.insert(list, SIZE_MAX, {tracks[0]}); });
            lap("add one at the top", [&](int) { lists.insert(list, 0, {tracks[0]}); });
            lap("remove one", [&](int i) { lists.erase(list, {size_t(10 + i)}); });
            lap("move one", [&](int i) { lists.moveItems(list, {size_t(10 + i)}, 30); });
            lap("undo", [&](int) { lists.undo(list); });
            w.playlist()->selectAll();
            lap("move one, all selected", [&](int i) { lists.moveItems(list, {size_t(10 + i)}, 30); });
            w.playlist()->clearSelection();
            // A rectangle from below the last track, which goes on while the mouse is held above
            auto* v = w.playlist();
            const auto mouse = [&](QEvent::Type type, QPoint p) { QMouseEvent e(type, p, v->viewport()->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {}); QApplication::sendEvent(v->viewport(), &e); };
            v->scrollToBottom();
            const int below = v->visualRect(v->model()->index(v->model()->rowCount() - 1, 1)).bottom() + 3;
            mouse(QEvent::MouseButtonPress, {200, below});
            mouse(QEvent::MouseMove, {220, 20});
            v->verticalScrollBar()->setValue(0);
            double most = 0;
            for (int i = 0; i < 50; ++i) { clock.start(); mouse(QEvent::MouseMove, {220 + i, 100 + 5 * i}); QApplication::processEvents(); most = std::max(most, double(clock.nsecsElapsed()) / 1e6); }
            std::printf("  rectangle around %zu tracks (press at %d): at most %.1f ms for a move\n", v->selection().size(), below, most);
            mouse(QEvent::MouseButtonRelease, {270, 345});
        }
    }
    else if (t == "speed") { // ui-test speed COUNT
        const int n = QString(argv[2]).toInt();
        for (int i = 0; i < n; ++i) {
            const std::string folder = "large/" + std::to_string(i / 1000);
            if (i % 1000 == 0) CHECK(QDir(g_dir->path()).mkpath(qt(folder)));
            CHECK(QFile(qt(path(folder + "/" + std::to_string(i) + ".flac"))).open(QIODevice::WriteOnly));
        }
        auto c = open();
        auto window = std::make_unique<MainWindow>(c.get());
        MainWindow& w = *window;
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
        lap("album list, in the background");
        CHECK(until([&] { return allMusic(albums(w)).data().toString() == QString("All Music (%1)").arg(n); }, 60000));
        lap("until it shows");
        albums(w)->tree()->selectAll();
        sendToCurrent(c.get(), albums(w)->selectedTracks(), "");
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
        setPlaylistStyle(c.get(), playlistStyles()[0].columns, playlistStyles()[0].group);
        lap("group by album");
        emit c->listsChanged();
        lap("reload grouped");
        c->playItem(c->active(), 5);
        lap("play");
        QApplication::processEvents();
        lap("draw");
        c->save();
        lap("save");
        for (int round = 0; round < 2; ++round)
            for (auto& preset : presets()) { // as Quick setup does
                clock.restart();
                w.layout()->setLayout(preset.layout);
                const qint64 set = clock.restart();
                QApplication::processEvents();
                const qint64 drawn = clock.restart();
                qint64 hang = 0;
                QElapsedTimer all;
                all.start();
                const auto there = [&] { hang = std::max(hang, clock.restart()); return !albums(w) || allMusic(albums(w)).data().toString() == QString("All Music (%1)").arg(n); };
                CHECK(until(there, 60000));
                std::printf("layout %s: %lld ms, drawn in %lld ms, album list %lld ms later, hanging for %lld ms\n", qPrintable(preset.name), set, drawn, all.elapsed(), hang);
                std::fflush(stdout);
            }
        window.reset();
        c.reset();
        clock.restart();
        c = open();
        lap("start again");
        MainWindow again(c.get());
        again.show();
        QApplication::processEvents();
        lap("window");
        CHECK(until([&] { return c->libraryLoaded(); }));
        lap("library loaded");
        CHECK(until([&] { return allMusic(albums(again)).data().toString() == QString("All Music (%1)").arg(n); }, 60000));
        lap("album list");
    }
    else return 2;
}

#include "ui_test.moc"
