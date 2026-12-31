#include "icons.h"

#include <QPainter>
#include <QPainterPath>

#include <cmath>
#include <map>

namespace lv::ui {
namespace {

// Draws on 16 by 16, in one colour
struct Pen {
    QPainter& p;
    QColor colour;

    void line(const QPolygonF& points, double width = 1.4) const { p.setPen(QPen(colour, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); p.drawPolyline(points); }
    void path(const QPainterPath& all, double width = 1.4) const { p.setPen(QPen(colour, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); p.drawPath(all); }
    void ring(double x, double y, double r, double width = 1.4) const { QPainterPath a; a.addEllipse({x, y}, r, r); path(a, width); }
    void arc(double x, double y, double r, double from, double by, double width = 1.4) const { // in degrees, counterclockwise from the right
        QPainterPath a;
        const QRectF box(x - r, y - r, 2 * r, 2 * r);
        a.arcMoveTo(box, from);
        a.arcTo(box, from, by);
        path(a, width);
    }
    void box(double x, double y, double w, double h) const { line({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, {x, y}}); }
    void full(const QPolygonF& points) const { p.setPen(Qt::NoPen); p.setBrush(colour); p.drawPolygon(points); }
    void bar(double x, double y, double w, double h) const { full({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}); }
    void dot(double x, double y, double r) const { p.setPen(Qt::NoPen); p.setBrush(colour); p.drawEllipse(QPointF(x, y), r, r); }
    void right(double x, double y, double w, double h) const { full({{x, y}, {x + w, y + h / 2}, {x, y + h}}); }

    // Parts of several
    void plus() const { line({{12.5, 9.5}, {12.5, 14.5}}, 1.6); line({{10, 12}, {15, 12}}, 1.6); }
    void page() const { line({{8.5, 14}, {3, 14}, {3, 2}, {9, 2}, {12, 5}, {12, 7.5}}); line({{9, 2}, {9, 5}, {12, 5}}); }
    void folder(double right, double bottom) const { line({{right, bottom}, {1.8, bottom}, {1.8, 3.2}, {6, 3.2}, {7.5, 5}, {14, 5}, {14, 7.5}}); }
    void rows(double to, int count = 4) const { for (int i = 0; i < count; ++i) line({{2, 3 + i * 3.3}, {to, 3 + i * 3.3}}); }
    void cross(double x, double y, double r) const { line({{x - r, y - r}, {x + r, y + r}}, 1.6); line({{x - r, y + r}, {x + r, y - r}}, 1.6); }
    void lens(double x, double y, double r) const { ring(x, y, r); line({{x + r * 0.75, y + r * 0.75}, {x + r * 0.75 + 3, y + r * 0.75 + 3}}, 1.9); }
    void speaker() const { full({{1.5, 6}, {4, 6}, {7.5, 2.8}, {7.5, 13.2}, {4, 10}, {1.5, 10}}); }
    void back() const { // an arrow that turns to the left
        QPainterPath a;
        a.moveTo(3, 6);
        a.lineTo(9.5, 6);
        a.arcTo(QRectF(5.75, 6, 7.5, 7), 90, -180);
        a.lineTo(6, 13);
        path(a, 1.6);
        full({{6, 2.4}, {6, 9.6}, {1.5, 6}});
    }
};
void flip(QPainter& p) { p.translate(16, 0); p.scale(-1, 1); }

const std::map<QString, void (*)(const Pen&)>& pictures() {
    using P = const Pen&;
    static const std::map<QString, void (*)(P)> all{
        {"File / Open", [](P d) { d.line({{1.8, 13}, {1.8, 3.2}, {6, 3.2}, {7.5, 5}, {12.5, 5}, {12.5, 7}}); d.line({{1.8, 13}, {4.3, 7}, {15, 7}, {12.5, 13}, {1.8, 13}}); }},
        {"File / Add files", [](P d) { d.page(); d.plus(); }},
        {"File / Add folder", [](P d) { d.folder(8.5, 13); d.plus(); }},
        {"File / Add location", [](P d) { // the globe
            d.arc(7, 7.5, 5.6, 15, 285);
            QPainterPath a;
            a.addEllipse(QPointF(7, 7.5), 2.5, 5.6);
            d.path(a, 1.1);
            d.line({{1.6, 7.5}, {12.4, 7.5}}, 1.1);
            d.p.setCompositionMode(QPainter::CompositionMode_Clear);
            d.bar(9, 8.4, 7, 7.6);
            d.p.setCompositionMode(QPainter::CompositionMode_SourceOver);
            d.plus();
        }},
        {"File / New playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {8, 9.6}}); d.line({{2, 12.9}, {8, 12.9}}); d.plus(); }},
        {"File / Load playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.line({{12, 14.5}, {12, 9.5}}, 1.6); d.full({{8.8, 11}, {15.2, 11}, {12, 7.2}}); }},
        {"File / Save playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.line({{12, 7.5}, {12, 12}}, 1.6); d.full({{8.8, 11}, {15.2, 11}, {12, 14.8}}); }},
        {"File / Remove playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.line({{8.8, 11.2}, {15, 11.2}}, 1.8); }},
        {"File / Restore removed playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.arc(12, 11.8, 2.6, -60, 210, 1.5); d.full({{7.8, 11.4}, {11.6, 11.4}, {9.6, 14.8}}); }},
        {"File / Rename playlist", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.line({{9.5, 14}, {14, 8}}, 2.2); }},
        {"File / Preferences", [](P d) { // a cogwheel
            for (int i = 0; i < 8; ++i) { const double a = i * M_PI / 4; d.line({{8 + 4.8 * std::cos(a), 8 + 4.8 * std::sin(a)}, {8 + 6.2 * std::cos(a), 8 + 6.2 * std::sin(a)}}, 2.4); }
            d.ring(8, 8, 4.4, 1.6);
            d.dot(8, 8, 1.5);
        }},
        {"File / Exit", [](P d) { d.line({{9, 2.5}, {2.5, 2.5}, {2.5, 13.5}, {9, 13.5}}); d.line({{6.5, 8}, {11.5, 8}}, 1.6); d.right(10.7, 4.6, 4.3, 6.8); }},
        {"Edit / Undo", [](P d) { d.back(); }},
        {"Edit / Redo", [](P d) { flip(d.p); d.back(); }},
        {"Edit / Clear", [](P d) { d.rows(13.5, 2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.cross(12, 12, 2.4); }},
        {"Edit / Select all", [](P d) { for (int i = 0; i < 3; ++i) { d.bar(1.5, 2 + i * 4.4, 13, 3.2); } }},
        {"Edit / Search", [](P d) { d.lens(6.5, 6.5, 4.6); }},
        {"Edit / Remove duplicates", [](P d) { d.line({{5, 5}, {5, 2}, {13.5, 2}, {13.5, 8}, {11.5, 8}}); d.box(2, 5, 8.5, 8.5); d.line({{4, 9.25}, {8.5, 9.25}}, 1.6); }},
        {"Edit / Remove dead items", [](P d) { d.page(); d.cross(12, 12, 2.4); }},
        {"Edit / Sort / Sort by", [](P d) { d.line({{2, 3}, {4, 3}}); d.line({{2, 6.3}, {5.5, 6.3}}); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {8.5, 12.9}}); d.line({{12, 2.5}, {12, 11}}, 1.6); d.full({{9, 9.8}, {15, 9.8}, {12, 14}}); }},
        {"Edit / Sort / Reverse", [](P d) { d.line({{4.5, 14}, {4.5, 5}}, 1.6); d.full({{1.5, 6}, {7.5, 6}, {4.5, 1.8}}); d.line({{11.5, 2}, {11.5, 11}}, 1.6); d.full({{8.5, 10}, {14.5, 10}, {11.5, 14.2}}); }},
        {"Edit / Sort / Randomize", [](P d) { d.box(2.5, 2.5, 11, 11); for (const double x : {5.3, 10.7}) for (const double y : {5.3, 10.7}) d.dot(x, y, 1.1); d.dot(8, 8, 1.1); }}, // a die
        {"Selection / Remove", [](P d) { d.bar(1.5, 2, 13, 3.2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.cross(12, 11.4, 2.4); }},
        {"Selection / Crop", [](P d) { d.line({{4.5, 1.5}, {4.5, 11.5}, {14.5, 11.5}}, 1.5); d.line({{1.5, 4.5}, {11.5, 4.5}, {11.5, 14.5}}, 1.5); }},
        {"Selection / Send to new playlist", [](P d) { d.bar(1.5, 2, 13, 3.2); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.plus(); }},
        {"Selection / Add to playback queue", [](P d) { d.right(1.5, 1.5, 5, 6); d.line({{9, 4.5}, {14, 4.5}}); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.plus(); }},
        {"Selection / Open containing folder", [](P d) { d.folder(8.5, 13); d.full({{10, 9.5}, {15, 9.5}, {15, 14.5}}); d.line({{9.5, 15}, {13.5, 11}}, 1.5); }},
        {"Selection / Properties", [](P d) { d.page(); d.ring(11.8, 11.8, 3); d.dot(11.8, 11.8, 1); }},
        {"Playback / Clear playback queue", [](P d) { d.right(1.5, 1.5, 5, 6); d.line({{9, 4.5}, {14, 4.5}}); d.line({{2, 9.6}, {7, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.cross(12, 12, 2.4); }},
        {"View / Always on Top", [](P d) { d.line({{8, 10}, {8, 14.5}}); d.line({{3.5, 10}, {12.5, 10}}, 1.6); d.full({{5.5, 2}, {10.5, 2}, {10.2, 6}, {11.8, 9.5}, {4.2, 9.5}, {5.8, 6}}); }},
        {"View / Show or hide the window", [](P d) { d.box(2, 3, 12, 10); d.bar(2, 3, 12, 2.6); }},
        {"View / Console", [](P d) { d.box(1.8, 2.5, 12.4, 11); d.line({{4.5, 5.8}, {7, 8}, {4.5, 10.2}}); d.line({{8.5, 10.6}, {11.5, 10.6}}); }},
        {"View / Internet Radio", [](P d) { d.dot(8, 7, 1.6); d.line({{8, 7}, {8, 14}}, 1.6); for (const double r : {3.6, 6.2}) { d.arc(8, 7, r, -45, 90); d.arc(8, 7, r, 135, 90); } }},
        {"View / Playlist Manager", [](P d) { for (int i = 0; i < 3; ++i) { d.dot(3, 3.5 + i * 4.5, 1.2); d.line({{6.5, 3.5 + i * 4.5}, {14, 3.5 + i * 4.5}}); } }},
        {"View / DSP / Equalizer", [](P d) { const double at[] = {9.5, 4.5, 7}; for (int i = 0; i < 3; ++i) { d.line({{3.5 + i * 4.5, 2}, {3.5 + i * 4.5, 14}}); d.bar(1.8 + i * 4.5, at[i], 3.4, 2.4); } }},
        {"View / Visualizations / Spectrum", [](P d) { const double h[] = {6, 11, 8, 4}; for (int i = 0; i < 4; ++i) d.bar(2 + i * 3.2, 14 - h[i], 2.4, h[i]); }},
        {"View / Visualizations / Oscilloscope", [](P d) { QPainterPath a; a.moveTo(1.5, 8); a.cubicTo(4, -1.5, 5.8, -1.5, 8, 8); a.cubicTo(10.2, 17.5, 12, 17.5, 14.5, 8); d.path(a, 1.6); }},
        {"View / Visualizations / VU meter", [](P d) { d.arc(8, 12, 6.2, 0, 180, 1.6); d.line({{8, 12}, {11, 7}}, 1.6); d.dot(8, 12, 1.4); }},
        {"View / Layout / Enable layout editing mode", [](P d) { d.box(2, 3, 12, 10); d.line({{6.5, 3}, {6.5, 13}}); d.line({{6.5, 8.5}, {14, 8.5}}); }},
        {"Playback / Stop", [](P d) { d.bar(3.5, 3.5, 9, 9); }},
        {"Playback / Play", [](P d) { d.right(4, 2.5, 9.5, 11); }},
        {"Playback / Pause", [](P d) { d.bar(3.5, 3, 3.2, 10); d.bar(9.3, 3, 3.2, 10); }},
        {"Playback / Play or pause", [](P d) { d.right(1.5, 3, 7, 10); d.bar(9.8, 3, 1.9, 10); d.bar(13, 3, 1.9, 10); }},
        {"Playback / Previous", [](P d) { flip(d.p); d.right(3, 3, 8, 10); d.bar(11, 3, 2, 10); }},
        {"Playback / Next", [](P d) { d.right(3, 3, 8, 10); d.bar(11, 3, 2, 10); }},
        {"Playback / Random", [](P d) {
            for (const bool up : {false, true}) {
                const auto y = [up](double v) { return up ? 16 - v : v; };
                QPainterPath a;
                a.moveTo(1.5, y(4.5));
                a.cubicTo(6.5, y(4.5), 7, y(11.5), 11.5, y(11.5));
                d.right(11, y(11.5) - 2.5, 4, 5);
                d.path(a, 1.6);
            }
        }},
        {"Playback / Stop after current", [](P d) { d.right(1.5, 3, 6.5, 10); d.bar(9.5, 5.2, 5.6, 5.6); }},
        {"Playback / Playback follows cursor", [](P d) { d.full({{2, 1.5}, {2, 11}, {4.4, 9}, {6, 12.3}, {7.8, 11.4}, {6.3, 8.3}, {9, 8}}); d.right(10, 7.5, 5, 7); }},
        {"Playback / Cursor follows playback", [](P d) { d.right(1.5, 1.8, 5, 7); d.full({{8, 4}, {8, 13.5}, {10.4, 11.5}, {12, 14.8}, {13.8, 13.9}, {12.3, 10.8}, {15, 10.5}}); }},
        {"Playback / Volume up", [](P d) { d.speaker(); d.line({{9.8, 8}, {14.6, 8}}, 1.6); d.line({{12.2, 5.6}, {12.2, 10.4}}, 1.6); }},
        {"Playback / Volume down", [](P d) { d.speaker(); d.line({{9.8, 8}, {14.6, 8}}, 1.6); }},
        {"Playback / Mute", [](P d) { d.speaker(); d.cross(12.2, 8, 2.2); }},
        {"Library / Album List", [](P d) { for (const double y : {3.0, 8.0, 13.0}) d.line({{y == 3 ? 2.0 : 7.0, y}, {14, y}}); d.line({{3.5, 5}, {3.5, 13}, {5, 13}}, 1.1); d.line({{3.5, 8}, {5, 8}}, 1.1); }},
        {"Library / Facets", [](P d) { d.box(1.8, 2.5, 12.4, 11); d.line({{1.8, 5.5}, {14.2, 5.5}}); d.line({{5.9, 2.5}, {5.9, 13.5}}); d.line({{10.1, 2.5}, {10.1, 13.5}}); }},
        {"Library / Search", [](P d) { d.line({{2, 3}, {13.5, 3}}); d.line({{2, 6.3}, {5, 6.3}}); d.line({{2, 9.6}, {5, 9.6}}); d.line({{2, 12.9}, {7, 12.9}}); d.lens(9.6, 8.6, 2.7); }},
        {"Library / Rescan folders", [](P d) { for (const double a : {0.0, 180.0}) { d.p.save(); d.p.translate(8, 8); d.p.rotate(a); d.arc(0, 0, 5.4, 20, 125, 1.6); d.full({{2.4, -1.6}, {7.6, -1.6}, {5.6, 2.4}}); d.p.restore(); } }},
        {"Library / Configure", [](P d) { d.folder(7, 13); d.ring(11.5, 11.5, 2.2); for (int i = 0; i < 6; ++i) { const double a = i * M_PI / 3; d.line({{11.5 + 3 * std::cos(a), 11.5 + 3 * std::sin(a)}, {11.5 + 3.5 * std::cos(a), 11.5 + 3.5 * std::sin(a)}}, 1.5); } }},
        {"Help / Title formatting help", [](P d) { d.ring(4.6, 4.6, 2.3); d.ring(11.4, 11.4, 2.3); d.line({{12.6, 2.4}, {3.4, 13.6}}, 1.6); }},
        {"Help / Search query syntax", [](P d) { d.lens(6.8, 6.8, 5.2); d.arc(6.8, 5.6, 1.7, 180, -225, 1.3); d.line({{6.8, 7.2}, {6.8, 7.9}}, 1.3); d.dot(6.8, 9.6, 0.8); }},
        {"Help / About", [](P d) { d.ring(8, 8, 6); d.dot(8, 4.9, 1); d.line({{8, 7.5}, {8, 11.5}}, 1.7); }},
    };
    return all;
}
} // namespace

QIcon commandIcon(const QString& command, const QColor& colour) {
    const auto i = pictures().find(command);
    if (i == pictures().end()) return {};
    QPixmap picture(64, 64);
    picture.fill(Qt::transparent);
    QPainter p(&picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(4, 4);
    i->second({p, colour});
    p.end();
    return QIcon(picture);
}

} // namespace lv::ui
