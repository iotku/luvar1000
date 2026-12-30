#include <cstring>
// Scripted panels: drawing, what scripts can reach, and the panel itself, without a screen.
#include "check.h"
#include "gjs_engine.h"
#include "ui/layout.h"
#include "ui/look.h"
#include "ui/main_window.h"
#include "ui/playlist_view.h"
#include "ui/script/panel.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <malloc.h>
#include <thread>

using namespace lv;
using namespace lv::ui;
using namespace lv::ui::script;

// LUVAR_PICTURES: a folder that gets pictures to look at
static void picture(const QImage& image, const char* name) {
    if (const QString folder = qEnvironmentVariable("LUVAR_PICTURES"); !folder.isEmpty()) CHECK(image.save(QDir(folder).filePath(name)));
}
static bool near(QRgb a, QRgb b, int by = 3) { return std::abs(qRed(a) - qRed(b)) <= by && std::abs(qGreen(a) - qGreen(b)) <= by && std::abs(qBlue(a) - qBlue(b)) <= by && std::abs(qAlpha(a) - qAlpha(b)) <= by; }

struct Canvas {
    QImage image;
    QPainter painter;
    Graphics g;
    explicit Canvas(int w = 100, int h = 100) : image(w, h, QImage::Format_ARGB32_Premultiplied), g(nullptr) {
        image.fill(Qt::white);
        painter.begin(&image);
        g = Graphics(&painter);
    }
    QRgb at(int x, int y) const { return image.pixel(x, y); }
    QRect inked() const { // where it is not white
        QRect r;
        for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) if (!near(at(x, y), 0xffffffff)) r |= QRect(x, y, 1, 1);
        return r;
    }
};
constexpr QRgb kRed = 0xffff0000, kBlue = 0xff0000ff, kWhite = 0xffffffff;

static void drawing() {
    // Colours as scripts have them: bit operations give negative numbers
    CHECK(colourOf(4294901760.0) == QColor(255, 0, 0) && colourOf(-65536) == QColor(255, 0, 0) && colourOf(0x8000ff00u).alpha() == 128 && argb(QColor(255, 0, 0)) == 4294901760.0);
    CHECK_THROWS(colourOf(NAN), Error);
    {
        Canvas c;
        c.g.fillSolidRect(10, 20, 30, 40, Qt::red);
        CHECK(c.inked() == QRect(10, 20, 30, 40) && c.at(10, 20) == kRed && c.at(39, 59) == kRed);
        c.g.fillSolidRect(10, 20, 30, 40, QColor(0, 0, 255, 128)); // mixed with what is there
        CHECK(near(c.at(20, 30), 0xff7f0080));
        c.g.fillSolidRect(50, 50, -5, 10, Qt::red);
        CHECK(c.at(47, 55) == kWhite);
    }
    { // from left to right, from top to bottom, and there and back
        Canvas c;
        c.g.fillGradRect(0, 0, 100, 50, 0, Qt::red, Qt::blue);
        CHECK(near(c.at(0, 10), kRed, 6) && near(c.at(99, 10), kBlue, 6) && near(c.at(50, 10), 0xff7f007f, 6) && c.at(30, 0) == c.at(30, 49));
        c.g.fillGradRect(0, 50, 100, 50, 90, Qt::red, Qt::blue);
        CHECK(near(c.at(10, 50), kRed, 8) && near(c.at(10, 99), kBlue, 8) && c.at(0, 70) == c.at(99, 70));
        c.g.fillGradRect(0, 0, 100, 100, 0, Qt::red, Qt::blue, 0.5);
        CHECK(near(c.at(0, 5), kRed, 8) && near(c.at(50, 5), kBlue, 8) && near(c.at(99, 5), kRed, 8));
        c.g.fillGradRect(0, 0, 100, 100, 0, Qt::red, Qt::blue, 0);
        CHECK(near(c.at(0, 5), kBlue, 6) && near(c.at(99, 5), kRed, 6));
    }
    {
        Canvas c;
        c.g.fillRoundRect(0, 0, 60, 60, 20, 20, Qt::red);
        CHECK(c.at(1, 1) == kWhite && c.at(30, 1) == kRed && c.at(30, 30) == kRed && c.inked() == QRect(0, 0, 60, 60));
        c.g.fillEllipse(60, 60, 40, 40, Qt::blue);
        CHECK(c.at(80, 80) == kBlue && c.at(61, 61) == kWhite);
    }
    { // lines, sharp with and without smoothing
        for (const int mode : {0, 4}) {
            Canvas c;
            c.g.setSmoothing(mode);
            c.g.drawRect(10, 10, 50, 30, 1, Qt::red);
            CHECK(c.at(10, 10) == kRed && c.at(60, 40) == kRed && c.at(30, 10) == kRed && c.at(30, 20) == kWhite && c.inked() == QRect(10, 10, 51, 31));
            c.g.drawLine(5, 70, 95, 70, 1, Qt::blue);
            CHECK(c.at(50, 70) == kBlue && c.at(50, 69) == kWhite && c.at(50, 71) == kWhite);
        }
        Canvas c;
        c.g.drawLine(0, 0, 90, 0, 0, Qt::red); // no line at all
        c.g.drawEllipse(10, 10, 40, 40, 2, Qt::red);
        c.g.drawRoundRect(60, 60, 30, 30, 5, 5, 2, Qt::blue);
        CHECK(c.at(30, 30) == kWhite && c.at(75, 75) == kWhite && c.at(75, 60) == kBlue && c.at(45, 0) == kWhite);
    }
    { // a star, whose middle is inside or not
        const QPolygonF star({{50, 5}, {80, 95}, {5, 40}, {95, 40}, {20, 95}});
        Canvas a, b;
        a.g.fillPolygon(Qt::red, 0, star);
        b.g.fillPolygon(Qt::red, 1, star);
        CHECK(a.at(50, 55) == kWhite && b.at(50, 55) == kRed && a.at(50, 20) == kRed);
        a.g.drawPolygon(Qt::blue, 1, star);
    }
    { // nobody draws once on_paint() is over
        Canvas c;
        c.g.end();
        CHECK_THROWS(c.g.fillSolidRect(0, 0, 1, 1, Qt::red), Error);
        CHECK_THROWS(c.g.setSmoothing(1), Error);
    }
}

static void text() {
    const Font font("Sans", 20, 0), bold("Sans", 20, Font::Bold | Font::Italic);
    CHECK(font.size() == 20 && font.name() == "Sans" && font.height() > 20 && font.style() == 0 && bold.style() == 3);
    CHECK_THROWS(Font("Sans", 0, 0), Error);
    CHECK_THROWS(Font("Sans", NAN, 0), Error);
    const double w = Graphics::textWidth("Hello", font);
    CHECK(w > 20 && w < 100 && w == std::floor(w) && Graphics::textWidth("Hello", font, true) <= w && Graphics::textHeight(font) == font.height());
    using G = Graphics;
    const auto inked = [&](const char* s, uint32_t flags, const QRectF& in = {0, 0, 200, 100}) { Canvas c(200, 100); c.g.drawText(s, font, Qt::black, in, flags | G::NoPrefix); return c.inked(); };
    const QRect plain = inked("Hello", 0), middle = inked("Hello", G::Center | G::VCenter | G::SingleLine), end = inked("Hello", G::Right | G::Bottom | G::SingleLine);
    CHECK(plain.left() < 6 && plain.top() < 12 && std::abs(middle.center().x() - 100) < 4 && std::abs(middle.center().y() - 50) < 8 && end.right() > 193 && end.bottom() > 85);
    CHECK(inked("Hello", G::VCenter).top() == plain.top()); // only a single line is centred
    // Lines
    const char* words = "one two three four five six seven eight";
    CHECK(inked(words, G::WordBreak).height() > 2 * font.height() - 10 && inked(words, 0).height() < 30 && inked("a\nb", 0).height() > font.height() && inked("a\nb", G::SingleLine).height() < 25);
    // Too long: cut off, or with dots
    const QRect cut = inked(words, G::SingleLine, {0, 0, 80, 30}), dots = inked(words, G::SingleLine | G::EndEllipsis, {0, 0, 80, 30}), all = inked(words, G::SingleLine | G::TextNoClip, {0, 0, 80, 30});
    CHECK(cut.right() <= 79 && dots.right() <= 79 && all.right() > 150);
    CHECK(inked(words, G::WordBreak | G::EndEllipsis, {0, 0, 80, 60}).bottom() < 60);
    { // & marks a key, unless told otherwise; && is one &
        const auto draw = [&](const char* s, uint32_t flags) { Canvas c(200, 40); c.g.drawText(s, font, Qt::black, {0, 0, 200, 40}, flags); return c.image; };
        CHECK(draw("&File", G::HidePrefix) == draw("File", G::NoPrefix) && draw("&File", 0) != draw("File", G::NoPrefix) && draw("R&&B", 0) == draw("R&B", G::NoPrefix) && draw("R&&B", G::NoPrefix) != draw("R&B", G::NoPrefix));
        CHECK(draw("A&", 0) == draw("A", G::NoPrefix));
    }
    { // of GDI+: alignment is a number of its own
        const auto at = [&](uint32_t flags) { Canvas c(200, 100); c.g.drawString("Hello", font, Qt::black, {0, 0, 200, 100}, flags); return c.inked(); };
        CHECK(at(0).left() < 6 && std::abs(at(0x11000000).center().x() - 100) < 4 && std::abs(at(0x11000000).center().y() - 50) < 8 && at(0x20000000).right() > 193 && at(0x02000000).bottom() > 85);
        const auto m = G::measureString("Hello", font, {10, 10, 200, 100}, 0x11000000);
        CHECK(m.lines == 1 && m.characters == 5 && std::abs(m.width - w) < 2 && std::abs(m.x - (10 + (200 - m.width) / 2)) < 0.01 && std::abs(m.y - (10 + (100 - m.height) / 2)) < 0.01);
        const auto few = G::measureString(words, font, {0, 0, 80, double(font.height() * 2)}, 0);
        CHECK(few.lines == 2 && few.characters > 3 && few.characters < 25);
        CHECK(G::measureString(words, font, {0, 0, 0, 0}, 0).lines == 1); // as wide as it has to be
    }
    const auto lines = G::wrap(words, font, 100);
    CHECK(lines.size() > 3 && lines[0].text.startsWith("one"));
    QStringList joined;
    for (auto& l : lines) { CHECK(l.width <= 101); joined.append(l.text); }
    CHECK(joined.join(' ') == words && G::wrap("a\n\nb", font, 100).size() == 3 && G::wrap("", font, 100).size() == 1);
    Canvas c(420, 200);
    c.g.fillGradRect(0, 0, 420, 200, 90, QColor("#203040"), QColor("#0a1016"));
    c.g.setSmoothing(4);
    c.g.fillRoundRect(10, 10, 180, 60, 12, 12, QColor("#3a5f8a"));
    c.g.drawRoundRect(10, 10, 180, 60, 12, 12, 1, Qt::white);
    c.g.drawText("&Centred", font, Qt::white, {10, 10, 180, 60}, G::Center | G::VCenter | G::SingleLine);
    c.g.drawString("DrawString, wrapped and in the middle", bold, Qt::yellow, {200, 10, 200, 80}, 0x11000000);
    c.g.drawText(words, font, Qt::white, {10, 90, 150, 60}, G::WordBreak | G::EndEllipsis);
    c.g.drawEllipse(200, 100, 80, 80, 3, Qt::red);
    c.g.fillEllipse(300, 100, 80, 80, QColor(0, 200, 100, 128));
    picture(c.image, "script_drawing.png");
}

