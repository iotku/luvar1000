#include "frame.h"

#include <QApplication>
#include <QBoxLayout>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSplitter>
#include <QStyle>
#include <QStyleOption>

#include <utility>

namespace lv::ui::columns {

namespace { constexpr int kOpen = 150, kClose = 400; } // ms

class Frame::Bar : public QWidget {
public:
    Bar(Frame* frame, QString title) : QWidget(frame), frame_(frame), title_(std::move(title)) { setObjectName("caption"); }
    int thickness() const { return fontMetrics().height() + 6; }
    QSize sizeHint() const override { return {thickness(), thickness()}; }
    QSize minimumSizeHint() const override { return sizeHint(); }
    bool upright() const { return frame_->hidden_ ? frame_->splitter_ == Qt::Horizontal : frame_->beside_; } // a strip at the side, with its text turned

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), palette().color(QPalette::Button));
        p.setPen(palette().color(QPalette::Mid));
        if (upright()) p.drawLine(rect().topRight(), rect().bottomRight()); else p.drawLine(rect().bottomLeft(), rect().bottomRight());
        QRect r = rect();
        if (upright()) { p.translate(width(), 0); p.rotate(90); r = QRect(0, 0, height(), width()); }
        QStyleOption arrow;
        arrow.initFrom(this);
        const int side = r.height() / 2;
        arrow.rect = QRect(r.x() + 5, r.y() + (r.height() - side) / 2, side, side);
        style()->drawPrimitive(frame_->hidden_ ? QStyle::PE_IndicatorArrowRight : QStyle::PE_IndicatorArrowDown, &arrow, &p, this);
        r.adjust(side + 11, 0, -4, 0);
        p.setPen(palette().color(QPalette::ButtonText));
        p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(title_, Qt::ElideRight, r.width()));
    }
    void mousePressEvent(QMouseEvent* e) override { if (e->button() == Qt::LeftButton) frame_->setFolded(!frame_->folded()); }
    void contextMenuEvent(QContextMenuEvent* e) override {
        QMenu menu;
        frame_->fillMenu(&menu);
        menu.exec(e->globalPos());
    }
    void changeEvent(QEvent* e) override {
        if (e->type() == QEvent::FontChange) updateGeometry();
        QWidget::changeEvent(e);
    }

private:
    Frame* const frame_;
    const QString title_;
};

bool Frame::wanted(const QJsonObject& node) { return node["caption"].toBool() || node["hidden"].toBool() || node["locked"].toBool() || node["hides"].toBool(); }
Frame* Frame::around(QWidget* panel) { return panel ? qobject_cast<Frame*>(panel->parentWidget()) : nullptr; }

Frame::Frame(QWidget* panel, const QString& title, const QJsonObject& node, Qt::Orientation splitter, int size)
    : panel_(panel), bar_(new Bar(this, title)), splitter_(splitter), caption_(node["caption"].toBool()), beside_(node["beside"].toBool()), hidden_(node["hidden"].toBool() || node["hides"].toBool()), locked_(node["locked"].toBool()), hides_(node["hides"].toBool()), open_(size) {
    mouse_.setSingleShot(true);
    connect(&mouse_, &QTimer::timeout, this, [this] {
        if (!hides_) return;
        // Not while a menu of it is open or something is dragged, as the mouse is elsewhere then
        if (!hidden_ && (QApplication::activePopupWidget() || QApplication::mouseButtons() != Qt::NoButton)) return mouse_.start(kClose);
        setFolded(!underMouse());
    });
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    l->addWidget(bar_);
    l->addWidget(panel_, 1);
    l->addStretch(0); // after a caption alone
    showParts();
}

