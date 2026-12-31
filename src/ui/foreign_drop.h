// Tracks that were dragged out of a window of a component, which belongs to Wine and cannot drop anything on us.
#pragma once
#include "../core/playlists.h"

#include <QObject>

#include <functional>
#include <vector>

class QWidget;

namespace lv::ui {

// The mouse belongs to the other window until its button is up. If it is above one of ours then, that is told at once, on
// Wayland as well. So what it enters now is where the tracks go; if nothing, they were let go elsewhere. Deletes itself.
class ForeignDrop : public QObject {
    Q_OBJECT
public:
    ForeignDrop(std::vector<core::TrackRef> tracks, std::function<void()> taken, QObject* parent);
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void drop(QWidget* window, const QPoint& at);
    const std::vector<core::TrackRef> tracks_;
    const std::function<void()> taken_;
    bool done_ = false;
};

} // namespace lv::ui