static void pictures() {
    const auto memory = std::make_shared<PictureMemory>();
    {
        auto b = std::make_shared<Bitmap>(40, 20, memory);
        CHECK(memory->used == 40 * 20 * 4 && b->image().pixel(0, 0) == 0);
        auto g = b->graphics();
        CHECK_THROWS(b->graphics(), Error);
        g->fillSolidRect(0, 0, 20, 20, Qt::red);
        g->fillSolidRect(20, 0, 20, 20, Qt::blue);
        CHECK_THROWS(b->blur(4), Error);
        b->release(*g);
        CHECK_THROWS(g->fillSolidRect(0, 0, 1, 1, Qt::red), Error);
        const auto left = [](const Bitmap& b) { return b.image().pixel(0, 0); };
        CHECK(left(*b) == kRed && left(*b->clone(20, 0, 10, 10)) == kBlue && b->clone(30, 0, 20, 20)->image().pixel(15, 5) == 0);
        CHECK(b->resized(80, 40, 5)->image().pixel(79, 39) == kBlue && std::abs(qAlpha(left(*b->faded(128))) - 128) < 2 && left(*b->inverted()) == 0xff00ffff);
        const auto c = b->clone(0, 0, 40, 20);
        c->rotateFlip(4);
        CHECK(left(*c) == kBlue && c->width() == 40);
        c->rotateFlip(1); // to the right: what was at the left is on top
        CHECK(c->width() == 20 && c->height() == 40 && left(*c) == kBlue && c->image().pixel(0, 39) == kRed);
        CHECK_THROWS(c->rotateFlip(8), Error);
        const auto shades = b->colours(5);
        CHECK(shades.size() == 2 && std::abs(shades[0].part - 0.5) < 0.01 && b->colours(1).size() == 1);
        b->blur(8);
        CHECK(near(b->image().pixel(0, 10), kRed, 8) && qRed(b->image().pixel(20, 10)) > 90 && qRed(b->image().pixel(20, 10)) < 160 && qAlpha(b->image().pixel(20, 10)) == 255);
        CHECK_THROWS(b->blur(1), Error);

        // Black of the mask keeps
        Bitmap m(40, 20, memory);
        auto on = m.graphics();
        on->fillSolidRect(0, 0, 40, 20, Qt::white);
        on->fillSolidRect(0, 0, 10, 20, Qt::black);
        m.release(*on);
        c->rotateFlip(3);
        c->mask(m);
        CHECK(qAlpha(c->image().pixel(5, 5)) == 255 && qAlpha(c->image().pixel(30, 5)) == 0);
        CHECK_THROWS(c->mask(Bitmap(3, 3, memory)), Error);
        auto dangling = Bitmap(5, 5, memory).graphics(); // its picture is gone
        CHECK_THROWS(dangling->fillSolidRect(0, 0, 1, 1, Qt::red), Error);
    }
    CHECK(memory->used == 0);
    CHECK_THROWS(Bitmap(0, 5, memory), Error);
    CHECK_THROWS(Bitmap(100000, 5, memory), Error);
    CHECK_THROWS(Bitmap(QImage(), memory), Error);
    { // no more than so much for one panel
        std::vector<std::shared_ptr<Bitmap>> many;
        bool stopped = false;
        for (int i = 0; i < 200 && !stopped; ++i)
            try { many.push_back(std::make_shared<Bitmap>(2000, 1000, memory)); } catch (const Error&) { stopped = true; }
        CHECK(stopped && many.size() == 67 && memory->used == 67 * 8000000ll);
    }
    CHECK(memory->used == 0);
    { // drawn at other sizes, turned and faded
        QImage checks(400, 400, QImage::Format_RGB32);
        for (int y = 0; y < 400; ++y) for (int x = 0; x < 400; ++x) checks.setPixel(x, y, (x + y) % 2 ? 0xff000000 : 0xffffffff);
        Bitmap b(checks, memory);
        Canvas c;
        c.g.drawImage(b, {0, 0, 50, 50}, {0, 0, 400, 400});
        for (int i = 5; i < 45; ++i) CHECK(near(c.at(i, 7), 0xff808080, 12)); // no patterns
        Bitmap two(20, 10, memory);
        auto g = two.graphics();
        g->fillSolidRect(0, 0, 20, 10, Qt::red);
        two.release(*g);
        Canvas d;
        d.g.drawImage(two, {40, 45, 20, 10}, {0, 0, 20, 10}, 90, 128);
        CHECK(d.at(50, 42) != kWhite && d.at(42, 50) == kWhite && near(d.at(50, 50), 0xffff7f7f));
        d.g.drawImage(two, {0, 0, 20, 10}, {0, 0, 0, 0});
        CHECK(d.at(5, 5) == kWhite);
        d.g.drawImage(RawBitmap(two, memory).bitmap, {0, 0, 20, 10}, {0, 0, 20, 10});
        CHECK(d.at(5, 5) == kRed);
    }
}

// The rest, with a player

static QTemporaryDir* g_dir;
static QString path(const QString& name) { return g_dir->path() + "/" + name; }
template <class F> static bool until(F done, int milliseconds = 20000) {
    QElapsedTimer t;
    for (t.start(); t.elapsed() < milliseconds; QThread::msleep(2)) {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (done()) return true;
    }
    return false;
}
static QString wav(const QString& name, double seconds) {
    const uint32_t rate = 8000, bytes = uint32_t(seconds * rate) * 2;
    QByteArray b;
    const auto number = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i))); };
    b.append("RIFF"); number(36 + bytes, 4); b.append("WAVEfmt "); number(16, 4); number(1, 2); number(1, 2);
    number(rate, 4); number(rate * 2, 4); number(2, 2); number(16, 2); b.append("data"); number(bytes, 4);
    b.append(QByteArray(bytes, 1));
    CHECK(QDir().mkpath(path("music")));
    QFile f(path("music/" + name));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
    return f.fileName();
}
static std::unique_ptr<Controller> open() {
    auto* s = new QSettings(path("settings.ini"), QSettings::IniFormat);
    s->setValue("device", "null");
    return std::make_unique<Controller>(std8(path("library.db")), std8(path("playlists.db")), s);
}
static void put(const QString& file, const QByteArray& text) {
    CHECK(QDir().mkpath(QFileInfo(file).path()));
    QFile f(file);
    CHECK(f.open(QIODevice::WriteOnly) && f.write(text) == text.size());
}
static std::shared_ptr<Host> hostOf(Controller* c, QWidget* panel, Rights rights = {}, const char* name = "test") {
    CHECK(QDir().mkpath(scriptsFolder() + "/" + name));
    return std::make_shared<Host>(Host::Setup{c, panel, name, scriptsFolder() + "/" + name, {}, rights});
}
static QString refusal(const std::function<void()>& what) { try { what(); } catch (const Error& e) { return e.text(); } return {}; }
using M = Engine::Member;

