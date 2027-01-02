// The default interface, driven without a screen: what ui_test.cpp has for the rest of the program.
#include "check.h"
#include "ui/dialogs.h"
#include "ui/layout.h"
#include "ui/file_dialogs.h"
#include "ui/properties.h"
#include "ui/remote.h"
#include "library/tag_file.h"
#include "ui/main_window.h"
#include "ui/panels.h"
#include "ui/album_list.h"
#include "ui/playlist_view.h"
#include "ui/playlist_columns.h"
#include "ui/preference_pages.h"
#include "ui/file_history.h"
#include "ui/file_pictures.h"
#include "ui/gain_page.h"
#include "ui/look.h"
#include "ui/spectrum.h"
#include "ui/theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QAbstractItemView>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QProxyStyle>
#include <QStyle>
#include <QToolBar>
#include <QWindow>
#include <QMessageBox>
#include <QTreeWidget>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QMimeData>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>

#include <fstream>
#include <numeric>
#include <type_traits>

using namespace lv;
using namespace lv::ui;

// What events of dragging take: later versions of Qt want QPointF
using Point = std::conditional_t<std::is_constructible_v<QDragMoveEvent, QPointF, Qt::DropActions, const QMimeData*, Qt::MouseButtons, Qt::KeyboardModifiers>, QPointF, QPoint>;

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
static std::string wav(const std::string& name, double seconds = 0.5) { // of silence
    const uint32_t rate = 8000, bytes = uint32_t(seconds * rate) * 2;
    QByteArray b;
    const auto number = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i))); };
    b.append("RIFF"); number(36 + bytes, 4); b.append("WAVEfmt "); number(16, 4); number(1, 2); number(1, 2);
    number(rate, 4); number(rate * 2, 4); number(2, 2); number(16, 2); b.append("data"); number(bytes, 4);
    b.append(QByteArray(bytes, 0));
    CHECK(QDir().mkpath(QFileInfo(qt(path(name))).path()));
    QFile f(qt(path(name)));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
    return path(name);
}
static std::unique_ptr<Controller> open() {
    auto* s = new QSettings(qt(path("settings.ini")), QSettings::IniFormat);
    s->setValue("device", "null");
    return std::make_unique<Controller>(path("library.db"), path("playlists.db"), s);
}
static void picture(QWidget& w, const char* name) { for (int i = 0; i < 5; ++i) QApplication::processEvents(); if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(w.grab().save(to + "/" + name + ".png")); }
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
    const Marked k = readMarks(QString("a\3" "0080FF\3b\3" "000001|000002\3c\3\3d\3" "e"));
    CHECK(k.text == "abcd\3e" && k.colours.size() == 6 && !k.colours[0].first.isValid() && k.colours[1].first == QColor(255, 128, 0) && !k.colours[1].second.isValid());
    CHECK(k.colours[2].second == QColor(2, 0, 0) && !k.colours[3].first.isValid() && isColoured("a$RGB(1,2,3)") && !isColoured("%title%"));
    const Marked f = readMarks(QString("a\6s" "font-size: 20\6" "b\6f" "Serif\5" "14\5" "bold\6" "c\6r\6" "d\6"));
    CHECK(f.text == "abcd\6" && f.font == (std::vector<size_t>{0, 1, 2, 0, 0}) && f.fonts[1].fontPointSize() == 20 && !f.fonts[1].hasProperty(QTextFormat::FontWeight));
    CHECK(f.fonts[2].fontWeight() == 700 && f.fonts[2].fontFamilies().toStringList() == QStringList{"Serif"} && isColoured("$set_font(Sans)"));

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
    { // Colours, which only the picture has
        auto coloured = now;
        coloured.back().format = "$rgb(250,0,0)%title%$rgb() - <$transition(%album%,$rgb(0,200,0),$rgb(0,0,250))>";
        setPlaylistStyle(c.get(), coloured, "");
        CHECK(v->model()->index(0, 5).data() == "Song <0> - Album 1" && v->model()->index(0, 5).data(Qt::ToolTipRole) == "Song <0> - Album 1");
        const auto reds = [&](int row) { // clearly red pixels
            const QImage i = v->viewport()->grab(v->visualRect(v->model()->index(row, 5))).toImage();
            int n = 0;
            for (int y = 0; y < i.height(); ++y) for (int x = 0; x < i.width(); ++x) { const QColor p = i.pixelColor(x, y); n += p.red() > p.green() + 90 && p.red() > p.blue() + 90; }
            return n;
        };
        v->clearSelection();
        v->setCurrentIndex({});
        v->horizontalScrollBar()->setValue(v->horizontalScrollBar()->maximum());
        picture(w, "columns-coloured");
        CHECK(reds(3) > 20);
        v->selectionModel()->select(v->model()->index(3, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        CHECK(reds(3) == 0 && reds(4) > 20); // it was made for the usual background
        picture(w, "columns-coloured-selected");
        v->clearSelection();
        v->horizontalScrollBar()->setValue(0);
        setPlaylistStyle(c.get(), now, "");
    }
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

    { // A click on a header sorts below each header of a group, and all of it without those
        const auto stored = loadColumns(c->settings());
        const auto order = [&] { std::string out; for (auto& i : c->lists().find(c->active())->items) out += i.track->values("album")[0].back() + i.track->values("tracknumber")[0] + " "; return out; };
        const auto was = order();
        CHECK(was == "11 12 13 14 21 22 23 24 31 32 33 34 ");
        setPlaylistStyle(c.get(), {{"No", "%tracknumber%", 50, false}, {"Song", "%title%", 200, false}}, "%artist%\n%album%");
        emit v->header()->sectionClicked(0);
        CHECK(order() == "11 12 13 14 31 32 33 34 21 22 23 24 "); // the two of one artist together
        emit v->header()->sectionClicked(0);
        CHECK(order() == "14 13 12 11 34 33 32 31 24 23 22 21 " && v->model()->rowCount() == 12 + 5);
        CHECK(c->lists().undo(c->active()) && c->lists().undo(c->active()) && order() == was);
        setPlaylistStyle(c.get(), {{"No", "%tracknumber%", 50, false}, {"Song", "%title%", 200, false}}, "%album%");
        emit v->header()->sectionClicked(1);
        emit v->header()->sectionClicked(1);
        CHECK(order() == "14 13 12 11 24 23 22 21 34 33 32 31 ");
        setPlaylistStyle(c.get(), {{"No", "%tracknumber%", 50, false}, {"Song", "%title%", 200, false}}, "");
        emit v->header()->sectionClicked(0);
        CHECK(order() == "11 21 31 12 22 32 13 23 33 14 24 34 ");
        setPlaylistStyle(c.get(), {{"No", "%tracknumber%", 50, false}, {"Song", "%title%", 200, false}}, "%album%"); // apart by now
        emit v->header()->sectionClicked(1);
        CHECK(order() == was && v->model()->rowCount() == 12 + 3);
        setPlaylistStyle(c.get(), stored, "");
    }

    { // A cover takes what the others leave, and gives it back, down to the width that it was given
        const auto stored = loadColumns(c->settings());
        auto columns = stored;
        for (auto& one : columns) one.width = 100;
        columns.push_back({"Album cover", kCover, 150, false});
        const int cover = int(columns.size()) - 1, beside = cover - 1, window = 1300;
        setPlaylistStyle(c.get(), columns, "");
        w.resize(window, 900);
        const auto full = [&] { return all() == v->viewport()->width(); };
        const auto width = [&](int i) { return v->columnWidth(i); };
        const auto settled = [&] { return until([&] { const auto& s = v->model()->coverSpace(); return s.width == std::min(width(cover) - 4, 1000); }); };
        const auto drag = [&](int i, int to) { v->header()->resizeSection(i, to); };
        CHECK(until(full) && width(cover) > 150 && width(beside) == 100 && settled());
        const int grown = width(cover);
        drag(beside, 60);
        CHECK(full() && width(cover) == grown + 40 && width(0) == 100 && settled());
        drag(beside, 160);
        CHECK(full() && width(cover) == grown - 60 && settled());
        CHECK(loadColumns(c->settings())[size_t(cover)].width == 150 && loadColumns(c->settings())[size_t(beside)].width == 160);
        drag(0, grown + 500); // no room is left
        CHECK(width(cover) == 150 && all() > v->viewport()->width() && settled());
        drag(0, 100);
        CHECK(full());
        w.resize(window + 200, 900);
        CHECK(until([&] { return full() && width(cover) > grown; }) && settled());
        picture(w, "cover-grows");
        const int now = width(cover);
        until([] { return false; }, 500); // and rests
        CHECK(width(cover) == now && full());
        { // It comes to rest at any height, whether or not a cover of that size needs a scroll bar, and leaves a gap for one only where it does
            QImage square(300, 300, QImage::Format_RGB32);
            square.fill(Qt::red);
            std::vector<core::TrackRef> two;
            for (const char* folder : {"grow1", "grow2"}) {
                CHECK(QDir(g_dir->path()).mkpath(folder) && square.save(qt(path(std::string(folder) + "/cover.png"))));
                core::Track t;
                t.path = path(std::string(folder) + "/1.flac");
                t.tags = {{"artist", "A"}, {"album", folder}, {"title", "s"}};
                two.push_back(std::make_shared<core::Track>(t));
            }
            const uint64_t before = c->active(), list = c->lists().create("Two");
            c->lists().insert(list, 0, two);
            c->edited();
            c->setActive(list);
            const int bar = v->verticalScrollBar()->sizeHint().width();
            int gaps = 0, bars = 0;
            for (int height = 400; height <= 1200; height += 40) {
                w.resize(window, height);
                CHECK(settled());
                until([] { return false; }, 200);
                const int at = width(cover);
                int changes = 0;
                const auto watch = QObject::connect(v->header(), &QHeaderView::sectionResized, v, [&] { ++changes; });
                until([] { return false; }, 200);
                QObject::disconnect(watch);
                const int gap = v->viewport()->width() - all();
                CHECK(!changes && width(cover) == at && settled());
                CHECK(gap == 0 || (gap == bar && !v->verticalScrollBar()->isVisible()));
                gaps += gap > 0;
                bars += v->verticalScrollBar()->isVisible();
            }
            CHECK(bars > 0 && bars < 21 && gaps <= 3);
            // A long album has a large one, as high as its tracks at most. One with a single track keeps the size that was given
            std::vector<core::TrackRef> more;
            for (int i = 2; i < 21; ++i) {
                core::Track t = *two[1];
                t.path = path("grow2/" + std::to_string(i) + ".flac");
                more.push_back(std::make_shared<core::Track>(t));
            }
            c->lists().insert(list, 2, more);
            c->edited();
            w.resize(window, 1000);
            const auto red = [&](int g) {
                const QImage i = v->viewport()->grab().toImage();
                const double ratio = i.devicePixelRatio();
                const auto& group = v->model()->groups()[size_t(g)];
                const int row = v->model()->coverSpace().row, top = v->visualRect(v->model()->index(group.row, 0)).y();
                QRect found;
                for (int y = int(top * ratio); y < int((top + group.rows * row) * ratio); ++y) for (int x = int(v->columnViewportPosition(cover) * ratio); x < i.width(); ++x) if (i.valid(x, y) && i.pixelColor(x, y) == QColor(Qt::red)) found |= QRect(x, y, 1, 1);
                return (QSizeF(found.size()) / ratio).toSize();
            };
            const auto side = [&](int g, int size) { const QSize s = red(g); return std::abs(s.width() - size) <= 1 && std::abs(s.height() - size) <= 1; };
            const auto& groups = v->model()->groups();
            const int row = v->model()->coverSpace().row;
            CHECK(until([&] { v->viewport()->update(); return groups.size() == 2 && side(0, 146) && side(1, std::min(width(cover) - 4, 20 * row - 4)); }));
            CHECK(width(cover) > 300 && groups[0].rows == (146 + 4 + row - 1) / row && groups[1].rows == 20);
            picture(w, "cover-heights");
            const int rows = v->model()->rowCount();
            w.resize(window + 300, 1000); // more room for the long one, and none added below the short one
            CHECK(until([&] { v->viewport()->update(); return full() && side(0, 146) && side(1, 20 * row - 4); }) && v->model()->rowCount() == rows);
            c->setActive(before);
            c->lists().remove(list);
            c->edited();
            w.resize(window + 200, 900);
            CHECK(until(full) && settled());
        }
        // Also in the middle
        std::swap(columns[size_t(cover)], columns[1]);
        setPlaylistStyle(c.get(), columns, "");
        CHECK(until(full) && width(1) > 150 && width(cover) == 100);
        std::swap(columns[size_t(cover)], columns[1]);
        setPlaylistStyle(c.get(), columns, "");
        press({"Album cover fills free space"});
        CHECK(width(cover) == 150 && !full() && !ticked({"Album cover fills free space"}));
        press({"Album cover fills free space"});
        CHECK(until(full));
        // With all columns fitted to the window, it is the one to the right of the last
        press({"Fit columns to the window"});
        CHECK(until(full) && width(cover) == 150);
        const int other = width(0), last = width(beside);
        drag(beside, last - 80);
        CHECK(full() && width(cover) == 230 && width(0) == other && settled());
        drag(beside, last + 50);
        CHECK(full() && width(cover) == 100 && width(0) == other && settled());
        drag(beside, last + 700);
        CHECK(full() && width(cover) == 60 && width(0) == other);
        drag(beside, last);
        CHECK(full() && width(cover) == 150 && loadColumns(c->settings())[size_t(cover)].width == 150);
        press({"Fit columns to the window"});
        setPlaylistStyle(c.get(), stored, "");
    }

    { // Covers come and go with the grouping, until the user decides on them
        const auto stored = loadColumns(c->settings());
        const auto covered = [&] { const auto now = loadColumns(c->settings()); return !now.empty() && now.back().format == kCover && v->model()->coverColumn() == int(now.size()) - 1; };
        const auto bare = [&] { return v->model()->coverColumn() < 0 && loadColumns(c->settings()).size() == stored.size(); };
        const auto group = [&](const char* by) { press({"Grouping", by}); };
        c->settings().remove("playlist_cover");
        CHECK(bare());
        group("By artist");
        CHECK(bare());
        group("By album");
        CHECK(covered());
        v->header()->resizeSection(v->model()->coverColumn(), 260);
        group("By folder");
        CHECK(covered());
        group("By artist"); // as they are
        CHECK(covered());
        group("None");
        CHECK(bare());
        group("By folder");
        CHECK(covered() && loadColumns(c->settings()).back().width == 260); // as wide as it was
        press({"Album cover"}); // the user wants none
        CHECK(bare());
        for (const char* by : {"By album", "None", "By folder"}) { group(by); CHECK(bare()); }
        press({"Album cover"}); // or always
        CHECK(covered());
        for (const char* by : {"None", "By album", "None"}) { group(by); CHECK(covered()); }
        // One of the styles starts anew
        press({"Default playlist"});
        CHECK(v->model()->coverColumn() < 0 && !v->model()->grouped());
        group("By album");
        CHECK(v->model()->coverColumn() == int(defaultColumns().size()));
        // Also on the page of the preferences
        setPlaylistStyle(c.get(), stored, "");
        const auto choose = [&](PlaylistViewPage& p, const QString& by) { auto* box = p.findChild<QComboBox*>("grouping"); box->setCurrentIndex(box->findText(by)); emit box->activated(box->currentIndex()); };
        const auto tick = [&](PlaylistViewPage& p, bool on) {
            auto* table = p.findChild<QTableWidget*>("columns");
            for (int row = 0; row < table->rowCount(); ++row) if (table->item(row, 1)->text() == kCover) return table->item(row, 0)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
            CHECK(!"there");
        };
        const auto applied = [&](PlaylistViewPage& p) { p.apply(); emit c->styleChanged(); };
        {
            PlaylistViewPage p(c.get());
            choose(p, "By album");
            CHECK(bare()); // not applied yet
            applied(p);
            CHECK(covered() && v->model()->grouped() && !c->settings().contains("playlist_cover"));
            choose(p, "None");
            applied(p);
            CHECK(bare() && !v->model()->grouped());
            choose(p, "By folder");
            tick(p, false);
            applied(p);
            CHECK(bare() && v->model()->grouped() && !c->settings().value("playlist_cover", true).toBool());
            choose(p, "By album");
            applied(p);
            CHECK(bare());
        }
        { // Defaults
            PlaylistViewPage p(c.get());
            p.reset();
            applied(p);
            CHECK(!c->settings().contains("playlist_cover") && v->model()->coverColumn() < 0);
            choose(p, "By album");
            applied(p);
            CHECK(v->model()->coverColumn() >= 0);
        }
        { // Quick setup: what it only showed is taken back
            press({"Album cover"});
            const auto columns = loadColumns(c->settings()).size();
            QuickSetup q(c.get(), w.layout(), &w);
            auto* styles = q.findChild<QListWidget*>("styles");
            for (int i = 0; i < 4; ++i) {
                styles->setCurrentRow(i);
                const auto& style = playlistStyles()[size_t(i)];
                CHECK((v->model()->coverColumn() >= 0) == (i == 0) && loadColumns(c->settings()).size() == style.columns.size());
                CHECK(c->settings().contains("playlist_cover") == (i == 2));
            }
            q.reject();
            CHECK(!c->settings().value("playlist_cover", true).toBool() && loadColumns(c->settings()).size() == columns && v->model()->coverColumn() < 0);
        }
        c->settings().remove("playlist_cover");
        setPlaylistStyle(c.get(), stored, "");
    }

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
    CHECK(v->model()->groups().size() == 1 && v->model()->groupTitle(v->model()->groups()[0]) == "1990s" && ticked({"Grouping", "Decades"}));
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
        QDragEnterEvent enter(Point(at), Qt::MoveAction | Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &enter);
        QDragMoveEvent move(Point(at), Qt::MoveAction | Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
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
    QDragEnterEvent enter(Point(tabs->tabRect(1).center()), Qt::CopyAction, two.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs, &enter);
    QDragMoveEvent move(Point(tabs->tabRect(1).center()), Qt::CopyAction, two.get(), Qt::LeftButton, Qt::NoModifier);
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

    // Columns beside the names
    const auto column = [&](const char* name) { QMenu menu; m->fillColumns(&menu); entry(menu, {name})->trigger(); };
    const auto figures = [&](int row) { return m->item(row)->data(Qt::UserRole + 1).toStringList(); };
    const QString name = m->item(0)->text();
    CHECK(name.endsWith(QString(" (%1)").arg(size(first))) && figures(0).isEmpty());
    column("Size");
    column("Tracks");
    CHECK(figures(0).size() == 2 && figures(0)[0] == QString::number(size(first)) && figures(0)[1].endsWith("B") && name.startsWith(m->item(0)->text() + " ("));
    column("Duration");
    CHECK(figures(0).size() == 3 && figures(0)[1].contains(':'));
    picture(w, "playlist-manager-columns");
    for (auto* n : {"Tracks", "Duration", "Size"}) column(n);
    CHECK(m->item(0)->text() == name && figures(0).isEmpty() && !c->settings().contains("playlist_manager/figures"));

    // Columns of one's own: new ones are shown at once, after the usual ones
    const auto edit = [&](const std::vector<PatternTable::Row>& rows, bool ok = true) {
        QMenu menu;
        m->fillColumns(&menu);
        entry(menu, {"Edit own columns..."})->trigger();
        auto* d = w.findChild<QDialog*>("playlist_manager_columns");
        CHECK(d && d->isVisible());
        d->findChild<PatternTable*>()->setRows(rows);
        if (ok && rows.size() > 1) picture(*d, "playlist-manager-own");
        d->findChild<QDialogButtonBox*>()->button(ok ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    edit({{"Cancelled", "x"}}, false);
    CHECK(figures(0).isEmpty());
    const QString one = "%index%$if(%is_playing%,p,-)$if(%is_active%,a,-)$if(%is_automatic%,s,-)";
    edit({{"R&B", one}, {"Mean", "$div(%duration_seconds%,%tracks%) s"}, {"", "%nothing%"}});
    CHECK(figures(0).size() == 3);
    CHECK(figures(0)[0] == "1pa-" && figures(0)[2] == "?" && figures(1)[0] == "2---" && figures(0)[1].endsWith(" s"));
    column("Tracks");
    CHECK(figures(1).size() == 4 && figures(1)[0] == QString::number(size(second)) && figures(1)[1] == "2---");
    column("R&&B");
    CHECK(figures(1).size() == 3 && !figures(1)[1].startsWith("2-"));
    picture(w, "playlist-manager-own-columns");
    edit({{"Mean", "%name%"}, {"R&B", one}}); // the other one stays hidden, and what is gone is not shown
    CHECK(figures(1) == QStringList({QString::number(size(second)), qt(c->lists().find(second)->name)}));
    column("Tracks");
    edit({});
    CHECK(figures(0).isEmpty() && !c->settings().contains("playlist_manager/figures") && !c->settings().contains("playlist_manager/own"));
}

static void scratchbox() { // keeps its text, whatever the layout does, and types what would be shortcuts
    const auto part = [](const char* type) { return QJsonObject{{"type", type}}; };
    const auto parts = [](const char* type, QJsonArray all) { return QJsonObject{{"type", type}, {"children", all}}; };
    auto c = open();
    {
        MainWindow w(c.get());
        w.show();
        w.layout()->setLayout(parts("horizontal", {part("scratchbox"), part("scratchbox")}));
        auto both = w.layout()->findChildren<Scratchbox*>();
        CHECK(both.size() == 2 && both[0]->toPlainText().isEmpty());
        both[0]->setFocus();
        for (const char k : std::string("to hear: b c\rx")) {
            const int code = k == '\r' ? int(Qt::Key_Return) : QChar(k).toUpper().unicode();
            QKeyEvent wanted(QEvent::ShortcutOverride, code, Qt::NoModifier, QString(QChar(k)));
            wanted.ignore();
            QApplication::sendEvent(both[0], &wanted);
            CHECK(wanted.isAccepted());
            QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, QString(QChar(k)));
            QApplication::sendEvent(both[0], &press);
        }
        CHECK(both[1]->toPlainText() == "to hear: b c\nx");
        w.layout()->setLayout(part("playlist"));
        w.layout()->setLayout(part("scratchbox"));
        CHECK(w.layout()->findChild<Scratchbox*>()->toPlainText() == "to hear: b c\nx" && !QString(writeLayout(w.layout()->layout())).contains("to hear"));
    }
    c.reset();
    c = open();
    MainWindow w(c.get());
    w.layout()->setLayout(part("scratchbox"));
    auto* box = w.layout()->findChild<Scratchbox*>();
    CHECK(box->toPlainText() == "to hear: b c\nx");
    box->clear();
    CHECK(!c->settings().contains("scratchbox"));
}

static void sections() { // what Properties say of one track, and of several
    const auto track = [](const char* path, const char* gain, const char* codec) {
        core::Track t;
        t.path = path;
        t.length = 60;
        t.size = 2048;
        t.tags = {{"title", path}, {"replaygain_track_gain", gain}};
        t.info = {{"codec", codec}, {"samplerate", "44100"}};
        return std::make_shared<const core::Track>(t);
    };
    const auto say = [](const std::vector<core::TrackRef>& tracks) {
        QStringList out;
        for (auto& s : details(tracks)) { out.append(QString("[%1]").arg(s.name)); for (auto& p : s.all) out.append(p.name + "=" + (p.mixed ? "*" : p.value)); }
        return out;
    };
    const auto a = track("/m/x/a.flac", "-1.00 dB", "FLAC"), b = track("/m/x/b.flac", "-2.00 dB", "FLAC"), other = track("/m/y/c.mp3", "-2.00 dB", "MP3");
    const auto one = say({a}), two = say({a, b}), three = say({a, b, other, a});
    CHECK(one.contains("File name=a.flac") && one.contains("codec=FLAC") && one.contains("Track gain=-1.00 dB") && !one.contains("[Playback Statistics]") && !one.contains("Tracks=1"));
    CHECK(one.indexOf("[Location]") == 0 && one.indexOf("[General]") < one.indexOf("codec=FLAC") && one.indexOf("[ReplayGain]") > one.indexOf("codec=FLAC"));
    CHECK(two.contains("Folder=/m/x") && !two.contains("Path=*") && two.contains("Tracks=2") && two.contains("Duration=2:00") && two.contains("codec=FLAC") && two.contains("Track gain=*"));
    CHECK(three.contains("Folder=*") && three.contains("codec=*") && three.contains("samplerate=44100") && three.contains("Tracks=4") && !three.filter("(6144 bytes)").isEmpty()); // a file counts once
    CHECK(details({}).empty());
}

static void speakers() { // named only where they are not those that the number of channels means anyway
    const auto named = [](uint32_t channels, uint32_t mask) {
        audio::TrackInfo i;
        i.format = {48000, channels, mask, 16, false};
        core::Track t;
        t.info = library::about(i, 0);
        return std::string(t.information("channel_mask").value_or("-"));
    };
    CHECK(named(2, 3) == "-" && named(6, 0x3F) == "-" && named(2, 0) == "-" && named(6, 0x60F) == "FL FR FC LFE SL SR");
}

static void properties() {
    speakers();
    // Reading fields out of names
    const auto read = [](const char* pattern, const char* text) { QStringList out; if (const auto f = readFields(pattern, text)) for (auto& [name, value] : *f) out.append(name + "=" + value); return out.join("|"); };
    CHECK(read("%tracknumber% - %title%", "03 - One - Two") == "title=One - Two|tracknumber=03");
    CHECK(read("%Artist% - %title%", "A (b) - C") == "artist=A (b)|title=C" && read("%artist% - %title%", "nothing") == "" && read("%%. %title%", "x. y") == "title=y");
    CHECK(read("%tracknumber% %title%", "Not a number") == "" && read("%artist%/[%date%] %title%", "A/[1999] B") == "artist=A|date=1999|title=B");

    std::vector<core::TrackRef> tracks;
    for (auto* name : {"p/one/01 - Alpha.wav", "p/one/02 - Beta.wav", "p/two/01 - Gamma.wav"}) tracks.push_back(std::make_shared<core::Track>(library::readTracks(wav(name)).at(0)));
    CHECK(numbered(tracks) == (std::vector<std::pair<int, int>>{{1, 2}, {2, 2}, {1, 1}}));
    auto c = open();
    MainWindow w(c.get());
    c->lists().insert(c->active(), 0, tracks);
    c->edited();
    auto* d = new PropertiesDialog(c.get(), tracks, &w);
    d->show();
    auto* table = d->findChild<QTableWidget*>("tags");
    const auto row = [&](const QString& name) { for (int r = 0; r < table->rowCount(); ++r) if (table->item(r, 0)->text() == name) return r; return -1; };
    const auto value = [&](const QString& name) { const int r = row(name); return r < 0 ? QString("none") : table->item(r, 1)->text(); };
    const auto tool = [&](const char* name) { QMenu m; d->fillTools(&m); return entry(m, {name})->isEnabled(); };
    const auto press = [&](const char* name) { QMenu m; d->fillTools(&m); entry(m, {name})->trigger(); };
    const auto file = [&](int i, const char* tag) { const auto v = library::readTracks(tracks[size_t(i)]->path).at(0).values(tag); return v.empty() ? std::string() : v[0]; };
    CHECK(!tool("Discard changes") && !tool("Copy fields"));

    press("Auto track number");
    CHECK(value("tracknumber") == "«multiple values»" && table->item(row("tracknumber"), 1)->font().bold() && tool("Discard changes"));
    press("Automatically fill values...");
    auto* fill = d->findChild<FillDialog*>();
    CHECK(fill);
    fill->findChild<QComboBox*>("pattern")->setCurrentText("%% - %title%");
    fill->findChild<QComboBox*>("source")->setCurrentText("%filename%");
    CHECK(fill->findChild<QTableWidget*>("found")->item(1, 1)->text() == "Beta");
    picture(*fill, "properties-fill");
    fill->accept();
    CHECK(value("title") == "«multiple values»");
    table->item(row("album"), 1)->setText("Letters"); // for all
    // One by one
    emit table->cellDoubleClicked(row("genre"), 0);
    auto* edit = d->findChild<QDialog*>("edit_values");
    CHECK(edit && edit->findChild<QTabWidget*>()->currentIndex() == 0);
    edit->findChild<QTabWidget*>()->setCurrentIndex(1);
    edit->findChild<QTableWidget*>("individual")->item(2, 1)->setText("Jazz; Blues");
    picture(*edit, "properties-edit");
    edit->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    CHECK(value("genre") == "«multiple values»");
    picture(*d, "properties-dialog");

    // Copying and pasting fields
    table->selectRow(row("album"));
    press("Copy fields");
    CHECK(QApplication::clipboard()->text() == "album: Letters");
    QApplication::clipboard()->setText("Date: 2001\nmood: calm");
    press("Paste fields");
    CHECK(value("date") == "2001" && value("mood") == "calm");
    table->selectRow(row("date"));
    QApplication::clipboard()->setText("2002");
    press("Paste fields");
    CHECK(value("date") == "2002");
    table->selectRow(row("mood"));
    press("Remove fields");
    CHECK(value("mood").isEmpty());

    // Apply writes, and leaves the window open
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    CHECK(d->isVisible() && !table->item(row("album"), 1)->font().bold() && !tool("Discard changes"));
    CHECK(until([&] { const auto& i = c->lists().find(c->active())->items; return !i[2].track->values("genre").empty() && !i[0].track->values("title").empty(); }));
    CHECK(file(0, "title") == "Alpha" && file(1, "title") == "Beta" && file(2, "title") == "Gamma" && file(1, "tracknumber") == "2" && file(2, "tracknumber") == "1" && file(0, "totaltracks") == "2");
    CHECK(file(0, "genre").empty() && library::readTracks(tracks[2]->path)[0].values("genre") == (std::vector<std::string>{"Jazz", "Blues"}) && file(1, "album") == "Letters" && file(0, "date") == "2002");
    // As one step that can be undone
    const auto step = c->fileHistory().next(true);
    CHECK(step && step->files == 3);
    table->item(row("album"), 1)->setText("Other");
    press("Discard changes");
    CHECK(value("album") == "Letters");
    d->close();

    // Tracks that share a file have its tags in common
    PropertiesDialog shared(c.get(), {tracks[0], tracks[0]}, nullptr);
    QMenu m;
    shared.fillTools(&m);
    CHECK(!entry(m, {"Auto track number"})->isEnabled() && entry(m, {"Add field"})->isEnabled());
}

static void elements() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 600);
    w.show();
    LayoutView* l = w.layout();
    const auto press = [&](const LayoutView::Path& at, const char* name) { QMenu m; l->fillMenu(&m, at); entry(m, {name})->trigger(); };

    // A part of a splitter keeps its size, whatever the window does
    l->setLayout(readLayout(R"({"version":1,"layout":{"type":"horizontal","sizes":[300,350,340],"children":[{"type":"artwork"},{"type":"properties"},{"type":"empty"}]}})"));
    const auto splitter = [&] { return l->findChild<QSplitter*>(); };
    QApplication::processEvents();
    press({0}, "Lock width");
    QApplication::processEvents();
    const int width = splitter()->sizes()[0];
    CHECK(std::abs(width - 300) < 5 && !splitter()->handle(1)->isEnabled() && splitter()->handle(2)->isEnabled());
    w.resize(1400, 600);
    QApplication::processEvents();
    CHECK(splitter()->sizes()[0] == width && splitter()->sizes()[1] > 450);
    w.resize(900, 600);
    QApplication::processEvents();
    CHECK(splitter()->sizes()[0] == width);
    l->setEditing(true);
    CHECK(splitter()->handle(1)->isEnabled());
    l->setEditing(false);
    CHECK(!splitter()->handle(1)->isEnabled());
    press({0}, "Move right"); // it goes along
    CHECK(l->layout()["locked_parts"].toArray() == (QJsonArray{false, true, false}));
    l->add({}, QString("empty"));
    CHECK(l->layout()["locked_parts"].toArray().size() == 4);
    press({1}, "Move left");
    l->remove({2});
    CHECK(l->layout()["locked_parts"].toArray() == (QJsonArray{true, false, false}));
    { QMenu m; l->fillMenu(&m, {0}); CHECK(entry(m, {"Lock width"})->isChecked()); }
    press({0}, "Lock width");
    CHECK(!l->layout().contains("locked_parts"));

    // Other pictures than the front
    const auto colour = [&](const char* name, Qt::GlobalColor what) { QImage i(40, 40, QImage::Format_RGB32); i.fill(what); CHECK(i.save(qt(path(name)))); };
    auto track = std::make_shared<core::Track>(library::readTracks(wav("e/one.wav")).at(0));
    colour("e/cover.png", Qt::red);
    colour("e/Back.png", Qt::blue);
    c->lists().insert(c->active(), 0, {track});
    c->edited();
    c->setSelection({track});
    auto* art = l->findChild<ArtworkPanel*>();
    const auto shown = [&] { return art->image().isNull() ? QColor() : art->image().pixelColor(5, 5); };
    CHECK(until([&] { return shown() == QColor(Qt::red); }) && !QJsonDocument(l->layout()).toJson().contains("shows"));
    const auto show = [&](const char* name) { QMenu m; art->fillMenu(&m); entry(m, {name})->trigger(); };
    show("Back cover");
    CHECK(until([&] { return shown() == QColor(Qt::blue); }) && QJsonDocument(l->layout()).toJson().contains("back"));
    const QJsonObject kept = l->layout();
    l->setLayout(QJsonObject{{"type", "empty"}});
    l->setLayout(kept);
    art = l->findChild<ArtworkPanel*>();
    CHECK(art->kind() == "back" && until([&] { return shown() == QColor(Qt::blue); }));
    show("Artist");
    CHECK(until([&] { return art->image().isNull(); }));

    // Values can be edited in the panel
    c->writeTags({*track}, {{"title", {"Old"}}, {"genre", {"Jazz"}}});
    auto* info = l->findChild<PropertiesPanel*>();
    const auto now = [&] { return c->lists().find(c->active())->items[0].track; };
    CHECK(until([&] { return !now()->values("title").empty(); }));
    c->setSelection({now()});
    const auto cell = [&](const char* name) -> QTableWidgetItem* { for (int r = 0; r < info->rowCount(); ++r) if (info->item(r, 0)->text() == name) return info->item(r, 1); return nullptr; };
    CHECK(cell("title") && cell("title")->flags() & Qt::ItemIsEditable && !(cell("Duration")->flags() & Qt::ItemIsEditable) && !(cell("Metadata")->flags() & Qt::ItemIsEditable));
    info->setCurrentItem(cell("title"));
    info->editItem(cell("title"));
    auto* line = info->findChild<QLineEdit*>();
    CHECK(line && line->text() == "Old");
    line->setText("New");
    emit c->trackChanged(); // does not take the editor away
    CHECK(info->findChild<QLineEdit*>() == line && line->text() == "New");
    picture(w, "elements-editing");
    const auto enter = [&] { for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) { QKeyEvent e(type, Qt::Key_Return, {}, "\r"); QApplication::sendEvent(line, &e); } };
    enter();
    // which is written only on demand. Until then the panel stays with the track
    const auto title = [&] { return library::readTracks(track->path)[0].values("title")[0]; };
    auto* bar = l->findChild<QWidget*>("unwritten");
    const auto type = [&](const char* name, const char* text) {
        CHECK(until([&] { return cell(name) && !info->findChild<QLineEdit*>(); }));
        info->setCurrentItem(cell(name));
        info->editItem(cell(name));
        line = info->findChild<QLineEdit*>();
        line->setText(text);
    };
    CHECK(until([&] { return bar->isVisible() && cell("title")->font().bold(); }));
    picture(w, "elements-unwritten");
    c->setSelection({});
    CHECK(!until([&] { return title() != "Old" || now()->values("title")[0] != "Old"; }, 300) && cell("title") && cell("title")->text() == "New");
    bar->findChild<QPushButton*>("discard")->click();
    CHECK(!bar->isVisible() && until([&] { return !cell("title"); })); // and goes on to what is selected now
    c->setSelection({now()});
    CHECK(until([&] { return cell("title") && cell("title")->text() == "Old"; }));
    type("title", "New");
    enter();
    CHECK(until([&] { return bar->isVisible(); }));
    type("title", "Old"); // as it was
    enter();
    CHECK(until([&] { return !bar->isVisible() && !cell("title")->font().bold(); }));
    type("title", "New");
    enter();
    type("genre", "Rock; Pop"); // still open
    bar->findChild<QPushButton*>("apply")->click();
    CHECK(!bar->isVisible());
    CHECK(until([&] { return now()->values("title") == std::vector<std::string>{"New"} && now()->values("genre").size() == 2; }) && title() == "New");
    c->setSelection({now()}); // as the playlist does, which is not there
    CHECK(until([&] { return cell("title") && cell("title")->text() == "New" && !cell("title")->font().bold(); }));
    // and its parts hidden
    const auto part = [&](const char* name) { QMenu m; info->fillMenu(&m); entry(m, {name})->trigger(); };
    part("Show general");
    CHECK(!cell("Duration") && cell("title"));
    part("Show metadata");
    CHECK(cell("Location") && cell("File name") && !cell("Metadata"));
    part("Show location");
    CHECK(info->rowCount() == 0);
    part("Show location");
    part("Show general");
    part("Show metadata");
    CHECK(cell("Duration") && cell("title") && c->settings().value("properties_hidden").toStringList().isEmpty());
}

