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
// A page of a component's preferences. It is a window of Wine, so it cannot be inside ours
class ComponentPage : public QWidget {
    Q_OBJECT

public:
    explicit ComponentPage(Controller* controller, QWidget* parent = nullptr);
    void show(const QString& component, const QString& name, uint32_t page);
    void open() { c_->openComponentSettings(component_, page_); }

private:
    Controller* c_;
    QString component_;
    uint32_t page_ = 0;
    QLabel* text_;
    QPushButton* open_;
};

// The windows that show a library: ours, and those of components.
class LibraryViewersPage : public QWidget {
    Q_OBJECT

public:
    explicit LibraryViewersPage(Controller* controller, QWidget* parent = nullptr);

signals:
    void albumListWanted();
    void folderWanted(const QString& address); // to be in the library

private:
    void reload();
    void choose(); // what can be done with the selected one
    const components::Offer* offer() const; // of the selected one; null for ours
    Controller* c_;
    QTreeWidget* list_;
    QPushButton *activate_, *add_;
    QLabel* note_;
};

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
