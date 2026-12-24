#include "shortcuts.h"

#include <QAction>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace lv::ui {

void nameCommands(QMenuBar* menus) {
    const std::function<void(const QList<QAction*>&, const QString&)> visit = [&](const QList<QAction*>& actions, const QString& before) {
        for (auto* a : actions) {
            if (a->isSeparator()) continue;
            const QString name = before + a->text().remove('&').remove("...");
            if (a->menu()) { visit(a->menu()->actions(), name + " / "); continue; }
            a->setProperty("command", name);
            a->setProperty("standard_key", a->shortcut().toString(QKeySequence::PortableText));
        }
    };
    visit(menus->actions(), "");
}
std::vector<Command> commands(QWidget* window) {
    std::vector<Command> out;
    for (auto* a : window->findChildren<QAction*>())
        if (const QString name = a->property("command").toString(); !name.isEmpty()) out.push_back({name, a, QKeySequence(a->property("standard_key").toString(), QKeySequence::PortableText)});
    return out;
}
void loadShortcuts(QWidget* window, Controller* c) {
    const QJsonObject changed = QJsonDocument::fromJson(c->settings().value("shortcuts").toByteArray()).object();
    for (auto& i : commands(window)) i.action->setShortcut(changed.contains(i.name) ? QKeySequence(changed[i.name].toString(), QKeySequence::PortableText) : i.standard);
}

ShortcutsPage::ShortcutsPage(Controller* controller, QWidget* window, QWidget* parent) : QWidget(parent), c_(controller), window_(window), list_(new QTreeWidget) {
    for (auto& i : commands(window)) keys_[i.name] = i.action->shortcut();
    list_->setObjectName("shortcuts");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Action", "Key"});
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setStretchLastSection(false);
    list_->setColumnWidth(1, 160);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText("Filter");
    filter->setClearButtonEnabled(true);
    auto* key = new QKeySequenceEdit;
    auto *set = new QPushButton("Assign"), *clear = new QPushButton("Remove"), *standard = new QPushButton("Reset all");
    auto* taken = new QLabel;
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Key"));
    row->addWidget(key, 1);
    for (auto* b : {set, clear, standard}) row->addWidget(b);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(filter);
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    layout->addWidget(taken);
    layout->addWidget(new QLabel("Media keys always work while the window has the focus."));
    connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < list_->topLevelItemCount(); ++i) list_->topLevelItem(i)->setHidden(!list_->topLevelItem(i)->text(0).contains(text, Qt::CaseInsensitive));
    });
    connect(list_, &QTreeWidget::currentItemChanged, this, [this, key](QTreeWidgetItem* i) { if (i) key->setKeySequence(keys_[i->text(0)]); });
    connect(key, &QKeySequenceEdit::keySequenceChanged, this, [this, taken](const QKeySequence& now) {
        QString by;
        for (auto& [name, k] : keys_) if (!now.isEmpty() && k == now && !(list_->currentItem() && list_->currentItem()->text(0) == name)) by = name;
        taken->setText(by.isEmpty() ? "" : "Assigning it takes it from " + by);
    });
    connect(set, &QPushButton::clicked, this, [this, key] { if (auto* i = list_->currentItem()) assign(i->text(0), key->keySequence()); });
    connect(clear, &QPushButton::clicked, this, [this, key] { key->clear(); if (auto* i = list_->currentItem()) assign(i->text(0), {}); });
    connect(standard, &QPushButton::clicked, this, [this] { for (auto& i : commands(window_)) keys_[i.name] = i.standard; reload(); });
    for (auto& [name, k] : keys_) new QTreeWidgetItem(list_, {name, ""});
    reload();
}
void ShortcutsPage::reload() {
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* row = list_->topLevelItem(i);
        row->setText(1, keys_[row->text(0)].toString(QKeySequence::NativeText));
    }
}
void ShortcutsPage::assign(const QString& command, const QKeySequence& key) {
    if (!keys_.count(command)) return;
    if (!key.isEmpty()) for (auto& [name, k] : keys_) if (k == key) k = {};
    keys_[command] = key;
    reload();
}
void ShortcutsPage::apply() {
    QJsonObject changed;
    for (auto& i : commands(window_)) if (keys_[i.name] != i.standard) changed[i.name] = keys_[i.name].toString(QKeySequence::PortableText);
    c_->settings().setValue("shortcuts", QJsonDocument(changed).toJson(QJsonDocument::Compact));
    loadShortcuts(window_, c_);
}

} // namespace lv::ui