static void themes() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 500);
    w.show();
    c->lists().insert(c->active(), 0, someTracks(12));
    c->edited();
    LayoutView* l = w.layout();
    const QJsonObject usual = l->layout();

    // A theme comes back as it was, or parts of it
    saveLook(c->settings(), Look{"dark", {{"selection", "#804020"}}, {}});
    applyLook(loadLook(c->settings()));
    auto mine = defaultColumns();
    mine[2].right = false;
    mine[2].centre = true;
    mine.push_back({"Genre", "[%genre%]", 111});
    setPlaylistStyle(c.get(), mine, "%genre%");
    l->setLayout(QJsonObject{{"type", "playlist"}});
    picture(w, "theme");
    const QByteArray file = writeTheme(c.get(), l);
    CHECK(readLayout(file) == l->layout()); // as an older version reads it, too
    const auto back = [&] {
        saveLook(c->settings(), {});
        applyLook({});
        setPlaylistStyle(c.get(), defaultColumns(), "");
        l->setLayout(usual);
    };
    back();
    const auto theme = readTheme(file);
    applyTheme(c.get(), l, theme);
    CHECK(l->layout()["type"] == "playlist" && loadLook(c->settings()).theme == "dark" && lookColour("selection") == QColor("#804020"));
    CHECK(loadColumns(c->settings()).size() == 6 && loadColumns(c->settings())[5].width == 111 && loadColumns(c->settings())[2].centre && c->settings().value("playlist_group") == "%genre%");
    back();
    auto* d = new ThemeDialog(c.get(), l, theme, &w);
    d->show();
    d->findChild<QCheckBox*>("look")->setChecked(false);
    d->findChild<QCheckBox*>("layout")->setChecked(false);
    picture(*d, "theme-parts");
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    CHECK(loadColumns(c->settings()).size() == 6 && loadLook(c->settings()) == Look{} && sameLayout(l->layout(), usual));
    ThemeDialog some(c.get(), l, readTheme(writeLayout(usual)), nullptr);
    CHECK(some.findChild<QCheckBox*>("layout")->isChecked() && !some.findChild<QCheckBox*>("look")->isEnabled());
    CHECK_THROWS(readTheme("{}"), std::runtime_error);
    CHECK_THROWS(readTheme(R"({"version":2,"look":{}})"), std::runtime_error);

    // The toolbar goes with it: parts, rows, places and buttons. An older file leaves it alone, and none hides the menu
    back();
    const auto bar = [&](const char* name) { auto* b = w.findChild<QToolBar*>(name); CHECK(b); return b; };
    const auto toolbar = [&] { QApplication::processEvents(); return l->toolbar.now(); };
    const auto same = [](const QJsonObject& a, const QJsonObject& b) { return a["bars"] == b["bars"] && a["buttons"] == b["buttons"]; };
    const QJsonObject before = toolbar();
    CHECK(before["bars"].toArray().contains("Menu") && !before["bars"].toArray().contains("Playlist switcher") && !before["state"].toString().isEmpty());
    l->toolbar.set({{"bars", QJsonArray{"Menu", "Volume", "|Playlist switcher", "Playback buttons"}}, {"buttons", QJsonArray{"Playback / Stop", "", "Playback / Next"}}});
    const QJsonObject own = toolbar();
    CHECK((own["bars"].toArray() == QJsonArray{"Menu", "Volume", "|Playlist switcher", "Playback buttons"}) && (own["buttons"].toArray() == QJsonArray{"Playback / Stop", "", "Playback / Next"}));
    CHECK(bar("Playback buttons")->actions().size() == 3 && bar("Playlist switcher")->y() > bar("Menu")->y());
    const int at = bar("Playback buttons")->x();
    const QByteArray exported = writeLayout(l->layout(), own), whole = writeTheme(c.get(), l);
    CHECK(readLayout(exported) == l->layout() && readTheme(exported)["toolbar"] == QJsonValue(own));
    l->toolbar.set(before);
    CHECK(same(toolbar(), before) && bar("Playlist switcher")->isHidden());
    applyTheme(c.get(), l, readTheme(writeLayout(usual)));
    CHECK(same(toolbar(), before));
    for (auto& text : {exported, whole}) {
        applyTheme(c.get(), l, readTheme(text));
        CHECK(same(toolbar(), own) && bar("Playback buttons")->x() == at);
        CHECK(l->undo() && same(toolbar(), before));
    }
    // So do the columns of the playlist. Without them in the file, they stay
    {
        const std::vector<Column> other{{"Only", "%title%", 222, true}};
        const auto titles = [&] { QStringList all; for (auto& x : loadColumns(c->settings())) all << x.title; return all; };
        setPlaylistStyle(c.get(), other, "%artist%");
        c->settings().setValue("playlist_fit", true);
        const QByteArray file = writeLayout(l->layout(), {}, playlistPart(c.get()));
        c->settings().setValue("playlist_fit", false);
        setPlaylistStyle(c.get(), mine, "%genre%");
        const QStringList had = titles();
        applyTheme(c.get(), l, readTheme(writeLayout(usual)));
        CHECK(titles() == had && l->undo() && titles() == had);
        applyTheme(c.get(), l, readTheme(file));
        CHECK(titles() == QStringList{"Only"} && loadColumns(c->settings())[0].width >= 20 && loadColumns(c->settings())[0].right && c->settings().value("playlist_group") == "%artist%" && c->settings().value("playlist_fit").toBool());
        CHECK(l->undo() && titles() == had && c->settings().value("playlist_group") == "%genre%" && !c->settings().value("playlist_fit").toBool());
    }
    applyTheme(c.get(), l, {{"toolbar", own}}); // on its own
    CHECK(same(toolbar(), own) && sameLayout(l->layout(), usual) && l->undo() && same(toolbar(), before));
    applyTheme(c.get(), l, {{"toolbar", QJsonObject{{"bars", QJsonArray{"Volume"}}, {"buttons", own["buttons"]}}}});
    CHECK(toolbar()["bars"].toArray().contains("Menu") && !bar("Menu")->isHidden() && l->undo() && same(toolbar(), before));
    back();
    setPlaylistStyle(c.get(), mine, "%genre%");

    // The page of the preferences follows what is changed elsewhere, and does not undo it
    PlaylistViewPage p(c.get());
    CHECK(p.findChild<QTableWidget*>("columns")->rowCount() == 6);
    back();
    CHECK(p.findChild<QTableWidget*>("columns")->rowCount() == 5);
    p.apply();
    CHECK(loadColumns(c->settings()).size() == 5);
    PreferencesDialog prefs(c.get(), nullptr);
    prefs.showPage("Default User Interface");
    prefs.show();
    picture(prefs, "theme-page");

    // The status bar
    auto *status = w.findChild<QLabel*>("status"), *sums = w.findChild<QLabel*>("sums");
    CHECK(!sums->isVisible());
    c->setOption("status_selection", true);
    c->setSelection({});
    CHECK(sums->isVisible() && sums->text() == "12 tracks, 43:42");
    c->setSelection({c->lists().find(c->active())->items[1].track});
    CHECK(sums->text() == "1 track, 3:07");
    c->setOption("status_volume", true);
    c->setVolume(-6);
    CHECK(sums->text() == "1 track, 3:07 | -6.0 dB");
    picture(w, "theme-status");
    const uint64_t first = c->active(), second = c->lists().create("Second");
    c->lists().insert(second, 0, {std::make_shared<core::Track>(library::readTracks(wav("s/one.wav")).at(0))});
    c->edited();
    c->playItem(second, 0);
    CHECK(until([&] { return c->state() == Controller::State::Playing; }) && c->active() == first);
    c->playOrPause();
    QMouseEvent twice(QEvent::MouseButtonDblClick, QPointF(5, 5), status->mapToGlobal(QPointF(5, 5)), Qt::LeftButton, Qt::LeftButton, {});
    QApplication::sendEvent(status, &twice);
    CHECK(c->active() == second && w.playlist()->currentIndex().row() == 0);
}

