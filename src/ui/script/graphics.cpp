#include "graphics.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QPainterPath>
#include <QTextLayout>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <map>

namespace lv::ui::script {

QColor colourOf(double argb) {
    if (!std::isfinite(argb)) throw Error("a colour has to be a number");
    return QColor::fromRgba(QRgb(uint32_t(int64_t(std::clamp(argb, -4294967296.0, 4294967295.0)))));
}

// Fonts

Font::Font(const QString& name, double pixels, int style) : name_(name) {
    if (!(pixels >= 0.5 && pixels <= 2000)) throw Error(QString("a font cannot be %1 pixels large").arg(pixels));
    font_.setFamily(name);
    font_.setPixelSize(std::max(1, int(std::lround(pixels))));
    font_.setBold(style & Bold);
    font_.setItalic(style & Italic);
    font_.setUnderline(style & Underline);
    font_.setStrikeOut(style & Strikeout);
}
Font::Font(const QFont& font) : font_(font), name_(font.family()) { font_.setPixelSize(size()); }
int Font::size() const { return std::max(1, QFontInfo(font_).pixelSize()); }
int Font::height() const { return int(std::ceil(QFontMetricsF(font_).height())); }
int Font::style() const { return (font_.bold() ? Bold : 0) | (font_.italic() ? Italic : 0) | (font_.underline() ? Underline : 0) | (font_.strikeOut() ? Strikeout : 0); }

// Pictures

static QImage blank(int w, int h) {
    if (w < 1 || h < 1 || w > Bitmap::kLongest || h > Bitmap::kLongest) throw Error(QString("a picture cannot be %1 by %2 pixels large").arg(w).arg(h));
    if (qint64(w) * h * 4 > PictureMemory::kMost) throw Error("this picture would take too much memory");
    QImage i(w, h, QImage::Format_ARGB32_Premultiplied);
    if (i.isNull()) throw Error("there is not enough memory for this picture");
    i.fill(Qt::transparent);
    return i;
}

Bitmap::Bitmap(QImage image, PictureMemoryRef memory) : image_(std::move(image)), memory_(std::move(memory)) {
    if (image_.isNull()) throw Error("there is no picture");
    if (image_.width() > kLongest || image_.height() > kLongest) throw Error(QString("a picture of %1 by %2 pixels is too large").arg(image_.width()).arg(image_.height()));
    if (image_.format() != QImage::Format_ARGB32_Premultiplied && image_.format() != QImage::Format_RGB32) image_ = std::move(image_).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    image_.setDevicePixelRatio(1);
    bytes_ = image_.sizeInBytes();
    if ((memory_->used += bytes_) > PictureMemory::kMost) {
        memory_->used -= bytes_;
        throw Error(QString("the pictures of this panel take more than %1 MB").arg(PictureMemory::kMost >> 20));
    }
}
Bitmap::Bitmap(int width, int height, PictureMemoryRef memory) : Bitmap(blank(width, height), std::move(memory)) {}
Bitmap::~Bitmap() {
    if (const auto g = graphics_.lock()) g->end(); // it paints on this
    memory_->used -= bytes_;
}

std::shared_ptr<Graphics> Bitmap::graphics() {
    if (const auto g = graphics_.lock(); g && g->p_) throw Error("ReleaseGraphics() has to be called before the next GetGraphics()");
    if (image_.format() != QImage::Format_ARGB32_Premultiplied) image_ = image_.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    changed();
    auto painter = std::make_unique<QPainter>(&image_);
    auto g = std::make_shared<Graphics>(painter.get());
    g->own_ = std::move(painter);
    graphics_ = g;
    return g;
}
void Bitmap::release(Graphics& graphics) {
    if (graphics_.lock().get() != &graphics) throw Error("this GdiGraphics belongs to another picture");
    graphics.end();
    changed();
}
std::shared_ptr<Bitmap> Bitmap::clone(int x, int y, int w, int h) const {
    auto out = std::make_shared<Bitmap>(w, h, memory_);
    QPainter(&out->image_).drawImage(QPointF(0, 0), image_, QRectF(x, y, w, h));
    return out;
}
std::shared_ptr<Bitmap> Bitmap::resized(int w, int h, int mode) const {
    if (w < 1 || h < 1 || w > kLongest || h > kLongest) throw Error(QString("a picture cannot be %1 by %2 pixels large").arg(w).arg(h));
    return std::make_shared<Bitmap>(image_.scaled(w, h, Qt::IgnoreAspectRatio, mode == 5 ? Qt::FastTransformation : Qt::SmoothTransformation), memory_);
}
std::shared_ptr<Bitmap> Bitmap::faded(int alpha) const {
    auto out = std::make_shared<Bitmap>(width(), height(), memory_);
    QPainter p(&out->image_);
    p.setOpacity(std::clamp(alpha, 0, 255) / 255.0);
    p.drawImage(0, 0, image_);
    return out;
}
std::shared_ptr<Bitmap> Bitmap::inverted() const {
    QImage i = image_.convertToFormat(QImage::Format_ARGB32);
    i.invertPixels();
    return std::make_shared<Bitmap>(std::move(i), memory_);
}
void Bitmap::mask(const Bitmap& mask) {
    if (mask.image_.size() != image_.size()) throw Error("the mask has to be as large as the picture");
    changed();
    const QImage other = mask.image_.convertToFormat(QImage::Format_ARGB32);
    QImage out = image_.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < out.height(); ++y) {
        auto* to = reinterpret_cast<QRgb*>(out.scanLine(y));
        const auto* by = reinterpret_cast<const QRgb*>(other.constScanLine(y));
        for (int x = 0; x < out.width(); ++x) to[x] = qRgba(qRed(to[x]), qGreen(to[x]), qBlue(to[x]), qAlpha(to[x]) * (255 - qBlue(by[x])) / 255);
    }
    image_ = out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// Two running averages after each other weigh the middle more, as a cone does
static void average(const QRgb* from, QRgb* to, int count, int step, int radius) {
    int sum[4] = {};
    const auto at = [&](int i) { return from[std::clamp(i, 0, count - 1) * step]; };
    const auto add = [&](QRgb c, int sign) { sum[0] += sign * qRed(c); sum[1] += sign * qGreen(c); sum[2] += sign * qBlue(c); sum[3] += sign * qAlpha(c); };
    const int size = 2 * radius + 1;
    for (int i = -radius; i <= radius; ++i) add(at(i), 1);
    for (int i = 0; i < count; ++i) {
        const auto mean = [&](int n) { return (sum[n] + size / 2) / size; };
        to[i * step] = qRgba(mean(0), mean(1), mean(2), mean(3));
        add(at(i + radius + 1), 1);
        add(at(i - radius), -1);
    }
}
void Bitmap::blur(int radius) {
    if (radius < 2 || radius > 254) throw Error("the radius of StackBlur() has to be from 2 to 254");
    if (graphics_.lock() && graphics_.lock()->p_) throw Error("ReleaseGraphics() has to be called before StackBlur()");
    changed();
    QImage other(image_.size(), image_.format());
    if (other.isNull()) throw Error("there is not enough memory for StackBlur()");
    const int w = width(), h = height(), step = int(image_.bytesPerLine() / 4), half = (radius + 1) / 2;
    auto *a = reinterpret_cast<QRgb*>(image_.bits()), *b = reinterpret_cast<QRgb*>(other.bits());
    for (int y = 0; y < h; ++y) { average(a + y * step, b + y * step, w, 1, half); average(b + y * step, a + y * step, w, 1, half); }
    for (int x = 0; x < w; ++x) { average(a + x, b + x, h, step, half); average(b + x, a + x, h, step, half); }
}
void Bitmap::rotateFlip(int mode) {
    if (mode < 0 || mode > 7) throw Error("RotateFlip() takes numbers from 0 to 7");
    changed();
    QTransform t;
    if (mode >= 4) t.scale(-1, 1); // from right to left, after it was turned
    t.rotate(90 * (mode % 4));
    image_ = image_.transformed(t);
}
std::vector<Bitmap::Shade> Bitmap::colours(int most) const {
    const QImage small = (width() > 220 || height() > 220 ? image_.scaled(220, 220, Qt::KeepAspectRatio, Qt::SmoothTransformation) : image_).convertToFormat(QImage::Format_ARGB32);
    struct Sum { double r = 0, g = 0, b = 0; int count = 0; };
    std::map<int, Sum> all; // by the upper bits, so that much the same counts together
    int seen = 0;
    for (int y = 0; y < small.height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            const QRgb c = line[x];
            if (qAlpha(c) < 128) continue;
            auto& s = all[(qRed(c) >> 4) << 8 | (qGreen(c) >> 4) << 4 | qBlue(c) >> 4];
            s.r += qRed(c); s.g += qGreen(c); s.b += qBlue(c);
            ++s.count;
            ++seen;
        }
    }
    std::vector<Sum> sorted;
    for (auto& [key, s] : all) sorted.push_back(s);
    std::stable_sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.count > b.count; });
    if (sorted.size() > size_t(std::max(0, most))) sorted.resize(size_t(std::max(0, most)));
    std::vector<Shade> out;
    for (auto& s : sorted) out.push_back({double(qRgb(int(std::lround(s.r / s.count)), int(std::lround(s.g / s.count)), int(std::lround(s.b / s.count)))), double(s.count) / seen});
    return out;
}
const QImage& Bitmap::scaled(const QRect& part, const QSize& size) const {
    if (scaled_.size() != size || scaledPart_ != part) {
        scaled_ = (part == image_.rect() ? image_ : image_.copy(part)).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        scaledPart_ = part;
    }
    return scaled_;
}

