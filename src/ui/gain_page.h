// The page of the Properties dialog with the ReplayGain values of each track.
#pragma once
#include "audio/replaygain.h"
#include "controller.h"

#include <QWidget>

class QMenu;
class QPushButton;
class QTableWidget;

namespace lv::ui {

class GainPage : public QWidget {
    Q_OBJECT

public:
    GainPage(const std::vector<core::TrackRef>& tracks, QWidget* parent = nullptr);
    void fillMenu(QMenu* menu); // for the cells that are selected
    bool set(const QString& text); // in these; empty removes. False if it is no such value
    std::vector<library::TagChanges> take(); // for each track what is to be written, which then counts as being there

private:
    struct Row { audio::ReplayGain before, now; QString fixed; }; // fixed: why it cannot be changed
    std::vector<std::pair<int, int>> chosen() const; // those that can be changed
    bool change(int row, int column, const QString& text);
    void show(int row);
    void ask();
    const std::vector<core::TrackRef> tracks_;
    std::vector<Row> rows_;
    QTableWidget* table_;
    QPushButton *set_, *remove_;
};

} // namespace lv::ui
