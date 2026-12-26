// The default interface, driven without a screen: what ui_test.cpp has for the rest of the program.
#include "check.h"
#include "ui/dialogs.h"
#include "ui/layout.h"
#include "ui/main_window.h"
#include "ui/panels.h"
#include "ui/playlist_columns.h"
#include "ui/preference_pages.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>

#include <fstream>
#include <numeric>

using namespace lv;
using namespace lv::ui;

static QTemporaryDir* g_dir;
static std::string path(const std::string& name) { return std8(g_dir->path()) + "/" + name; }

template <class F> static bool until(F done, int milliseconds = 10000) {
    QElapsedTimer t;
    for (t.start(); t.elapsed() < milliseconds; QThread::msleep(2)) {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (done()) return true;
    }
    return false;
}
static std::unique_ptr<Controller> open() {
    auto* s = new QSettings(qt(path("settings.ini")), QSettings::IniFormat);
    s->setValue("device", "null");
    return std::make_unique<Controller>(path("library.db"), path("playlists.db"), s);
}
static void picture(QWidget& w, const char* name) { if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(w.grab().save(to + "/" + name + ".png")); }
// By the names of the menus on the way
static QAction* entry(QMenu& menu, const QStringList& way) {
    QMenu* m = &menu;
    QAction* found = nullptr;
    for (auto& name : way) {
        found = nullptr;
        if (m) for (auto* a : m->actions()) if (a->text() == name) found = a;
        m = found ? found->menu() : nullptr;
    }
    if (!found) std::fprintf(stderr, "no entry %s\n", qPrintable(way.join(" > ")));
    CHECK(found);
    return found;
}
static std::vector<core::TrackRef> someTracks(int count) { // albums of four
    std::vector<core::TrackRef> out;
    for (int i = 0; i < count; ++i) {
        core::Track t;
        t.path = path("music/" + std::to_string(i / 4) + "/" + std::to_string(i % 4 + 1) + ".flac");
        t.length = 180 + 7 * i;
        t.tags = {{"artist", i / 4 % 2 ? "Second Artist" : "First Artist"}, {"album", "Album " + std::to_string(i / 4 + 1)}, {"date", std::to_string(1990 + i / 4)},
                  {"title", "Song <" + std::to_string(i) + ">"}, {"tracknumber", std::to_string(i % 4 + 1)}, {"genre", "Jazz"}};
        t.info = {{"codec", "FLAC"}, {"bitrate", "900"}};
        out.push_back(std::make_shared<core::Track>(t));
    }
    return out;
}

