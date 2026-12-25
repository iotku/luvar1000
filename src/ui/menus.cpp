#include "menus.h"

#include <QApplication>
#include <QEvent>
#include <QMenu>
#include <QStyle>

namespace lv::ui {
namespace {

// A menu keeps its measurements until something like its font changes.
void setMinimum(QMenu* menu, int width) {
    if (menu->minimumWidth() == width) return;
    menu->setMinimumWidth(width);
    QEvent changed(QEvent::FontChange);
    QCoreApplication::sendEvent(menu, &changed);
}

void widen(QMenu* menu) {
    setMinimum(menu, 0);
    if (menu->style()->objectName().compare("breeze", Qt::CaseInsensitive) != 0) return;
    const QFontMetrics font = menu->fontMetrics();
    int longest = 0, opens = 0, shortcut = 0;
    for (auto* a : menu->actions()) {
        if (a->isSeparator() || !a->isVisible()) continue;
        const int width = font.size(Qt::TextSingleLine | Qt::TextShowMnemonic, a->text()).width();
        longest = std::max(longest, width);
        if (a->menu()) opens = std::max(opens, width);
        else if (!a->shortcut().isEmpty()) shortcut = std::max(shortcut, font.horizontalAdvance(a->shortcut().toString(QKeySequence::NativeText)));
    }
    if (!opens) return;
    const int missing = menu->style()->pixelMetric(QStyle::PM_MenuButtonIndicator, nullptr, menu) - shortcut - (longest - opens);
    if (missing > 0) setMinimum(menu, menu->sizeHint().width() + missing);
}

struct Filter : QObject {
    using QObject::QObject;
    bool eventFilter(QObject* object, QEvent* event) override {
        // Each menu is polished once before it is first shown.
        if (event->type() == QEvent::Polish)
            if (auto* menu = qobject_cast<QMenu*>(object)) connect(menu, &QMenu::aboutToShow, menu, [menu] { widen(menu); });
        return false;
    }
};

} // namespace

void makeRoomForArrows() {
    static const QCoreApplication* done = nullptr;
    if (std::exchange(done, qApp) != qApp) qApp->installEventFilter(new Filter(qApp));
}

} // namespace lv::ui