// Shapes

QPainter& Graphics::painter() const {
    if (!p_) throw Error("this GdiGraphics can no longer be used: on_paint() has returned, or ReleaseGraphics() was called");
    return *p_;
}
void Graphics::setSmoothing(int mode) { smooth_ = mode == 2 || mode == 4; painter().setRenderHint(QPainter::Antialiasing, smooth_); }
void Graphics::setInterpolation(int mode) { nearest_ = mode == 5; painter(); }

template <class F> void Graphics::fill(QColor colour, F draw) {
    QPainter& p = painter();
    p.setPen(Qt::NoPen);
    p.setBrush(colour);
    draw(p);
}
template <class F> void Graphics::stroke(double line, QColor colour, F draw) {
    QPainter& p = painter();
    if (line <= 0) return;
    QPen pen(colour, line);
    pen.setJoinStyle(Qt::MiterJoin);
    pen.setMiterLimit(10);
    pen.setCapStyle(Qt::FlatCap);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    // Whole numbers are the middle of a pixel for GDI+, and its corner for Qt
    if (smooth_) p.translate(0.5, 0.5);
    draw(p);
    if (smooth_) p.translate(-0.5, -0.5);
}

void Graphics::fillSolidRect(double x, double y, double w, double h, QColor colour) {
    QPainter& p = painter();
    p.setRenderHint(QPainter::Antialiasing, false);
    if (w > 0 && h > 0) p.fillRect(QRectF(x, y, w, h), colour);
    p.setRenderHint(QPainter::Antialiasing, smooth_);
}
void Graphics::fillGradRect(double x, double y, double w, double h, double angle, QColor from, QColor to, double focus) {
    QPainter& p = painter();
    if (w <= 0 || h <= 0) return;
    const double a = angle * M_PI / 180, c = std::cos(a), s = std::sin(a), half = (w * std::abs(c) + h * std::abs(s)) / 2;
    const QPointF middle(x + w / 2, y + h / 2), way(c * half, s * half); // up to where the corners are
    QLinearGradient g(middle - way, middle + way);
    focus = std::clamp(std::isnan(focus) ? 1 : focus, 0.0, 1.0);
    g.setColorAt(0, focus > 0 ? from : to);
    g.setColorAt(1, focus < 1 ? from : to);
    if (focus > 0 && focus < 1) g.setColorAt(focus, to);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(QRectF(x, y, w, h), g);
    p.setRenderHint(QPainter::Antialiasing, smooth_);
}
void Graphics::fillRoundRect(double x, double y, double w, double h, double arcWidth, double arcHeight, QColor colour) { fill(colour, [&](QPainter& p) { p.drawRoundedRect(QRectF(x, y, w, h), arcWidth, arcHeight); }); }
void Graphics::fillEllipse(double x, double y, double w, double h, QColor colour) { fill(colour, [&](QPainter& p) { p.drawEllipse(QRectF(x, y, w, h)); }); }
void Graphics::fillPolygon(QColor colour, int mode, const QPolygonF& points) { fill(colour, [&](QPainter& p) { p.drawPolygon(points, mode == 1 ? Qt::WindingFill : Qt::OddEvenFill); }); }
void Graphics::drawRect(double x, double y, double w, double h, double line, QColor colour) {
    if (!smooth_) return stroke(line, colour, [&](QPainter& p) { p.drawRect(QRectF(x, y, w, h)); });
    if (line <= 0) return;
    const double o = 0.5 - line / 2, i = 0.5 + line / 2; // as an area, whose corners are sharp
    QPainterPath path;
    path.addRect(QRectF(QPointF(x + o, y + o), QPointF(x + w + i, y + h + i)));
    if (w > line && h > line) path.addRect(QRectF(QPointF(x + i, y + i), QPointF(x + w + o, y + h + o)));
    fill(colour, [&](QPainter& p) { p.drawPath(path); });
}
void Graphics::drawRoundRect(double x, double y, double w, double h, double arcWidth, double arcHeight, double line, QColor colour) {
    stroke(line, colour, [&](QPainter& p) { p.drawRoundedRect(QRectF(x, y, w, h), arcWidth, arcHeight); });
}
void Graphics::drawEllipse(double x, double y, double w, double h, double line, QColor colour) { stroke(line, colour, [&](QPainter& p) { p.drawEllipse(QRectF(x, y, w, h)); }); }
void Graphics::drawPolygon(QColor colour, double line, const QPolygonF& points) { stroke(line, colour, [&](QPainter& p) { p.drawPolygon(points); }); }
void Graphics::drawLine(double x1, double y1, double x2, double y2, double line, QColor colour) { stroke(line, colour, [&](QPainter& p) { p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); }); }