static void columns() {
    CHECK(marked("%title%") == "%title%" && unmarked(marked("a<b>")) == "ab" && marked("'<'a") == "'<'a");
    const Marked m = readMarks(marked("a<<b>c>>>d<<e"));
    CHECK(m.text == "abcde" && m.levels == (std::vector<int>{0, -2, -1, 2, 0}));

    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 500);
    w.show();
    c->lists().insert(c->active(), 0, someTracks(12));
    c->edited();
    TrackView* v = w.playlist();
    const auto titles = [&] { QStringList out; for (auto& x : loadColumns(c->settings())) out.append(x.title); return out.join("|"); };
    const auto press = [&](const QStringList& way, int column = -1) { QMenu menu; v->fillHeaderMenu(menu, column); entry(menu, way)->trigger(); };
    const auto ticked = [&](const QStringList& way, int column = -1) { QMenu menu; v->fillHeaderMenu(menu, column); return entry(menu, way)->isChecked(); };
    const QString usual = "Playing|Artist/album|Track no|Title / track artist|Duration";

    // Which are shown
    CHECK(titles() == usual && ticked({"Columns", "Duration"}) && !ticked({"Columns", "Genre"}));
    press({"Columns", "Genre"});
    press({"Columns", "Playing"});
    CHECK(titles() == "Artist/album|Track no|Title / track artist|Duration|Genre" && v->model()->index(0, 4).data() == "Jazz");
    // One of the user's own is only hidden
    auto now = loadColumns(c->settings());
    now.push_back({"Mine", "<%date%> - >%title%<", 200});
    setPlaylistStyle(c.get(), now, "");
    CHECK(v->model()->index(0, 5).data() == "1990 - Song <0>"); // those of a tag are only text
    picture(w, "columns-marked");
    press({"Columns", "Mine"});
    CHECK(titles() == "Artist/album|Track no|Title / track artist|Duration|Genre" && !ticked({"Columns", "Mine"}));
    press({"Columns", "Mine"});
    CHECK(titles().endsWith("|Mine") && loadColumns(c->settings()).back().width == 200);

    // Sides
    { QMenu menu; v->fillHeaderMenu(menu); for (auto* a : menu.actions()) CHECK(a->text() != "Alignment"); }
    CHECK(ticked({"Alignment", "Right"}, 1) && ticked({"Alignment", "Left"}, 0));
    press({"Alignment", "Centre"}, 1);
    CHECK(ticked({"Alignment", "Centre"}, 1) && !ticked({"Alignment", "Right"}, 1) && v->model()->index(0, 1).data(Qt::TextAlignmentRole).toInt() & Qt::AlignHCenter);
    press({"Alignment", "Right"}, 5);
    picture(w, "columns-right");

    // Dragging a header, the first one too
    v->header()->moveSection(0, 2);
    CHECK(until([&] { return titles() == "Track no|Title / track artist|Artist/album|Duration|Genre|Mine"; }));
    for (int i = 0; i < 6; ++i) CHECK(v->header()->logicalIndex(i) == i);
    CHECK(v->model()->headerData(2, Qt::Horizontal, Qt::DisplayRole) == "Artist/album" && v->columnWidth(2) == 260);
    v->header()->moveSection(5, 0);
    CHECK(until([&] { return titles().startsWith("Mine|"); }));

    // As wide as the window
    const auto all = [&] { int sum = 0; for (int i = 0; i < v->header()->count(); ++i) sum += v->columnWidth(i); return sum; };
    const auto before = loadColumns(c->settings());
    CHECK(all() != v->viewport()->width());
    press({"Fit columns to the window"});
    CHECK(all() == v->viewport()->width() && ticked({"Fit columns to the window"}));
    w.resize(1300, 500);
    CHECK(until([&] { return all() == v->viewport()->width(); }) && loadColumns(c->settings())[0].width == before[0].width);
    const int first = v->columnWidth(0);
    v->header()->resizeSection(1, 200); // those to its right give way
    CHECK(v->columnWidth(0) == first && v->columnWidth(1) == 200 && all() == v->viewport()->width() && loadColumns(c->settings())[1].width == 200);
    picture(w, "columns-fit");
    press({"Fit columns to the window"});
    CHECK(v->columnWidth(1) == 200);

    // Groups, also the user's own
    press({"Grouping", "By artist"});
    CHECK(v->model()->groups().size() == 3 && ticked({"Grouping", "By artist"}) && !ticked({"Grouping", "None"}));
    PlaylistViewPage p(c.get());
    p.resize(660, 600);
    p.show();
    auto *table = p.findChild<QTableWidget*>("columns"), *schemes = p.findChild<QTableWidget*>("schemes");
    CHECK(table->rowCount() == 6 && schemes->rowCount() == 0 && p.findChild<QComboBox*>("grouping")->currentText() == "By artist");
    table->item(0, 0)->setCheckState(Qt::Unchecked); // Mine
    table->item(1, 3)->setText("Left");
    const auto button = [&](QTableWidget* t, const char* name) { for (auto* b : t->parentWidget()->findChildren<QAbstractButton*>()) if (b->text() == name) return b->click(); CHECK(false); };
    button(schemes, "Add");
    schemes->closePersistentEditor(schemes->currentItem());
    schemes->item(0, 0)->setText("Decades");
    schemes->item(0, 1)->setText("$left(%date%,3)0s");
    picture(p, "columns-page");
    p.apply();
    emit c->styleChanged();
    CHECK(titles() == "Track no|Title / track artist|Artist/album|Duration|Genre" && ownColumns(c->settings()).size() == 1 && !loadColumns(c->settings())[0].centre);
    press({"Grouping", "Decades"});
    CHECK(v->model()->groups().size() == 1 && v->model()->groups()[0].title == "1990s" && ticked({"Grouping", "Decades"}));
    PlaylistViewPage again(c.get());
    CHECK(again.findChild<QComboBox*>("grouping")->currentText() == "Decades" && again.findChild<QTableWidget*>("columns")->rowCount() == 6);
    again.reset();
    again.apply();
    CHECK(titles() == usual && ownColumns(c->settings()).size() == 1 && ownGroupings(c->settings()).size() == 1);
    // "More..." opens the page
    press({"Columns", "More..."});
    CHECK(w.findChild<PreferencesDialog*>());
}