static void files() {
    const QString root = path("one");
    put(root + "/main.js", "script");
    put(root + "/Images/Cover.txt", "\xef\xbb\xbf" "c\xc3\xa4");
    put(path("secret.txt"), "secret");
    put(path("one more/x.txt"), "x");
    CHECK(QFile::link(path("secret.txt"), root + "/link.txt") && QFile::link(g_dir->path(), root + "/up"));
    const Files f(root);
    CHECK(f.read("main.js") == "script" && f.read(".\\main.js") == "script" && f.read("./images/../MAIN.JS") == "script" && Files::text(f.read("images\\cover.TXT")).endsWith("c\u00e4"));
    for (auto* bad : {"../secret.txt", "..\\secret.txt", "images/../../secret.txt", "link.txt", "up/secret.txt", "/etc/passwd", "C:\\Windows\\win.ini", "~/x", "../one more/x.txt", "up/../secret.txt"}) {
        CHECK(refusal([&] { f.read(bad); }).contains("refused"));
        CHECK(!f.exists(bad) && !f.isFile(bad));
        CHECK(!refusal([&] { f.write(bad, "x"); }).isEmpty());
    }
    CHECK(!refusal([&] { f.write("main.js", "x"); }).isEmpty() && !refusal([&] { f.write("new.txt", "x"); }).isEmpty() && !refusal([&] { f.write("data", "x"); }).isEmpty() && f.read("main.js") == "script");
    f.write("data\\a.txt", "one");
    CHECK(f.read(".\\data\\a.txt") == "one" && f.exists("DATA/A.TXT") && !refusal([&] { f.write("data/no/a.txt", "x"); }).isEmpty());
    f.makeFolder("data/deep");
    f.write("data/deep/b.txt", "two");
    CHECK(f.isFolder("data/deep") && !refusal([&] { f.remove("data/deep"); }).isEmpty() && f.matching("data\\*.txt") == QStringList{".\\data\\a.txt"});
    CHECK(QFile::link(g_dir->path(), root + "/data/out") && refusal([&] { f.write("data/out/x.txt", "x"); }).contains("refused"));
    f.remove("data/a.txt");
    CHECK(!f.exists("data/a.txt") && !refusal([&] { f.remove("main.js"); }).isEmpty());
    const QByteArray large(60 << 20, 'x');
    f.write("data/1", large);
    f.write("data/1", large); // instead of itself
    CHECK(refusal([&] { f.write("data/2", large); }).contains("100 MB"));
    CHECK(Files::codepageOf("a\xe4") == 1252 && Files::text("a\xe4") == "a\u00e4" && Files::codepageOf("a\xc3\xa4") == 65001 && Files::text(QByteArray("\xff\xfe" "a\0", 4)).endsWith("a"));
}

static void clocks() {
    using namespace std::chrono_literals;
    Clock c;
    CHECK(!c.over());
    {
        Clock::Turn t(c, 40ms);
        CHECK(!c.over() && c.left() <= 40ms);
        {
            Clock::Pause p(c); // a menu is open
            std::this_thread::sleep_for(60ms);
            CHECK(!c.over());
            { Clock::Turn inner(c, 10ms); CHECK(!c.over()); std::this_thread::sleep_for(15ms); CHECK(c.over()); } // which draws meanwhile
            CHECK(!c.over());
        }
        CHECK(!c.over());
        std::this_thread::sleep_for(45ms);
        CHECK(c.over());
    }
    CHECK(!c.over() && !c.busy());
    c.end();
    CHECK(c.over());
    // Short turns without a rest
    Clock d;
    const auto from = std::chrono::steady_clock::now();
    while (!d.busy() && std::chrono::steady_clock::now() - from < 15s) { Clock::Turn t(d, 1s); std::this_thread::sleep_for(20ms); }
    CHECK(d.busy() && std::chrono::steady_clock::now() - from < 12s);
}

