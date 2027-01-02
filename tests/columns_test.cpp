// The second interface, and reading layouts for it. Without a screen.
#include "check.h"
#include "fcl_writer.h"
#include "ui/columns/frame.h"
#include "ui/columns/import.h"
#include "ui/columns/interface.h"
#include "ui/columns/item_details.h"
#include "ui/columns/styling.h"
#include "ui/dialogs.h"
#include "ui/facets.h"
#include "ui/album_list.h"
#include "ui/fth_import.h"
#include "ui/shortcuts.h"
#include "ui/layout.h"
#include "ui/look.h"
#include "ui/main_window.h"
#include "ui/panels.h"
#include "ui/theme.h"
#include "ui/playlist_view.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QMenu>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTabWidget>
#include <QTableWidget>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>

#include <algorithm>
#include <random>
#include <stdexcept>

using namespace lv;
using namespace fclwriter;

static std::string refusal(std::span<const uint8_t> b) { try { fcl::read(b); return ""; } catch (const std::runtime_error& e) { return e.what(); } }

static void reading() {
    using namespace fcl::panels;
    CHECK(kRow.text() == "8FA0BC24-882A-4FFF-8A3B-215EA7FBD07F" && kRow.bytes[0] == 0x24 && kRow.bytes[8] == 0x8A);
    const fcl::File f = fcl::read(everything());
    CHECK(f.version == 2 && !f.forOneself && f.damaged.empty() && f.parts.size() == 12 && f.nameOf(kStranger) == "Lyrics of a stranger" && f.nameOf(kTabs) == kTabs.text());
    CHECK(f.presets.size() == 3 && f.presets[0].name == "Main" && f.presets[2].panel.guid.none() && f.active == 0);
    const auto& main = f.presets[0].panel;
    CHECK(main.guid == kRow && main.children.size() == 2 && main.children[0].size == 300);
    const auto& left = main.children[0].children;
    CHECK(left.size() == 3 && left[0].guid == kSwitcher && left[0].title == "Lists" && left[0].caption && left[1].locked && !left[1].hidden && !left[2].caption);
    CHECK(left[2].text.starts_with("$set_font") && left[2].across == 1 && left[2].down == 2 && left[2].wraps);
    const auto& right = main.children[1].children;
    CHECK(right[0].children[1].text == "Artist" && right[1].children.size() == 1 && right[1].children[0].guid == kPlaylistView && right[2].guid == kStranger && right[2].hidden);
    CHECK(f.presets[1].panel.active == 1 && f.presets[1].panel.children[1].title == "Bars");
    CHECK(f.toolbars->size() == 4 && (*f.toolbars)[2].newRow && !(*f.toolbars)[1].newRow && f.statusBar == true);
    CHECK(f.columns->size() == 4 && (*f.columns)[0].side == 2 && (*f.columns)[1].width == 300 && (*f.columns)[1].ownStyle && !(*f.columns)[2].shown);
    CHECK(f.groups->size() == 2 && (*f.groups)[1].pattern == "[%date% - ]%album%" && f.grouping && f.artwork == true && f.artworkWidth == 180);
    CHECK(f.windowTitle == "%title% - %artist%" && f.statusText == "%codec%" && f.fields.size() == 2 && f.fields[1].pattern == "Album Artist;Artist");
    CHECK(f.mode == 1u && f.dark[0].background == 0x001020u && f.dark[0].text == 0xC0D0E0u && f.light[0].selection == 0x0000FFu);
    CHECK(f.fonts.size() == 3 && f.fonts[2].family == "DejaVu Serif" && f.fonts[2].points == 11.5 && f.fonts[2].weight == 700);

    // Older ones: no sizes for other screens, and no mode
    const Guid layout = Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8");
    const auto preset = [&](const Guid& guid, const Bytes& settings) { return Out().u32(0).u32(7).u32(1).guid(guid).text("One").sized(settings).b; };
    const auto old = fcl::read(file({{layout, "Layout", preset(kColumn, splitter({{kArtwork, {}, 120}}, false))}}, {}, 0));
    CHECK(old.version == 0 && old.active == 0 && old.presets[0].panel.children[0].size == 120 && !old.columns && !old.mode);
    CHECK(fcl::read(file({{layout, "", preset(kColumn, splitter({{kArtwork, {}, 300, true, false, false, "", 144}}))}})).presets[0].panel.children[0].size == 200);
}

static void refusing() {
    const Bytes good = everything();
    CHECK(refusal({}) == "This is not a layout file of Columns UI." && refusal(Bytes(100, 'x')) == refusal({}));
    CHECK(refusal(file({})).starts_with("There is nothing") && refusal(file({}, {}, 3)).find("newer") != std::string::npos);
    for (size_t n = 0; n < good.size(); ++n) CHECK(!refusal(Bytes(good.begin(), good.begin() + long(n))).empty()); // cut off anywhere

    // Each part cut off anywhere, in a file that is whole otherwise: the others are still read
    const Guid layout = Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8"), texts = Guid::of("9AF6A28B-3EFF-4D1A-AD81-FA1759F1D66C");
    for (const char* part : {"2CF00365-F2D7-4E78-9FCA-C1D56E2707D8", "78AA8894-4B2C-477D-B233-E7A7A7663D24", "2F802663-0BD1-4D3D-AE7E-0663007A9C2B", "2415AAE7-7F5E-4AD8-94E2-1E730A2139EF", "A89F68C6-B40A-4200-BA2A-68999F704FFD",
                             "4C440D22-CDD6-41CD-899E-782A3526AF14", "165946E7-6165-4680-A08E-84B5768458E8", "A806A9CD-4117-43DA-805E-FE4EB348C90C"}) {
        // Finds its bytes in the good file: GUID, name, panels, size
        const Guid g = Guid::of(part);
        const auto at = std::search(good.begin(), good.end(), g.bytes.begin(), g.bytes.end());
        CHECK(at != good.end());
        const auto number = [&](size_t i) { uint32_t n = 0; for (size_t k = 4; k--;) n = n << 8 | *(at + long(i + k)); return size_t(n); };
        size_t from = 16 + 4 + number(16);
        from += 4 + 4 * number(from);
        const Bytes whole(at + long(from) + 4, at + long(from + 4 + number(from)));
        size_t bad = 0;
        for (size_t n = 0; n < whole.size(); ++n) {
            const fcl::File f = fcl::read(file({{g, "", Bytes(whole.begin(), whole.begin() + long(n))}, {texts, "", Out().item(0, "x").b}}));
            CHECK(f.windowTitle == "x");
            bad += f.damaged.size();
        }
        CHECK(bad > whole.size() / 2);
        CHECK(fcl::read(file({{g, "", whole}})).damaged.empty());
    }

    // Numbers that promise more than there is, and panels in panels without end
    CHECK(!refusal(file({{layout, "", Out().u32(0).u32(0).u32(0xFFFFFFFF).b}})).empty());
    CHECK(!refusal(file({{layout, "", Out().u32(9).b}})).empty());
    Bytes deep;
    for (int i = 0; i < 40; ++i) deep = splitter({{fcl::panels::kRow, deep}});
    CHECK(!refusal(file({{layout, "", Out().u32(0).u32(0).u32(1).guid(fcl::panels::kRow).text("").sized(deep).b}})).empty());

    // Whatever is changed in it, it is read or refused
    std::mt19937 random(1);
    for (int i = 0; i < 20000; ++i) {
        Bytes b = good;
        for (int n = 1 + int(random() % 4); n--;) b[random() % b.size()] = random() % 3 ? uint8_t(random()) : random() % 2 ? 0xFF : 0;
        refusal(b);
    }
}

// With windows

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
static void picture(QWidget& w, const char* name) { if (const auto to = qEnvironmentVariable("LUVAR_PICTURES"); !to.isEmpty()) CHECK(w.grab().save(to + "/" + name + ".png")); }
static std::unique_ptr<Controller> open() {
    auto* s = new QSettings(qt(path("settings.ini")), QSettings::IniFormat);
    s->setValue("device", "null");
    return std::make_unique<Controller>(path("library.db"), path("playlists.db"), s);
}
static core::TrackRef track(const std::string& artist, const std::string& album, const std::string& date, int n, const std::string& title) {
    core::Track t;
    t.path = path(artist + album) + "/" + std::to_string(n) + ".flac";
    t.length = 180 + n;
    t.tags = {{"artist", artist}, {"album", album}, {"date", date}, {"tracknumber", std::to_string(n)}, {"title", title}, {"genre", n % 2 ? "Jazz" : "Rock"}};
    return std::make_shared<core::Track>(t);
}
static void fill(Controller* c) { // two albums of one artist, one of another, and one track without either
    std::vector<core::TrackRef> all;
    for (int i = 1; i <= 3; ++i) all.push_back(track("Ann", "First", "1999", i, "One " + std::to_string(i)));
    for (int i = 1; i <= 2; ++i) all.push_back(track("Ann", "Second", "2004", i, "Two " + std::to_string(i)));
    for (int i = 1; i <= 2; ++i) all.push_back(track("Bob", "Second", "2004", i, "Three " + std::to_string(i)));
    const uint64_t list = c->lists().create("Mixed");
    c->lists().insert(list, 0, all);
    c->edited();
    c->setActive(list);
}

static void styling() {
    CHECK(columns::plain("%title%[ - $upper(%artist%)]") == "%title%[ - $upper(%artist%)]");
    CHECK(columns::plain("$rgb(1,2,3)%title%$rgb()") == "%title%" && columns::plain("$transition(%title%,$rgb(),$rgb(9,9,9))") == "%title%");
    CHECK(columns::plain("$set_global(x,'$rgb(1,2,3)')$get_global(x)") == "$puts(x,'$rgb(1,2,3)')$get(x)");
    CHECK(columns::plain("$rgb(1,2,3") == "$rgb(1,2,3" && columns::plain("[$rgb(1,2,3)") == "[$rgb(1,2,3)"); // whose mistakes stay to be seen
    CHECK(columns::plain("// $rgb(\n$rgb(1,2,3)%title%\n%album%") == "%title%%album%");
    for (const QString& s : {QString("$"), QString("$rgb"), QString("$("), QString("%"), QString("'"), QString("["), QString("$rgb("), QString("$a(,)"), QString("$rgb(").repeated(500)}) { columns::plain(s); columns::marked(s); }

    const auto t = track("Ann", "First", "1999", 1, "One");
    QTextDocument d;
    const auto show = [&](const QString& pattern) { columns::showMarked(&d, qt(core::TitleFormat(std8(columns::marked(pattern)))(*t)), QFont()); return d.toPlainText(); };
    const auto look = [&](int at) { QTextCursor c(&d); c.setPosition(at + 1); return c.charFormat(); };
    CHECK(show("$set_font(Serif,$add(10,4),bold;italic)%title%$reset_font() $rgb(200,10,20)%artist%$rgb()!") == "One Ann!");
    CHECK(look(0).fontPointSize() == 14 && look(0).fontWeight() == 700 && look(0).fontItalic() && look(0).fontFamilies().toStringList() == QStringList{"Serif"});
    CHECK(!look(4).hasProperty(QTextFormat::FontPointSize) && look(4).foreground().color() == QColor(200, 10, 20) && !look(7).hasProperty(QTextFormat::ForegroundBrush));
    CHECK(show("$set_format(font-size: 20; font-weight: bold; text-decoration: underline)%title%$set_format(font-weight: initial)%album%") == "OneFirst");
    CHECK(look(0).fontPointSize() == 20 && look(0).fontUnderline() && look(5).fontPointSize() == 20 && look(5).fontWeight() == 400);
    CHECK(show("%title%$crlf()%album%") == "One\nFirst" && d.blockCount() == 2);
}

