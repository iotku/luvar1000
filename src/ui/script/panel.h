// The panel that a script draws, and the window for its text, properties and rights.
//
// A script is a folder of its own in the user's data directory, with main.js in it. A layout only names the folder, so
// that a layout from somewhere else brings no script with it, and rights are kept in the settings, not in either.
#pragma once
#include "host.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QTableWidget;
class QTabWidget;

namespace lv::ui::script {

struct Sample { const char *file, *name; }; // below :/script/samples/
const std::vector<Sample>& samples();
QString sampleText(const Sample& sample);
bool haveEngine();

QString scriptsFolder();                  // where all are
bool validName(const QString& name);      // of a script: it becomes a folder
QStringList scriptNames();                // those that are there
Rights rightsOf(const QSettings& settings, const QString& name);
void setRights(QSettings& settings, const QString& name, const Rights& rights);

class ScriptWindow;

class ScriptPanel : public QWidget {
    Q_OBJECT

public:
    ScriptPanel(Controller* controller, const QString& name, const QJsonObject& properties, QWidget* parent = nullptr);
    ~ScriptPanel() override;
    const QString& name() const { return name_; } // empty until one is chosen
    QJsonObject properties() const { return host_ ? host_->properties() : properties_; }
    void setProperties(const QJsonObject& properties); // and starts anew
    void setName(const QString& name);
    void reload();
    const QString& problem() const { return problem_; } // why it does not run
    Host* host() const { return host_.get(); }
    ScriptWindow* edit(); // its window

signals:
    void changed(); // what the layout has of it

protected:
    void paintEvent(QPaintEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;
    bool focusNextPrevChild(bool next) override;
    void focusInEvent(QFocusEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;

private:
    void start();
    void end();
    void menu(const QPoint& at);
    Value tell(const QString& callback, const List& args = {});
    Controller* c_;
    QString name_, problem_;
    QJsonObject properties_;
    std::shared_ptr<Host> host_;
    bool started_ = false;
    QSize told_;
    int wheel_ = 0, wheelAcross_ = 0;
    Qt::MouseButton doubled_ = Qt::NoButton; // whose second click it was: only the double-click is told
    QPointer<ScriptWindow> window_;
};

class ScriptWindow : public QDialog {
    Q_OBJECT

public:
    ScriptWindow(Controller* controller, ScriptPanel* panel);
    bool apply(); // writes and runs it
    void showProperties();

protected:
    void closeEvent(QCloseEvent* e) override;
    void reject() override;

private:
    bool mayClose();
    void load();
    void showState();
    void fillProperties(bool anyway); // also while something is typed there
    Controller* c_;
    QPointer<ScriptPanel> panel_;
    QString loaded_; // the text as it is in the file
    QPlainTextEdit* text_;
    QLabel *where_, *state_;
    QCheckBox *network_, *programs_;
    QTableWidget* properties_;
    QTabWidget* tabs_;
};

} // namespace lv::ui::script