// Everything that scripts reach, called as an engine would, without one
static void objects() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    QWidget panel;
    panel.resize(300, 200);
    const auto h = hostOf(c.get(), &panel);
    const auto call = [&](const char* owner, const char* name, const List& args = {}, const Value& self = {}) { return h->use(M::Method, owner, name, args, self.object<HostObject>()); };
    const auto get = [&](const char* owner, const char* name, const Value& self = {}) { return h->use(M::Get, owner, name, {}, self.object<HostObject>()); };
    const auto set = [&](const char* owner, const char* name, const Value& to, const Value& self = {}) { h->use(M::Set, owner, name, {to}, self.object<HostObject>()); };
    const auto number = [](const Value& v) { CHECK(v.get<double>()); return *v.get<double>(); };
    const auto text = [](const Value& v) { return toText(v); };

    // No name twice, and no getter without what it belongs to
    std::set<std::tuple<int, QByteArray, QByteArray>> names;
    for (auto& m : h->members()) CHECK(names.insert({int(m.type), m.owner, m.name}).second);
    CHECK(names.size() > 300);

    // Pictures and fonts
    const Value image = call("gdi", "CreateImage", {40, 30}), font = call("gdi", "Font", {"Sans", 16, 1});
    CHECK(number(get("GdiBitmap", "Width", image)) == 40 && number(get("GdiFont", "Size", font)) == 16 && number(get("GdiFont", "Style", font)) == 1);
    const Value gr = call("GdiBitmap", "GetGraphics", {}, image);
    call("GdiGraphics", "FillSolidRect", {0, 0, 40, 30, 4294901760.0}, gr);
    call("GdiGraphics", "DrawPolygon", {4278190335.0, 1, List{List{0, 0}, List{10, 0}, List{5, 9}}}, gr);
    CHECK(number(call("GdiGraphics", "CalcTextWidth", {"abc", font}, gr)) > 10 && call("GdiGraphics", "EstimateLineWrap", {"a b", font, 1000}, gr).get<List>()->size() == 2);
    CHECK(refusal([&] { call("GdiGraphics", "FillPolygon", {0, 0, List{1, 2}}, gr); }).contains("pairs"));
    CHECK(refusal([&] { call("GdiGraphics", "GdiDrawText", {"abc", nullptr, 0, 0, 0, 10, 10}, gr); }).contains("argument 2 has to be a GdiFont, but is null"));
    CHECK(refusal([&] { call("GdiGraphics", "FillSolidRect", {0, 0, 40, 30}, gr); }).contains("argument 5 has to be a number, but is missing"));
    call("GdiBitmap", "ReleaseGraphics", {gr}, image);
    CHECK(text(call("GdiBitmap", "GetColourSchemeJSON", {1}, image)).contains("\"col\":42949"));
    call("GdiBitmap", "SaveAs", {".\\data\\red.png"}, image);
    CHECK(QImage(scriptsFolder() + "/test/data/red.png").size() == QSize(40, 30) && number(get("GdiBitmap", "Height", call("gdi", "Image", {"data\\red.png"}))) == 30);
    CHECK(refusal([&] { call("GdiBitmap", "SaveAs", {"red.png"}, image); }).contains("\"data\"") && refusal([&] { call("gdi", "Image", {"/etc/passwd"}); }).contains("refused") && call("gdi", "Image", {"no.png"}).get<Value::Null>());

    // window
    CHECK(number(get("window", "Width")) == 300 && number(get("window", "InstanceType")) == 1 && number(call("window", "GetColourDUI", {1})) == argb(lookColour("background")) && call("window", "GetFontDUI", {3}).object<script::Font>() && call("window", "GetFontDUI", {9}).get<Value::Null>());
    int saved = 0;
    QObject::connect(h.get(), &Host::propertiesChanged, [&] { ++saved; });
    CHECK(number(call("window", "GetProperty", {" size ", 5})) == 5 && number(call("window", "GetProperty", {"size", 9})) == 5 && call("window", "GetProperty", {"none"}).missing() && saved == 1);
    call("window", "SetProperty", {"name", "x"});
    call("window", "SetProperty", {"name", "x"});
    CHECK(saved == 2 && h->properties() == (QJsonObject{{"size", 5}, {"name", "x"}}));
    call("window", "SetProperty", {"name"});
    CHECK(h->properties().size() == 1 && refusal([&] { call("window", "SetProperty", {"o", List{}}); }).contains("property"));
    call("window", "DefineScript", {"My script", Map{{"author", "me"}}});
    CHECK(text(get("window", "Name")) == "My script" && !refusal([&] { call("window", "DefineScript", {"Again"}); }).isEmpty());
    set("window", "MinHeight", 50);
    CHECK(panel.minimumHeight() == 50 && number(get("window", "MinHeight")) == 50);
    const Value tip = get("window", "Tooltip");
    set("FbTooltip", "Text", "Hello", tip);
    call("FbTooltip", "Activate", {}, tip);
    CHECK(text(get("FbTooltip", "Text", tip)) == "Hello");
    call("console", "log", {"a", 1, true, nullptr, List{1, 2.5}});
    CHECK(c->console().back().endsWith("test: a 1 true null 1,2.5"));
    for (int i = 0; i < 300; ++i) call("console", "log", {"much"});
    CHECK(c->console().filter("much").size() <= 100);

    // A menu, whose entry is chosen
    panel.show();
    const Value menu = call("window", "CreatePopupMenu"), sub = call("window", "CreatePopupMenu");
    call("MenuObject", "AppendMenuItem", {0, 1, "One"}, menu);
    call("MenuObject", "AppendMenuSeparator", {}, menu);
    call("MenuObject", "AppendTo", {menu, 0x10, "More"}, sub);
    call("MenuObject", "AppendMenuItem", {1, 7, "Seven"}, sub); // after it was put there
    call("MenuObject", "CheckMenuItem", {1, true}, menu);
    CHECK(refusal([&] { call("MenuObject", "AppendTo", {sub, 0, "x"}, menu); }).contains("inside itself"));
    QTimer::singleShot(100, [&] {
        auto* m = panel.findChild<QMenu*>();
        CHECK(m && m->isVisible() && m->actions().size() == 3 && m->actions()[0]->isChecked() && m->actions()[2]->menu()->actions().size() == 1 && !m->actions()[2]->menu()->actions()[0]->isEnabled());
        m->setActiveAction(m->actions()[0]);
        QKeyEvent e(QEvent::KeyPress, Qt::Key_Return, {});
        QApplication::sendEvent(m, &e);
    });
    CHECK(number(call("MenuObject", "TrackPopupMenu", {5, 5}, menu)) == 1);
    QTimer::singleShot(100, [&] { QApplication::activePopupWidget()->close(); });
    CHECK(number(call("MenuObject", "TrackPopupMenu", {5, 5}, menu)) == 0);

    // The main menu
    const auto inWindow = hostOf(c.get(), w.centralWidget());
    const auto main = [&](const char* path) { return *inWindow->use(M::Method, "fb", "RunMainMenuCommand", {path}).get<bool>(); };
    CHECK(!main("View/No such thing") && !main("View/Layout") && main("playback/stop after current") && until([&] { return c->stopAfter(); }));
    CHECK(*inWindow->use(M::Method, "fb", "IsMainMenuCommandChecked", {"Playback/Stop after current"}).get<bool>() && *get("fb", "StopAfterCurrent").get<bool>());
    c->setStopAfter(false);

    // Tracks
    const QString a = wav("a.wav", 30), b = wav("b.wav", 40);
    c->addFiles({a, b}, c->active(), 0);
    CHECK(until([&] { return c->lists().find(c->active())->items.size() == 2 && !c->unread(); }));
    const Value list = call("plman", "GetPlaylistItems", {0});
    CHECK(number(get("FbMetadbHandleList", "Count", list)) == 2 && number(call("FbMetadbHandleList", "CalcTotalDuration", {}, list)) == 70);
    const Value first = call("FbMetadbHandleList", "__at", {0}, list), second = call("FbMetadbHandleList", "__at", {1}, list);
    CHECK(text(get("FbMetadbHandle", "Path", first)) == a && number(get("FbMetadbHandle", "Length", second)) == 40 && call("FbMetadbHandleList", "__at", {2}, list).get<std::monostate>() && call("FbMetadbHandleList", "__at", {-1}, list).get<std::monostate>());
    CHECK(*call("FbMetadbHandle", "Compare", {call("FbMetadbHandleList", "__at", {0}, call("plman", "GetPlaylistItems", {0}))}, first).get<bool>() && !*call("FbMetadbHandle", "Compare", {second}, first).get<bool>());
    CHECK(number(call("FbMetadbHandleList", "Find", {second}, list)) == 1);
    const Value one = call("__host", "handleList", {second});
    call("FbMetadbHandleList", "MakeIntersection", {list}, one);
    CHECK(number(get("FbMetadbHandleList", "Count", one)) == 1);
    call("FbMetadbHandleList", "MakeDifference", {list}, one);
    CHECK(number(get("FbMetadbHandleList", "Count", one)) == 0 && !refusal([&] { call("FbMetadbHandleList", "Insert", {3, first}, one); }).isEmpty());
    const Value format = call("fb", "TitleFormat", {"%filename% [%isplaying%]"});
    CHECK(text(call("FbTitleFormat", "EvalWithMetadb", {first}, format)) == "a " && text(call("FbTitleFormat", "EvalWithMetadbs", {list}, format)) == "a ,b ");
    call("FbMetadbHandleList", "OrderByFormat", {format, -1}, list);
    CHECK(call("FbMetadbHandleList", "__at", {0}, list).object<Handle>() == second.object<Handle>());
    CHECK(number(get("FbMetadbHandleList", "Count", call("fb", "GetQueryItems", {list, "%length_seconds% GREATER 35"}))) == 1 && !refusal([&] { call("fb", "GetQueryItems", {list, "a AND"}); }).isEmpty());
    const Value info = call("FbMetadbHandle", "GetFileInfo", {}, first);
    const double rate = number(call("FbFileInfo", "InfoFind", {"SAMPLERATE"}, info));
    CHECK(rate >= 0 && text(call("FbFileInfo", "InfoValue", {rate}, info)) == "8000" && number(call("FbFileInfo", "MetaFind", {"none"}, info)) == -1);
    call("FbMetadbHandle", "SetRating", {4}, first);
    CHECK(core::statistics().get(*first.object<Handle>()->track).rating == 4);
    CHECK(refusal([&] { call("FbMetadbHandleList", "UpdateFileInfoFromJSON", {"{}"}, list); }).contains("not supported"));

    // What would change files only runs if the user chose it
    CHECK(refusal([&] { call("fb", "RunContextCommandWithMetadb", {"File Operations/Move to...", first}); }).contains("the user has to choose"));
    CHECK(*call("fb", "RunContextCommandWithMetadb", {"Add to playback queue", first}).get<bool>() && until([&] { return c->lists().queue().size() == 1; }));
    c->lists().clearQueue();
    const Value manager = call("fb", "CreateContextMenuManager"), tracks = call("window", "CreatePopupMenu");
    call("ContextMenuManager", "InitContext", {list}, manager);
    call("ContextMenuManager", "BuildMenu", {tracks, 1, -1}, manager);
    int refused = 0, id = -1;
    for (int i = 0; i < 60; ++i) if (const QString why = refusal([&] { auto* m = manager.object<HostObject>(); if (i > 3) h->use(M::Method, "ContextMenuManager", "ExecuteByID", {i}, m); }); why.contains("the user has to choose")) { ++refused; id = i; break; }
    CHECK(refused == 1 && id > 0);

    // Files, by the old ways of Windows
    CHECK(refusal([&] { call("__host", "activeX", {"SomeThing.Else"}); }).contains("not available"));
    const Value fs = call("__host", "activeX", {"Scripting.FileSystemObject"});
    const Value out = call("FileSystemObject", "CreateTextFile", {".\\data\\t.txt", true}, fs);
    call("TextStream", "WriteLine", {"first"}, out);
    call("TextStream", "Write", {"second"}, out);
    call("TextStream", "Close", {}, out);
    CHECK(!refusal([&] { call("TextStream", "Write", {"x"}, out); }).isEmpty() && *call("FileSystemObject", "FileExists", {"data/t.txt"}, fs).get<bool>() && !*call("FileSystemObject", "FileExists", {"/etc/passwd"}, fs).get<bool>());
    const Value in = call("FileSystemObject", "OpenTextFile", {"data/t.txt", 1}, fs);
    CHECK(text(call("TextStream", "ReadLine", {}, in)) == "first" && !*get("TextStream", "AtEndOfStream", in).get<bool>() && text(call("TextStream", "ReadAll", {}, in)) == "second" && *get("TextStream", "AtEndOfStream", in).get<bool>());
    CHECK(refusal([&] { call("FileSystemObject", "OpenTextFile", {"/etc/passwd", 1}, fs); }).contains("refused") && refusal([&] { call("FileSystemObject", "CreateTextFile", {"main.js"}, fs); }).contains("data"));
    CHECK(get("File", "Files", call("FileSystemObject", "GetFolder", {".\\data\\"}, fs)).get<List>()->size() == 2 && text(call("FileSystemObject", "GetBaseName", {"a\\b.c.txt"}, fs)) == "b.c" && text(call("FileSystemObject", "BuildPath", {"a", "b"}, fs)) == "a\\b");
    call("utils", "WriteTextFile", {".\\data\\w.txt", "\u00e4"});
    CHECK(text(call("utils", "ReadTextFile", {"data\\w.txt"})) == "\u00e4" && number(call("utils", "GetFileSize", {"data\\w.txt"})) == 5);
    call("utils", "WriteINI", {"data/x.ini", "One", "key", "a=b"});
    call("utils", "WriteINI", {"data/x.ini", "Two", "key", "2"});
    call("utils", "WriteINI", {"data/x.ini", "one", "other", "3"});
    call("utils", "WriteINI", {"data/x.ini", "One", "KEY", "4"});
    CHECK(text(call("utils", "ReadINI", {"data/x.ini", "one", "key"})) == "4" && text(call("utils", "ReadINI", {"data/x.ini", "Two", "key"})) == "2" && text(call("utils", "ReadINI", {"data/x.ini", "One", "other"})) == "3" && text(call("utils", "ReadINI", {"data/x.ini", "Two", "other", "none"})) == "none");
    CHECK(text(call("utils", "SplitFilePath", {"C:\\a\\b.c.mp3"})) == "C:\\a\\,b.c,.mp3" && *call("utils", "PathWildcardMatch", {"*.MP3", "x.mp3"}).get<bool>() && !*call("utils", "PathWildcardMatch", {"a?", "abc"}).get<bool>());
    CHECK(text(call("utils", "FormatDuration", {187})) == "3:07" && text(call("utils", "FormatDuration", {3723})) == "1:02:03" && text(call("utils", "FormatDuration", {8 * 86400 + 62})) == "1wk 1d 1:02" && text(call("utils", "FormatFileSize", {1536})) == "1.5 KB");
    CHECK(call("utils", "GetAlbumArtV2", {first}).get<Value::Null>() && *call("utils", "CheckComponent", {"foo_spider_monkey_panel"}).get<bool>() && !*call("utils", "CheckComponent", {"foo_none"}).get<bool>());

    // Programs and the network only with leave, and never quietly
    const Value shell = call("__host", "activeX", {"WScript.Shell"});
    CHECK(refusal([&] { call("WScriptShell", "Run", {"touch " + path("ran")}, shell); }).contains("may not start programs") && refusal([&] { call("WScriptShell", "Run", {"https://example.org/"}, shell); }).contains("network"));
    CHECK(refusal([&] { call("__host", "activeX", {"Microsoft.XMLHTTP"}); }).contains("network") && refusal([&] { call("plman", "AddLocations", {0, List{"http://example.org/x.mp3"}}); }).contains("network") && refusal([&] { call("plman", "AddLocations", {0, List{path("secret")}}); }).contains("refused"));
    const auto trusted = hostOf(c.get(), &panel, {true, true});
    trusted->use(M::Method, "WScriptShell", "Run", {"touch " + path("ran")}, trusted->use(M::Method, "__host", "activeX", {"WScript.Shell"}).object<HostObject>());
    CHECK(until([&] { return QFileInfo::exists(path("ran")); }) && !refusal([&] { trusted->use(M::Method, "gdi", "Image", {"/etc/passwd"}); }).isEmpty());
    { // One that is given up, or asks for something else, is not kept
        std::weak_ptr<HostObject> gone;
        {
            const Value r = trusted->use(M::Method, "__host", "activeX", {"Microsoft.XMLHTTP"});
            const auto o = r.object<HostObject>();
            gone = *r.get<Object>();
            for (int i = 0; i < 2; ++i) {
                trusted->use(M::Method, "XMLHttpRequest", "open", {"GET", "http://127.0.0.1:1/", true}, o);
                trusted->use(M::Method, "XMLHttpRequest", "send", {}, o);
            }
            trusted->use(M::Method, "XMLHttpRequest", "abort", {}, o);
        }
        CHECK(gone.expired());
    }
    const Value request = trusted->use(M::Method, "__host", "activeX", {"Microsoft.XMLHTTP"});
    CHECK(refusal([&] { trusted->use(M::Method, "XMLHttpRequest", "open", {"GET", "https://example.org", false}, request.object<HostObject>()); }).contains("freeze") && refusal([&] { trusted->use(M::Method, "XMLHttpRequest", "open", {"GET", "file:///etc/passwd", true}, request.object<HostObject>()); }).contains("only http"));
}

