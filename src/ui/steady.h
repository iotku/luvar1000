// A view that stays where it is sideways. Qt moves it to show the whole cell that was clicked.
#pragma once
#include <QAbstractItemView>
#include <QScrollBar>

namespace lv::ui {

template <class View> class Steady : public View {
public:
    using View::View;
    void scrollTo(const QModelIndex& index, QAbstractItemView::ScrollHint hint = QAbstractItemView::EnsureVisible) override {
        const int x = this->horizontalScrollBar()->value();
        View::scrollTo(index, hint);
        this->horizontalScrollBar()->setValue(x);
    }
};

} // namespace lv::ui
