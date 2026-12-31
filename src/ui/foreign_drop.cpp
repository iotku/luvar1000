#include "foreign_drop.h"
#include "library_actions.h"

#include <QApplication>
#include <QCursor>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QPointer>
#include <QTimer>

#include <memory>
#include <type_traits>

namespace lv::ui {

constexpr int kWait = 300; // ms. The mouse may be elsewhere, and come here later for something else

ForeignDrop::ForeignDrop(std::vector<core::TrackRef> tracks, std::function<void()> taken, QObject* parent) : QObject(parent), tracks_(std::move(tracks)), taken_(std::move(taken)) {
    QTimer::singleShot(kWait, this, &QObject::deleteLater);
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->underMouse()) {
            QMetaObject::invokeMethod(this, [this, w = QPointer<QWidget>(w)] { if (w) drop(w, w->mapFromGlobal(QCursor::pos())); }, Qt::QueuedConnection);
            return;
        }
    qApp->installEventFilter(this);
}

bool ForeignDrop::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() != QEvent::Enter || !watched->isWidgetType()) return false;
    auto* const w = static_cast<QWidget*>(watched);
    if (w->isWindow()) QMetaObject::invokeMethod(this, [this, w = QPointer<QWidget>(w), at = static_cast<QEnterEvent*>(event)->position().toPoint()] { if (w) drop(w, at); }, Qt::QueuedConnection);
    return false;
}

void ForeignDrop::drop(QWidget* window, const QPoint& at) {
    if (std::exchange(done_, true)) return;
    qApp->removeEventFilter(this);
    if (QWidget* modal = QApplication::activeModalWidget(); modal && modal != window) return;
    QWidget* const child = window->childAt(at);
    QWidget* const to = child ? child : window;
    // Later versions of Qt want QPointF
    const std::conditional_t<std::is_constructible_v<QDragMoveEvent, QPointF, Qt::DropActions, const QMimeData*, Qt::MouseButtons, Qt::KeyboardModifiers>, QPointF, QPoint> p(to->mapFrom(window, at));
    const std::unique_ptr<QMimeData> data(dragged(tracks_));
    const auto keys = QApplication::keyboardModifiers();
    // The same that comes with a drag of Qt's own. QApplication looks for whoever takes it, from there outwards
    QDragEnterEvent enter(p, Qt::CopyAction, data.get(), Qt::LeftButton, keys);
    enter.setDropAction(Qt::CopyAction);
    QCoreApplication::sendEvent(to, &enter);
    if (!enter.isAccepted()) return;
    QDragMoveEvent move(p, Qt::CopyAction, data.get(), Qt::LeftButton, keys);
    move.setDropAction(Qt::CopyAction);
    QCoreApplication::sendEvent(to, &move);
    if (!move.isAccepted()) {
        QDragLeaveEvent leave;
        QCoreApplication::sendEvent(to, &leave);
        return;
    }
    QDropEvent drop(p, Qt::CopyAction, data.get(), Qt::NoButton, keys);
    drop.setDropAction(Qt::CopyAction);
    QCoreApplication::sendEvent(to, &drop);
    taken_();
}

} // namespace lv::ui