void Graphics::drawImage(const Bitmap& image, const QRectF& to, const QRectF& from, double angle, int alpha) {
    QPainter& p = painter();
    if (to.width() <= 0 || to.height() <= 0 || from.width() <= 0 || from.height() <= 0) return;
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, !nearest_);
    if (alpha < 255) p.setOpacity(p.opacity() * std::clamp(alpha, 0, 255) / 255.0);
    if (angle != 0) { p.translate(to.center()); p.rotate(angle); p.translate(-to.center()); }
    const double ratio = p.device()->devicePixelRatioF();
    const QSize size = (to.size() * ratio).toSize();
    const QRect part = from.toRect();
    // Qt looks at four pixels for each, which is too few for much smaller ones
    if (!nearest_ && part == from && image.image().rect().contains(part) && (size.width() * 2 <= part.width() || size.height() * 2 <= part.height()) && !size.isEmpty()) p.drawImage(to, image.scaled(part, size));
    else p.drawImage(to, image.image(), from);
    p.restore();
}

// Text

namespace {
struct Laid { QString text; double width; int start, length; }; // text: without what ends the line

std::vector<Laid> lay(const QString& text, const QFont& font, double width, bool wrap) {
    std::vector<Laid> out;
    const QFontMetricsF m(font);
    int start = 0;
    for (const QString& paragraph : text.split('\n')) {
        if (!wrap || paragraph.isEmpty()) out.push_back({paragraph, m.horizontalAdvance(paragraph), start, int(paragraph.size())});
        else {
            QTextLayout layout(paragraph, font);
            QTextOption o;
            o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(o);
            layout.beginLayout();
            for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
                line.setLineWidth(std::max(1.0, width));
                QString part = paragraph.mid(line.textStart(), line.textLength());
                while (part.endsWith(' ')) part.chop(1);
                out.push_back({part, m.horizontalAdvance(part), start + line.textStart(), line.textLength()});
            }
            layout.endLayout();
        }
        start += int(paragraph.size()) + 1;
    }
    return out;
}

