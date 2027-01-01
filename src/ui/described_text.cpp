#include "described_text.h"
#include "controller.h"

#include <QAbstractScrollArea>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QStyle>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace lv::ui {

using bridge::ViewEvent, bridge::ViewLine;

namespace {
constexpr int kLeftAlone = 4000; // ms after the user has scrolled
constexpr int kScroll = 250;     // ms that it takes to the next line
constexpr int kEdge = 12;
} // namespace

// The lines themselves. How high they are is only computed for another width or font
class DescribedText::Lines : public QAbstractScrollArea {
public:
    struct Row { ViewLine line; QString text, below; int top = 0, height = 0, first = 0; }; // first: how much of it is text
    std::function<void(double)> seek;
    std::function<void(QContextMenuEvent*)> menu;
    std::vector<Row> rows;
    QString title;
    bool timed = false;
    int from = -1, to = -1; // what is due

    explicit Lines(QWidget* parent) : QAbstractScrollArea(parent) {
        setObjectName("described_lines");
        setFrameShape(QFrame::NoFrame);
        setFocusPolicy(Qt::StrongFocus);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        viewport()->setBackgroundRole(QPalette::Base);
        viewport()->setAutoFillBackground(true);
        viewport()->setMouseTracking(true);
        scroll_.setDuration(kScroll);
        scroll_.setEasingCurve(QEasingCurve::InOutQuad);
        connect(&scroll_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { verticalScrollBar()->setValue(v.toInt()); });
        connect(verticalScrollBar(), &QScrollBar::actionTriggered, this, [this] { // only by the user
            scroll_.stop();
            alone_.start();
        });
        alone_.setSingleShot(true);
        alone_.setInterval(kLeftAlone);
        connect(&alone_, &QTimer::timeout, this, [this] { if (verticalScrollBar()->isSliderDown()) alone_.start(); else follow(true); });
    }
    bool follows() const { return timed && !alone_.isActive(); }

    void set(ViewEvent& e) {
        const bool same = title == qt(e.title) && rows.size() == e.lines.size() && std::equal(rows.begin(), rows.end(), e.lines.begin(), [](auto& a, auto& b) { return a.line.text == b.text; });
        title = qt(e.title);
        rows.clear();
        timed = false;
        for (auto& l : e.lines) {
            timed |= l.from >= 0;
            Row r{std::move(l), {}, {}};
            r.text = qt(r.line.text);
            r.below = qt(r.line.below);
            rows.push_back(std::move(r));
        }
        from = to = -1;
        scroll_.stop();
        if (!same) alone_.stop();
        arrange();
        if (!same) verticalScrollBar()->setValue(0);
        setAccessibleName(title);
    }
    void due(int first, int last) {
        if (first == from && last == to) return;
        from = first;
        to = last;
        viewport()->update();
        follow(true);
    }
    void follow(bool smooth) {
        if (!follows() || from < 0 || from >= int(rows.size())) return;
        const Row &a = rows[size_t(from)], &b = rows[size_t(to)];
        const int middle = (a.top + b.top + b.height) / 2, want = std::clamp(middle - viewport()->height() / 2, 0, verticalScrollBar()->maximum()), at = verticalScrollBar()->value();
        if (scroll_.state() == QAbstractAnimation::Running && scroll_.endValue().toInt() == want) return;
        scroll_.stop();
        if (want == at) return;
        // Not for those who have turned such things off, nor across half of the text
        if (!smooth || !isVisible() || std::abs(want - at) > viewport()->height() * 2 || style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this) <= 0) return verticalScrollBar()->setValue(want);
        scroll_.setStartValue(at);
        scroll_.setEndValue(want);
        scroll_.start();
    }
    void resume() { alone_.stop(); follow(true); }
    int rowAt(const QPoint& p) const {
        const int y = p.y() + verticalScrollBar()->value();
        const auto after = std::upper_bound(rows.begin(), rows.end(), y, [](int v, const Row& r) { return v < r.top; });
        return after == rows.begin() || y >= std::prev(after)->top + std::prev(after)->height ? -1 : int(after - rows.begin()) - 1;
    }

