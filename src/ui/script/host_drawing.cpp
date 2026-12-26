// gdi, and what it makes: pictures, fonts and the canvas of on_paint()
#include "host.h"

#include <QBuffer>
#include <QImageReader>
#include <QImageWriter>

namespace lv::ui::script {

static QPolygonF points(const Args& a, size_t i) { // [[x, y], ...]
    QPolygonF out;
    for (auto& p : a.list(i)) {
        const auto* pair = p.get<List>();
        if (!pair || pair->size() < 2) throw Error("the points have to be pairs, as in [[0, 0], [10, 5]]");
        const Args xy(*pair);
        out.append(QPointF(xy.number(0), xy.number(1)));
    }
    return out;
}
static QRectF rect(const Args& a, size_t i) { return {a.number(i), a.number(i + 1), a.number(i + 2), a.number(i + 3)}; }
static uint32_t flags(const Args& a, size_t i) { return uint32_t(int64_t(std::clamp(a.number(i, 0), -4294967296.0, 4294967295.0))); }

std::shared_ptr<Bitmap> Host::read(const QString& path) const {
    QByteArray bytes = files_.read(path);
    QBuffer from(&bytes);
    const QImage i = QImageReader(&from).read();
    return i.isNull() ? nullptr : std::make_shared<Bitmap>(i, pictures_);
}

void Host::addDrawing(Members m) {
    using G = Graphics;
    m.method<G>("FillSolidRect", [](G& g, const Args& a) { g.fillSolidRect(a.number(0), a.number(1), a.number(2), a.number(3), colourOf(a.number(4))); return Value(); });
    m.method<G>("FillGradRect", [](G& g, const Args& a) { g.fillGradRect(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), colourOf(a.number(5)), colourOf(a.number(6)), a.number(7, 1)); return Value(); });
    m.method<G>("FillRoundRect", [](G& g, const Args& a) { g.fillRoundRect(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), a.number(5), colourOf(a.number(6))); return Value(); });
    m.method<G>("FillEllipse", [](G& g, const Args& a) { g.fillEllipse(a.number(0), a.number(1), a.number(2), a.number(3), colourOf(a.number(4))); return Value(); });
    m.method<G>("FillPolygon", [](G& g, const Args& a) { g.fillPolygon(colourOf(a.number(0)), a.whole(1), points(a, 2)); return Value(); });
    m.method<G>("DrawRect", [](G& g, const Args& a) { g.drawRect(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), colourOf(a.number(5))); return Value(); });
    m.method<G>("DrawRoundRect", [](G& g, const Args& a) { g.drawRoundRect(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), a.number(5), a.number(6), colourOf(a.number(7))); return Value(); });
    m.method<G>("DrawEllipse", [](G& g, const Args& a) { g.drawEllipse(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), colourOf(a.number(5))); return Value(); });
    m.method<G>("DrawPolygon", [](G& g, const Args& a) { g.drawPolygon(colourOf(a.number(0)), a.number(1), points(a, 2)); return Value(); });
    m.method<G>("DrawLine", [](G& g, const Args& a) { g.drawLine(a.number(0), a.number(1), a.number(2), a.number(3), a.number(4), colourOf(a.number(5))); return Value(); });
    m.method<G>("DrawImage", [](G& g, const Args& a) { g.drawImage(*a.object<Bitmap>(0), rect(a, 1), rect(a, 5), a.number(9, 0), a.whole(10, 255)); return Value(); });
    m.method<G>("GdiDrawBitmap", [](G& g, const Args& a) { g.drawImage(a.object<RawBitmap>(0)->bitmap, rect(a, 1), rect(a, 5)); return Value(); });
    m.method<G>("GdiAlphaBlend", [](G& g, const Args& a) { g.drawImage(a.object<RawBitmap>(0)->bitmap, rect(a, 1), rect(a, 5), 0, a.whole(9, 255)); return Value(); });
    m.method<G>("GdiDrawText", [](G& g, const Args& a) { g.drawText(a.text(0), *a.object<Font>(1), colourOf(a.number(2)), rect(a, 3), flags(a, 7)); return Value(); });
    m.method<G>("DrawString", [](G& g, const Args& a) { g.drawString(a.text(0), *a.object<Font>(1), colourOf(a.number(2)), rect(a, 3), flags(a, 7)); return Value(); });
    m.method<G>("MeasureString", [](G&, const Args& a) {
        const auto s = G::measureString(a.text(0), *a.object<Font>(1), rect(a, 2), flags(a, 6));
        return Value(Map{{"X", s.x}, {"Y", s.y}, {"Width", s.width}, {"Height", s.height}, {"Lines", s.lines}, {"Chars", s.characters}});
    });
    m.method<G>("CalcTextWidth", [](G&, const Args& a) { return Value(G::textWidth(a.text(0), *a.object<Font>(1), a.flag(2))); });
    m.method<G>("CalcTextHeight", [](G&, const Args& a) { a.text(0); return Value(G::textHeight(*a.object<Font>(1))); });
    m.method<G>("EstimateLineWrap", [](G&, const Args& a) {
        List out;
        for (auto& l : G::wrap(a.text(0), *a.object<Font>(1), a.number(2))) { out.push_back(l.text); out.push_back(l.width); }
        return Value(out);
    });
    m.method<G>("SetSmoothingMode", [](G& g, const Args& a) { g.setSmoothing(a.whole(0, 0)); return Value(); });
    m.method<G>("SetInterpolationMode", [](G& g, const Args& a) { g.setInterpolation(a.whole(0, 0)); return Value(); });
    m.method<G>("SetTextRenderingHint", [](G&, const Args& a) { a.whole(0, 0); return Value(); }); // the desktop decides that

    m.get<Font>("Name", [](Font& f) { return Value(f.name()); });
    m.get<Font>("Size", [](Font& f) { return Value(f.size()); });
    m.get<Font>("Height", [](Font& f) { return Value(f.height()); });
    m.get<Font>("Style", [](Font& f) { return Value(f.style()); });

    using B = Bitmap;
    m.get<B>("Width", [](B& b) { return Value(b.width()); });
    m.get<B>("Height", [](B& b) { return Value(b.height()); });
    m.get<RawBitmap>("Width", [](RawBitmap& b) { return Value(b.bitmap.width()); });
    m.get<RawBitmap>("Height", [](RawBitmap& b) { return Value(b.bitmap.height()); });
    m.method<B>("GetGraphics", [](B& b, const Args&) { return Value(b.graphics()); });
    m.method<B>("ReleaseGraphics", [](B& b, const Args& a) { b.release(*a.object<Graphics>(0)); return Value(); });
    m.method<B>("Clone", [](B& b, const Args& a) { return Value(b.clone(a.whole(0), a.whole(1), a.whole(2), a.whole(3))); });
    m.method<B>("Resize", [](B& b, const Args& a) { return Value(b.resized(a.whole(0), a.whole(1), a.whole(2, 0))); });
    m.method<B>("ApplyAlpha", [](B& b, const Args& a) { return Value(b.faded(a.whole(0))); });
    m.method<B>("ApplyMask", [](B& b, const Args& a) { b.mask(*a.object<Bitmap>(0)); return Value(true); });
    m.method<B>("InvertColours", [](B& b, const Args&) { return Value(b.inverted()); });
    m.method<B>("StackBlur", [](B& b, const Args& a) { b.blur(a.whole(0)); return Value(); });
    m.method<B>("RotateFlip", [](B& b, const Args& a) { b.rotateFlip(a.whole(0)); return Value(); });
    m.method<B>("CreateRawBitmap", [this](B& b, const Args&) { return Value(std::make_shared<RawBitmap>(b, pictures_)); });
    m.method<B>("GetColourScheme", [](B& b, const Args& a) { List l; for (auto& s : b.colours(a.whole(0))) l.push_back(s.colour); return Value(l); });
    m.method<B>("GetColourSchemeJSON", [](B& b, const Args& a) {
        QStringList l;
        for (auto& s : b.colours(a.whole(0))) l.append(QString(R"({"col":%1,"freq":%2})").arg(qint64(s.colour)).arg(s.part, 0, 'f', 4));
        return Value("[" + l.join(',') + "]");
    });
    m.method<B>("SaveAs", [this](B& b, const Args& a) {
        const QByteArray kind = a.text(1, "image/png").section('/', -1).toLatin1();
        if (!QImageWriter::supportedImageFormats().contains(kind)) throw Error(QString("pictures cannot be saved as %1 here").arg(QString::fromLatin1(kind).left(40)));
        QByteArray bytes;
        QBuffer to(&bytes);
        if (!b.image().save(&to, kind.constData())) return Value(false);
        files_.write(a.text(0), bytes);
        return Value(true);
    });

    m.method("gdi", "Font", [](const Args& a) { return Value(std::make_shared<Font>(a.text(0), a.number(1), a.whole(2, 0))); });
    m.method("gdi", "CreateImage", [this](const Args& a) { return Value(std::make_shared<Bitmap>(a.whole(0), a.whole(1), pictures_)); });
    m.method("gdi", "Image", [this](const Args& a) { const QString path = a.text(0); return files_.exists(path) ? Value(read(path)) : (files_.find(path), Value(nullptr)); });
    m.method("__host", "copyBitmap", [](const Args& a) { const auto b = a.object<Bitmap>(0); return Value(b->clone(0, 0, b->width(), b->height())); });
    // Small enough to be read here; what waits for it still gets it later. __host.loadImage(path, done): done(picture, path)
    m.method("__host", "loadImage", [this](const Args& a) {
        const QString path = a.text(0);
        const Function done = a.function(1);
        const QString real = files_.find(path); // refused at once
        const auto image = std::make_shared<QImage>();
        background([real, image] { *image = QImageReader(real).read(); }, [this, done, image, path] {
            std::shared_ptr<Bitmap> b;
            try { if (!image->isNull()) b = std::make_shared<Bitmap>(*image, pictures_); } catch (const Error& e) { log(e.text()); }
            send(done, {b, path});
        });
        return Value(nextCookie_++);
    });
}

} // namespace lv::ui::script
