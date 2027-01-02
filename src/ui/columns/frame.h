// A panel in a splitter with a caption above or beside it: it can be hidden but for that caption, and keep its size.
//
// In the layout, the panel has "caption", "beside", "hidden", "locked", "hides" and "title" for it. One that hides by itself is only open while the mouse is on it.
#pragma once
#include <QJsonObject>
#include <QTimer>
#include <QWidget>

class QBoxLayout;
class QMenu;
class QSplitter;

namespace lv::ui::columns {

class Frame : public QWidget {
    Q_OBJECT

public:
    static bool wanted(const QJsonObject& node); // whether it says anything of that
    static Frame* around(QWidget* panel); // or null
    // size: in the splitter, or 0
    Frame(QWidget* panel, const QString& title, const QJsonObject& node, Qt::Orientation splitter, int size);
    QWidget* panel() const { return panel_; }
    bool folded() const { return hidden_; }
    bool locked() const { return locked_; }
    void setFolded(bool on);
    void setLocked(bool on);
    bool hidesItself() const { return hides_; }
    void setHidesItself(bool on);
    int openSize(int now) const { return hidden_ && open_ ? open_ : now; } // that it has, or had before it was hidden
    int shownSize(int open) const; // that it takes if this is its size while it is not hidden
    void save(QJsonObject& node) const;
    void fillMenu(QMenu* menu);
    static void arrange(QSplitter* splitter); // holds those that keep their size

protected:
    void resizeEvent(QResizeEvent* e) override;
    void enterEvent(QEnterEvent* e) override;
    void leaveEvent(QEvent* e) override;

private:
    class Bar;
    int size() const { return splitter_ == Qt::Horizontal ? width() : height(); }
    void hold(int size); // -1: any
    void showParts();
    QSplitter* splitterAround() const;
    QWidget* panel_;
    Bar* bar_;
    const Qt::Orientation splitter_;
    bool caption_, beside_, hidden_, locked_, hides_;
    QTimer mouse_; // until it opens or closes by itself
    int open_; // its size while it is not hidden
};

} // namespace lv::ui::columns