static void playlists() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    const auto h = hostOf(c.get(), w.centralWidget());
    const auto call = [&](const char* name, const List& args = {}) { return h->use(M::Method, "plman", name, args); };
    const auto get = [&](const char* name) { return *h->use(M::Get, "plman", name).get<double>(); };
    const auto number = [](const Value& v) { CHECK(v.get<double>()); return *v.get<double>(); };
    const auto yes = [](const Value& v) { CHECK(v.get<bool>()); return *v.get<bool>(); };
    QStringList files;
    for (auto* n : {"a.wav", "b.wav", "c.wav", "d.wav", "e.wav"}) files.append(wav(n, 20));
    c->addFiles(files, c->active(), 0);
    const auto names = [&](size_t list = 0) { QString s; for (auto& i : c->lists().all()[list].items) s += QFileInfo(qt(i.track->path)).baseName(); return s; };
    CHECK(until([&] { return names() == "abcde" && !c->unread(); }));
    CHECK(get("PlaylistCount") == 1 && get("ActivePlaylist") == 0 && get("PlayingPlaylist") == -1 && number(call("PlaylistItemCount", {0})) == 5 && !refusal([&] { call("PlaylistItemCount", {1}); }).isEmpty());
    // Selection
    call("SetPlaylistSelection", {0, List{1, 2}, true});
    CHECK(yes(call("IsPlaylistItemSelected", {0, 1})) && !yes(call("IsPlaylistItemSelected", {0, 0})) && call("GetPlaylistSelectedItems", {0}).object<HandleList>()->items.size() == 2);
    CHECK(yes(call("MovePlaylistSelection", {0, 2})) && names() == "adebc" && !yes(call("MovePlaylistSelection", {0, 1})));
    call("Undo", {0});
    call("Undo", {0});
    CHECK(names() == "abcde");
    call("ClearPlaylistSelection", {0});
    call("SetPlaylistSelection", {0, List{4, 1, 0, 1, 99, -1, NAN}, true}); // in any order, and only what there is
    call("SetPlaylistSelection", {0, List{1}, false});
    CHECK(yes(call("IsPlaylistItemSelected", {0, 0})) && yes(call("IsPlaylistItemSelected", {0, 4})) && call("GetPlaylistSelectedItems", {0}).object<HandleList>()->items.size() == 2);
    call("ClearPlaylistSelection", {0});
    call("SetPlaylistSelectionSingle", {0, 3, true});
    CHECK(w.playlist()->selection() == std::vector<size_t>{3} && !yes(call("MovePlaylistSelection", {0, -4})) && yes(call("MovePlaylistSelection", {0, -3})) && names() == "dabce");
    call("SetPlaylistFocusItem", {0, 4});
    CHECK(number(call("GetPlaylistFocusItemIndex", {0})) == 4 && h->use(M::Method, "fb", "GetFocusItem").object<Handle>()->track->path == std8(files[4]));
    call("ClearPlaylistSelection", {0});
    call("SetPlaylistSelection", {0, List{0, 1}, true});
    call("RemovePlaylistSelection", {0, true});
    CHECK(names() == "da");
    CHECK(yes(call("SortByFormat", {0, "%filename%"})) && names() == "ad" && yes(call("SortByFormatV2", {0, "%filename%", -1})) && names() == "da");
    // Other lists
    CHECK(number(call("CreatePlaylist", {0, "New"})) == 0 && get("PlaylistCount") == 2 && get("ActivePlaylist") == 1 && number(call("FindPlaylist", {"new"})) == 0 && number(call("FindPlaylist", {"none"})) == -1);
    const Value items = call("GetPlaylistItems", {1});
    call("InsertPlaylistItems", {0, 0, items});
    call("InsertPlaylistItems", {0, 1, items});
    CHECK(names(0) == "ddaa" && refusal([&] { call("SetPlaylistSelection", {0, List{0}, true}); }).contains("active playlist") && number(call("GetPlaylistFocusItemIndex", {0})) == -1);
    const Value twice = h->use(M::Method, "__host", "handleList", {call("GetPlaylistItems", {0})});
    call("ClearPlaylist", {0});
    call("InsertPlaylistItemsFilter", {0, 0, twice});
    CHECK(names(0) == "da" && number(call("DuplicatePlaylist", {0, ""})) == 1 && names(1) == "da" && c->lists().all()[1].name == "New");
    h->use(M::Set, "plman", "ActivePlaylist", {0});
    CHECK(get("ActivePlaylist") == 0 && yes(call("RemovePlaylistSwitch", {0})) && get("PlaylistCount") == 2 && get("ActivePlaylist") == 0 && !yes(call("RemovePlaylist", {5})));
    CHECK(yes(call("RenamePlaylist", {0, "Zebra"})) && yes(call("MovePlaylist", {0, 1})) && c->lists().all()[1].name == "Zebra");
    call("SortPlaylistsByName", {-1});
    CHECK(c->lists().all()[0].name == "Zebra");
    // One that fills itself
    const double self = number(call("CreateAutoPlaylist", {9, "Auto", "ALL", "%title%"}));
    CHECK(self == 2 && yes(call("IsAutoPlaylist", {self})) && refusal([&] { call("InsertPlaylistItems", {self, 0, items}); }).contains("fills itself") && !refusal([&] { call("CreateAutoPlaylist", {9, "Bad", "a AND"}); }).isEmpty() && get("PlaylistCount") == 3);
    // The queue, and playing
    call("AddPlaylistItemToPlaybackQueue", {0, 1});
    call("AddItemToPlaybackQueue", {Value(items.object<HandleList>()->items[0])});
    const Value queue = call("GetPlaybackQueueContents");
    CHECK(queue.get<List>()->size() == 2 && *(*queue.get<List>())[0].get<Map>()->at(2).second.get<double>() == 1);
    call("RemoveItemsFromPlaybackQueue", {Value(List{0, 1})});
    CHECK(c->lists().queue().empty());
    CHECK(yes(call("ExecutePlaylistDefaultAction", {0, 1})) && get("PlayingPlaylist") == 0 && *call("GetPlayingItemLocation").get<Map>()->at(2).second.get<double>() == 1);
    CHECK(until([&] { return c->status().position > 0.1; }));
    CHECK(h->use(M::Method, "fb", "GetNowPlaying").object<Handle>() && *h->use(M::Get, "fb", "PlaybackLength").get<double>() == 20);
    h->use(M::Set, "fb", "PlaybackTime", {10});
    CHECK(until([&] { return *h->use(M::Get, "fb", "PlaybackTime").get<double>() >= 10; }));
    h->use(M::Set, "fb", "Volume", {-20});
    CHECK(c->volume() == -20);
    c->stop();
}

static ScriptPanel* panelWith(MainWindow& w, const QString& name, const QByteArray& script, const QJsonObject& properties = {}) {
    if (!script.isEmpty()) put(scriptsFolder() + "/" + name + "/main.js", script);
    QJsonObject node{{"type", "script"}, {"name", name}};
    if (!properties.isEmpty()) node["properties"] = properties;
    w.layout()->setLayout(readLayout(writeLayout(QJsonObject{{"type", "vertical"}, {"children", QJsonArray{node, QJsonObject{{"type", "playlist"}}}}})));
    auto* p = w.layout()->findChild<ScriptPanel*>();
    CHECK(p);
    return p;
}

static void noEngine() { // the player goes on without, and says what is missing
    setEngineMaker([](const Engine::Limits&) { return nullptr; });
    auto c = open();
    MainWindow w(c.get());
    w.show();
    auto* p = panelWith(w, "One", "window.Repaint();");
    CHECK(until([&] { return p->problem().contains("without a JavaScript engine"); }) && !p->grab().isNull());
    p = panelWith(w, "Not there", "");
    CHECK(until([&] { return p->problem().contains("is not here"); }));
    p = panelWith(w, "../../music", "");
    CHECK(p->name().isEmpty());
}

static void mouse(QWidget* w, QEvent::Type type, Qt::MouseButton button, QPoint at, Qt::KeyboardModifiers keys = {}) {
    QMouseEvent e(type, at, w->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, keys);
    QApplication::sendEvent(w, &e);
}
static void click(QWidget* w, QPoint at, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {}) { mouse(w, QEvent::MouseButtonPress, button, at, keys); mouse(w, QEvent::MouseButtonRelease, button, at, keys); }

