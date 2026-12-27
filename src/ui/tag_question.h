// Asks whether a component may change the tags of files.
#pragma once
#include "controller.h"

#include <QDialog>

class QLabel;
class QTreeWidget;

namespace lv::ui {

// All that one component wants to change. More may be added while it is open, and nothing is written before an answer.
// Closing it means no
class TagQuestion : public QDialog {
    Q_OBJECT

public:
    TagQuestion(Controller* controller, const QString& component, QWidget* parent = nullptr);
    const QString& component() const { return component_; }

private:
    void look(); // what is asked now; closes once that is nothing
    Controller* c_;
    const QString component_;
    QLabel* text_;
    QTreeWidget* list_;
    bool answered_ = false;
};

} // namespace lv::ui