static void visuals() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 600);
    w.show();
    LayoutView* l = w.layout();
    l->setLayout(readLayout(R"({"version":1,"layout":{"type":"vertical","children":[{"type":"spectrum"},{"type":"spectrum","options":{"bars":20,"range":100,"nonsense":3,"peaks":7}},{"type":"oscilloscope"},{"type":"spectrogram"}]}})"));
    std::vector<Visualisation*> all;
    for (int i = 0; i < 4; ++i) all.push_back(qobject_cast<Visualisation*>(l->findChild<QSplitter*>()->widget(i)));
    CHECK(all[0]->options().isEmpty() && all[1]->options() == (QJsonObject{{"bars", 20}, {"range", 100}}));
    auto* second = qobject_cast<Spectrum*>(all[1]);
    CHECK(until([&] { return second->levels().size() == 20; }));
    CHECK(std::abs(second->bar(0, -100).height()) < 0.01 && std::abs(second->bar(0, -50).height() - second->area().height() / 2) < 0.01);
    picture(w, "visuals");
    const auto press = [&](int i, const QStringList& way) { QMenu m; all[i]->fillMenu(&m); entry(m, way)->trigger(); };
    press(2, {"Duration", "100 ms"});
    press(3, {"Speed", "Fast"});
    press(1, {"Bars", "Automatic"});
    press(1, {"Peaks", "Hidden"});
    const auto kept = [&](int i) { return l->element({i})["options"].toObject(); };
    CHECK(kept(2) == (QJsonObject{{"ms", 100}}) && kept(3) == (QJsonObject{{"speed", 100}}) && kept(1) == (QJsonObject{{"range", 100}, {"peaks", 0}}) && !l->element({0}).contains("options"));
    press(1, {"Style", "Line"}); // more points than there would be bars
    CHECK(until([&] { return int(second->levels().size()) > second->width() / 16 + 5; }));
    press(1, {"Scales", "Hidden"});
    CHECK(second->area() == QRectF(second->rect()));
    press(1, {"Scales", "Shown"});
    press(1, {"Style", "Bars"});
    CHECK(kept(1) == (QJsonObject{{"range", 100}, {"peaks", 0}}));
    { QMenu m; all[1]->fillMenu(&m); CHECK(entry(m, {"Range", "100 dB"})->isChecked() && entry(m, {"Peaks", "Hidden"})->isChecked()); }
    // The one on the whole screen is the same
    auto* full = all[2]->showFullScreen();
    CHECK(full->options() == all[2]->options());
    { QMenu m; full->fillMenu(&m); entry(m, {"Duration", "10 ms"})->trigger(); CHECK(kept(2) == (QJsonObject{{"ms", 10}})); entry(m, {"Leave full screen"})->trigger(); }
    CHECK(until([&] { return l->findChildren<Visualisation*>().size() == 4; }));
}

