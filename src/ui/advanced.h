// Preferences > Advanced: options that few people need, all in one list.
#pragma once
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QWidget>

#include <span>

class QTreeWidget;

namespace lv::ui {

class Controller;

struct AdvancedOption {
    const char *group, *title, *key; // key: in the settings, below "advanced/"
    QVariant standard;               // and its kind: bool, int, double or text
    double lowest = 0, highest = 0;  // of a number
    const char* unit = "";
    const char* about = "";
    QStringList choices = {}; // of which the number is one
};
std::span<const AdvancedOption> advancedOptions();
QVariant advanced(const QSettings& settings, const char* key); // as it is set, within its limits

class AdvancedPage : public QWidget {
    Q_OBJECT

public:
    explicit AdvancedPage(Controller* controller, QWidget* parent = nullptr);
    void apply();
    void reset();

private:
    Controller* c_;
    QTreeWidget* tree_;
};

} // namespace lv::ui
