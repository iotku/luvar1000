// Settings and dialogs that a component describes, see native/component/luvar_ui.h
#pragma once
#include "described_view.h"

#include <QDialog>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class QDialogButtonBox;
class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace lv::ui {

// It looks like the player's own pages. What the user types is sent on, and what comes back changes the widgets that are there, so that
// the cursor, the selection and what is being typed stay
class DescribedPage : public QWidget {
    Q_OBJECT

public:
    explicit DescribedPage(std::unique_ptr<DescribedView> view, QWidget* parent = nullptr);
    ~DescribedPage() override;
    // Saves, if anything was changed here or the component says so. done is called once it knows, also if this is gone by then, and with why
    // it did not work, which is also shown here
    void apply(DescribedView::Applied done = {}, bool always = false);
    void reset(); // to the defaults, not applied yet
    bool changed() const { return changed_; } // there is something to apply
    bool filled() const { return filled_; }   // the component has said what is in it
    void focusFirst();
    QSize sizeHint() const override;

signals:
    void changedChanged(bool changed);
    void filledFirst();
    void closed(const QString& problem); // by the component, or as its worker ended. It says so here, too
    void againWanted();                  // the user wants another try after that

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    friend class DescribedDialog;
    struct Field;
    struct Group { QWidget* box = nullptr; bool used = false; };
    using FieldRef = std::shared_ptr<Field>;
    void fill(const bridge::ViewEvent& event);
    void say(const QString& text, bool again = false); // instead of the controls
    void complain(const QString& problem);             // below them
    FieldRef make(const bridge::ViewControl& c, QWidget* parent);
    void update(Field& f, const bridge::ViewControl& c);
    void arrange(const std::vector<FieldRef>& all);
    void later(Field& f); // what it holds now is to be sent
    void flush();         // what was not sent yet
    void send(bridge::ViewInput input);
    void colour();
    const std::unique_ptr<DescribedView> view_;
    QLabel *text_, *problem_;
    QPushButton* again_;
    QScrollArea* area_;
    QWidget* inside_;
    std::map<std::string, FieldRef> fields_;
    std::vector<FieldRef> order_;
    std::map<std::string, Group> groups_;
    std::vector<std::string> shape_; // what is where. As long as it stays, nothing has to be arranged anew
    QTimer typed_;
    bool changed_ = false, touched_ = false, filled_ = false, trust_ = false, quiet_ = false;
};

// With OK and Cancel. Stays open and says why if OK does not work. Shows itself once the component has said what is in it, and deletes itself
class DescribedDialog : public QDialog {
    Q_OBJECT

public:
    DescribedDialog(std::unique_ptr<DescribedView> view, const QString& title, QWidget* parent = nullptr);
    DescribedPage* page() const { return page_; }

private:
    void ok();
    void fit(); // so that nothing has to be scrolled to, if there is room
    DescribedPage* page_;
    QDialogButtonBox* buttons_;
};

} // namespace lv::ui