static void autoplaylists() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 500);
    w.show();
    for (auto* name : {"lib/a.wav", "lib/b.wav", "lib/c.wav"}) library::writeTags(wav(name), {{"title", {QFileInfo(name).completeBaseName().toStdString()}}, {"genre", {name[4] == 'c' ? "Rock" : "Jazz"}}});
    c->library().addFolder(path("lib"));
    c->rescan();
    CHECK(until([&] { return c->library().tracks()->size() == 3 && !c->scanning(); }));
    const uint64_t list = c->active();
    c->lists().insert(list, 0, someTracks(2));
    c->edited();
    const auto press = [&](const char* name) { QMenu m; fillPlaylistMenu(&m, c.get(), c->active(), &w); entry(m, {name})->trigger(); };
    const auto names = [&] { QStringList out; for (auto& i : c->lists().find(c->active())->items) out.append(qt(i.track->values("title")[0])); return out.join("|"); };
    press("Duplicate playlist");
    CHECK(c->active() != list && c->lists().all().size() == 2 && c->lists().all()[1].id == c->active() && c->lists().find(c->active())->name == "Default (copy)" && names() == "Song <0>|Song <1>");
    press("Convert to autoplaylist...");
    auto* d = w.findChild<AutoplaylistDialog*>();
    auto* ok = d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    auto *query = d->findChild<QLineEdit*>("query");
    CHECK(d && !ok->isEnabled());
    query->setText("genre IS");
    CHECK(until([&] { return !d->findChild<QLabel*>("query_note")->text().contains("by hand"); }) && !ok->isEnabled());
    query->setText("genre IS jazz SORT DESCENDING BY %title%");
    CHECK(until([&] { return ok->isEnabled(); }) && d->findChild<QLabel*>("query_note")->text().startsWith("2 tracks"));
    d->findChild<QCheckBox*>("keep_sorted")->setChecked(true);
    picture(*d, "autoplaylist");
    ok->click();
    CHECK(names() == "b|a" && c->lists().find(c->active())->automatic() && c->lists().find(c->active())->keepSorted);
    CHECK(w.findChild<PlaylistTabs*>()->tabToolTip(1).contains("genre IS jazz"));
    CHECK(until([&] { return !w.findChild<AutoplaylistDialog*>(); }));
    press("Autoplaylist properties...");
    d = w.findChild<AutoplaylistDialog*>();
    query = d->findChild<QLineEdit*>("query");
    CHECK(query->text().startsWith("genre IS jazz") && d->findChild<QCheckBox*>("keep_sorted")->isChecked());
    query->setText("genre IS rock");
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); // at once, before the search was tried
    CHECK(names() == "c" && !c->lists().find(c->active())->keepSorted);
    press("Convert to normal playlist");
    CHECK(names() == "c" && !c->lists().find(c->active())->automatic() && c->lists().erase(c->active(), {0}));
}

