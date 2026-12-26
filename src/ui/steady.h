// What Qt's views do too much of.
#pragma once
#include <QAbstractItemView>
#include <QEvent>
#include <QScrollBar>

namespace lv::ui {

// A view that does not paint all of itself whenever the mouse enters or leaves it. Plasma's style, Breeze, makes Qt do that, and
// with a long list it holds up what moves elsewhere in the window. The row under the mouse is still marked.
template <class View> class Calm : public View {
public:
    using View::View;

protected:
    bool event(QEvent* e) override {
        const bool done = View::event(e);
        if (e->type() == QEvent::Polish || e->type() == QEvent::StyleChange) this->setAttribute(Qt::WA_Hover, false); // which the style has set, for the frame
        return done;
    }
    bool viewportEvent(QEvent* e) override {
        const bool done = View::viewportEvent(e); // updates the rows that it concerns
        return done || e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverLeave; // else the viewport updates everything
    }
};

// Also stays where it is sideways. Qt moves it to show the whole cell that was clicked.
template <class View> class Steady : public Calm<View> {
public:
    using Calm<View>::Calm;
    void scrollTo(const QModelIndex& index, QAbstractItemView::ScrollHint hint = QAbstractItemView::EnsureVisible) override {
        const int x = this->horizontalScrollBar()->value();
        View::scrollTo(index, hint);
        this->horizontalScrollBar()->setValue(x);
    }
};

} // namespace lv::ui