static bool withQuickJs = false; // and not in gjs, whose limits are its own

// Runs JavaScript in a host and gives what it says
struct Runner {
    std::unique_ptr<Controller> c = open();
    MainWindow w{c.get()};
    std::shared_ptr<Host> h;
    QString why;
    Runner() { w.show(); }
    bool start(const QString& source, Rights rights = {}) {
        if (h) h->unload();
        h = hostOf(c.get(), w.centralWidget(), rights);
        QObject::connect(h.get(), &Host::stopped, [this](const QString& w) { why = w; });
        why.clear();
        return h->start(source, "main.js");
    }
    QString value(const QString& expression) { return start("var result = (" + expression + ");\nfunction answer() { return result; }") ? toText(h->send("answer")) : "! " + why; }
};

static void language() {
    Runner r;
    const auto is = [&](const QString& expression, const QString& wanted) { const QString v = r.value(expression); if (v != wanted) std::fprintf(stderr, "%s: %s\n", qPrintable(expression), qPrintable(v)); return v == wanted; };
    CHECK(is("1 + 1", "2") && is("[1, 'a', null, 2.5]", "1,a,,2.5") && is("undefined", "undefined") && is("NaN", "NaN") && is("(0xff << 24) | 1", "-16777215"));
    CHECK(is("typeof __host + typeof __prototype", "undefinedundefined"));
    CHECK(is("window.Width > 0 && typeof window.GetColourDUI(0)", "number") && is("gdi.Font('Sans', 12).Size", "12") && is("gdi.Font('Sans', 12) instanceof GdiFont", "true"));
    CHECK(is("(() => { try { gdi.Font('Sans'); } catch (e) { return e instanceof Error && e.message; } })()", "gdi.Font: argument 2 has to be a number, but is missing"));
    CHECK(is("(() => { try { new FbMetadbHandle(); } catch (e) { return e.message; } })()", "FbMetadbHandle cannot be made with \"new\""));
    CHECK(is("(() => { try { new ActiveXObject('Some.Thing'); } catch (e) { return e.message; } })()", "__host.activeX: \"Some.Thing\" is an object of Windows that is not available here"));
    CHECK(is("(() => { try { GdiFont.prototype.__lookupGetter__('Size').call({}); } catch (e) { return 'refused'; } })()", "refused"));
    CHECK(is("new Enumerator([4, 5]).item()", "4") && is("fb.CreateProfiler('x').Time < 1000", "true"));
    r.c->addFiles({wav("a.wav", 10), wav("b.wav", 20)}, r.c->active(), 0);
    CHECK(until([&] { return r.c->lists().find(r.c->active())->items.size() == 2 && !r.c->unread(); }));
    const QString l = "(() => { const l = plman.GetPlaylistItems(0); ";
    CHECK(is(l + "return l[1].Length; })()", "20") && is(l + "return l[2]; })()", "undefined") && is(l + "l[0] = l[1]; return l[0].Length; })()", "20") && is(l + "return [...l].map(h => h.Length); })()", "10,20") && is(l + "return l.Convert().length + new FbMetadbHandleList(l).Count + new FbMetadbHandleList().Count + new FbMetadbHandleList([l[0]]).Count; })()", "5"));
    CHECK(is(l + "l.mine = 5; return l.mine + String(l.none) + (l instanceof FbMetadbHandleList) + Object.keys(l); })()", "5undefinedtruemine"));

    // Files of the script, and what the component brought
    put(scriptsFolder() + "/test/lib/more.js", "const fromMore = 7;\nvar loads = (globalThis.loads || 0) + 1;\n");
    CHECK(r.start("include('lib\\\\more.js'); include('./lib/more.js'); include(`${fb.ComponentPath}docs\\\\Flags.js`); include('docs/Helpers.js');\nfunction answer() { return [fromMore, loads, DT_CENTER | DT_VCENTER, RGB(255, 0, 0), getRed(RGB(1, 2, 3)), blendColours(RGB(0, 0, 0), RGB(255, 255, 255), 0.5) === RGB(128, 128, 128), StringFormat(1, 1)]; }"));
    CHECK(toText(r.h->send("answer")) == "7,1,5,4294901760,1,true,285212672");
    CHECK(!r.start("include('../../../../x.js');") && r.why.contains("refused") && !r.start("include('none.js');") && r.why.contains("there is no file"));

    // Mistakes say what and where
    CHECK(!r.start("\n\nlet a = ;") && r.why.contains("SyntaxError") && !r.start("function f() { null.x; }\nf();") && r.why.contains("TypeError") && r.why.contains(withQuickJs ? "at f (main.js:1" : "f@"));
    CHECK(r.start("function on_paint() { throw new Error('in vain'); }") && r.h->running());
    r.h->send("on_paint");
    CHECK(!r.h->running() && r.why.contains("in vain") && r.c->console().filter("in vain").size() == 1);
    r.h->send("on_paint"); // no more
    CHECK(r.c->console().filter("in vain").size() == 1);

    // Later: timers and promises
    CHECK(r.start("var said = []; let n = 0; const id = setInterval(() => { said.push('i' + ++n); if (n === 3) clearInterval(id); }, 10); setTimeout((a, b) => said.push(a + b), 5, 'x', 'y');\n"
                  "const never = window.SetTimeout(() => said.push('never'), 30); window.ClearTimeout(never);\nPromise.resolve('p').then(v => said.push(v));\nfunction answer() { return said.join(); }"));
    CHECK(until([&] { return toText(r.h->send("answer")).contains("i3"); }));
    until([] { return false; }, 80);
    const QString said = toText(r.h->send("answer"));
    CHECK(said.startsWith("p,") && said.contains("xy") && said.count('i') == 3 && !said.contains("never"));
    QImage red(20, 10, QImage::Format_RGB32);
    red.fill(Qt::red);
    CHECK(red.save(scriptsFolder() + "/test/red.png"));
    CHECK(red.save(path("music/cover.png")));
    CHECK(r.start("var got = []; function on_load_image_done(id, image, path) { got.push(id === cookie, image.Width, path); }\nconst cookie = gdi.LoadImageAsync(0, 'red.png');\ngdi.LoadImageAsyncV2(0, 'red.png').then(i => got.push('v2', i.Height));\n"
                  "function on_get_album_art_done(handle, kind, image, path) { got.push('art', kind, image.Width); }\nconst first = plman.GetPlaylistItems(0)[0]; utils.GetAlbumArtAsync(0, first);\n(async () => { const r = await utils.GetAlbumArtAsyncV2(0, first); got.push('artV2', r.image.Height); })();\nfunction answer() { return got.join(); }"));
    CHECK(until([&] { const QString s = toText(r.h->send("answer")); return s.contains("true,20,red.png") && s.contains("v2,10") && s.contains("art,0,20") && s.contains("artV2,10"); }));

    // Between panels
    const auto other = hostOf(r.c.get(), r.w.centralWidget(), {}, "other");
    CHECK(other->start("var heard = ''; function on_notify_data(name, info) { heard = name + info.a[1]; } function answer() { return heard; }", "main.js"));
    CHECK(r.start("window.NotifyOthers('hello', { a: [1, 2] }); function on_notify_data() { throw 'myself'; }"));
    CHECK(until([&] { return toText(other->send("answer")) == "hello2"; }) && r.h->running());
    other->unload();

    // What the player tells
    CHECK(r.start("var heard = [];\nfor (const name of ['on_playback_new_track', 'on_playback_stop', 'on_playback_pause', 'on_playback_seek', 'on_volume_change', 'on_playlists_changed', 'on_playlist_items_added', 'on_playlist_items_removed', 'on_playlist_items_reordered', 'on_playlist_switch', 'on_playback_order_changed', 'on_metadb_changed', 'on_playback_time', 'on_script_unload'])\n"
                  "    globalThis[name] = (...args) => heard.push(name.slice(3) + ':' + args.map(a => a instanceof FbMetadbHandle ? a.Length : a instanceof FbMetadbHandleList ? a.Count : Math.round(a)).join('/'));\nfunction answer() { const h = heard.join(' '); heard = []; return h; }"));
    const auto heard = [&] { return toText(r.h->send("answer")); };
    QString all;
    const auto hears = [&](const char* what) { return until([&] { all += heard() + " "; return all.contains(what); }); };
    r.c->playItem(r.c->active(), 1);
    CHECK(hears("playback_new_track:20"));
    r.c->seek(12);
    CHECK(hears("playback_seek:12") && hears("playback_time:13"));
    r.c->playOrPause();
    CHECK(hears("playback_pause:1"));
    r.c->playItem(r.c->active(), 0);
    CHECK(hears("playback_stop:2") && hears("playback_new_track:10"));
    r.c->stop();
    CHECK(hears("playback_stop:0"));
    all.clear();
    r.c->setVolume(-7);
    r.c->setOrder(2);
    CHECK(hears("volume_change:-7") && hears("playback_order_changed:2"));
    r.c->setOrder(0);
    const uint64_t fresh = r.c->lists().create("Fresh");
    r.c->edited();
    r.c->setActive(fresh);
    CHECK(hears("playlists_changed:") && hears("playlist_switch:") && !all.contains("items_"));
    std::vector<core::TrackRef> tracks;
    for (auto& i : r.c->lists().all()[0].items) tracks.push_back(i.track);
    r.c->lists().insert(fresh, 0, tracks);
    r.c->edited();
    r.c->lists().reverse(fresh);
    r.c->edited();
    r.c->lists().erase(fresh, {0});
    r.c->edited();
    CHECK(hears("playlist_items_added:1") && hears("playlist_items_reordered:1") && hears("playlist_items_removed:1/1"));
    all.clear();
    CHECK(r.start("var held = plman.GetPlaylistItems(0)[0], seen = ''; function on_metadb_changed(list, hook) { seen += [list.Count, list[0].Compare(held), hook, fb.TitleFormat('%title%').EvalWithMetadb(held)].join() + ';'; } function answer() { return seen; }"));
    r.c->writeTags({*tracks[0]}, {{"title", {"Another"}}});
    CHECK(until([&] { return heard().contains("1,true,false,Another;"); }));
    r.h->unload();
}