void Frame::showParts() {
    bar_->setVisible(caption_ || hidden_); // or there would be no way back
    panel_->setVisible(!hidden_);
    const bool upright = bar_->upright();
    static_cast<QBoxLayout*>(layout())->setDirection(upright ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    bar_->setSizePolicy(upright ? QSizePolicy::Fixed : QSizePolicy::Preferred, upright ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    bar_->update();
}
void Frame::enterEvent(QEnterEvent* e) {
    QWidget::enterEvent(e);
    if (hides_) mouse_.start(kOpen); // not at once: it may only pass by
}
void Frame::leaveEvent(QEvent* e) {
    QWidget::leaveEvent(e);
    if (hides_) mouse_.start(kClose);
}
void Frame::setHidesItself(bool on) {
    hides_ = on;
    mouse_.stop();
    setFolded(on && !underMouse());
}
QSplitter* Frame::splitterAround() const { return qobject_cast<QSplitter*>(parentWidget()); }

void Frame::setFolded(bool on) {
    if (on == hidden_) return;
    auto* s = splitterAround();
    if (on && !(locked_ && open_ > 0)) open_ = size();
    QList<int> sizes = s ? s->sizes() : QList<int>{};
    hidden_ = on;
    showParts();
    if (!s) return;
    arrange(s);
    const int at = s->indexOf(this);
    // The others share what is given or taken by their sizes
    const int change = on ? open_ - bar_->thickness() : -(open_ - bar_->thickness());
    sizes[at] = on ? bar_->thickness() : open_;
    int others = 0;
    const auto gives = [&](int i) { auto* f = qobject_cast<Frame*>(s->widget(i)); return i != at && !(f && (f->hidden_ || f->locked_)); };
    for (int i = 0; i < sizes.size(); ++i) if (gives(i)) others += sizes[i];
    for (int i = 0; i < sizes.size() && others; ++i) if (gives(i)) sizes[i] = std::max(1, sizes[i] + int(qint64(change) * sizes[i] / others));
    s->setSizes(sizes);
}
void Frame::setLocked(bool on) {
    locked_ = on;
    if (!hidden_ && size() > 0) open_ = size();
    if (auto* s = splitterAround()) arrange(s);
}
void Frame::hold(int size) {
    const int least = size < 0 ? 0 : size, most = size < 0 ? QWIDGETSIZE_MAX : size;
    if (splitter_ == Qt::Horizontal) { setMinimumWidth(least); setMaximumWidth(most); }
    else { setMinimumHeight(least); setMaximumHeight(most); }
}
void Frame::arrange(QSplitter* s) {
    // If all kept their size, nothing could fill the window: then the last one gives way
    Frame* last = nullptr;
    bool any = false;
    for (int i = 0; i < s->count(); ++i) {
        auto* f = qobject_cast<Frame*>(s->widget(i));
        if (!f || (!f->hidden_ && !f->locked_)) any = true;
        else if (!f->hidden_) last = f;
    }
    if (!any && !last) { // all hidden: a splitter without any that can grow would not let them come back
        last = qobject_cast<Frame*>(s->widget(s->count() - 1));
    }
    for (int i = 0; i < s->count(); ++i)
        if (auto* f = qobject_cast<Frame*>(s->widget(i))) f->hold(f == last && f->hidden_ ? -1 : f->hidden_ ? f->bar_->thickness() : f->locked_ && f->open_ > 0 && (any || f != last) ? f->open_ : -1);
}
void Frame::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    if (!hidden_ && !locked_ && isVisible()) open_ = size(); // a locked one may only be filling the window
}

int Frame::shownSize(int open) const { return hidden_ ? bar_->thickness() : open; }
void Frame::save(QJsonObject& node) const {
    for (auto& [key, on] : {std::pair{"caption", caption_}, {"beside", beside_}, {"hidden", hidden_ && !hides_}, {"locked", locked_}, {"hides", hides_}}) if (on) node[key] = true; else node.remove(key);
}
void Frame::fillMenu(QMenu* menu) {
    const auto option = [&](const QString& name, bool on, auto set) { auto* a = menu->addAction(name, this, set); a->setCheckable(true); a->setChecked(on); };
    if (!hides_) option("Hidden", hidden_, [this] { setFolded(!hidden_); });
    option("Hide by itself", hides_, [this] { setHidesItself(!hides_); });
    option("Locked size", locked_, [this] { setLocked(!locked_); });
    option("Caption", caption_, [this] { caption_ = !caption_; showParts(); });
    option("Caption at the side", beside_, [this] { beside_ = !beside_; showParts(); });
}

} // namespace lv::ui::columns
