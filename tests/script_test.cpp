// Scripted panels: drawing, what scripts can reach, and the panel itself, without a screen.
#include "check.h"
#include "ui/script/graphics.h"

#include <QApplication>
#include <QDir>

#include <cmath>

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

int main(int argc, char** argv) {
    CHECK(argc >= 2);
    for (auto* name : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_VERSION", "GNOME_DESKTOP_SESSION_ID", "QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE"}) qunsetenv(name);
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    QApplication app(argc, argv);
    const std::string t = argv[1];
    if (t == "drawing") drawing();
    else if (t == "text") text();
    else if (t == "pictures") pictures();
    else CHECK(!"known test");
}
