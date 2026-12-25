// The preferences pages about Windows components.
#pragma once
#include "controller.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QTreeWidget;

namespace lv::ui {

class ComponentsPage : public QWidget {
    Q_OBJECT

public:
    explicit ComponentsPage(Controller* controller, QWidget* parent = nullptr);

private:
    void reload();
    Controller* c_;
    QTreeWidget* list_;
    QLabel* note_;
    QPushButton* settings_; // of the selected one
};

// Changes are heard at once; revert() takes them back.
class DspPage : public QWidget {
    Q_OBJECT

public:
    explicit DspPage(Controller* controller, QWidget* parent = nullptr);
    void revert();
    void keep(); // from here on, revert() comes back to this

private:
    class ActiveList;
    void reload();
    void change(std::vector<components::Dsp> dsps);
    void savePreset();
    Controller* c_;
    ActiveList* active_;
    QTreeWidget* available_;
    QComboBox* presets_;
    QLabel* note_;
    QJsonArray before_;
};

} // namespace lv::ui
