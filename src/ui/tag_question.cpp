#include "tag_question.h"

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <set>

namespace lv::ui {

TagQuestion::TagQuestion(Controller* controller, const QString& component, QWidget* parent) : QDialog(parent), c_(controller), component_(component), text_(new QLabel), list_(new QTreeWidget) {
    setObjectName("tag_question");
    setWindowTitle("Change tags?");
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_ShowWithoutActivating); // it may come at any time, while the user types
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setUniformRowHeights(true);
    list_->setHeaderLabels({"File", "Tag", "New value"});
    auto* note = new QLabel("Nothing is written until you allow it. What was written can be taken back with Library > Undo file changes.\n"
                            "\"Always\" and \"Never\" can be changed under Preferences > Components, in the menu of the component.");
    note->setWordWrap(true);
    auto* buttons = new QDialogButtonBox;
    const auto add = [&](const char* text, const char* name, Controller::TagAnswer answer) {
        auto* b = buttons->addButton(text, QDialogButtonBox::ActionRole);
        b->setObjectName(name);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, [this, answer] {
            answered_ = true;
            c_->answerTags(component_, answer);
            close();
        });
        return b;
    };
    add("Allow once", "once", Controller::TagAnswer::Once);
    add("Always allow", "always", Controller::TagAnswer::Always);
    auto* no = add("Don't allow", "refuse", Controller::TagAnswer::Refuse);
    add("Never allow", "never", Controller::TagAnswer::Never);
    no->setDefault(true); // what a key pressed by accident does
    no->setFocus();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(text_);
    layout->addWidget(list_, 1);
    layout->addWidget(note);
    layout->addWidget(buttons);
    resize(720, 360);
    connect(this, &QDialog::finished, this, [this] { if (!std::exchange(answered_, true)) c_->answerTags(component_, Controller::TagAnswer::Refuse); });
    connect(c_, &Controller::tagsAsked, this, [this](const QString& of) { if (of == component_ && !answered_) look(); });
    look();
    list_->header()->resizeSection(0, 300);
    list_->header()->resizeSection(1, 130);
}

void TagQuestion::look() {
    const auto asked = c_->tagRequests(component_);
    if (asked.empty()) { // answered elsewhere
        answered_ = true;
        close();
        return;
    }
    std::set<std::string> files;
    list_->clear();
    for (auto* r : asked)
        for (auto& [track, changes] : r->work) {
            files.insert(track.path);
            const QString path = qt(track.path);
            for (auto& [name, values] : changes) {
                QStringList all;
                for (auto& v : values) all.append(qt(v));
                const QString value = all.join("; ");
                auto* i = new QTreeWidgetItem(list_, {QFileInfo(path).fileName(), qt(name).toUpper(), values.empty() ? "(removed)" : value.left(300).simplified() + (value.size() > 300 ? "..." : "")});
                i->setToolTip(0, path);
                i->setToolTip(2, value.size() > 2000 ? value.left(2000) + "..." : value);
            }
        }
    text_->setText(QString("%1 wants to change tags in %2:").arg(c_->componentTitle(component_), files.size() == 1 ? "a file" : QString("%1 files").arg(files.size())));
}

} // namespace lv::ui