static void limits() {
    Runner r;
    QElapsedTimer t;
    t.start();
    CHECK(!r.start("while (true);") && r.why.contains("too long") && t.elapsed() > 4000 && t.elapsed() < 9000);
    CHECK(r.start("function on_paint() { for (;;) try { while (true); } catch (e) {} }"));
    t.start();
    r.h->send("on_paint");
    CHECK(!r.h->running() && r.why.contains("too long") && t.elapsed() < 5000);
    // While a menu is open, time stands still, and the panel can go
    CHECK(r.start("function on_mouse_rbtn_up() { const m = window.CreatePopupMenu(); m.AppendMenuItem(0, 5, 'Five'); return m.TrackPopupMenu(0, 0); } function on_paint() { return 'painted'; }"));
    QString painted;
    QTimer::singleShot(2500, [&] { painted = toText(r.h->send("on_paint")); QApplication::activePopupWidget()->close(); });
    CHECK(toText(r.h->send("on_mouse_rbtn_up")) == "0" && painted == "painted" && r.h->running());
    auto* p = new QWidget(r.w.centralWidget());
    p->show();
    auto gone = std::make_shared<Host>(Host::Setup{r.c.get(), p, "test", scriptsFolder() + "/test", {}, {}});
    CHECK(gone->start("function f() { const m = window.CreatePopupMenu(); m.AppendMenuItem(0, 5, 'Five'); m.TrackPopupMenu(0, 0); console.log('still here'); }", "main.js"));
    std::weak_ptr<Host> watch = gone;
    QTimer::singleShot(100, [&] { gone->unload(); gone.reset(); delete p; });
    watch.lock()->send("f");
    CHECK(watch.expired() && r.c->console().filter("still here").isEmpty());
    // Leaks: of pictures, and of timers
    CHECK(!r.start("const all = []; for (;;) all.push(gdi.CreateImage(2000, 2000));") && r.why.contains("512 MB"));
    CHECK(!r.start("for (;;) setTimeout(() => {}, 100000);") && r.why.contains("500 timers"));
    r.h.reset();
    if (withQuickJs) { // it guards the player's own memory and stack
        const auto stops = [&](const QString& source, const char* reason) {
            const bool stopped = !r.start(source) && r.why.contains(reason);
            if (!stopped) std::fprintf(stderr, "%s: %s\n", qPrintable(source), qPrintable(r.why));
            return stopped;
        };
        CHECK(stops("const all = []; for (;;) all.push(new Uint8Array(1e7));", "too much memory"));
        CHECK(stops("let s = 'abcdefgh'; for (;;) s = s + s + 'x';", ""));
        CHECK(stops("const m = new Map(); for (let i = 0;; ++i) try { m.set(i, new Uint8Array(1e6)); } catch (e) {}", "too"));
        CHECK(stops("function f() { return f() + 1; } f();", "stack") && r.start("function f() { return f() + 1; } try { f(); } catch (e) {}"));
        CHECK(stops("window.NotifyOthers('x', new Proxy([], { get: (o, name) => name === 'length' ? -1 : o[name] }));", "array is too long"));
        CHECK(stops("/^(a+)+$/.test('a'.repeat(40) + 'b');", "too long"));
        CHECK(stops("function next() { Promise.resolve().then(next); } next();", "too long"));
        // Functions that the player holds, and which hold what holds others
        CHECK(r.start("const o = {}; const f = () => o; o.f = f; o.image = gdi.CreateImage(10, 10); for (let i = 0; i < 20; ++i) setTimeout(() => [f, o, i], 100000); setInterval(f, 20);"));
        CHECK(!until([&] { return !r.h->running(); }, 200));
        CHECK(r.start("1;"));
    }
    // Busy without an end
    CHECK(r.start("setInterval(() => { const to = Date.now() + 300; while (Date.now() < to); }, 10);"));
    CHECK(until([&] { return r.why.contains("nearly all the time"); }, 40000));
}

static void panel() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(700, 500);
    w.show();
    auto* p = panelWith(w, "Red", "let size = [];\nfunction on_size(w, h) { size = [w, h]; }\nfunction on_paint(gr) { gr.FillSolidRect(0, 0, window.Width, window.Height, 0xffff0000); kept = gr; }\nvar kept, seen = [];\n"
                                  "for (const name of ['lbtn_down', 'lbtn_up', 'lbtn_dblclk', 'move', 'wheel', 'leave']) globalThis['on_mouse_' + name] = (...args) => { seen.push(name + args.join('/')); };\n"
                                  "function on_mouse_rbtn_up() { seen.push('menu'); return true; }\nfunction on_key_down(k) { seen.push('key' + k); }\nfunction on_char(k) { seen.push('char' + k); }\n"
                                  "function answer() { const s = size[0] === window.Width && size[1] === window.Height ? seen.join(' ') : 'wrong size'; seen = []; return s; }\nwindow.SetProperty('count', window.GetProperty('count', 0) + 1);\nfunction late() { kept.FillSolidRect(0, 0, 1, 1, 0); }\n");
    CHECK(until([&] { return p->host() && p->host()->running(); }) && p->problem().isEmpty());
    CHECK(p->grab().toImage().pixel(5, 5) == kRed);
    const auto answer = [&] { return toText(p->host()->send("answer")); };
    answer();
    click(p, {10, 12});
    click(p, {10, 12}, Qt::RightButton);
    mouse(p, QEvent::MouseMove, Qt::NoButton, {20, 12}, Qt::ShiftModifier);
    CHECK(answer() == "lbtn_down10/12/1 lbtn_up10/12/0 menu move20/12/4" && !p->findChild<QMenu*>());
    QWheelEvent wheel(QPointF(5, 5), p->mapToGlobal(QPointF(5, 5)), {}, {0, -240}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
    QApplication::sendEvent(p, &wheel);
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Left, {}), letter(QEvent::KeyPress, Qt::Key_A, {}, "a");
    QApplication::sendEvent(p, &key);
    QApplication::sendEvent(p, &letter);
    CHECK(answer() == "wheel-1 wheel-1 key37 key65 char97");
    w.resize(640, 480);
    CHECK(until([&] { return answer() != "wrong size"; }));
    // Always a way to the menu
    click(p, {10, 12}, Qt::RightButton, Qt::ControlModifier | Qt::ShiftModifier);
    CHECK(p->findChild<QMenu*>() && p->findChild<QMenu*>()->isVisible());
    delete p->findChild<QMenu*>();
    // Its properties are in the layout, and stay with it
    const auto node = [&] { return w.layout()->layout()["children"].toArray()[0].toObject(); };
    CHECK(node()["properties"].toObject() == QJsonObject({{"count", 1}}) && node()["name"] == "Red");
    p->reload();
    CHECK(node()["properties"].toObject() == QJsonObject({{"count", 2}}));
    p->grab();
    p->host()->send("late");
    CHECK(p->problem().contains("can no longer be used") && p->grab().toImage().pixel(300, 100) != kRed);
    p->reload();
    CHECK(p->problem().isEmpty() && p->host()->running());
    // Showing something else ends it, and what it had is given back
    w.layout()->setLayout(presets()[0].layout);
    CHECK(until([&] { return !w.layout()->findChild<ScriptPanel*>(); }));
    CHECK(w.layout()->undo() && until([&] { auto* again = w.layout()->findChild<ScriptPanel*>(); return again && again->host() && again->host()->running(); }));
    w.layout()->setEditing(true); // while the layout is edited, clicks are not for it
    p = w.layout()->findChild<ScriptPanel*>();
    toText(p->host()->send("answer"));
    click(p, {10, 12});
    CHECK(toText(p->host()->send("answer")).isEmpty());
    w.layout()->setEditing(false);
    // The layout changes while a script's menu is open, or in the middle of its answer
    for (const bool wheels : {false, true}) {
        p = panelWith(w, "Menu", "function menu() { const m = window.CreatePopupMenu(); m.AppendMenuItem(0, 5, 'Five'); m.TrackPopupMenu(0, 0); return true; }\nconst on_mouse_rbtn_up = menu, on_mouse_wheel = menu;\n"
                                 "globalThis.on_mouse_rbtn_up = menu; globalThis.on_mouse_wheel = menu;\n");
        CHECK(until([&] { return p->host() && p->host()->running(); }));
        const QPointer<ScriptPanel> watched = p;
        bool opened = false;
        QTimer::singleShot(100, &w, [&] { opened = QApplication::activePopupWidget(); w.layout()->setLayout(presets()[0].layout); });
        QTimer::singleShot(400, &w, [] { if (auto* m = QApplication::activePopupWidget()) m->close(); });
        if (wheels) QApplication::sendEvent(p, &wheel);
        else mouse(p, QEvent::MouseButtonRelease, Qt::RightButton, {10, 12});
        CHECK(opened && until([&] { return !watched; }));
    }
    // A mistake is shown
    p = panelWith(w, "Broken", "function on_paint(gr) {\n    gr.FillSolidRec(0, 0, 10, 10, 0);\n}\n");
    CHECK(until([&] { p->grab(); return !p->problem().isEmpty(); }) && p->problem().contains("main.js") && c->console().filter("FillSolidRec").size() >= 1);
    picture(p->grab().toImage(), "script_problem.png");
}