static void levels() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(1000, 700);
    w.show();
    fill(c.get());
    auto* m = static_cast<TrackModel*>(w.playlist()->model());
    const auto rows = [&] {
        QStringList out;
        for (int r = 0; r < m->rowCount(); ++r) {
            if (auto* g = m->header(r)) out << QString(g->level, '-') + m->groupTitle(*g) + ":" + QString::number(g->first) + "+" + QString::number(g->count);
            else out << (m->item(r) == SIZE_MAX ? "" : QString::number(m->item(r)));
        }
        return out.join(" ");
    };
    setPlaylistStyle(c.get(), {{"Title", "%title%", 300}}, "%artist%\n%album%");
    CHECK(until([&] { return m->rowCount() == 12; }));
    CHECK(rows() == "Ann:0+5 -First:0+3 0 1 2 -Second:3+2 3 4 Bob:5+2 -Second:5+2 5 6"); // an album of the same name is another one there
    for (size_t i = 0; i < 7; ++i) CHECK(m->item(m->row(i)) == i);
    // A header selects all that is below it
    const auto press = [&](int row) {
        const QPoint at = w.playlist()->visualRect(m->index(row, 0)).center();
        QMouseEvent e(QEvent::MouseButtonPress, at, w.playlist()->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QApplication::sendEvent(w.playlist()->viewport(), &e);
        QMouseEvent up(QEvent::MouseButtonRelease, at, w.playlist()->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, {});
        QApplication::sendEvent(w.playlist()->viewport(), &up);
        return w.playlist()->selection();
    };
    CHECK(press(0) == (std::vector<size_t>{0, 1, 2, 3, 4}) && press(5) == (std::vector<size_t>{3, 4}) && press(8) == (std::vector<size_t>{5, 6}));
    // An empty level has no header
    setPlaylistStyle(c.get(), {{"Title", "%title%", 300}}, "%artist%\n$ifequal($len(%album%),5,,%album%)\n%genre%");
    CHECK(until([&] { return rows().contains("--"); }) && !rows().contains("First") && rows().startsWith("Ann:0+5 --Jazz:0+1 0 --Rock:1+1 1"));
    // With covers, for which rows are taken away again where there are none
    setPlaylistStyle(c.get(), {{"Cover", kCover, 120}, {"Title", "%title%", 300}}, "%artist%\n%album%");
    CHECK(until([&] { return m->rowCount() == 12; }));
    for (auto& g : m->groups()) CHECK(m->row(g.first) == g.row && m->item(g.row) == g.first && m->header(g.row - 1) == &g);
    CHECK(rows() == "Ann:0+5 -First:0+3 0 1 2 -Second:3+2 3 4 Bob:5+2 -Second:5+2 5 6");
    // One level is as it was
    setPlaylistStyle(c.get(), {{"Title", "%title%", 300}}, "%artist%");
    CHECK(until([&] { return m->rowCount() == 9; }) && rows() == "Ann:0+5 0 1 2 3 4 Bob:5+2 5 6");
}