// Takes out the & that mark keys, and says where they were
QString unmarked(const QString& text, std::vector<int>& marks) {
    QString out;
    for (int i = 0; i < text.size(); ++i) {
        const bool last = i + 1 == text.size();
        if (text[i] != '&') out += text[i];
        else if (!last && text[i + 1] == '&') out += text[++i];
        else if (!last) marks.push_back(int(out.size()));
    }
    return out;
}
QString oneLine(QString text) { return text.remove('\r').replace('\n', ' '); }
QString lines(QString text) { return text.replace("\r\n", "\n").replace('\r', '\n').replace('\t', "        "); }

struct Placing { double width, height, line, ascent; std::vector<Laid> lines; }; // height: of all lines
Placing place(const QString& text, const QFont& font, double width, bool wrap) {
    const QFontMetricsF m(font);
    Placing p{0, 0, std::ceil(m.height()), m.ascent(), lay(text, font, width, wrap)};
    for (auto& l : p.lines) p.width = std::max(p.width, l.width);
    p.height = p.line * double(p.lines.size());
    return p;
}
double shift(double room, double size, int alignment) { return alignment == 1 ? (room - size) / 2 : alignment == 2 ? room - size : 0; }
} // namespace

void Graphics::drawText(const QString& text, const Font& font, QColor colour, const QRectF& in, uint32_t flags) {
    QPainter& p = painter();
    if (flags & CalcRect || in.width() <= 0 || in.height() <= 0) return;
    std::vector<int> marks;
    QString shown = flags & SingleLine ? oneLine(text) : lines(text);
    if (!(flags & NoPrefix)) shown = unmarked(shown, marks);
    if (flags & HidePrefix) marks.clear();
    const QFontMetricsF m(font.font());
    Placing all = place(shown, font.font(), in.width(), (flags & WordBreak) && !(flags & SingleLine));
    const auto elide = flags & PathEllipsis ? Qt::ElideMiddle : Qt::ElideRight;
    if (flags & (EndEllipsis | WordEllipsis | PathEllipsis)) {
        const size_t fit = size_t(std::max(1.0, std::floor(in.height() / all.line)));
        if (all.lines.size() > fit && flags & EndEllipsis) { // the last that fits says that there is more
            Laid& last = all.lines[fit - 1];
            last.text += QChar(0x2026);
            last.width = m.horizontalAdvance(last.text);
            all.lines.resize(fit);
        }
        for (auto& l : all.lines) if (l.width > in.width()) { l.text = m.elidedText(l.text, elide, in.width()); l.width = m.horizontalAdvance(l.text); }
    }
    p.save();
    if (!(flags & TextNoClip)) p.setClipRect(in, Qt::IntersectClip);
    p.setFont(font.font());
    p.setPen(colour);
    // As GDI does, several lines always begin at the top
    double y = in.y() + (flags & SingleLine ? shift(in.height(), all.line, flags & VCenter ? 1 : flags & Bottom ? 2 : 0) : 0);
    for (auto& l : all.lines) {
        const double x = in.x() + shift(in.width(), l.width, flags & Center ? 1 : flags & (Right | TextRightToLeft) ? 2 : 0);
        p.drawText(QPointF(x, y + all.ascent), l.text);
        for (const int mark : marks)
            if (mark >= l.start && mark < l.start + l.length && mark - l.start < l.text.size()) {
                const double from = m.horizontalAdvance(l.text.left(mark - l.start)), to = m.horizontalAdvance(l.text.left(mark - l.start + 1));
                p.fillRect(QRectF(x + from, std::round(y + all.ascent + m.underlinePos()), to - from, std::max(1.0, std::round(m.lineWidth()))), colour);
            }
        y += all.line;
    }
    p.restore();
}

