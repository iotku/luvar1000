// Drives the real windows without a screen, playing into silence.
#include "check.h"
#include "ui/album_list.h"
#include "ui/dialogs.h"
#include "ui/layout.h"
#include "ui/main_window.h"
#include "ui/panels.h"
#include "ui/playlist_view.h"
#include "ui/spectrum.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QSplitter>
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
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // as a running program does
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
    for (auto* m : w.findChild<QMenuBar*>()->actions())
        if (m->text().remove('&') == menu) for (auto* a : m->menu()->actions()) if (a->text().remove('&') == name) return a;
    return nullptr;
}

static AlbumList* albums(MainWindow& w) { return w.layout()->findChild<AlbumList*>(); }

static void menus(const char* file) {
    auto c = open();
    MainWindow w(c.get());
    QStringList real;
    for (auto* m : w.findChild<QMenuBar*>()->actions()) {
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
    QTreeWidget* tree = albums(w)->tree();
    CHECK(until([&] { return tree->topLevelItem(0)->text(0) == "All Music (2)"; }) && tree->topLevelItem(0)->isExpanded());
    const auto folder = [&] { return tree->topLevelItem(0)->child(0); };
    CHECK(folder()->text(0) == "music (2)");
    folder()->setExpanded(true);
    CHECK(folder()->childCount() == 2);
    folder()->setSelected(true);
    albums(w)->sendToCurrent();
    CHECK(count(*c) == 2);

    // A new file is noticed, and the tree stays open
    wav("music/three.wav", 1);
    CHECK(until([&] { return c->library().tracks()->size() == 3; }, 20000));
    CHECK(until([&] { return folder() && folder()->text(0) == "music (3)"; }) && folder()->isExpanded());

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
    auto* devices = p.findChild<QTreeWidget*>("device");
    CHECK(devices->topLevelItemCount() >= 3 && devices->currentItem()->text(2) == "null"); // the one that is set, though not listed
    p.showPage("Output");
    p.show();
    QApplication::processEvents();
    for (int i = 0; i < devices->topLevelItemCount(); ++i) // no name is cut
        CHECK(devices->columnWidth(0) >= devices->fontMetrics().horizontalAdvance(devices->topLevelItem(i)->text(0)));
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
    CHECK(m->groups()[0].title == "Artist - [2001] One (FLAC)" && m->item(0) == SIZE_MAX && m->item(4) == 2 && m->row(4) == 6);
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
    auto covers = columns;
    covers.push_back({"Album cover", kCover, 120, false});
    setPlaylistStyle(c.get(), covers, "");
    CHECK(m->grouped() && m->groups().size() == 2 && !m->header(0) && m->groups()[0].rows > 3 && m->item(2) == SIZE_MAX);
    CHECK(m->index(2, 0).flags() == Qt::NoItemFlags && !m->index(2, 0).data().isValid());
    w.resize(1400, 700);
    const auto pixel = [&] {
        const QRect r = v->visualRect(m->index(0, m->coverColumn()));
        return v->viewport()->grab().toImage().pixelColor(v->viewport()->mapFrom(v->viewport(), r.topLeft() + QPoint(60, 60)));
    };
    CHECK(until([&] { return pixel() == QColor(Qt::red); }));
    setPlaylistStyle(c.get(), columns, "");
    CHECK(!m->grouped() && m->rowCount() == 5);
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

    auto c = open();
    MainWindow w(c.get());
    w.show();
    CHECK(w.findChild<Spectrum*>());
    c->addFiles({wav("a.wav", 5)}, c->active(), 0);
    CHECK(until([&] { return count(*c) == 1; }));
    c->playItem(c->active(), 0);
    uint32_t rate = 0;
    CHECK(until([&] { return c->heard(100, rate) == std::vector<float>(100, 257 / 32768.0f); }) && rate == 8000); // what wav() writes
    c->stop();
    CHECK(c->heard(3, rate) == std::vector<float>(3));
}

static QString shape(const QJsonObject& o) { // such as horizontal(album_list,playlist)
    QStringList inside;
    for (auto c : o["children"].toArray()) inside.append(shape(c.toObject()));
    return o["type"].toString() + (inside.isEmpty() ? "" : "(" + inside.join(',') + ")");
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
        CHECK(l->findChild<QTabWidget*>()->tabText(1) == "About && more" && l->findChild<QTabWidget*>()->tabText(0) == "Album list");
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
        l->setEditing(true);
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
        auto* q = new QuickSetup(c.get(), l, &w);
        q->show();
        const QString before = now();
        for (int i = 0; i < int(presets().size()); ++i) {
            q->findChild<QListWidget*>("layouts")->setCurrentRow(i);
            QApplication::processEvents();
            CHECK(now() == shape(presets()[size_t(i)].layout));
        }
        q->findChild<QListWidget*>("colours")->setCurrentRow(2);
        CHECK(QApplication::palette().color(QPalette::Base) == QColor("#181818"));
        q->reject();
        CHECK(now() == before && QApplication::palette().color(QPalette::Base) != QColor("#181818"));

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

    w.layout()->setLayout(presets().back().layout); // with the playlist manager
    auto* lists = w.layout()->findChild<PlaylistManager*>();
    const uint64_t other = c->lists().create("Other");
    c->edited();
    CHECK(lists->count() == 2 && lists->item(0)->text() == "Default (2)" && lists->item(1)->text() == "Other (0)");
    lists->setCurrentRow(1);
    CHECK(c->active() == other && w.playlist()->model()->rowCount() == 0);
    CHECK(lists->model()->moveRow({}, 1, {}, 0));
    CHECK(until([&] { return c->lists().all()[0].id == other; }) && lists->item(0)->text() == "Other (0)" && c->active() == other);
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
    else if (t == "layout") layout();
    else if (t == "panels") panels();
    else if (t == "groups") groups();
    else if (t == "visualisation") visualisation();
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
        applyColours("dark");
        w.layout()->setLayout(presets()[1].layout);
        setPlaylistStyle(c.get(), playlistStyles()[0].columns, playlistStyles()[0].group);
        w.resize(1300, 800);
        until([] { return false; }, 1500);
        CHECK(w.grab().save(QString(argv[2]) + "/dark.png"));
        applyColours("");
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
        p.showPage("Output");
        CHECK(p.grab().save(QString(argv[2]) + "/output.png"));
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
        albums(w)->tree()->selectAll();
        albums(w)->sendToCurrent();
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
    }
    else return 2;
}
