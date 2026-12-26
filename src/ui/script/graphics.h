// Drawing for scripts: the calls of GDI and GDI+ that they were written for, on QPainter and QImage.
//
// Colours are 0xAARRGGBB. Flags are those of Windows. See docs/scripted-panels.md for what differs.
#pragma once
#include "value.h"

#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPolygonF>

#include <atomic>
#include <span>

namespace lv::ui::script {

QColor colourOf(double argb); // also of the negative numbers that bit operations in JavaScript give
inline double argb(const QColor& c) { return double(c.rgba()); }

class Font : public HostObject {
public:
    static constexpr char kKind[] = "GdiFont";
    enum Style { Bold = 1, Italic = 2, Underline = 4, Strikeout = 8 };
    Font(const QString& name, double pixels, int style); // throws Error
    explicit Font(const QFont& font);
    const char* kind() const override { return kKind; }
    const QFont& font() const { return font_; }
    QString name() const { return name_; }
    int size() const;   // in pixels
    int height() const; // of a line
    int style() const;

private:
    QFont font_;
    QString name_; // as it was asked for, though another may stand in for it
};

// How much memory the pictures of one panel take, and how much they may
struct PictureMemory {
    static constexpr qint64 kMost = 512ll << 20;
    std::atomic<qint64> used{0};
};
using PictureMemoryRef = std::shared_ptr<PictureMemory>;

class Graphics;

class Bitmap : public HostObject {
public:
    static constexpr char kKind[] = "GdiBitmap";
    static constexpr int kLongest = 16384; // side
    Bitmap(QImage image, PictureMemoryRef memory); // these throw Error if it is too large
    Bitmap(int width, int height, PictureMemoryRef memory);
    ~Bitmap() override;
    const char* kind() const override { return kKind; }
    const QImage& image() const { return image_; }
    int width() const { return image_.width(); }
    int height() const { return image_.height(); }

    std::shared_ptr<Graphics> graphics();             // to draw on it, until release()
    void release(Graphics& graphics);
    std::shared_ptr<Bitmap> clone(int x, int y, int w, int h) const; // what is outside is transparent
    std::shared_ptr<Bitmap> resized(int w, int h, int mode) const;   // mode: as setInterpolation()
    std::shared_ptr<Bitmap> faded(int alpha) const;
    std::shared_ptr<Bitmap> inverted() const;
    void mask(const Bitmap& mask); // of the same size: black keeps, white removes
    void blur(int radius);
    void rotateFlip(int mode);
    struct Shade { double colour, part; }; // part: of the picture, up to 1
    std::vector<Shade> colours(int most) const; // the most frequent ones
    // A part of it at another size, kept for the next time
    const QImage& scaled(const QRect& part, const QSize& size) const;

private:
    void changed() { scaled_ = {}; }
    QImage image_;
    PictureMemoryRef memory_;
    qint64 bytes_ = 0;
    std::weak_ptr<Graphics> graphics_;
    mutable QImage scaled_;
    mutable QRect scaledPart_;
};

class RawBitmap : public HostObject { // the same picture without transparency, which is all that GDI knew
public:
    static constexpr char kKind[] = "GdiRawBitmap";
    explicit RawBitmap(const Bitmap& from, PictureMemoryRef memory) : bitmap(from.image().convertToFormat(QImage::Format_RGB32), std::move(memory)) {}
    const char* kind() const override { return kKind; }
    Bitmap bitmap;
};

class Graphics : public HostObject {
public:
    static constexpr char kKind[] = "GdiGraphics";
    // Of DrawString: these, and above them alignment << 28, vertical alignment << 24 and trimming << 20
    enum StringFlags { RightToLeft = 0x1, NoWrap = 0x1000, LineLimit = 0x2000, NoClip = 0x4000 };
    enum TextFlags { Center = 0x1, Right = 0x2, VCenter = 0x4, Bottom = 0x8, WordBreak = 0x10, SingleLine = 0x20, ExpandTabs = 0x40, TextNoClip = 0x100, CalcRect = 0x400,
                     NoPrefix = 0x800, PathEllipsis = 0x4000, EndEllipsis = 0x8000, TextRightToLeft = 0x20000, WordEllipsis = 0x40000, HidePrefix = 0x100000 };

    explicit Graphics(QPainter* painter) : p_(painter) {}
    const char* kind() const override { return kKind; }
    void end() { p_ = nullptr; own_.reset(); } // calls after this throw

    void setSmoothing(int mode);     // 2 and 4: on
    void setInterpolation(int mode); // 5: nearest neighbour; others are smooth
    void fillSolidRect(double x, double y, double w, double h, QColor colour);
    void fillGradRect(double x, double y, double w, double h, double angle, QColor from, QColor to, double focus = 1);
    void fillRoundRect(double x, double y, double w, double h, double arcWidth, double arcHeight, QColor colour);
    void fillEllipse(double x, double y, double w, double h, QColor colour);
    void fillPolygon(QColor colour, int mode, const QPolygonF& points);
    void drawRect(double x, double y, double w, double h, double line, QColor colour);
    void drawRoundRect(double x, double y, double w, double h, double arcWidth, double arcHeight, double line, QColor colour);
    void drawEllipse(double x, double y, double w, double h, double line, QColor colour);
    void drawPolygon(QColor colour, double line, const QPolygonF& points);
    void drawLine(double x1, double y1, double x2, double y2, double line, QColor colour);
    void drawImage(const Bitmap& image, const QRectF& to, const QRectF& from, double angle = 0, int alpha = 255); // angle: in degrees, around the middle
    void drawText(const QString& text, const Font& font, QColor colour, const QRectF& in, uint32_t flags);
    void drawString(const QString& text, const Font& font, QColor colour, const QRectF& in, uint32_t flags);

    struct Measure { double x = 0, y = 0, width = 0, height = 0; int lines = 0, characters = 0; };
    static Measure measureString(const QString& text, const Font& font, const QRectF& in, uint32_t flags);
    static double textWidth(const QString& text, const Font& font, bool exact = false);
    static int textHeight(const Font& font) { return font.height(); }
    struct Line { QString text; double width; };
    static std::vector<Line> wrap(const QString& text, const Font& font, double width);

private:
    friend class Bitmap;
    QPainter& painter() const;
    template <class F> void stroke(double line, QColor colour, F draw);
    template <class F> void fill(QColor colour, F draw);
    QPainter* p_;
    std::unique_ptr<QPainter> own_; // for a picture
    bool smooth_ = false, nearest_ = false;
};

} // namespace lv::ui::script