protected:
    void resizeEvent(QResizeEvent*) override { arrange(); follow(false); }
    void changeEvent(QEvent* e) override {
        QAbstractScrollArea::changeEvent(e);
        if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange) { arrange(); follow(false); }
    }
    void keyPressEvent(QKeyEvent* e) override {
        auto* bar = verticalScrollBar();
        switch (e->key()) {
        case Qt::Key_Up: return bar->triggerAction(QScrollBar::SliderSingleStepSub);
        case Qt::Key_Down: return bar->triggerAction(QScrollBar::SliderSingleStepAdd);
        case Qt::Key_PageUp: return bar->triggerAction(QScrollBar::SliderPageStepSub);
        case Qt::Key_PageDown: return bar->triggerAction(QScrollBar::SliderPageStepAdd);
        case Qt::Key_Home: return bar->triggerAction(QScrollBar::SliderToMinimum);
        case Qt::Key_End: return bar->triggerAction(QScrollBar::SliderToMaximum);
        default: QAbstractScrollArea::keyPressEvent(e);
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const int row = rowAt(e->pos());
        const bool goes = row >= 0 && rows[size_t(row)].line.from >= 0;
        if (goes != (viewport()->cursor().shape() == Qt::PointingHandCursor)) viewport()->setCursor(goes ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    void mousePressEvent(QMouseEvent* e) override { pressed_ = e->button() == Qt::LeftButton ? rowAt(e->pos()) : -1; }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int row = rowAt(e->pos());
        if (e->button() != Qt::LeftButton || row < 0 || row != std::exchange(pressed_, -1) || rows[size_t(row)].line.from < 0) return;
        const double at = rows[size_t(row)].line.from;
        resume();
        if (seek) seek(at);
    }
    void contextMenuEvent(QContextMenuEvent* e) override { if (menu) menu(e); }
    void paintEvent(QPaintEvent* e) override {
        QPainter p(viewport());
        p.translate(0, -verticalScrollBar()->value());
        const QRect seen = e->rect().translated(0, verticalScrollBar()->value());
        const QColor text = palette().color(QPalette::Text), dim = palette().color(QPalette::PlaceholderText);
        const int width = viewport()->width() - 2 * kEdge, flags = this->flags();
        if (!title.isEmpty() && seen.top() < head_) {
            p.setFont(rows.empty() ? font() : titleFont()); // alone, it says why there is nothing
            p.setPen(rows.empty() ? dim : text);
            p.drawText(QRect(kEdge, kEdge, width, head_), flags, title);
        }
        for (auto i = std::upper_bound(rows.begin(), rows.end(), seen.top(), [](int y, const Row& r) { return y < r.top + r.height; }); i != rows.end() && i->top <= seen.bottom(); ++i) {
            const int n = int(i - rows.begin());
            const bool marked = n >= from && n <= to && from >= 0;
            p.setFont(marked ? bold() : font());
            p.setPen(marked || !timed ? text : dim);
            p.drawText(QRect(kEdge, i->top + gap(), width, i->first), flags, i->text);
            if (i->below.isEmpty()) continue;
            p.setFont(small());
            p.setPen(marked ? text : dim);
            p.drawText(QRect(kEdge, i->top + gap() + i->first, width, i->height), flags, i->below);
        }
    }

private:
    QFont bold() const { QFont f = font(); f.setBold(true); return f; }
    QFont titleFont() const { QFont f = bold(); if (f.pointSizeF() > 0) f.setPointSizeF(f.pointSizeF() * 1.2); return f; }
    QFont small() const { QFont f = font(); if (f.pointSizeF() > 0) f.setPointSizeF(f.pointSizeF() * 0.9); return f; }
    int gap() const { return timed ? std::max(2, fontMetrics().height() / 5) : 0; }
    int flags() const { return int(Qt::TextWordWrap) | int(Qt::TextExpandTabs) | int(Qt::AlignTop) | int(timed || rows.empty() ? Qt::AlignHCenter : Qt::AlignLeft); }
    void arrange() {
        // With the room for bold ones, so that nothing moves once one is due
        const QFontMetrics text(timed ? bold() : font()), below(small()), head(rows.empty() ? font() : titleFont());
        const int width = std::max(viewport()->width() - 2 * kEdge, 20);
        const auto high = [&](const QFontMetrics& m, const QString& s) { return s.isEmpty() ? m.lineSpacing() : std::max(m.lineSpacing(), m.boundingRect(QRect(0, 0, width, 1 << 20), flags(), s).height()); };
        int y = kEdge;
        if (!title.isEmpty()) y += high(head, title) + head.height() / 2;
        head_ = y;
        for (auto& r : rows) {
            r.top = y;
            r.first = high(text, r.text);
            r.height = r.first + (r.below.isEmpty() ? 0 : high(below, r.below)) + 2 * gap();
            y += r.height;
        }
        verticalScrollBar()->setRange(0, std::max(0, y + kEdge - viewport()->height()));
        verticalScrollBar()->setPageStep(viewport()->height());
        verticalScrollBar()->setSingleStep(fontMetrics().lineSpacing());
        viewport()->update();
    }
    QVariantAnimation scroll_;
    QTimer alone_;
    int head_ = 0, pressed_ = -1;
};

DescribedText::DescribedText(std::unique_ptr<DescribedView> view, QWidget* parent)
    : QWidget(parent), view_(std::move(view)), lines_(new Lines(this)), note_(new QLabel), again_(new QPushButton("Try again")), menu_(new DescribedMenu(view_.get(), this)) {
    setObjectName("described_text_panel");
    note_->setObjectName("described_note");
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    note_->setContentsMargins(4, 2, 4, 2);
    note_->hide();
    again_->setObjectName("described_again");
    again_->hide();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(lines_, 1);
    layout->addWidget(note_);
    layout->addWidget(again_, 0, Qt::AlignLeft);
    setFocusProxy(lines_);
    next_.setSingleShot(true);
    next_.setTimerType(Qt::PreciseTimer);
    connect(&next_, &QTimer::timeout, this, &DescribedText::mark);
    connect(again_, &QPushButton::clicked, this, &DescribedText::againWanted);
    lines_->seek = [this](double seconds) { emit seekWanted(seconds); };
    lines_->menu = [this](QContextMenuEvent* e) {
        auto* menu = new QMenu(this);
        const int row = e->reason() == QContextMenuEvent::Mouse ? lines_->rowAt(e->pos()) : lines_->from;
        const auto copy = [this](size_t from, size_t to) {
            QStringList all;
            for (size_t i = from; i < std::min(to, lines_->rows.size()); ++i) { all << lines_->rows[i].text; if (!lines_->rows[i].below.isEmpty()) all << lines_->rows[i].below; }
            QGuiApplication::clipboard()->setText(all.join('\n'));
        };
        menu->addAction("Copy line", this, [=] { copy(size_t(row), size_t(row) + 1); })->setEnabled(row >= 0 && !lines_->rows[size_t(row)].text.isEmpty());
        menu->addAction("Copy all", this, [=] { copy(0, SIZE_MAX); })->setEnabled(!lines_->rows.empty());
        menu_->open(menu, {}, e->globalPos());
    };
    view_->listen([this](ViewEvent& e) {
        if (e.kind == ViewEvent::Lines) { lines_->set(e); mark(); }
        else if (e.kind == ViewEvent::Menu) menu_->take(e);
    }, [this](const QString& problem) {
        paintNote(note_, !problem.isEmpty());
        note_->setText(problem.isEmpty() ? "The component has closed this." : (lines_->rows.empty() ? "This cannot be shown: " : "The component stopped: ") + problem);
        note_->show();
        again_->show();
        emit closed(problem);
    });
}
DescribedText::~DescribedText() { delete menu_; } // it needs the view

void DescribedText::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::PaletteChange) paintNote(note_, note_->property("warning").toBool());
}
int DescribedText::due() const { return lines_->from; }
bool DescribedText::follows() const { return lines_->follows(); }
double DescribedText::now() const { return position_ < 0 || !running_ ? position_ : position_ + double(since_.nsecsElapsed()) / 1e9; }
void DescribedText::setPosition(double seconds, bool running) {
    position_ = std::isfinite(seconds) ? seconds : -1;
    running_ = running;
    since_.start();
    mark();
}
void DescribedText::mark() {
    next_.stop();
    if (!lines_->timed) return;
    const double at = now(), a_bit = 0.005; // timers may be early
    double begun = -1, next = INFINITY;
    for (auto& r : lines_->rows) { // they need not be in order
        if (r.line.from < 0) continue;
        if (r.line.from <= at + a_bit) begun = std::max(begun, r.line.from);
        else next = std::min(next, r.line.from);
    }
    int first = -1, last = -1;
    if (at >= 0 && begun >= 0)
        for (size_t i = 0; i < lines_->rows.size(); ++i) {
            const bool is = lines_->rows[i].line.from == begun;
            if (first < 0) { if (is) first = last = int(i); }
            else if (is && int(i) == last + 1) last = int(i); // such as in two languages
            else break;
        }
    lines_->due(first, last);
    if (running_ && at >= 0 && std::isfinite(next)) next_.start(int(std::clamp(std::ceil((next - at) * 1000), 1.0, 60000.0)));
}

} // namespace lv::ui