void Graphics::drawString(const QString& text, const Font& font, QColor colour, const QRectF& in, uint32_t flags) {
    QPainter& p = painter();
    const int across = int(flags >> 28 & 3), down = int(flags >> 24 & 3), trimming = int(flags >> 20 & 7);
    const bool endless = in.width() <= 0; // GDI+ takes no width for as much as it needs
    const QFontMetricsF m(font.font());
    Placing all = place(lines(text), font.font(), in.width(), !(flags & NoWrap) && !endless);
    if (in.height() > 0) { // what does not fit is left out
        const double fit = flags & LineLimit ? std::floor(in.height() / all.line) : std::ceil(in.height() / all.line);
        if (all.lines.size() > size_t(std::max(1.0, fit)) && !(flags & NoClip && trimming == 0)) {
            all.lines.resize(size_t(std::max(1.0, fit)));
            if (trimming >= 3) { all.lines.back().text += QChar(0x2026); all.lines.back().width = m.horizontalAdvance(all.lines.back().text); }
        }
        all.height = all.line * double(all.lines.size());
    }
    if (!endless && trimming) for (auto& l : all.lines) if (l.width > in.width()) {
        l.text = trimming < 3 ? m.elidedText(l.text, Qt::ElideRight, in.width() + m.horizontalAdvance(QChar(0x2026))).remove(QChar(0x2026)) : m.elidedText(l.text, trimming == 5 ? Qt::ElideMiddle : Qt::ElideRight, in.width());
        l.width = m.horizontalAdvance(l.text);
    }
    p.save();
    if (!(flags & NoClip) && !endless && in.height() > 0) p.setClipRect(in, Qt::IntersectClip);
    p.setFont(font.font());
    p.setPen(colour);
    double y = in.y() + shift(in.height(), all.height, down);
    for (auto& l : all.lines) {
        p.drawText(QPointF(in.x() + shift(endless ? 0 : in.width(), l.width, flags & RightToLeft ? (across == 0 ? 2 : across == 2 ? 0 : 1) : across), y + all.ascent), l.text);
        y += all.line;
    }
    p.restore();
}