// The page with ReplayGain values, for each track
static void gains() {
    const auto a = wav("lib/a.wav"), b = wav("lib/b.wav");
    library::writeTags(a, {{"title", {"A"}}, {"replaygain_track_gain", {"-6.5 dB"}}, {"replaygain_track_peak", {"0.5"}}});
    library::writeTags(b, {{"title", {"B"}}});
    auto c = open();
    MainWindow w(c.get());
    c->addFiles({qt(a), qt(b)}, c->active(), 0);
    CHECK(until([&] { return c->lists().find(c->active())->items.size() == 2 && !c->unread(); }));
    std::vector<core::TrackRef> tracks;
    for (auto& i : c->lists().find(c->active())->items) tracks.push_back(i.track);
    auto opus = std::make_shared<core::Track>(*tracks[1]); // what cannot be changed is only shown
    opus->path = path("lib/c.opus");
    opus->info = {{"codec", "OPUS"}};
    opus->tags = {{"title", "C"}, {"r128_track_gain", "-512"}};
    auto sheet = std::make_shared<core::Track>(*tracks[0]);
    sheet->path = path("lib/d.flac");
    sheet->setSheet(path("lib/d.cue"));
    {
        PropertiesDialog d(c.get(), {tracks[0], tracks[1], opus, sheet}, &w);
        d.setAttribute(Qt::WA_DeleteOnClose, false);
        auto* page = d.findChild<GainPage*>();
        auto* table = page->findChild<QTableWidget*>("gains");
        const auto row = [&](int r) { QStringList out; for (int i = 1; i < 5; ++i) out.append(table->item(r, i)->text()); return out.join("|"); };
        const auto free = [&](int r, int column) { return bool(table->item(r, column)->flags() & Qt::ItemIsEditable); };
        const auto select = [&](std::vector<std::pair<int, int>> cells) { table->clearSelection(); for (auto& [r, column] : cells) table->item(r, column)->setSelected(true); };
        CHECK(row(0) == "-6.50 dB||0.500000|" && row(1) == "|||" && row(2) == "3.00 dB|||");
        CHECK(free(0, 1) && free(1, 4) && free(2, 1) && !free(2, 3) && !free(3, 1) && !free(0, 0));
        auto* tags = d.findChild<QTableWidget*>("tags");
        for (int r = 0; r < tags->rowCount(); ++r) CHECK(!tags->item(r, 0)->text().contains("gain"));
        table->item(1, 1)->setText("2,5");
        CHECK(row(1) == "2.50 dB|||" && table->item(1, 1)->font().bold() && !table->item(0, 1)->font().bold());
        for (auto* wrong : {"loud", "1000"}) { table->item(1, 1)->setText(wrong); CHECK(row(1) == "2.50 dB|||"); }
        table->item(1, 3)->setText("-1");
        CHECK(row(1) == "2.50 dB|||");
        select({{0, 2}, {1, 2}, {3, 2}});
        CHECK(page->set("-7") && row(0) == "-6.50 dB|-7.00 dB|0.500000|" && row(1) == "2.50 dB|-7.00 dB||" && !row(3).contains("-7"));
        d.show();
        d.findChild<QTabWidget*>()->setCurrentWidget(page);
        picture(d, "gains");
        QMenu m;
        page->fillMenu(&m);
        entry(m, {"Discard changes"})->trigger();
        CHECK(row(0) == "-6.50 dB||0.500000|" && row(1) == "|||");
    }
    PropertiesDialog d(c.get(), tracks, &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* page = d.findChild<GainPage*>();
    auto* table = page->findChild<QTableWidget*>("gains");
    const auto was = library::readTags(a);
    const auto value = [](const std::string& f, const char* tag) { const auto v = library::readTracks(f)[0].values(tag); return v.empty() ? std::string() : v[0]; };
    table->item(0, 1)->setText("");
    table->item(1, 1)->setText("-3.25 dB");
    table->item(1, 3)->setText("0.75");
    d.setValues("album", {"New", "New"});
    d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    CHECK(until([&] { const auto e = c->fileHistory().next(true); return e && e->files == 2; }) && !table->item(1, 1)->font().bold());
    CHECK(value(a, "replaygain_track_gain").empty() && value(a, "replaygain_track_peak") == "0.5" && value(a, "album") == "New"); // as it was written
    CHECK(value(b, "replaygain_track_gain") == "-3.25 dB" && value(b, "replaygain_track_peak") == "0.750000" && value(b, "replaygain_album_gain").empty());
    auto* p = undoFiles(c.get(), true, &w);
    p->setAttribute(Qt::WA_DeleteOnClose, false);
    CHECK(until([&] { return p->finished(); }) && p->problems().isEmpty() && library::readTags(a) == was && value(b, "replaygain_track_gain").empty());
    delete p;
}

// Pictures inside files: the menus, the Artwork tab, and the way back
static void filePictures() {
    using library::kFront, library::kBack, library::kDisc;
    const auto image = [](Qt::GlobalColor color, const char* format, int size = 40) {
        QImage i(size, size, QImage::Format_RGB32);
        i.fill(color);
        QByteArray out;
        QBuffer b(&out);
        CHECK(i.save(&b, format));
        return std::make_shared<const std::string>(out.toStdString());
    };
    const auto red = image(Qt::red, "PNG"), blue = image(Qt::blue, "PNG", 300), green = image(Qt::green, "BMP");
    const auto a = wav("lib/a.wav"), b = wav("lib/b.wav");
    for (auto& f : {a, b}) library::writeTags(f, {{"title", {f == a ? "A" : "B"}}});
    auto c = open();
    MainWindow w(c.get());
    w.show();
    c->addFiles({qt(a), qt(b)}, c->active(), 0);
    CHECK(until([&] { return c->lists().find(c->active())->items.size() == 2 && !c->unread(); }));
    const auto tracks = [&] { std::vector<core::TrackRef> t; for (auto& i : c->lists().find(c->active())->items) t.push_back(i.track); return t; };
    const auto finish = [&](ProgressDialog* p) { CHECK(p); p->setAttribute(Qt::WA_DeleteOnClose, false); CHECK(until([&] { return p->finished(); })); const QString s = p->problems(); delete p; return s; };
    const auto undo = [&] { return finish(undoFiles(c.get(), true, &w)); };
    const auto redo = [&] { return finish(undoFiles(c.get(), false, &w)); };
    const auto next = [&](bool back) { const auto e = c->fileHistory().next(back); return e ? QString("%1 %2").arg(e->what).arg(e->files) : QString(); };
    const auto inside = [](const std::string& f) { std::map<int, std::string> out; for (auto& p : library::readPictures(f)) out[p.type] = p.bytes; return out; };
    const auto stored = [&] { return QDir(qt(path("undo/pictures"))).entryList(QDir::Files).size(); };
    using Inside = std::map<int, std::string>;
    int shown = 0;
    QObject::connect(c.get(), &Controller::artworkChanged, c.get(), [&] { ++shown; });

    // For all files at once
    CHECK(finish(changePictures(c.get(), tracks(), {kFront, red}, &w)).isEmpty() && inside(a) == (Inside{{kFront, *red}}) && inside(b) == inside(a));
    CHECK(shown == 1 && next(true) == "Attach picture 2" && stored() == 1 && library::readTracks(a)[0].values("title") == std::vector<std::string>{"A"});
    CHECK(finish(changePictures(c.get(), {tracks()[0]}, {kBack, blue}, &w)).isEmpty() && inside(a).size() == 2 && inside(b).size() == 1 && stored() == 2);
    CHECK(undo().isEmpty() && inside(a) == (Inside{{kFront, *red}}) && shown == 3);
    CHECK(redo().isEmpty() && inside(a) == (Inside{{kFront, *red}, {kBack, *blue}}));
    CHECK(finish(changePictures(c.get(), tracks(), {kFront, red}, &w)).isEmpty() && next(true) == "Attach picture 1"); // changed nothing
    // Everything, asked before
    {
        QMenu m;
        addTaggingActions(&m, c.get(), tracks(), &w);
        entry(m, {"Attach pictures", "Front cover..."});
        const auto remove = [&](const QStringList& way) {
            entry(m, way)->trigger();
            QPointer<QMessageBox> ask = w.findChild<QMessageBox*>("remove_pictures");
            CHECK(ask && ask->text().contains("2 files"));
            for (auto* button : ask->buttons()) if (button->text().remove('&') == "Remove") { button->click(); break; }
            CHECK(until([&] { return next(true).startsWith("Remove pictures ") && !ask; }));
        };
        remove({"Remove pictures", "Back cover..."}); // of one kind
        CHECK(until([&] { return inside(a) == (Inside{{kFront, *red}}); }) && inside(b) == inside(a));
        CHECK(undo().isEmpty() && inside(a).size() == 2);
        entry(m, {"Remove all pictures..."})->trigger();
        auto* ask = w.findChild<QMessageBox*>("remove_pictures");
        CHECK(ask && ask->text().contains("2 files") && inside(a).size() == 2);
        for (auto* button : ask->buttons()) if (button->text().remove('&') == "Remove") { button->click(); break; }
        CHECK(until([&] { return next(true) == "Remove pictures 2"; }) && inside(a).empty() && inside(b).empty());
    }
    CHECK(undo().isEmpty() && inside(a) == (Inside{{kFront, *red}, {kBack, *blue}}) && inside(b) == (Inside{{kFront, *red}}));
    // One that was changed since stays; the other goes on
    library::writePictures(b, {{*green, kDisc, "", ""}});
    CHECK(redo().contains("changed since") && inside(a).empty() && inside(b) == (Inside{{kDisc, *green}}));
    // What cannot be put back is said
    {
        FileHistory again(path("undo"));
        const auto step = again.read(*again.next(true));
        CHECK(step.tags.size() == 2 && step.tags[0].path == a && step.tags[0].pictures && step.tags[0].pictures->before.size() == 2 && step.tags[0].before.empty());
        for (auto& p : step.tags[0].pictures->before) CHECK(QFile::rename(qt(path("undo/pictures/" + p.file)), qt(path(p.file))));
        CHECK(undo().contains("is gone") && inside(a).empty());
        for (auto& p : step.tags[0].pictures->before) CHECK(QFile::rename(qt(path(p.file)), qt(path("undo/pictures/" + p.file))));
    }
    CHECK(undo().contains("changed since") && inside(a).size() == 2 && inside(b) == (Inside{{kDisc, *green}})); // b, as before

    // The Artwork tab: nothing is written before OK or Apply, then with the tags as one step
    PropertiesDialog d(c.get(), tracks(), &w);
    d.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* page = d.findChild<PicturesPage*>();
    auto* tabs = d.findChild<QTabWidget*>();
    CHECK(page && tabs && !page->loaded());
    d.show();
    tabs->setCurrentWidget(page);
    CHECK(until([&] { return page->loaded(); }));
    auto* list = page->findChild<QTreeWidget*>("pictures");
    const auto rows = [&] { QStringList out; for (int i = 0; i < list->topLevelItemCount(); ++i) out.append(list->topLevelItem(i)->text(0) + ": " + list->topLevelItem(i)->text(1).section('\n', 1).replace('\n', ", ")); out.sort(); return out; };
    CHECK(rows() == QStringList({"Back cover: In 1 of 2 files", "Disc: In 1 of 2 files", "Front cover: In 1 of 2 files"}));
    CHECK(list->findItems("Back cover", Qt::MatchExactly)[0]->text(1).startsWith("300 × 300, PNG"));
    page->set(kFront, blue);
    page->set(kBack, nullptr);
    page->set(library::kArtist, red);
    CHECK(rows() == QStringList({"Artist: Will be added", "Back cover: Will be removed", "Disc: In 1 of 2 files", "Front cover: Will replace the one there"}));
    picture(d, "artwork");
    CHECK(inside(a) == (Inside{{kFront, *red}, {kBack, *blue}}));
    d.setValues("album", {"New", "New"});
    d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    CHECK(until([&] { return next(true) == "Edit tags 2"; }));
    CHECK(inside(a) == (Inside{{kFront, *blue}, {library::kArtist, *red}}) && inside(b) == (Inside{{kFront, *blue}, {kDisc, *green}, {library::kArtist, *red}}));
    CHECK(library::readTracks(b)[0].values("album") == std::vector<std::string>{"New"} && rows() == QStringList({"Artist: ", "Disc: In 1 of 2 files", "Front cover: "}));
    CHECK(until([&] { return tracks()[0]->values("album").size() == 1; }) && undo().isEmpty());
    CHECK(inside(a) == (Inside{{kFront, *red}, {kBack, *blue}}) && inside(b) == (Inside{{kDisc, *green}}) && library::readTracks(b)[0].values("album").empty());
    // Only pictures
    page->set(kFront, green);
    d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    CHECK(until([&] { return next(true) == "Change pictures 2"; }) && inside(b).at(kFront) == *green);

    // Files that are no pictures, and stored ones that no step needs
    QString problem;
    CHECK(!loadPicture(qt(a), problem) && problem.contains("not a picture"));
    CHECK(!loadPicture(qt(path("none.png")), problem) && stored() > 0);
    while (const auto e = c->fileHistory().next(true)) c->fileHistory().forget(*e);
    while (const auto e = c->fileHistory().next(false)) c->fileHistory().forget(*e);
    CHECK(stored() == 0);
}

// The mouse going from one list to another: only the rows it was on and is on now are painted, whatever the style wants
struct HoverStyle : QProxyStyle { // as Breeze does it
    void polish(QWidget* w) override {
        QProxyStyle::polish(w);
        if (qobject_cast<QAbstractItemView*>(w)) { w->setAttribute(Qt::WA_Hover); static_cast<QAbstractItemView*>(w)->viewport()->setAttribute(Qt::WA_Hover); }
    }
    using QProxyStyle::polish;
};
struct Paints : QObject {
    std::map<QObject*, std::pair<int, qint64>> seen; // how often, and pixels
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() != QEvent::Paint || !o->isWidgetType()) return false;
        auto& [times, area] = seen[o];
        ++times;
        for (auto& r : static_cast<QPaintEvent*>(e)->region()) area += qint64(r.width()) * r.height();
        return false;
    }
};
static void crossing() {
    if (const auto name = qEnvironmentVariable("LUVAR_STYLE"); name.isEmpty()) QApplication::setStyle(new HoverStyle); // that of Plasma, if one has it: breeze
    else CHECK(QApplication::setStyle(name));
    auto c = open();
    MainWindow w(c.get());
    w.resize(1600, 900);
    auto* l = w.findChild<LayoutView*>();
    const auto part = [](const char* type) { return QJsonObject{{"type", type}}; };
    const auto parts = [](const char* type, QJsonArray all) { return QJsonObject{{"type", type}, {"children", all}}; };
    l->setLayout(parts("horizontal", {parts("vertical", {part("album_list"), part("playlist_manager"), part("properties"), part("facets")}), parts("playlist_tabs", {part("playlist")})}));
    c->lists().insert(c->active(), 0, someTracks(400));
    c->edited();
    w.show();
    until([] { return false; }, 300);
    const auto move = [&](QPoint at) {
        QMouseEvent e(QEvent::MouseMove, QPointF(at), QPointF(w.windowHandle()->mapToGlobal(at)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w.windowHandle(), &e);
        QApplication::processEvents();
    };
    const auto lists = l->findChildren<QAbstractItemView*>();
    auto* playlist = l->findChild<TrackView*>();
    CHECK(playlist && lists.size() >= 5);
    const auto middle = [&](QAbstractItemView* v) { return v->viewport()->mapTo(&w, v->viewport()->rect().center()); };
    for (auto* other : lists) {
        if (other == playlist || !other->isVisible() || qobject_cast<QHeaderView*>(other)) continue;
        move(middle(playlist));
        const QImage marked = playlist->grab().toImage();
        move(middle(other));
        until([] { return false; }, 50);
        const QImage left = playlist->grab().toImage(); // this paints it anew
        move(middle(playlist));
        CHECK(playlist->grab().toImage() == marked && left.size() == marked.size());
        Paints p;
        qApp->installEventFilter(&p);
        QElapsedTimer t;
        t.start();
        constexpr int kTimes = 40;
        for (int i = 0; i < kTimes; ++i) { move(middle(other)); move(middle(playlist)); }
        const double each = double(t.nsecsElapsed()) / 1e6 / (2 * kTimes);
        qApp->removeEventFilter(&p);
        for (auto* v : {static_cast<QAbstractItemView*>(playlist), other}) {
            const double share = double(p.seen[v->viewport()].second) / kTimes / (double(v->viewport()->width()) * v->viewport()->height());
            if (qEnvironmentVariableIsSet("LUVAR_STYLE")) std::fprintf(stderr, "%s: %.0f%% painted, there and back; %.2f ms each way\n", v->metaObject()->className(), share * 100, each);
            else CHECK(share < 1); // a whole one each time is 2
        }
    }
}

static void commandLine() {
    const auto wrong = [](const QStringList& a) { try { readRequest(a); return QString(); } catch (const std::exception& e) { return QString(e.what()); } };
    CHECK(wrong({"--nonsense"}).contains("--nonsense") && wrong({"--command"}).contains("needs") && wrong({"--track-command", "Convert"}).contains("files") && !wrong({"--add"}).isEmpty() && !wrong({"--play=1"}).isEmpty());
    const Request r = readRequest({"--next", "http://a.b/c", "--command=Edit / Clear", "--", "--odd.flac"});
    CHECK(r.orders == QStringList({"next", "command=Edit / Clear"}) && r.files.size() == 2 && r.files[0] == "http://a.b/c" && r.files[1].endsWith("/--odd.flac") && !r.plain() && readRequest({"/x"}).plain());

    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto ask = [&](const QStringList& a) { return carryOut(readRequest(a), c.get(), &w); };
    const auto count = [&] { return c->lists().find(c->active())->items.size(); };
    c->lists().insert(c->active(), 0, someTracks(8));
    c->edited();
    // The main menu, whatever the case and the dots
    CHECK(!ask({"--command", "edit/SELECT all..."}).failed && until([&] { return w.playlist()->selection().size() == 8; }));
    CHECK(ask({"--command", "Edit / Nothing"}).failed && ask({"--command", "Edit"}).failed);
    // The menu of tracks: of the selection, of files, of what plays
    CHECK(!ask({"--playlist-command", "Add to playback queue"}).failed && until([&] { return c->lists().queue().size() == 8; }));
    w.playlist()->clearSelection();
    CHECK(ask({"--playlist-command", "Add to playback queue"}).failed && ask({"--playing-command", "Properties"}).text == "Nothing is played");
    const std::string a = wav("cmd/a.wav"), b = wav("cmd/b.wav");
    CHECK(!ask({"--track-command", "Properties", qt(a), qt(b)}).failed && until([&] { return !w.findChildren<PropertiesDialog*>().empty(); }) && count() == 8);
    delete w.findChild<PropertiesDialog*>();
    // Files with a preset of the converter
    c->settings().setValue("converter/presets", QJsonDocument(QJsonObject{{"Phone & car", QJsonObject{{"format", "flac"}, {"folder", qt(path("out"))}, {"pattern", "%filename%"}}}}).toJson());
    CHECK(!ask({"--track-command", "Convert / Phone & car", qt(a)}).failed && until([&] { return QFileInfo::exists(qt(path("out/a.flac"))); }));
    CHECK(until([&] { const auto all = w.findChildren<ProgressDialog*>(); for (auto* p : all) p->close(); return all.isEmpty(); }));
    QString said;
    QObject::connect(c.get(), &Controller::message, [&](const QString& m) { said = m; });
    CHECK(!ask({"--track-command", "Convert / Moon", qt(a)}).failed && until([&] { return said.contains("Convert / Moon"); }));
    // Adding files, and playing
    CHECK(!ask({"--add", qt(a)}).failed && until([&] { return count() == 9; }) && c->state() == Controller::State::Stopped);
    c->lists().clearQueue();
    c->openFiles({qt(wav("cmd/long.wav", 30))});
    CHECK(until([&] { return c->state() == Controller::State::Playing; }));
    CHECK(!ask({"--pause"}).failed && until([&] { return c->state() == Controller::State::Paused; }));
    CHECK(!ask({"--pause"}).failed && c->state() == Controller::State::Paused && !ask({"--play"}).failed && until([&] { return c->state() == Controller::State::Playing; }));
    CHECK(!ask({"--playing-command", "Playback Statistics / Rating / 4"}).failed);
    const QString all = ask({"--list-commands"}).text;
    CHECK(all.contains("--command \"Playback / Stop\"") && all.contains("--playing-command \"Convert / Phone & car\""));
    CHECK(!ask({"--stop"}).failed && c->state() == Controller::State::Stopped);
    CHECK(!ask({"--hide"}).failed && w.isMinimized() && !ask({"--show"}).failed && !w.isMinimized()); // without a notification area
    bool ended = false;
    QObject::connect(&w, &MainWindow::finished, [&] { ended = true; });
    CHECK(!ask({"--quit"}).failed && until([&] { return ended; }));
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
    else if (t == "properties") properties();
    else if (t == "sections") sections();
    else if (t == "elements") elements();
    else if (t == "themes") themes();
    else if (t == "visuals") visuals();
    else if (t == "autoplaylists") autoplaylists();
    else if (t == "gains") gains();
    else if (t == "crossing") crossing();
    else if (t == "commands") commandLine();
    else if (t == "scratchbox") scratchbox();
    else if (t == "file_pictures") filePictures();
    else return 2;
}