static void frames() {
    auto c = open();
    fill(c.get());
    MainWindow w(c.get());
    w.resize(1000, 700);
    w.show();
    const auto panel = [](const char* type, bool caption, bool hidden = false, bool locked = false) {
        QJsonObject o{{"type", type}};
        if (caption) o["caption"] = true;
        if (hidden) o["hidden"] = true;
        if (locked) o["locked"] = true;
        return o;
    };
    QJsonObject named = panel("properties", true);
    named["title"] = "My tags";
    w.layout()->setLayout({{"type", "horizontal"}, {"sizes", QJsonArray{300, 700}}, {"children", QJsonArray{
        QJsonObject{{"type", "vertical"}, {"sizes", QJsonArray{200, 200, 250}}, {"children", QJsonArray{panel("artwork", true, false, true), named, panel("playlist_manager", true)}}}, panel("playlist", false)}}});
    QApplication::processEvents();
    const auto frame = [&](int i) { return qobject_cast<columns::Frame*>(w.layout()->findChildren<QSplitter*>()[1]->widget(i)); };
    const auto saved = [&](int i) { return w.layout()->layout()["children"].toArray()[0].toObject()["children"].toArray()[i].toObject(); };
    const auto size = [&](int i) { return w.layout()->layout()["children"].toArray()[0].toObject()["sizes"].toArray()[i].toInt(); };
    { // a splitter in another can be locked itself, and have locked parts of the default interface
        QJsonObject inner{{"type", "vertical"}, {"locked", true}, {"locked_parts", QJsonArray{true, false}}, {"children", QJsonArray{panel("artwork", false), panel("properties", false)}}};
        const QJsonObject read = readLayout(writeLayout({{"type", "horizontal"}, {"children", QJsonArray{inner, panel("playlist", false)}}}))["children"].toArray()[0].toObject();
        CHECK(read["locked"].toBool() && read["locked_parts"].toArray() == (QJsonArray{true, false}));
    }
    CHECK(frame(0) && frame(1) && frame(2) && frame(0)->locked() && !columns::Frame::around(w.playlist()) && w.layout()->at(frame(1)) == (LayoutView::Path{0, 1}));
    CHECK(frame(0)->height() == 200);
    w.resize(1000, 900);
    QApplication::processEvents();
    CHECK(frame(0)->height() == 200 && frame(2)->height() > 260);
    // Hidden but for the caption, and as large as before afterwards
    const int before = frame(1)->height();
    frame(1)->setFolded(true);
    QApplication::processEvents();
    CHECK(frame(1)->height() < 40 && !frame(1)->panel()->isVisible() && frame(0)->height() == 200 && size(1) == before && saved(1)["hidden"].toBool() && saved(1)["title"] == "My tags");
    picture(w, "columns-folded");
    // Also in a layout that is read again
    w.layout()->setLayout(w.layout()->layout());
    QApplication::processEvents();
    CHECK(frame(1)->folded() && frame(1)->height() < 40 && size(1) == before);
    frame(1)->setFolded(false);
    QApplication::processEvents();
    CHECK(std::abs(frame(1)->height() - before) <= 2 && frame(1)->panel()->isVisible() && !saved(1).contains("hidden"));
    // All of them
    for (int i = 0; i < 3; ++i) { frame(i)->setLocked(true); }
    for (int i = 0; i < 3; ++i) { frame(i)->setFolded(true); QApplication::processEvents(); }
    for (int i = 0; i < 3; ++i) CHECK(frame(i)->folded());
    for (int i = 0; i < 3; ++i) { frame(i)->setFolded(false); QApplication::processEvents(); CHECK(frame(i)->panel()->isVisible() && frame(i)->height() > 40); }

    // A caption at the side takes width instead of height, and is a strip above the others while the panel is hidden
    {
        QJsonObject beside = panel("properties", true);
        beside["beside"] = true;
        w.layout()->setLayout({{"type", "horizontal"}, {"sizes", QJsonArray{300, 700}}, {"children", QJsonArray{
            QJsonObject{{"type", "vertical"}, {"sizes", QJsonArray{300, 300}}, {"children", QJsonArray{beside, panel("artwork", true)}}}, panel("playlist", false)}}});
        QApplication::processEvents();
        const auto one = [&] { auto* f = qobject_cast<columns::Frame*>(w.layout()->findChildren<QSplitter*>()[1]->widget(0)); CHECK(f); return f; };
        const auto its = [&] { return w.layout()->layout()["children"].toArray()[0].toObject()["children"].toArray()[0].toObject(); };
        auto* bar = one()->findChild<QWidget*>("caption");
        CHECK(bar->height() == one()->height() && bar->width() < 40 && one()->panel()->height() == one()->height() && one()->panel()->x() == bar->width() && its()["beside"].toBool());
        picture(w, "columns-beside");
        QTest::mouseClick(bar, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(one()->folded() && one()->height() < 40 && bar->width() == one()->width());
        QTest::mouseClick(bar, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!one()->folded() && bar->height() == one()->height() && bar->width() < 40);
        QMenu menu;
        one()->fillMenu(&menu);
        for (auto* a : menu.actions()) if (a->text() == "Caption at the side") { CHECK(a->isChecked()); a->trigger(); }
        QApplication::processEvents();
        CHECK(bar->width() == one()->width() && bar->height() < 40 && !its().contains("beside") && its()["caption"].toBool());
    }

    // One that hides by itself opens under the mouse, and closes once that is elsewhere
    {
        QJsonObject shy = panel("properties", true);
        shy["hides"] = true;
        w.layout()->setLayout({{"type", "horizontal"}, {"sizes", QJsonArray{250, 750}}, {"children", QJsonArray{shy, panel("playlist", false)}}});
        QApplication::processEvents();
        auto* f = w.layout()->findChild<columns::Frame*>();
        CHECK(f->hidesItself() && f->folded() && f->width() < 40);
        const auto point = [&](QWidget* on, QPoint at) { QTest::mouseMove(w.windowHandle(), on->mapTo(&w, at)); };
        point(w.playlist(), {200, 200});
        until([] { return false; }, 200);
        point(f, {5, 50});
        CHECK(until([&] { return !f->folded(); }) && std::abs(f->width() - 250) <= 5 && f->panel()->isVisible());
        until([] { return false; }, 700);
        CHECK(!f->folded());
        point(w.playlist(), {300, 200});
        CHECK(until([&] { return f->folded(); }));
        const QJsonObject node = w.layout()->layout()["children"].toArray()[0].toObject();
        CHECK(node["hides"].toBool() && !node.contains("hidden") && w.layout()->layout()["sizes"].toArray()[0].toInt() > 240);
        f->setHidesItself(false);
        CHECK(!f->folded());
        point(f, {5, 50});
        point(w.playlist(), {300, 200});
        until([] { return false; }, 700);
        CHECK(!f->folded());
    }

    // Beside each other: a strip with its title turned
    w.layout()->setLayout({{"type", "horizontal"}, {"sizes", QJsonArray{250, 750}}, {"children", QJsonArray{named, panel("playlist", false)}}});
    QApplication::processEvents();
    auto* side = w.layout()->findChild<columns::Frame*>();
    side->setFolded(true);
    QApplication::processEvents();
    CHECK(side->width() < 40 && side->height() > 500 && side->findChild<QWidget*>("caption")->height() == side->height() && w.playlist()->width() > 900);
    picture(w, "columns-strip");
    side->setFolded(false);
    QApplication::processEvents();
    CHECK(std::abs(side->width() - 250) <= 5);
}

// Colours of rows and cells by scripts, and columns that are sorted by something else
static void scripts() {
    auto c = open();
    QSettings& s = c->settings();
    s.setValue("interface", "columns");
    MainWindow w(c.get());
    w.resize(1000, 600);
    w.show();
    fill(c.get());
    s.setValue("playlist_style", "$if(%_is_group%,$set_style(back,$rgb(0,0,90))$set_style(group-line,false),$set_style(back,$ifequal($mod(%_display_index%,2),1,$rgb(200,0,0),$rgb(0,200,0)),$rgb(0,0,200)))\n$set_style(frame-bottom,1,$rgb(1,2,3))");
    Column length{"Length", "%title%", 200, false, false, "$sub(100,%tracknumber%)", "$set_style(back,$offset_colour(%_back%,$rgb(255,255,255),50))$set_style(frame-bottom,0)$set_style(frame-left,1,$rgb(9,9,9))"};
    setPlaylistStyle(c.get(), {{"Title", "%title%", 200}, length, {"Plain", "$rgb(255,255,255)%title%", 200}}, "%album%");
    CHECK(loadColumns(s)[1].sort == length.sort && loadColumns(s)[1].style == length.style && loadColumns(s)[0].style.isEmpty());
    auto* view = w.playlist();
    QApplication::processEvents();
    const auto seen = [&](int row, int column, int y = 2) { // the colour near the right end, where there is no text
        const QRect r = view->visualRect(view->model()->index(row, column));
        return view->viewport()->grab().toImage().pixelColor(r.right() - 4, y < 0 ? r.bottom() : r.y() + y);
    };
    picture(w, "columns-scripts");
    const int header = view->model()->groups()[0].row - 1, first = header + 1;
    CHECK(view->model()->header(header) && header == 0 && first == 1);
    CHECK(seen(3, 0) == QColor(200, 0, 0) && seen(2, 0) == QColor(0, 200, 0) && seen(3, 2) == QColor(200, 0, 0)); // the current row has a mark over it
    CHECK(seen(3, 1) == QColor(250, 50, 50) && seen(3, 0, -1) == QColor(1, 2, 3) && seen(3, 1, -1) == QColor(250, 50, 50)); // the column goes on from there
    CHECK(view->viewport()->grab().toImage().pixelColor(view->viewport()->width() - 8, view->visualRect(view->model()->index(1, 0)).y() - 8) == QColor(0, 0, 90)); // and the header has no line
    view->selectionModel()->select(view->model()->index(3, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    CHECK(seen(3, 0) == QColor(0, 0, 200) && seen(2, 0) == QColor(0, 200, 0));
    // Sorted by its own pattern: the later tracks first, in each group
    const auto numbers = [&] { std::string all; for (auto& i : view->model()->items()) all += core::TitleFormat("%track number%,")(*i.track); return all; };
    const std::string before = numbers();
    emit view->header()->sectionClicked(1);
    CHECK(until([&] { return numbers() != before; }));
    const auto& g = view->model()->groups()[0];
    const auto number = [&](size_t i) { return std::stoi(core::TitleFormat("%track number%")(*view->model()->items()[i].track)); };
    CHECK(g.count > 1 && number(g.first) > number(g.first + 1));
    // In a theme, and in the preferences
    const QJsonObject theme = readTheme(writeTheme(c.get(), w.layout()));
    CHECK(theme["playlist"]["style"] == s.value("playlist_style").toString() && theme["playlist"]["columns"][1]["sort"] == length.sort);
    w.showPreferences("Playlist View");
    auto* d = w.findChild<PreferencesDialog*>();
    auto* table = d->findChild<QTableWidget*>("columns");
    CHECK(d->findChild<QPlainTextEdit*>("playlist_style")->toPlainText() == s.value("playlist_style").toString() && !d->findChild<QLineEdit*>("column_sort")->isEnabled());
    table->setCurrentCell(1, 0);
    QApplication::processEvents();
    picture(*d, "columns-scripts-page");
    d->findChild<QTabWidget*>()->setCurrentIndex(2);
    QApplication::processEvents();
    picture(*d, "columns-colours-page");
    auto* sort = d->findChild<QLineEdit*>("column_sort");
    CHECK(sort->text() == length.sort && d->findChild<QLineEdit*>("column_style")->text() == length.style);
    sort->clear();
    QTest::keyClicks(sort, "%date%");
    d->findChild<QPlainTextEdit*>("playlist_style")->setPlainText("");
    table->setCurrentCell(0, 0);
    CHECK(sort->text().isEmpty());
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    QApplication::processEvents();
    CHECK(loadColumns(s)[1].sort == "%date%" && loadColumns(s)[1].style == length.style && !s.contains("playlist_style") && seen(2, 0) != QColor(0, 200, 0));
    d->reject();
}

// Columns that only some playlists have
static void some() {
    auto c = open();
    QSettings& s = c->settings();
    s.setValue("interface", "columns");
    MainWindow w(c.get());
    w.resize(1000, 600);
    w.show();
    fill(c.get());
    const uint64_t mixed = c->active(), other = c->lists().create("Radio 1");
    c->lists().insert(other, 0, {c->lists().find(mixed)->items[0].track, c->lists().find(mixed)->items[1].track});
    c->edited();
    Column station{"Station", "%artist%", 150}, number{"No.", "%tracknumber%", 60}, title{"Title", "%title%", 300};
    station.lists = "radio*; Streams";
    number.lists = "Radio 1";
    number.except = true;
    setPlaylistStyle(c.get(), {station, number, title}, "");
    auto* view = w.playlist();
    const auto shown = [&] { QString all; for (int i = 0; i < 3; ++i) all += view->header()->isSectionHidden(i) ? '-' : '+'; return all; };
    const auto widths = [&] { std::vector<int> all; for (auto& x : loadColumns(s)) all.push_back(x.width); return all; };
    QApplication::processEvents();
    CHECK(shown() == "-++" && loadColumns(s)[0].lists == station.lists && loadColumns(s)[1].except);
    c->setActive(other);
    QApplication::processEvents();
    CHECK(shown() == "+-+" && widths() == std::vector<int>({150, 60, 300}));
    c->lists().rename(other, "Else");
    c->edited();
    QApplication::processEvents();
    CHECK(shown() == "-++");
    // Rows can be used without the first column, and a width that is changed is kept for the right one
    view->setCurrentIndex(view->model()->index(0, 1));
    QTest::keyClick(view, Qt::Key_Down);
    CHECK(view->selection() == std::vector<size_t>{1});
    view->header()->resizeSection(1, 90);
    CHECK(widths() == std::vector<int>({150, 90, 300}));
    // They share the window without those that are not there
    s.setValue("playlist_fit", true);
    emit c->styleChanged();
    QApplication::processEvents();
    CHECK(view->header()->sectionSize(1) + view->header()->sectionSize(2) == view->viewport()->width() && view->header()->sectionSize(0) == 0);
    c->lists().rename(other, "Radio 2");
    c->edited();
    QApplication::processEvents();
    CHECK(shown() == "+++" && view->header()->length() == view->viewport()->width());
    c->lists().rename(other, "Radio 1");
    c->edited();
    QApplication::processEvents();
    CHECK(shown() == "+-+" && view->header()->length() == view->viewport()->width() && widths()[0] == 150);
    view->header()->resizeSection(0, 222);
    CHECK(widths()[1] == 90 && widths()[0] == 222 && view->header()->length() == view->viewport()->width());
    // If none is left, all are there
    setPlaylistStyle(c.get(), {number}, "");
    QApplication::processEvents();
    CHECK(!view->header()->isSectionHidden(0));
    setPlaylistStyle(c.get(), {station, number, title}, "");
    CHECK(playlistPart(c.get())["columns"].toArray()[1].toObject()["except"].toBool());
    w.showPreferences("Playlist View");
    auto* d = w.findChild<PreferencesDialog*>();
    d->findChild<QTableWidget*>("columns")->setCurrentCell(1, 0);
    QApplication::processEvents();
    picture(*d, "columns-some-page");
    CHECK(d->findChild<QLineEdit*>("column_lists")->text() == "Radio 1" && d->findChild<QComboBox*>("column_except")->currentIndex() == 1);
    d->findChild<QComboBox*>("column_except")->setCurrentIndex(0);
    emit d->findChild<QComboBox*>("column_except")->activated(0);
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    QApplication::processEvents();
    CHECK(!loadColumns(s)[1].except && loadColumns(s)[1].lists == "Radio 1" && shown() == "+++");
    d->reject();
}

// Columns with an entry of their own in the menu of the headers, and fonts within their text
static void pinned() {
    auto c = open();
    QSettings& s = c->settings();
    s.setValue("interface", "columns");
    MainWindow w(c.get());
    w.resize(1000, 400);
    w.show();
    fill(c.get());
    saveLook(s, {"light", {}, {}});
    applyLook(loadLook(s));
    const Column own{"Own", "%artist%!", 200}, codec{"Codec", "%codec%", 60};
    setPlaylistStyle(c.get(), {{"Title", "%title%", 300}, own, codec}, "");
    auto* view = w.playlist();
    const auto names = [&](int at) { // above "Columns", and in it
        QMenu m;
        view->fillHeaderMenu(m, at);
        QStringList all;
        for (auto* a : m.actions()) { if (a->menu()) { all << "|"; for (auto* b : a->menu()->actions()) all << b->text(); break; } if (!a->isSeparator()) all << a->text() + (a->isChecked() ? "+" : "-"); }
        return all.join(' ');
    };
    const auto press = [&](int at, const QString& name) { QMenu m; view->fillHeaderMenu(m, at); for (auto* a : m.actions()) if (a->text() == name) { a->trigger(); QApplication::processEvents(); return true; } return false; };
    CHECK(names(0).startsWith("| ") && names(0).contains("Own"));
    CHECK(press(1, "Pin to this menu") && loadColumns(s)[1].pinned && names(0).startsWith("Own+ |") && !names(0).section('|', 1).contains("Own"));
    CHECK(press(2, "Pin to this menu") && names(-1).startsWith("Codec+ Own+ |"));
    CHECK(press(-1, "Codec") && press(-1, "Own") && loadColumns(s).size() == 1 && names(0).startsWith("Codec- Own- |")); // also while they are hidden, ours too
    { // what the preferences do not change, they keep
        w.showPreferences("Playlist View");
        auto* d = w.findChild<PreferencesDialog*>();
        auto* table = d->findChild<QTableWidget*>("columns");
        table->setCurrentCell(0, 0);
        auto* box = d->findChild<QCheckBox*>("column_pinned");
        CHECK(!box->isChecked());
        box->click();
        d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        QApplication::processEvents();
        CHECK(loadColumns(s)[0].pinned && names(0).startsWith("Codec- Own- Title+ |"));
        d->reject();
    }
    CHECK(press(-1, "Own") && loadColumns(s).size() == 2 && loadColumns(s)[1].pinned && playlistPart(c.get())["columns"].toArray()[1].toObject()["pinned"].toBool());
    CHECK(press(1, "Pin to this menu") && !loadColumns(s)[1].pinned && names(0).startsWith("Codec- Title+ |"));

    // Fonts
    const auto ink = [&](int column) { // how high the text of the second row is, and how far it goes
        QApplication::processEvents();
        const QImage all = view->viewport()->grab().toImage();
        const QRect r = view->visualRect(view->model()->index(1, column)).adjusted(2, 0, -1, 0);
        QRect found;
        for (int y = r.top(); y <= r.bottom(); ++y) for (int x = r.left(); x <= r.right(); ++x) if (qGray(all.pixel(x, y)) < 120) found |= QRect(x, y, 1, 1);
        return found;
    };
    const auto text = [&](const QString& pattern, int width) { setPlaylistStyle(c.get(), {{"Text", pattern, width}, codec}, ""); view->setCurrentIndex({}); return ink(0); };
    const QRect usual = text("%title%", 300), same = text("$set_format(font-size: %default_font_size%)%title%$reset_format()", 300), large = text("$set_format(font-size: 15; font-weight: bold)%title%$reset_format()", 300);
    CHECK(usual.width() > 10 && std::abs(same.width() - usual.width()) < 3 && large.width() > usual.width() + 8 && large.height() > usual.height() + 1);
    const QRect mixed = text("$set_font(Serif,15,bold)%title%$reset_font() $rgb(0,0,120)%artist%", 300);
    picture(w, "columns-fonts");
    CHECK(mixed.width() > large.width());
    for (const int width : {110, 70, 40, 24}) CHECK(text("$set_format(font-size: 15)%title%$reset_format() %artist% %artist% %artist% %artist%", width).right() <= width);
    CHECK(view->model()->index(0, 0).data().toString() == "One 1 Ann Ann Ann Ann"); // what is copied or sorted has no marks
}

static void switching() {
    auto c = open();
    QSettings& s = c->settings();
    MainWindow w(c.get());
    w.resize(1150, 760);
    w.show();
    fill(c.get());
    // Something of one's own first, which has to be there again afterwards
    w.layout()->setLayout(presets()[9].layout);
    saveLook(s, {"dark", {{"selection", "#aa3300"}}, {}});
    applyLook(loadLook(s));
    setPlaylistStyle(c.get(), {{"Mine", "%title%", 321}}, "%genre%");
    s.setValue("window_title", "%title%!");
    auto* spectrum = w.findChild<QToolBar*>("Spectrum");
    spectrum->hide();
    QApplication::processEvents();
    const QJsonObject layout = w.layout()->layout();

    CHECK(!columns::active(s));
    const auto choose = [&](const char* which) {
        w.showPreferences("Display");
        auto* d = w.findChild<PreferencesDialog*>();
        d->findChild<QRadioButton*>(which)->setChecked(true);
        d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        CHECK(until([&] { return !w.findChild<PreferencesDialog*>(); }));
    };
    choose("interface_columns");
    CHECK(columns::active(s) && w.layout()->findChildren<columns::Frame*>().size() == 3 && w.layout()->findChild<columns::ItemDetails*>() && w.layout()->findChild<PlaylistManager*>());
    CHECK(loadColumns(s).size() == 6 && s.value("playlist_group").toString().contains('\n') && s.value("window_title") == "%title%!" && loadLook(s).theme == "dark");
    w.playlist()->setCurrentIndex(w.playlist()->model()->index(3, 0));
    CHECK(until([&] { return w.layout()->findChild<columns::ItemDetails*>()->toPlainText().startsWith("One "); }));
    picture(w, "columns-dark");
    // Its look can be changed without touching the other's
    saveLook(s, {"light", {}, {}});
    applyLook(loadLook(s));
    emit c->styleChanged();
    QApplication::processEvents();
    picture(w, "columns-light");
    w.showPreferences("Playlist View");
    {
        auto* d = w.findChild<PreferencesDialog*>();
        auto* levels = d->findChild<QPlainTextEdit*>("group_levels");
        CHECK(levels && levels->toPlainText() == s.value("playlist_group").toString() && !d->findChildren<QTreeWidget*>().isEmpty());
        QApplication::processEvents();
        picture(*d, "columns-preferences");
        levels->setPlainText("%genre%\n%artist%\n%album%\n");
        d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        QApplication::processEvents();
        CHECK(s.value("playlist_group") == "%genre%\n%artist%\n%album%" && w.findChild<PreferencesDialog*>() == d); // which stays open if the interface is the same
        d->reject();
        CHECK(until([&] { return !w.findChild<PreferencesDialog*>(); }));
    }
    choose("interface_default");
    QApplication::processEvents();
    CHECK(!columns::active(s) && sameLayout(w.layout()->layout(), layout) && loadColumns(s)[0].width == 321 && s.value("playlist_group") == "%genre%");
    CHECK(loadLook(s) == (Look{"dark", {{"selection", "#aa3300"}}, {}}) && !spectrum->isVisible() && !w.findChild<columns::Frame*>());
    choose("interface_columns");
    CHECK(s.value("playlist_group").toString().startsWith("%genre%\n%artist%") && loadLook(s).theme == "light" && spectrum->isVisible());

    // The text of item details
    auto* details = w.layout()->findChild<columns::ItemDetails*>();
    details->setPattern("$rgb(255,0,0)%title%");
    details->setPlace(2, 0, false);
    const double high = details->document()->documentLayout()->blockBoundingRect(details->document()->firstBlock()).y();
    details->setPlace(0, 2, false);
    CHECK(details->document()->documentLayout()->blockBoundingRect(details->document()->firstBlock()).y() > high + 20);
    const auto node = w.layout()->element(w.layout()->at(details));
    CHECK(node["pattern"] == "$rgb(255,0,0)%title%" && node["across"] == 0 && node["down"] == 2 && !node["wraps"].toBool() && node["caption"].toBool());
}

static void planning() {
    using namespace fcl::panels;
    const fcl::File f = fcl::read(everything());
    const columns::Plan p = columns::plan(f, 0, false, {"", {{"text", "#123456"}}, {{"general", "kept"}}});
    std::printf("%s\n--\n%s\n", qPrintable(p.taken.join('\n')), qPrintable(p.missing.join('\n')));
    const auto in = [](const QJsonObject& o, std::initializer_list<int> path) { QJsonObject n = o; for (int i : path) n = n["children"].toArray()[i].toObject(); return n; };
    CHECK(p.layout["type"] == "horizontal" && in(p.layout, {0})["type"] == "vertical" && in(p.layout, {0, 0})["type"] == "playlist_manager" && in(p.layout, {0, 0})["title"] == "Lists" && in(p.layout, {0, 0})["caption"].toBool());
    CHECK(in(p.layout, {0, 1})["type"] == "artwork" && in(p.layout, {0, 1})["locked"].toBool() && in(p.layout, {0, 2})["type"] == "item_details" && in(p.layout, {0, 2})["down"] == 2 && !in(p.layout, {0, 2}).contains("caption"));
    CHECK(in(p.layout, {1, 0})["type"] == "facets" && !in(p.layout, {1, 0})["stacked"].toBool() && in(p.layout, {1, 1, 0})["type"] == "playlist");
    CHECK(in(p.layout, {1, 2})["wanted"] == "Lyrics of a stranger" && in(p.layout, {1, 2})["hidden"].toBool() && p.layout["sizes"].toArray() == (QJsonArray{300, 900}));
    CHECK(p.filters.size() == 2 && p.filters[0].format == "%genre%" && p.filters[1].title == "Artist" && p.filters[1].format == "%album artist%");
    CHECK(p.columns->size() == 4 && (*p.columns)[0].format == kCover && (*p.columns)[0].width == 180 && (*p.columns)[1].right && (*p.columns)[3].title == "Length");
    CHECK(core::TitleFormat(std8((*p.columns)[1].format))(*track("Ann", "First", "1999", 7, "x")) == "07"); // with the variable
    CHECK((*p.columns)[2].format == "$rgb(255,0,0)%title%" && (*p.columns)[2].style == "$set_style(text,$rgb(1,2,3))" && p.style == "$set_style(back,$rgb(0,0,0))");
    CHECK(p.hidden.size() == 1 && p.hidden[0].title == "Hidden" && p.taken.join(' ').contains("headers: Hidden") && !p.missing.join(' ').contains("olours"));
    CHECK(p.groups == "%album artist%\n[%date% - ]%album%" && p.windowTitle == "%title% - %artist%" && p.statusBar == "%codec%");
    CHECK(p.look->theme == "dark" && p.look->colours == (QMap<QString, QString>{{"text", "#c0d0e0"}, {"background", "#001020"}, {"selection", "#204080"}}) && p.look->fonts["general"] == "kept");
    QFont font;
    CHECK(font.fromString(p.look->fonts["playlist"]) && font.family() == "DejaVu Serif" && font.pointSizeF() == 11.5 && font.bold() && font.fromString(p.look->fonts["tabs"]) && font.pointSizeF() == 9);
    CHECK(p.bars == (QStringList{"Menu", "Playback buttons", "|Seekbar", "Search"}) && (*p.columns)[3].centre && !p.fit);
    const QString missing = p.missing.join('\n');
    for (auto* part : {"Lyrics of a stranger", "Filter search", "Which buttons", "other layouts", "Of another component"})
        if (!missing.contains(part)) { std::fprintf(stderr, "not reported: %s\n", part); CHECK(false); }

    CHECK(columns::plan(f, 1, false, {}).layout["type"] == "tabs" && columns::plan(f, 1, false, {}).layout["current"] == 1 && columns::plan(f, 2, false, {}).layout["type"] == "empty" && columns::plan(f, 99, false, {}).layout.isEmpty());

    // Filters in several places are linked panels. Those beside each other are one of them, unless they have captions
    const auto layout = [](const Guid& guid, const Bytes& settings) { return Set{Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8"), "Layout", Out().u32(0).u32(0).u32(1).guid(guid).text("One").sized(settings).b}; };
    const auto one = [](const char* name, bool caption = false) { return Child{kFilter, filter(name), 200, caption}; };
    const auto spread = columns::plan(fcl::read(file({layout(kRow, splitter({{kColumn, splitter({one("Genre"), one("A;B")})}, {kPlaylistView, {}}, {kColumn, splitter({one("Date", true)})}, {kTabs, tabs({one("Codec"), one("")}, 0)}}))})), 0, false, {});
    const auto fields = [&](std::initializer_list<int> at) { QStringList all; for (auto f : in(spread.layout, at)["columns"].toArray()) all << f.toArray()[1].toString(); return all.join('|'); };
    CHECK(spread.layout["children"].toArray().size() == 4 && in(spread.layout, {0})["stacked"].toBool() && fields({0}) == "%genre%|$if2(%a%,%b%)" && in(spread.layout, {0})["widths"].toArray() == (QJsonArray{200, 200}));
    CHECK(fields({2, 0}) == "%date%" && in(spread.layout, {2, 0})["caption"].toBool() && in(spread.layout, {2, 0})["title"] == "Date" && fields({3, 0}) == "%codec%" && in(spread.layout, {3})["children"].toArray().size() == 1);
    CHECK(spread.filters.empty() && spread.taken.join(' ').contains("3 Facets panels") && spread.missing.size() == 1 && !in(p.layout, {1, 0}).contains("columns") && !in(p.layout, {1, 0}).contains("widths"));
    CHECK(!spread.columns && !spread.groups && !spread.look && !spread.bars);

    // Toolbars as panels: those in a row are one, also with those in the row below. A spectrum is one only among them
    const Guid stop = Guid::of("C3378028-165F-4374-966C-2FA2E0FCD3A8"), pause = Guid::of("FCEF5262-7FA5-452E-A527-C14E0CB582DE");
    const auto bars = [&](bool old) {
        return fcl::read(file({layout(kColumn, splitter({{kRow, splitter({{kButtons, fclwriter::buttons({stop, {}, pause, kRow, {}}, old), 200, false}, {kSpectrum, {}, 90, false}, {kMenu, {}, 90, false}, {kVolume, {}, 90, true}}), 30, false},
                                                         {kSeekbar, {}, 25, false}, {kColumnsPlaylist, {}, 500, false}, {kSpectrum, {}, 90, false}, {kOutput, {}, 25, true, false, true}, {kSeekbar, {}, 25, false}, {kSeekbar, {}, 25, false}}))}));
    };
    for (const bool old : {false, true}) {
        const auto p = columns::plan(bars(old), 0, false, {});
        const auto at = [&](int i) { return in(p.layout, {i}); };
        CHECK(p.layout["children"].toArray().size() == 6 && at(0)["type"] == "horizontal" && at(1)["bars"].toArray() == (QJsonArray{"Seekbar"}) && at(2)["type"] == "playlist" && at(3)["type"] == "spectrum");
        CHECK(in(p.layout, {0, 0})["bars"].toArray() == (QJsonArray{"Playback buttons", "Spectrum"}) && in(p.layout, {0, 0})["buttons"].toArray() == (QJsonArray{"Playback / Stop", "", "Playback / Pause"}) && in(p.layout, {0, 1})["bars"].toArray() == (QJsonArray{"Volume"}));
        CHECK(p.missing.join(' ').contains("A button that is not known") && p.missing.join(' ').contains("Menus within") && p.missing.join(' ').contains("that are hidden"));
    }
    const auto rows = columns::plan(fcl::read(file({layout(kColumn, splitter({{kRow, splitter({{kButtons, {}, 200, false}, {kVolume, {}, 90, false}}), 30, false}, {kSeekbar, {}, 25, false}, {kPlaylistView, {}, 500, false}}))})), 0, false, {});
    CHECK(rows.layout["children"].toArray().size() == 2 && in(rows.layout, {0})["bars"].toArray() == (QJsonArray{"Playback buttons", "Volume", "|Seekbar"}) && rows.layout["sizes"].toArray() == (QJsonArray{55, 500}));

    // Panels of components: with one, waiting for one, and ours in place of one
    const fcl::File strangers = fcl::read(file({layout(kRow, splitter({{kStranger, {}}, {kOutput, {}}}))}, {{kStranger, "Peak Meter"}}));
    const QString id = QByteArray(reinterpret_cast<const char*>(kStranger.bytes.data()), 16).toHex();
    CHECK(in(columns::plan(strangers, 0, false, {}).layout, {0})["type"] == "peak_meter");
    const auto there = columns::plan(strangers, 0, false, {}, {id});
    CHECK(in(there.layout, {0})["type"] == "empty" && in(there.layout, {0})["id"] == id && there.taken.join(' ').contains("Panels of components: Peak Meter"));
    CHECK(in(p.layout, {1, 2})["id"] == id);

    // Files of older versions do not say whether covers are beside the groups. They are
    const auto look = [](const Bytes& items) { return fcl::read(file({{Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "", fclwriter::columns({{"Title", "%title%"}})}, {Guid::of("A89F68C6-B40A-4200-BA2A-68999F704FFD"), "", groups({"%album%"})},
                                                                       {Guid::of("1D5291B1-392D-4469-B905-91202B80EB7B"), "", items}, {Guid::of("190F4811-899A-4366-A181-FF5161FC1C77"), "", Out().item(3, true).b}})); };
    const auto covers = columns::plan(look(Out().item(10, 4).b), 0, false, {}), bare = columns::plan(look(Out().item(15, false).b), 0, false, {});
    CHECK((*covers.columns)[0].format == kCover && (*covers.columns)[0].width == 100 && covers.fit == true && bare.columns->size() == 1);

    // Columns for some playlists, and a panel that hides by itself
    const auto some = columns::plan(fcl::read(file({{Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "", fclwriter::columns({{"A", "%a%", 50, 0, true, {}, 1, "Radio;Mine*"}, {"B", "%b%", 50, 0, true, {}, 2, "Radio"}, {"C", "%c%", 50, 0, true, {}, 1}, {"D", "%d%", 50, 0, true, {}, 0, "left from before"}})},
                                                    layout(kRow, splitter({{kPlaylistView, {}, 500, false}, {kProperties, {}, 200, true, false, false, {}, 96, true}}))})), 0, false, {});
    CHECK(some.columns->size() == 3 && (*some.columns)[0].lists == "Radio;Mine*" && !(*some.columns)[0].except && (*some.columns)[1].except && (*some.columns)[2].title == "D" && (*some.columns)[2].lists.isEmpty() && some.hidden.size() == 1);
    CHECK((*some.columns)[0].isFor("mine 2") && !(*some.columns)[0].isFor("Other") && !(*some.columns)[1].isFor("radio") && (*some.columns)[1].isFor("Radios") && (*some.columns)[2].isFor("x"));
    CHECK(in(some.layout, {1})["hides"].toBool() && some.missing.isEmpty());

    // Captions at the side; colours and fonts of single panels, and those of panels that we do not have
    const Guid tree = Guid::of("DA66E8F3-D210-4AD2-89D4-9B2CC58D0235");
    const auto own = columns::plan(fcl::read(file({layout(kRow, splitter({{kPlaylistView, {}, 500, false}, {kProperties, {}, 200, true, false, false, {}, 96, false, true}})),
        {Guid::of("165946E7-6165-4680-A08E-84B5768458E8"), "", Out().item(4, 1).item(2, colour({}, 0xFFFFFF, 0x101010, 0x804020)).item(3, Out().u32(3).item(0, colour(Guid::of("862F8A37-16E0-4A74-B27E-2B73DB567D0F"), 0x0000FF, 0x000020, 0xFF0000))
            .item(0, colour(Guid::of("C882D3AC-C014-44DF-9C7E-2DADF37645A0"), 0xFFFFFF, 0x200000, 0x804020)).item(0, colour(tree, 0, 0, 0))).b},
        {Guid::of("A806A9CD-4117-43DA-805E-FE4EB348C90C"), "", Out().item(0, fclwriter::font({}, "DejaVu Sans", 90)).item(1, fclwriter::font({}, "DejaVu Sans", 80)).item(2, Out().u32(2).item(0, fclwriter::font(Guid::of("755FBB3D-A8D4-46F3-B0BA-005B0A10A01A"), "DejaVu Serif", 140)).item(0, fclwriter::font(tree, "DejaVu Serif", 70))).b}})), 0, false, {});
    CHECK(in(own.layout, {1})["beside"].toBool() && in(own.layout, {1})["caption"].toBool());
    CHECK(own.look->colours["background"] == "#101010" && own.look->colours["properties/background"] == "#200000" && own.look->colours["properties/text"] == "#ff0000" && own.look->colours["playlist/background"] == "#000020" && own.look->colours.size() == 9);
    const auto points = [&](const char* name) { QFont f; return f.fromString(own.look->fonts.value(name)) ? f.pointSizeF() : 0; };
    CHECK(points("properties") == 14 && points("playlist") == 9 && points("facets") == 9 && points("album_list") == 9 && points("item_details") == 9 && points("tabs") == 8);
    CHECK(own.missing.size() == 2 && own.missing.join(' ').contains("not known here") && own.missing.join(' ').contains("no font of their own here") && own.taken.join(' ').contains("Selection properties"));

    // A pinned column, and fonts in its text
    const auto pin = columns::plan(fcl::read(file({{Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "", fclwriter::columns({{"A", "$set_font(Sans,14,bold;)%title%$reset_font()", 50, 0, true, {}, 0, "", true}, {"B", "%b%"}})}})), 0, false, {});
    CHECK((*pin.columns)[0].pinned && !(*pin.columns)[1].pinned && (*pin.columns)[0].format == "$set_font(Sans,14,bold;)%title%$reset_font()" && pin.missing.size() == 1); // that there is no layout

    // Functions that are not known, columns for single playlists, and texts that do not end
    const auto odd = columns::plan(fcl::read(file({{Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "", fclwriter::columns({{"Odd", "$nonsense(1)"}, {"", "$rgb(1"}})}})), 0, false, {});
    CHECK(odd.columns->size() == 2 && odd.missing.join(' ').contains("Column Odd: uses functions") && odd.layout.isEmpty());

    // Whatever is changed in a file, what is read of it makes a plan
    const Bytes good = everything();
    std::mt19937 random(2);
    int read = 0;
    for (int i = 0; i < 3000; ++i) {
        Bytes b = good;
        for (int n = 1 + int(random() % 4); n--;) b[random() % b.size()] = random() % 3 ? uint8_t(random()) : random() % 2 ? 0xFF : 0;
        try { const fcl::File x = fcl::read(b); ++read; for (size_t k = 0; k <= x.presets.size(); ++k) columns::plan(x, k, k % 2, {}); } catch (const std::runtime_error&) {}
    }
    CHECK(read > 1000);
}

// Colours and fonts of single panels
static void dressed() {
    auto c = open();
    QSettings& s = c->settings();
    columns::switchTo(s, true);
    MainWindow w(c.get());
    w.resize(1100, 700);
    w.show();
    fill(c.get());
    const auto panel = [](const char* type) { return QJsonObject{{"type", type}}; };
    const QJsonObject layout{{"type", "horizontal"}, {"children", QJsonArray{QJsonObject{{"type", "vertical"}, {"children", QJsonArray{panel("properties"), panel("album_list"), panel("artwork"), panel("playlist_manager"), panel("item_details")}}}, panel("playlist")}}};
    w.layout()->setLayout(layout);
    w.showPreferences("Colours and fonts");
    auto* d = w.findChild<PreferencesDialog*>();
    auto* whose = d->findChild<QComboBox*>("colours_of");
    CHECK(whose && whose->count() == 8 && d->findChild<QPushButton*>("background")->text() == "The theme's");
    whose->setCurrentIndex(whose->findData("properties/"));
    CHECK(d->findChild<QPushButton*>("background")->text() == "As everything" && !d->findChild<QPushButton*>("no_background")->isEnabled());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QTimer::singleShot(0, &w, [&] {
        QColorDialog* q = nullptr;
        CHECK(until([&] { q = qobject_cast<QColorDialog*>(QApplication::activeModalWidget()); return q; }));
        q->setCurrentColor("#204060");
        q->accept();
    });
    d->findChild<QPushButton*>("background")->click();
    CHECK(d->findChild<QPushButton*>("background")->text() == "#204060");
    QApplication::processEvents();
    picture(*d, "columns-colours");
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    auto* tags = w.layout()->findChild<PropertiesPanel*>();
    auto* albums = w.layout()->findChild<AlbumList*>();
    const auto back = [](const QWidget* v) { return v->palette().color(QPalette::Base).name(); };
    const QString usual = QApplication::palette().color(QPalette::Base).name();
    CHECK(loadLook(s).colours == (QMap<QString, QString>{{"properties/background", "#204060"}}) && back(tags->viewport()) == "#204060" && back(w.playlist()->viewport()) == usual);

    // All kinds, over other colours for everything, and for panels that are made later
    const QFont serif("DejaVu Serif", 17);
    Look look{"dark", {{"background", "#101010"}, {"text", "#eeeeee"}, {"album_list/text", "#ffcc00"}, {"album_list/background", "#300030"}, {"playlist/background", "#002000"}, {"playlist/selection", "#ffff00"}, {"artwork/background", "#500000"}, {"item_details/text", "#00ffff"}, {"playlist_manager/background", "#eeeeee"}, {"playlist_manager/text", "#000000"}},
              {{"properties", serif.toString()}, {"item_details", serif.toString()}, {"playlist_manager", serif.toString()}}};
    saveLook(s, look);
    applyLook(look);
    for (int round = 0; round < 2; ++round) {
        QApplication::processEvents();
        tags = w.layout()->findChild<PropertiesPanel*>();
        albums = w.layout()->findChild<AlbumList*>();
        auto* manager = w.layout()->findChild<PlaylistManager*>();
        CHECK(back(tags->viewport()) == "#101010" && back(albums->tree()->viewport()) == "#300030" && albums->tree()->viewport()->palette().color(QPalette::Text) == QColor("#ffcc00"));
        CHECK(back(w.playlist()->viewport()) == "#002000" && w.playlist()->palette().color(QPalette::Highlight) == QColor("#ffff00") && w.playlist()->palette().color(QPalette::HighlightedText) == QColor(Qt::black) && w.playlist()->palette().color(QPalette::Text) == QColor("#eeeeee"));
        CHECK(back(manager->viewport()) == "#eeeeee" && back(w.layout()->findChild<columns::ItemDetails*>()) == "#101010");
        CHECK(tags->font().pointSize() == 17 && manager->font().pointSize() == 17 && manager->item(0)->font().pointSize() == 17 && w.layout()->findChild<columns::ItemDetails*>()->font().pointSize() == 17 && w.playlist()->font().pointSize() != 17 && albums->tree()->font().pointSize() != 17);
        auto* art = w.layout()->findChild<ArtworkPanel*>();
        CHECK(art->grab().toImage().pixelColor(2, 2) == QColor("#500000"));
        if (!round) picture(w, "columns-dressed");
        w.layout()->setLayout(layout);
    }
    // In and out of a theme, without what is unknown
    QJsonObject theme = readTheme(writeTheme(c.get(), w.layout()));
    applyLook({});
    saveLook(s, {});
    QApplication::processEvents();
    CHECK(back(w.playlist()->viewport()) == usual && back(albums->tree()->viewport()) == usual && tags->font().pointSize() != 17);
    QJsonObject part = theme["look"].toObject(), colours = part["colours"].toObject();
    colours["stranger/text"] = "#123456";
    part["colours"] = colours;
    theme["look"] = part;
    applyTheme(c.get(), w.layout(), {{"look", part}});
    CHECK(loadLook(s) == look);
    applyLook({});
}

static void importing() {
    auto c = open();
    QSettings& s = c->settings();
    MainWindow w(c.get());
    w.resize(1200, 800);
    w.show();
    fill(c.get());
    setPlaylistStyle(c.get(), {{"Mine", "%title%", 321}}, "%genre%");
    QApplication::processEvents();
    const QJsonObject before = w.layout()->layout();
    const auto write = [](const std::string& name, const Bytes& b) { QFile f(qt(path(name))); CHECK(f.open(QIODevice::WriteOnly) && f.write(reinterpret_cast<const char*>(b.data()), qint64(b.size())) == qint64(b.size())); };
    write("mine.fcl", everything());
    Bytes half = everything();
    half.resize(half.size() / 2);
    write("half.fcl", half);
    // Through the menu, and through Preferences
    QString told;
    const auto choose = [&](const char* name, const std::function<void(columns::ImportDialog*)>& then, const std::function<void()>& start) {
        QTimer::singleShot(0, &w, [&, name, then] {
            QFileDialog* files = nullptr;
            CHECK(until([&] { files = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()); return files; }));
            QTimer::singleShot(0, &w, [&, then] {
                CHECK(until([&] { return QApplication::activeModalWidget() && !qobject_cast<QFileDialog*>(QApplication::activeModalWidget()); }));
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { told = box->text(); box->reject(); }
                else then(qobject_cast<columns::ImportDialog*>(QApplication::activeModalWidget()));
            });
            files->findChild<QLineEdit*>("fileNameEdit")->setText(qt(path(name)));
            QMetaObject::invokeMethod(files, "accept");
        });
        start();
    };
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto menu = [&] { for (auto* a : w.findChildren<QAction*>()) if (a->text() == "Import layout...") return a->trigger(); };
    choose("half.fcl", {}, menu);
    CHECK(told == "This file is damaged or incomplete." && !columns::active(s));
    choose("mine.fcl", [&](auto* d) { d->reject(); }, menu);
    CHECK(!columns::active(s) && w.layout()->layout() == before);

    choose("mine.fcl", [&](auto* d) {
        CHECK(d->template findChild<QComboBox*>("presets")->count() == 3 && d->template findChild<QListWidget*>("taken")->count() > 5);
        const int lost = d->template findChild<QListWidget*>("missing")->count();
        d->template findChild<QComboBox*>("presets")->setCurrentIndex(1);
        CHECK(d->template findChild<QListWidget*>("missing")->count() < lost); // the strange panel is only in the first
        d->template findChild<QComboBox*>("presets")->setCurrentIndex(0);
        QApplication::processEvents();
        picture(*d, "import-report");
        d->accept();
    }, menu);
    QApplication::processEvents();
    CHECK(columns::active(s) && w.layout()->findChild<columns::ItemDetails*>() && w.layout()->findChild<PlaylistManager*>() && w.layout()->findChild<Facets*>());
    CHECK(loadColumns(s).size() == 4 && loadLook(s).theme == "dark" && lookColour("background") == QColor("#001020") && lookFont("playlist").family() == "DejaVu Serif");
    CHECK(w.findChild<QToolBar*>("Seekbar")->isVisible() && !w.findChild<QToolBar*>("Volume")->isVisible() && w.toolBarBreak(w.findChild<QToolBar*>("Seekbar")) && !s.contains("window/bars"));
    CHECK(Facets::stored(s).size() == 2);
    const auto wide = [&](const char* name) { return w.findChild<QToolBar*>(name)->width(); };
    CHECK(wide("Seekbar") == 300 && wide("Menu") == 300 && w.findChild<QToolBar*>("Search")->x() == 300 && w.findChild<QSlider*>("seek")->width() > 260);
    { // the next time, too
        MainWindow again(c.get());
        again.restoreState(w.saveState(2), 2);
        again.resize(w.size());
        again.show();
        QApplication::processEvents();
        CHECK(again.findChild<QToolBar*>("Seekbar")->width() == 300);
    }
    w.playlist()->setCurrentIndex(w.playlist()->model()->index(3, 0));
    until([&] { return false; }, 300);
    picture(w, "import-done");
    for (auto* f : w.layout()->findChildren<columns::Frame*>()) // the one that is hidden leaves its room to the others
        if (f->folded()) CHECK(f->height() < 40 && f->geometry().bottom() >= f->parentWidget()->height() - 2);
    const QJsonObject imported = w.layout()->layout();

    // Again over it, from Preferences, and back
    w.showPreferences("Display");
    auto* d = w.findChild<PreferencesDialog*>();
    CHECK(d->findChild<QPushButton*>("undo_import")->isEnabled());
    QApplication::processEvents();
    picture(*d, "columns-choice");
    choose("mine.fcl", [&](auto* i) { i->template findChild<QComboBox*>("presets")->setCurrentIndex(1); i->accept(); }, [&] { d->findChild<QPushButton*>("import_layout")->click(); });
    QApplication::processEvents();
    CHECK(w.layout()->layout()["type"] == "tabs");
    CHECK(until([&] { return w.findChildren<PreferencesDialog*>().size() == 1; }));
    w.findChild<PreferencesDialog*>()->findChild<QPushButton*>("undo_import")->click();
    CHECK(until([&] { return w.findChildren<PreferencesDialog*>().size() == 1 && sameLayout(w.layout()->layout(), imported); }));
    d = w.findChild<PreferencesDialog*>();
    CHECK(!d->findChild<QPushButton*>("undo_import")->isEnabled());
    d->findChild<QRadioButton*>("interface_default")->setChecked(true);
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    CHECK(until([&] { return !columns::active(s) && !w.findChild<PreferencesDialog*>(); }));
    CHECK(sameLayout(w.layout()->layout(), before) && loadColumns(s)[0].width == 321 && s.value("playlist_group") == "%genre%" && loadLook(s) == Look{} && Facets::stored(s) == Facets::usual());
    CHECK(!s.contains("window/bar_widths") && wide("Seekbar") != 300);
}

// Filter panels in several places, each of which shows what those before it leave
static void chained() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(900, 600);
    w.show();
    const auto add = [&](const std::string& folder, std::vector<core::Fields> tags) {
        library::ScanOptions options;
        options.list = [=](const std::string&, const auto&) {
            std::vector<core::Track> tracks(tags.size());
            for (size_t i = 0; i < tags.size(); ++i) { tracks[i].tags = tags[i]; tracks[i].path = folder + "/" + std::to_string(i) + ".flac"; tracks[i].modified = 1; tracks[i].length = 1; }
            return tracks;
        };
        c->library().addFolder(folder);
        c->library().scan([](const std::string&) { return std::vector<core::Track>{}; }, {}, nullptr, options);
        emit c->libraryChanged();
    };
    add("fake://few", {{{"artist", "Ann"}, {"album", "One"}, {"genre", "Rock"}}, {{"artist", "Ann"}, {"album", "Two"}, {"genre", "Jazz"}}, {{"artist", "Bob"}, {"album", "Three"}, {"genre", "Jazz"}}});
    const auto node = [](QJsonArray columns, bool box) { QJsonObject o{{"type", "facets"}, {"columns", columns}}; if (!box) o["filter"] = false; return o; };
    const QJsonArray genre{QJsonArray{"Genre", "%genre%"}}, rest{QJsonArray{"Artist", "%artist%"}, QJsonArray{"Album", "%album%"}};
    const auto both = [&](bool box) { return QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{node(genre, box), QJsonObject{{"type", "playlist"}}, node(rest, true), QJsonObject{{"type", "facets"}}}}}; };
    w.layout()->setLayout(both(true));
    const auto panel = [&](int i) { return static_cast<Facets*>(w.layout()->findChild<QSplitter*>()->widget(i)); };
    const auto rows = [&](int p, size_t i) {
        CHECK(until([&] { return !panel(0)->busy() && !panel(2)->busy() && !panel(3)->busy(); }));
        QStringList out;
        auto* m = panel(p)->column(i)->model();
        for (int r = 0; r < m->rowCount(); ++r) out << m->index(r, 0).data().toString();
        return out.join('|');
    };
    const auto choose = [&](int p, size_t i, int row) { auto* v = panel(p)->column(i); v->selectionModel()->select(v->model()->index(row, 0), QItemSelectionModel::ClearAndSelect); };
    const auto sent = [&](size_t n) { return until([&] { const auto* l = c->lists().find(c->active()); return l->items.size() == n && l->name == "Library selection"; }); };
    CHECK(rows(0, 0) == "All (2)|Jazz (2)|Rock (1)" && rows(2, 0) == "All (2)|Ann (2)|Bob (1)" && panel(3)->fields() == Facets::usual() && !c->settings().contains("facets/columns"));
    choose(0, 0, 1);
    CHECK(rows(2, 0) == "All (2)|Ann (1)|Bob (1)" && rows(2, 1) == "All (2)|Three (1)|Two (1)" && rows(3, 1) == "All (2)|Ann (2)|Bob (1)" && sent(2)); // the last is not one of them
    choose(2, 0, 1);
    CHECK(rows(2, 1) == "All (1)|Two (1)" && rows(0, 0) == "All (2)|Jazz (2)|Rock (1)" && sent(1) && panel(0)->selectedTracks().size() == 1);
    choose(0, 0, 2);
    CHECK(rows(2, 1) == "All (1)|One (1)" && until([&] { const auto& now = c->lists().find(c->active())->items; return now.size() == 1 && now[0].track->values("album") == std::vector<std::string>{"One"}; }));
    // The box of the first is for all
    auto* box = panel(0)->findChild<QLineEdit*>("facets_filter");
    CHECK(box->isVisible() && !panel(2)->findChild<QLineEdit*>("facets_filter")->isVisible());
    choose(0, 0, 0);
    choose(2, 0, 0);
    box->setText("artist IS bob");
    CHECK(until([&] { return rows(2, 0) == "All (1)|Bob (1)"; }) && sent(1));
    box->clear();
    CHECK(until([&] { return rows(2, 0) == "All (2)|Ann (2)|Bob (1)"; }));
    // More in the library
    choose(0, 0, 1);
    add("fake://more", {{{"artist", "Cid"}, {"album", "Four"}, {"genre", "Jazz"}}, {{"artist", "Dot"}, {"album", "Five"}, {"genre", "Folk"}}});
    CHECK(until([&] { return rows(2, 0) == "All (3)|Ann (1)|Bob (1)|Cid (1)"; }) && rows(0, 0) == "All (3)|Folk (1)|Jazz (3)|Rock (1)");
    // Other columns stay in the layout, and not in the settings
    panel(2)->setFields({{"Album", "%album%"}});
    CHECK(rows(2, 0) == "All (3)|Four (1)|Three (1)|Two (1)" && !c->settings().contains("facets/columns") && panel(3)->fields() == Facets::usual());
    const QJsonObject now = w.layout()->layout();
    CHECK(now["children"][2]["columns"].toArray() == (QJsonArray{QJsonArray{"Album", "%album%"}}) && !now["children"][3].toObject().contains("columns") && !now["children"][0].toObject().contains("filter"));
    w.layout()->setLayout(QJsonObject{{"type", "horizontal"}, {"children", QJsonArray{now["children"][2], now["children"][0], QJsonObject{{"type", "playlist"}}, QJsonObject{{"type", "empty"}}}}});
    const auto all = [&](int p) { CHECK(until([&] { return !panel(0)->busy() && !panel(1)->busy(); })); return panel(p)->column(0)->model()->rowCount(); };
    CHECK(all(0) == 6 && all(1) == 4); // the other way round now
    choose(0, 0, 1); // Five
    CHECK(all(1) == 2 && all(0) == 6 && panel(0)->findChild<QLineEdit*>("facets_filter")->isVisible());
    c->settings().setValue("interface", "columns");
    // By the menu, as others or with its own; without the box
    const auto press = [&](int p, const QString& name) { QMenu m; panel(p)->fillColumnMenu(&m, 0); for (auto* a : m.actions()) if (a->text().startsWith(name)) { a->trigger(); return true; } return false; };
    CHECK(press(0, "Filter box") && !panel(0)->findChild<QLineEdit*>("facets_filter")->isVisible() && !w.layout()->layout()["children"][0]["filter"].toBool(true) && !press(1, "Filter box"));
    CHECK(press(0, "Own columns") && until([&] { return !panel(0)->busy(); }) && panel(0)->fields() == Facets::usual() && all(1) == 4 && !w.layout()->layout()["children"][0].toObject().contains("columns"));
    CHECK(panel(0)->findChild<QLineEdit*>("facets_filter")->isVisible() && press(0, "Own columns") && w.layout()->layout()["children"][0]["columns"].toArray().size() == 3);
    picture(w, "columns-chained");
    // A chain that loses its first
    w.layout()->remove({0});
    QApplication::processEvents();
    CHECK(panel(0)->fields().size() == 1 && until([&] { return !panel(0)->busy() && panel(0)->column(0)->model()->rowCount() == 4; }));
}

// Themes of the original's Default User Interface, made here from the notes in docs/fth-format.md
namespace theme {
using namespace fth::elements;
struct Node { Guid guid; Bytes settings; };
static const Guid kStranger = Guid::of("11111111-2222-3333-4444-555555555555"), kManager = Guid::of("11111111-2222-3333-4444-555555555556");
static Node split(const Guid& way, const Node& a, const Node& b, uint32_t share, int32_t one = -1, int32_t two = -1, uint32_t dpi = 96) {
    return {way, Out().guid(a.guid).guid(b.guid).u32(uint32_t(a.settings.size())).u32(uint32_t(b.settings.size())).u32(share).raw(a.settings).raw(b.settings).u32(dpi).u32(uint32_t(one)).u32(uint32_t(two)).u32(0).b};
}
static Node tabbed(const std::vector<std::pair<std::string, Node>>& all, uint32_t active) {
    Out o;
    o.u32(uint32_t(all.size())).u32(active);
    for (auto& [title, n] : all) o.guid(n.guid).text(title).sized(n.settings);
    return {kTabs, o.b};
}
static Node inTabs(const Node& n) { return {kPlaylistTabs, Out().guid(n.guid).raw(n.settings).b}; }
static Node headed(const Node& n) { 
    const Guid top = Guid::of("77CFBCD0-98DC-4015-B327-D7142C664806");
    const Bytes buttons = Out().u32(2).guid(top).u32(4).guid(top).guid(kStranger).u32(4).guid(kStranger).b;
    const Bytes bars = Out().u32(0).u32(3).guid(fth::bars::kButtons).u32(82).u32(1).sized(buttons).guid(fth::bars::kSearch).u32(252).u32(0).u32(0).guid(fth::bars::kOrder).u32(160).u32(0).u32(0).b;
    return {kHeader, Out().sized(bars).guid(n.guid).sized(n.settings).u32(0).b};
}
static Node playlist(uint32_t groups = 0) {
    Out o;
    o.u32(5).u32(0);
    o.guid(Guid::of("A7FAA27E-DAE4-425B-A15B-65548A4F8E09")).text("").text("").u32(44).u32(96).u32(0);
    o.guid(Guid::of("BE4DBEDE-FC6F-48EE-AB9C-BED6522974C7")).text("").text("").u32(30).u32(96).u32(5);
    o.guid({}).text("Rating").text("$rgb(255,0,0)[%rating%]").u32(120).u32(144).u32(0);
    o.guid(Guid::of("9F954E49-50B5-4402-8038-8E804517C4D4")).text("").text("").u32(55).u32(96).u32(0);
    o.guid(kStranger).text("").text("").u32(10).u32(96).u32(0);
    return {kPlaylistView, o.u32(0).u32(groups).u32(0).b};
}
static Bytes file(const Node& root, const std::string& status = "%codec%!", bool own = true) {
    Out tree, names, layout, colours, fonts, all;
    tree.guid(root.guid).raw(root.settings);
    names.u32(3).guid(kStranger).text("Lyrics of a stranger").guid(kManager).text("Playlist Manager").guid(kPlaylistView).text("Playlist View");
    layout.u32(2).guid(Guid::of("6872CAFD-F704-4A1F-9223-B1249C4EE2F5")).sized(tree.b).guid(Guid::of("9CF8150D-F2E6-420C-85EE-13256771D0DD")).sized(names.b);
    colours.u32(4);
    for (auto& [of, rgb, chosen] : {std::tuple{fth::colours::kText, 0xC0D0E0, true}, {fth::colours::kBackground, 0xFFFFFF, false}, {fth::colours::kHighlight, 0xFF0000, true}, {fth::colours::kSelection, 0x00DD00, true}})
        colours.guid(of).u8(uint8_t(rgb >> 16)).u8(uint8_t(rgb >> 8)).u8(uint8_t(rgb)).u8(own && chosen ? 0 : 128);
    fonts.u32(1).guid(fth::fonts::kPlaylists).u32(80).u32(700).u8(1).u8(238).text("DejaVu Serif");
    const std::pair<const char*, Bytes> parts[] = {{"3670C62D-2CC8-4762-97A0-2440ABE8518D", Out().u32(1).u32(0).text(status).b}, {"4F958346-B4D5-484C-AACA-2EB6FE004A49", Out().u32(0).u32(4).guid(fth::bars::kSeekbar).u32(200).u32(0).u32(0).guid(fth::bars::kMenu).u32(200).u32(0).u32(0)
            .guid(kStranger).u32(9).u32(0).u32(0).guid(fth::bars::kButtons).u32(80).u32(0).sized(Out().u32(1).guid(kManager).u32(4).guid(kManager).b).b},
        {"16691D51-440B-4E55-A459-F1AFA3EBF343", layout.b}, {"779E8557-2F11-4099-A04D-527D1B61742A", fonts.b}, {"598CEE8C-8A8D-488D-AA95-CA5BDA02622D", colours.b}};
    all.guid(Guid::of("ADA0BA98-36D4-4A16-8E14-415F73B4CB21")).u32(5);
    for (auto& [guid, bytes] : parts) all.guid(Guid::of(guid)).u32(uint32_t(bytes.size())).guid(kStranger).raw(bytes);
    return all.b;
}
static Node everything() {
    const Node side = split(kColumn, {kArtwork, Out().u32(1).guid(fth::pictures::kDisc).b}, split(kColumn, tabbed({{"Library", {kAlbumList, Out().u32(1).text("by genre").b}}, {"Mine", {kStranger, {9}}}, {"", {kManager, {}}}}, 1), headed(tabbed({{"Bars", {kSpectrum, Out().u32(40).b}}}, 0)), 7500), 2000);
    return split(kRow, side, split(kRow, inTabs(playlist()), {kProperties, {}}, 5000, -1, 150, 144), 2500);
}
static bool has(const QStringList& all, const char* what) { return std::any_of(all.begin(), all.end(), [&](auto& s) { return s.contains(what); }); }
} // namespace theme

static void themes() {
    using namespace theme;
    const auto refused = [](const Bytes& b) { try { fth::read(b); return std::string(); } catch (const std::runtime_error& e) { return std::string(e.what()); } };
    const Bytes good = theme::file(theme::everything());
    CHECK(refused(good).empty() && refused({}).starts_with("This is not a theme") && refused(::everything()).starts_with("This is not a theme"));
    for (size_t n = 16; n < good.size(); n += 7) CHECK(refused({good.begin(), good.begin() + long(n)}) == "This file is damaged or incomplete.");

    const auto p = plan(fth::read(good), Here{{"", {}, {{"general", "kept"}}}, {1000, 800}, {"by genre"}, {}});
    // Three beside each other, and three below each other, are one splitter each
    const auto& l = p.layout;
    CHECK(l["type"] == "horizontal" && l["sizes"].toArray() == QJsonArray({250, 650, 100}));
    const auto parts = l["children"].toArray();
    const QJsonObject side = parts[0].toObject(), middle = parts[1].toObject(), last = parts[2].toObject();
    const QJsonObject bars = side["children"].toArray()[2].toObject(); // with toolbars above it
    CHECK(bars["bars"].toArray() == QJsonArray({"Playback buttons", "Search", "Playback order"}) && bars["buttons"].toArray() == QJsonArray({"View / Always on Top"}));
    CHECK(side["type"] == "vertical" && side["sizes"].toArray() == QJsonArray({160, 480, 160}) && side["children"].toArray()[0].toObject()["type"] == "artwork" && bars["type"] == "toolbar" && bars["children"].toArray()[0].toObject()["children"].toArray()[0].toObject()["type"] == "spectrum");
    const QJsonObject tabs = side["children"].toArray()[1].toObject();
    CHECK(tabs["type"] == "tabs" && tabs["current"] == 1 && tabs["titles"].toArray() == QJsonArray({"Library", "Mine", ""}) && tabs["children"].toArray()[2].toObject()["type"] == "playlist_manager");
    CHECK(tabs["children"].toArray()[1].toObject() == QJsonObject({{"type", "empty"}, {"wanted", "Lyrics of a stranger"}, {"id", "11111111222233334444555555555555"}, {"settings", "CQ=="}}));
    CHECK(tabs["children"].toArray()[0].toObject() == QJsonObject({{"type", "album_list"}, {"view", "by genre"}}) && side["children"].toArray()[0].toObject()["shows"] == "disc");
    CHECK(bars["children"].toArray()[0].toObject()["children"].toArray()[0].toObject()["options"] == QJsonObject({{"bars", 40}}));
    CHECK(middle["type"] == "playlist_tabs" && middle["children"].toArray()[0].toObject()["type"] == "playlist" && !middle.contains("locked") && last == QJsonObject({{"type", "properties"}}) && l["locked_parts"].toArray() == QJsonArray({false, false, true}) && !side.contains("locked_parts"));
    CHECK(p.columns && p.columns->size() == 4 && (*p.columns)[1].format == defaultColumns()[0].format && (*p.columns)[1].width == 30 && (*p.columns)[3].width == 55 && (*p.columns)[3].right);
    CHECK((*p.columns)[0].format == "%list_index%" && (*p.columns)[0].width == 44 && (*p.columns)[0].right);
    CHECK((*p.columns)[2].title == "Rating" && (*p.columns)[2].format == "$rgb(255,0,0)[%rating%]" && (*p.columns)[2].width == 80);
    CHECK(p.look && p.look->theme == "dark" && (p.look->colours == QMap<QString, QString>({{"text", "#c0d0e0"}, {"selection", "#00dd00"}})) && p.look->fonts["general"] == "kept");
    QFont f;
    CHECK(f.fromString(p.look->fonts["playlist"]) && f.family() == "DejaVu Serif" && f.pointSize() == 12 && f.bold() && f.italic());
    CHECK(p.statusBar == "%codec%!" && p.groups == "" && p.bars == QStringList({"Seekbar", "Menu", "Playback buttons"}) && p.buttons.isEmpty() && !p.windowTitle);
    CHECK(has(p.taken, "Layout: 6 panels") && has(p.missing, "Lyrics of a stranger") && has(p.missing, "not known here") && has(p.missing, "highlights") && has(p.missing, "A button that") && has(p.missing, "A toolbar that") && has(p.taken, "Toolbars within the layout: Buttons, Search, Playback order") && has(p.taken, "Album list: by genre") && !has(p.missing, "grouped"));
    const auto ready = plan(fth::read(good), Here{{}, {1000, 800}, {}, {"11111111222233334444555555555555"}}); // its component is there
    CHECK(has(ready.taken, "Panels of components, with their settings: Lyrics of a stranger") && has(ready.taken, "7 panels") && !has(ready.missing, "stranger") && has(ready.missing, "the view by genre"));
    // Toolbars that cannot be read take nothing with them
    const Node torn{kHeader, Out().sized({1, 2, 3}).guid(kConsole).sized({}).u32(0).b};
    CHECK(plan(fth::read(theme::file(torn)), {}).layout["type"] == "console");
    const auto grouped = plan(fth::read(theme::file(playlist(1))), {});
    CHECK(!grouped.groups && has(grouped.missing, "grouped"));

    // What nobody chose is left as it is here
    const auto plain = plan(fth::read(theme::file(playlist(), "%codec% | %bitrate% kbps | %samplerate% Hz | %channels% | %playback_time%[ / %length%]", false)), {});
    CHECK(plain.layout["type"] == "playlist" && !plain.statusBar && plain.look && plain.look->theme.isEmpty() && plain.look->colours.isEmpty());
    // Damage in one panel is not felt by the others
    const auto half = plan(fth::read(theme::file(split(kRow, {kPlaylistView, {9, 9}}, {kConsole, {}}, 5000))), {});
    CHECK(half.layout["children"].toArray().size() == 2 && !half.columns && has(half.missing, "Playlist View: its settings could not be read"));
    CHECK(plan(fth::read(theme::file({kRow, {}})), {}).layout["children"].toArray().size() == 2);
    Node deep{kConsole, {}};
    for (int i = 0; i < 200; ++i) deep = split(i % 2 ? kRow : kColumn, deep, {kConsole, {}}, 5000);
    CHECK(!plan(fth::read(theme::file(deep)), {}).layout.isEmpty());

    std::mt19937 random(3);
    int read = 0;
    for (int i = 0; i < 3000; ++i) {
        Bytes b = good;
        for (int n = 1 + int(random() % 4); n--;) b[random() % b.size()] = random() % 3 ? uint8_t(random()) : random() % 2 ? 0xFF : 0;
        try { const auto x = fth::read(b); ++read; plan(x, Here{{}, {900, 600}, {}, {}}); } catch (const std::runtime_error&) {}
    }
    CHECK(read > 1000);
}

// Into the window and back. files: real ones, only for looking at; else one made here
static void themeImport(const QStringList& files) {
    auto c = open();
    QSettings& s = c->settings();
    MainWindow w(c.get());
    w.resize(1200, 800);
    w.show();
    fill(c.get());
    setPlaylistStyle(c.get(), {{"Mine", "%title%", 321}}, "%genre%");
    QApplication::processEvents();
    const QJsonObject before = w.layout()->layout();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto import = [&](const QString& file) {
        QTimer::singleShot(0, &w, [&] {
            QFileDialog* dialog = nullptr;
            CHECK(until([&] { dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()); return dialog; }));
            QTimer::singleShot(0, &w, [&] {
                CHECK(until([&] { return qobject_cast<columns::ImportDialog*>(QApplication::activeModalWidget()); }));
                auto* d = qobject_cast<columns::ImportDialog*>(QApplication::activeModalWidget());
                QApplication::processEvents();
                picture(*d, (QFileInfo(file).completeBaseName() + "-report").toUtf8().constData());
                d->accept();
            });
            dialog->findChild<QLineEdit*>("fileNameEdit")->setText(file);
            QMetaObject::invokeMethod(dialog, "accept");
        });
        for (auto* a : w.findChildren<QAction*>()) if (a->text() == "Import layout...") { a->trigger(); break; }
        until([] { return false; }, 300);
        picture(w, QFileInfo(file).completeBaseName().toUtf8().constData());
    };
    if (!files.isEmpty()) { w.resize(qEnvironmentVariableIntValue("LV_WIDTH") ? qEnvironmentVariableIntValue("LV_WIDTH") : 1200, w.height()); for (auto& f : files) import(f); return; }
    const Bytes b = theme::file(theme::everything());
    QFile f(qt(path("mine.fth")));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(reinterpret_cast<const char*>(b.data()), qint64(b.size())) == qint64(b.size()));
    f.close();
    columns::switchTo(s, true); // it goes into the other one
    w.adoptInterface();
    const QJsonObject other = w.layout()->layout();
    import(f.fileName());
    CHECK(!columns::active(s) && w.layout()->findChild<PlaylistManager*>() && loadColumns(s).size() == 4 && loadLook(s).theme == "dark" && s.value("status_bar") == "%codec%!" && s.value("playlist_group") == "");
    if (auto* header = w.playlist()->header()) // the names are to be read in full
        for (int i = 0; i < header->count(); ++i) if (loadColumns(s)[size_t(i)].format != kCover) CHECK(header->sectionSize(i) >= header->sectionSizeHint(i));
    {
        const auto all = commands(&w);
        for (auto& name : buttonsKnown()) if (std::none_of(all.begin(), all.end(), [&](auto& c) { return c.name == name; })) { std::printf("no command %s\n", qPrintable(name)); CHECK(false); }
        const auto shown = w.findChild<QToolBar*>("Header: Playback buttons")->actions();
        CHECK(shown.size() == 1 && shown[0]->text().contains("on &Top") && w.findChild<QToolBar*>("Playback buttons")->actions().size() == 6 && !w.findChild<QToolBar*>("Playback order")->isVisible());
        CHECK(w.layout()->findChild<ArtworkPanel*>()->kind() == "disc" && w.layout()->findChild<AlbumList*>()->findChild<QComboBox*>()->currentText() == "by genre" && !s.value("layout").toByteArray().contains("by genre"));
    }
    CHECK(w.findChild<QToolBar*>("Seekbar")->isVisible() && !w.findChild<QToolBar*>("Volume")->isVisible() && w.findChild<QToolBar*>("Seekbar")->x() < w.findChild<QToolBar*>("Playback buttons")->x());
    CHECK(columns::canUndo(s) && w.layout()->layout()["children"].toArray().size() == 3);
    columns::switchTo(s, true);
    w.adoptInterface();
    CHECK(sameLayout(w.layout()->layout(), other) && !columns::canUndo(s)); // each has its own
    columns::switchTo(s, false);
    columns::undoImport(s);
    w.adoptInterface();
    CHECK(sameLayout(w.layout()->layout(), before) && loadColumns(s)[0].width == 321 && w.findChild<QToolBar*>("Volume")->isVisible() && s.value("playlist_group") == "%genre%" && loadLook(s) == Look{} && !columns::canUndo(s));
}

int main(int argc, char** argv) {
    const std::string t = argc > 1 ? argv[1] : "";
    if (t == "reading") reading();
    else if (t == "refusing") refusing();
    else {
        QApplication app(argc, argv);
        QTemporaryDir dir;
        g_dir = &dir;
        if (t == "styling") styling();
        else if (t == "levels") levels();
        else if (t == "frames") frames();
        else if (t == "scripts") scripts();
        else if (t == "some") some();
        else if (t == "pinned") pinned();
        else if (t == "chained") chained();
        else if (t == "dressed") dressed();
        else if (t == "switching") switching();
        else if (t == "planning") planning();
        else if (t == "importing") importing();
        else if (t == "themes") themes();
        else if (t == "theme_import") themeImport(QApplication::arguments().mid(2));
        else return 2;
    }
}