static void sampleScripts() {
    auto c = open();
    MainWindow w(c.get());
    w.resize(760, 420);
    w.show();
    Look look;
    look.theme = "dark";
    applyLook(look);
    const QString a = wav("a.wav", 200);
    QImage cover(300, 300, QImage::Format_RGB32);
    { QPainter q(&cover); QLinearGradient g(0, 0, 300, 300); g.setColorAt(0, QColor("#c04848")); g.setColorAt(1, QColor("#480048")); q.fillRect(cover.rect(), g); q.setBrush(QColor("#ffd070")); q.drawEllipse(80, 80, 140, 140); }
    CHECK(cover.save(path("music/cover.png")));
    c->addFiles({a, wav("b.wav", 5)}, c->active(), 0);
    CHECK(until([&] { return c->lists().find(c->active())->items.size() == 2 && !c->unread(); }));
    c->writeTags({*c->lists().find(c->active())->items[0].track}, {{"title", {"A title & more"}}, {"artist", {"Someone"}}, {"album", {"Some album"}}, {"date", {"2026"}}});
    CHECK(until([&] { return c->lists().find(c->active())->items[0].track->has("artist"); }));
    c->playItem(c->active(), 0);
    CHECK(until([&] { return c->status().position > 0; }));
    c->seek(60);
    const auto show = [&](size_t i, int height) {
        auto* p = panelWith(w, QString("Sample %1").arg(i), sampleText(samples()[i]).toUtf8());
        p->setMinimumHeight(height);
        until([&] { return (p->host() && p->host()->running()) || !p->problem().isEmpty(); });
        if (!p->problem().isEmpty()) std::fprintf(stderr, "%s\n", qPrintable(p->problem()));
        CHECK(p->host()->running());
        p->setMinimumHeight(height); // not the script's
        until([] { return false; }, 100);
        const auto works = [&] { p->grab(); return p->problem().isEmpty(); };
        if (!works()) std::fprintf(stderr, "%s\n", qPrintable(p->problem()));
        CHECK(works());
        return p;
    };
    auto* p = show(0, 160);
    const QRgb middle = QColor("#ffd070").rgb();
    const auto shows = [&](QRgb colour) { const QImage i = p->grab().toImage(); for (int x = 0; x < i.width() / 2; ++x) if (near(i.pixel(x, i.height() / 2), colour, 6)) return true; return false; };
    until([&] { return shows(middle); }, 3000);
    picture(p->grab().toImage(), "script_now_playing.png");
    CHECK(shows(middle));
    picture(p->grab().toImage(), "script_now_playing.png");
    QWheelEvent wheel(QPointF(5, 5), p->mapToGlobal(QPointF(5, 5)), {}, {0, 240}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
    QApplication::sendEvent(p, &wheel);
    CHECK(p->properties()["Text size"] == 18);
    click(p, {30, p->height() / 2});
    CHECK(until([&] { return !shows(middle); }) && p->properties()["Show the cover"] == false && p->problem().isEmpty());

    p = show(1, 50);
    picture(p->grab().toImage(), "script_seekbar.png");
    const int half = p->width() / 2;
    mouse(p, QEvent::MouseButtonPress, Qt::LeftButton, {half, 20});
    mouse(p, QEvent::MouseMove, Qt::LeftButton, {half + 5, 20});
    mouse(p, QEvent::MouseMove, Qt::LeftButton, {half, 20});
    click(p, {half, 20}, Qt::RightButton); // called off
    mouse(p, QEvent::MouseButtonRelease, Qt::LeftButton, {half, 20});
    CHECK(c->status().position < 90);
    click(p, {half, 20});
    CHECK(until([&] { return std::abs(c->status().position - 100) < 5; }) && p->problem().isEmpty());

    p = show(2, 50);
    picture(p->grab().toImage(), "script_buttons.png");
    const auto button = [&](int i) { return QPoint((p->width() - 5 * 40 + 6) / 2 + i * 40 + 17, p->height() / 2); };
    mouse(p, QEvent::MouseMove, Qt::NoButton, button(1));
    CHECK(p->cursor().shape() == Qt::PointingHandCursor);
    click(p, button(1));
    CHECK(c->state() == Controller::State::Paused);
    click(p, button(3));
    CHECK(until([&] { return c->track() && c->track()->path == std8(path("music/b.wav")); }));
    click(p, button(0));
    CHECK(c->state() == Controller::State::Stopped);
    QTimer::singleShot(100, [&] {
        auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        CHECK(m && m->actions().size() == 7 && m->actions()[0]->isChecked());
        picture(m->grab().toImage(), "script_menu.png");
        m->setActiveAction(m->actions()[4]);
        QKeyEvent e(QEvent::KeyPress, Qt::Key_Return, {});
        QApplication::sendEvent(m, &e);
    });
    click(p, button(4));
    CHECK(c->lists().order == core::Order::ShuffleTracks && p->problem().isEmpty());
}

static void scriptWindow() {
    auto c = open();
    MainWindow w(c.get());
    w.show();
    CHECK(validName("My panel (2)") && !validName("") && !validName("..") && !validName("a/b") && !validName("a\\b") && !validName(" a") && !validName("a."));
    w.layout()->setLayout(QJsonObject{{"type", "script"}});
    auto* p = w.layout()->findChild<ScriptPanel*>();
    CHECK(p && p->name().isEmpty() && until([&] { return p->isVisible(); }) && p->problem().isEmpty());
    p->edit();
    auto* d = w.findChild<ScriptWindow*>();
    auto* text = d->findChild<QPlainTextEdit*>("script_text");
    auto* apply = d->findChild<QPushButton*>("script_apply");
    CHECK(d->isVisible() && !text->isEnabled() && !apply->isEnabled() && p->edit() == d);
    auto* menu = d->findChild<QPushButton*>("script_choose")->menu();
    emit menu->aboutToShow();
    QAction* made = nullptr;
    for (auto* a : menu->actions()) if (a->text() == "Samples") made = a->menu()->actions()[1];
    CHECK(made && made->text() == "Seekbar");
    made->trigger();
    CHECK(p->name() == "Seekbar" && p->host()->running() && text->toPlainText().contains("on_paint") && scriptNames() == QStringList{"Seekbar"} && w.layout()->layout()["name"] == "Seekbar");
    text->setPlainText("window.GetProperty('Number', 5); window.GetProperty('Text', 'x'); window.GetProperty('On', true); fb.Version = 3; new ActiveXObject('WScript.Shell').Run('true');");
    d->findChild<QTableWidget*>()->setRowCount(0);
    apply->click();
    CHECK(p->problem().contains("may not start programs"));
    auto* table = d->findChild<QTableWidget*>("script_properties");
    CHECK(table->rowCount() == 3);
    picture(d->grab().toImage(), "script_window.png");
    d->findChild<QCheckBox*>("script_programs")->setChecked(true);
    for (int i = 0; i < 3; ++i) table->item(i, 1)->setText(table->item(i, 0)->text() == "Number" ? "7" : table->item(i, 0)->text() == "On" ? "false" : "");
    apply->click();
    CHECK(p->problem().isEmpty() && p->properties() == (QJsonObject{{"Number", 7}, {"On", false}, {"Text", "x"}}) && rightsOf(c->settings(), "Seekbar").programs && !rightsOf(c->settings(), "Seekbar").network);
    CHECK(c->console().filter("Seekbar may start programs").size() == 1);
    // Another script has no rights from this
    CHECK(!rightsOf(c->settings(), "Other").programs);
    QFile f(scriptsFolder() + "/Seekbar/main.js");
    CHECK(f.open(QIODevice::ReadOnly) && f.readAll().startsWith("window.GetProperty"));
    d->close();
    CHECK(until([&] { return !w.findChild<ScriptWindow*>(); }));
}

int main(int argc, char** argv) {
    CHECK(argc >= 2);
    for (auto* name : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_VERSION", "GNOME_DESKTOP_SESSION_ID", "QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE"}) qunsetenv(name);
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    QApplication app(argc, argv);
    QTemporaryDir dir;
    g_dir = &dir;
    qputenv("XDG_DATA_HOME", (dir.path() + "/data").toUtf8());
    const std::string t = argv[1];
    // These run JavaScript
    static constexpr const char* kEngine[] = {"language", "samples", "panel", "limits", "window"};
    if (std::find(std::begin(kEngine), std::end(kEngine), t) != std::end(kEngine)) {
        if (!qEnvironmentVariableIsSet("LUVAR_SCRIPT_ENGINE") && !makeEngine()) { // set: the player's own, or fail
            if (!GjsEngine::available()) { std::puts("Neither QuickJS nor gjs is here"); return 77; }
            setEngineMaker([](const Engine::Limits&) { return std::make_unique<GjsEngine>(); });
        }
        std::printf("With %s\n", makeEngine()->name());
        withQuickJs = !std::strcmp(makeEngine()->name(), "QuickJS");
    }
    if (t == "drawing") drawing();
    else if (t == "text") text();
    else if (t == "pictures") pictures();
    else if (t == "files") files();
    else if (t == "clock") clocks();
    else if (t == "objects") objects();
    else if (t == "playlists") playlists();
    else if (t == "no_engine") noEngine();
    else if (t == "language") language();
    else if (t == "samples") sampleScripts();
    else if (t == "panel") panel();
    else if (t == "limits") limits();
    else if (t == "window") scriptWindow();
    else CHECK(!"known test");
}