Graphics::Measure Graphics::measureString(const QString& text, const Font& font, const QRectF& in, uint32_t flags) {
    const Placing all = place(lines(text), font.font(), in.width(), !(flags & NoWrap) && in.width() > 0);
    Measure m{0, 0, all.width, all.height, int(all.lines.size()), int(text.size())};
    if (in.height() > 0 && all.height > in.height()) {
        m.lines = std::max(1, int(flags & LineLimit ? in.height() / all.line : std::ceil(in.height() / all.line)));
        m.lines = std::min(m.lines, int(all.lines.size()));
        m.height = in.height();
        m.characters = all.lines[size_t(m.lines) - 1].start + all.lines[size_t(m.lines) - 1].length;
    }
    if (in.width() > 0) m.width = std::min(m.width, in.width());
    m.x = in.x() + shift(in.width(), m.width, int(flags >> 28 & 3));
    m.y = in.y() + shift(in.height(), m.height, int(flags >> 24 & 3));
    return m;
}
double Graphics::textWidth(const QString& text, const Font& font, bool exact) {
    const double w = QFontMetricsF(font.font()).horizontalAdvance(text);
    return exact ? w : std::ceil(w);
}
std::vector<Graphics::Line> Graphics::wrap(const QString& text, const Font& font, double width) {
    std::vector<Line> out;
    for (auto& l : lay(lines(text), font.font(), width, true)) out.push_back({l.text, std::ceil(l.width)});
    return out;
}

} // namespace lv::ui::script