static void dropping() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 500);
    w.show();
    const uint64_t first = c->active(), second = c->lists().create("Second"), third = c->lists().create("Automatic");
    c->lists().insert(first, 0, someTracks(6));
    c->lists().setQuery(third, "ALL", false);
    c->edited();
    const auto size = [&](uint64_t list) { return c->lists().find(list)->items.size(); };
    // As the mouse would: over the widget, then let go
    const auto drop = [](QWidget* on, QPoint at, const QMimeData* data) {
        QDragEnterEvent enter(at, Qt::MoveAction | Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &enter);
        QDragMoveEvent move(at, Qt::MoveAction | Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &move);
        QDropEvent e(at, Qt::MoveAction | Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &e);
        return enter.isAccepted() && move.isAccepted();
    };
    auto* tabs = w.findChild<PlaylistTabs*>();
    const auto* model = w.playlist()->model();
    const std::unique_ptr<QMimeData> two(model->mimeData({model->index(1, 0), model->index(3, 0)}));
    CHECK(drop(tabs, tabs->tabRect(1).center(), two.get()) && size(second) == 2 && size(first) == 6 && c->active() == first);
    CHECK(c->lists().find(second)->items[1].track == c->lists().find(first)->items[3].track);
    drop(tabs, tabs->tabRect(2).center(), two.get());
    CHECK(size(third) == 0);
    // Beside the tabs, into a new one
    CHECK(drop(tabs, {tabs->width() - 3, 5}, two.get()) && c->lists().all().size() == 4 && size(c->active()) == 2 && c->active() == c->lists().all().back().id);
    QMimeData other;
    other.setText("only words");
    CHECK(!drop(tabs, tabs->tabRect(1).center(), &other) && size(second) == 2);
    // Resting on a tab shows it, so that one can drop at a place in it
    QDragEnterEvent enter(tabs->tabRect(1).center(), Qt::CopyAction, two.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs, &enter);
    QDragMoveEvent move(tabs->tabRect(1).center(), Qt::CopyAction, two.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs, &move);
    CHECK(c->active() != second && until([&] { return c->active() == second; }));

    // The playlist manager
    w.layout()->setLayout(QJsonObject{{"type", "playlist_manager"}});
    auto* m = w.layout()->findChild<PlaylistManager*>();
    QApplication::processEvents();
    CHECK(drop(m->viewport(), m->visualItemRect(m->item(1)).center(), two.get()) && size(second) == 4);
    CHECK(drop(m->viewport(), {20, m->viewport()->height() - 5}, two.get()) && c->lists().all().size() == 5);
    const auto key = [&](int k) { QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier); QApplication::sendEvent(m, &e); };
    key(Qt::Key_Delete);
    CHECK(c->lists().all().size() == 4 && m->count() == 4);
    m->setCurrentRow(2);
    key(Qt::Key_Return); // nothing to play
    CHECK(c->state() == Controller::State::Stopped && !m->item(1)->font().bold());
    m->setCurrentRow(0);
    key(Qt::Key_Return);
    CHECK(c->lists().playing().list == first);
}

int main(int argc, char** argv) {
    CHECK(argc >= 2);
    for (auto* name : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_VERSION", "GNOME_DESKTOP_SESSION_ID", "QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE"}) qunsetenv(name);
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    QApplication app(argc, argv);
    QTemporaryDir dir;
    g_dir = &dir;
    const std::string t = argv[1];
    if (t == "columns") columns();
    else if (t == "dropping") dropping();
    else return 2;
}
