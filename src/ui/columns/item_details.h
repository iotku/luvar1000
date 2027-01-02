// A text about the track that is selected or played, with fonts and colours of its own.
#pragma once
#include "../controller.h"

#include <QJsonObject>
#include <QTextEdit>

namespace lv::ui::columns {

class ItemDetails : public QTextEdit {
    Q_OBJECT

public:
    // node: its element of the layout, with "pattern", "across" and "down" (0 left or top, 1 centre, 2 right or bottom) and "wraps"
    ItemDetails(Controller* controller, const QJsonObject& node, QWidget* parent = nullptr);
    void save(QJsonObject& node) const;
    void setPattern(const QString& pattern);
    void setPlace(int across, int down, bool wraps);
    void fillMenu(QMenu* menu);
    static const char* const kPattern; // at first

protected:
    void changeEvent(QEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void reload();
    void place();
    void edit();
    Controller* c_;
    QString pattern_, text_;
    core::TitleFormat format_;
    int across_, down_;
    bool wraps_, placing_ = false;
};

} // namespace lv::ui::columns
