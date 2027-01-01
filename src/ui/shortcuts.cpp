#include "shortcuts.h"
#include "global_keys.h"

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
            if (a->isSeparator() || a->property("command").isValid()) continue; // those of components have theirs
            const QString name = before + a->text().remove('&').remove("...");
            if (a->menu()) { visit(a->menu()->actions(), name + " / "); continue; }
            a->setProperty("command", name);
            a->setProperty("standard_key", a->shortcut().toString(QKeySequence::PortableText));
        }
    };
    visit(menus->actions(), "");
}
QString commandNow(const QString& saved) {
    static const std::map<QString, QString> all{{"View / Always on top", "View / Always on Top"}, {"View / Internet radio", "View / Internet Radio"},
                                                {"View / Playlist manager", "View / Playlist Manager"}, {"Library / Album list", "Library / Album List"}};
    if (const auto i = all.find(saved); i != all.end()) return i->second;
    const QString before = "View / Visualisations / ";
    return saved.startsWith(before) ? "View / Visualizations / " + saved.mid(before.size()) : saved;
}
std::vector<Command> commands(QWidget* window) {
    std::vector<Command> out;
    for (auto* a : window->findChildren<QAction*>())
        if (const QString name = a->property("command").toString(); !name.isEmpty()) out.push_back({name, a, QKeySequence(a->property("standard_key").toString(), QKeySequence::PortableText)});
    return out;
}
static QJsonObject savedKeys(Controller* c) { // by what the commands are called now
    const QJsonObject saved = QJsonDocument::fromJson(c->settings().value("shortcuts").toByteArray()).object();
    QJsonObject out;
    for (auto i = saved.begin(); i != saved.end(); ++i) out[commandNow(i.key())] = i.value();
    return out;
}
void loadShortcuts(QWidget* window, Controller* c) {
    const QJsonObject changed = savedKeys(c);
    for (auto& i : commands(window)) i.action->setShortcut(changed.contains(i.name) ? QKeySequence(changed[i.name].toString(), QKeySequence::PortableText) : i.standard);
}

ShortcutsPage::ShortcutsPage(Controller* controller, QWidget* window, GlobalKeys* global, QWidget* parent)
    : QWidget(parent), c_(controller), window_(window), global_(global), list_(new QTreeWidget), desktop_(new QLabel), ask_(new QPushButton) {
    for (auto& i : commands(window)) keys_[i.name] = i.action->shortcut();
    list_->setObjectName("shortcuts");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Action", "Key", "In all programs"});
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setStretchLastSection(false);
    list_->setColumnWidth(1, 150);
    list_->setColumnWidth(2, 170);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText("Filter");
    filter->setClearButtonEnabled(true);
    auto* key = new QKeySequenceEdit;
    auto *set = new QPushButton("Assign"), *clear = new QPushButton("Remove");
    auto* taken = new QLabel;
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Key"));
    row->addWidget(key, 1);
    for (auto* b : {set, clear}) row->addWidget(b);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(filter);
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    layout->addWidget(taken);
    desktop_->setObjectName("desktop");
    desktop_->setWordWrap(true);
    ask_->setObjectName("ask");
    auto* below = new QHBoxLayout;
    below->addWidget(desktop_, 1);
    below->addWidget(ask_);
    layout->addLayout(below);
    connect(ask_, &QPushButton::clicked, this, [this] { if (global_->canConfigure()) global_->configure(); else global_->update(true); });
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
    for (auto& [name, k] : keys_) new QTreeWidgetItem(list_, {name, ""});
    const QStringList everywhere = GlobalKeys::wanted(c_->settings());
    for (int i = 0; global_ && i < list_->topLevelItemCount(); ++i) list_->topLevelItem(i)->setCheckState(2, everywhere.contains(list_->topLevelItem(i)->text(0)) ? Qt::Checked : Qt::Unchecked);
    if (!global_) list_->hideColumn(2);
    else connect(global_, &GlobalKeys::changed, this, &ShortcutsPage::showGlobal);
    reload();
    showGlobal();
}
void ShortcutsPage::reset() {
    for (auto& i : commands(window_)) keys_[i.name] = i.standard;
    if (global_) for (int i = 0; i < list_->topLevelItemCount(); ++i) list_->topLevelItem(i)->setCheckState(2, Qt::Unchecked);
    reload();
}
void ShortcutsPage::reload() {
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* row = list_->topLevelItem(i);
        row->setText(1, keys_[row->text(0)].toString(QKeySequence::NativeText));
    }
}
void ShortcutsPage::showGlobal() {
    const auto state = global_ ? global_->state() : GlobalKeys::State::Off;
    const bool on = state == GlobalKeys::State::On;
    if (global_) for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* row = list_->topLevelItem(i);
        const QString command = row->text(0), key = global_->key(command);
        row->setText(2, on && GlobalKeys::wanted(c_->settings()).contains(command) ? key.isEmpty() ? "no key yet" : key : "");
    }
    QString text = "Media keys always work.";
    switch (state) {
    case GlobalKeys::State::Off: text += " Other keys work in all programs if ticked in the last column. Your desktop may ask you first, and decides which key it is."; break;
    case GlobalKeys::State::Asking: text = "Waiting for your desktop, which may ask you about the keys for all programs."; break;
    case GlobalKeys::State::On: text = "The last column shows the keys your desktop has set. They can be changed in its settings."; break;
    case GlobalKeys::State::Refused: text = "Your desktop or you turned down the keys for all programs. They work in this window only."; break;
    case GlobalKeys::State::Unavailable: text = "Your desktop does not offer keys for all programs. Its own settings may let you bind keys to a command such as \"playerctl play-pause\", which controls this player too."; break;
    }
    desktop_->setText(text);
    ask_->setText(on ? "Change..." : "Ask again");
    ask_->setVisible(global_ && (global_->canConfigure() || state == GlobalKeys::State::Refused || state == GlobalKeys::State::Unavailable));
}
void ShortcutsPage::assign(const QString& command, const QKeySequence& key) {
    if (!keys_.count(command)) return;
    if (!key.isEmpty()) for (auto& [name, k] : keys_) if (k == key) k = {};
    keys_[command] = key;
    reload();
}
void ShortcutsPage::apply() {
    QJsonObject changed = savedKeys(c_); // some may be for a component that is not here now
    for (auto& [name, key] : keys_) changed.remove(name);
    for (auto& i : commands(window_)) if (keys_.count(i.name) && keys_[i.name] != i.standard) changed[i.name] = keys_[i.name].toString(QKeySequence::PortableText);
    c_->settings().setValue("shortcuts", QJsonDocument(changed).toJson(QJsonDocument::Compact));
    loadShortcuts(window_, c_);
    if (!global_) return;
    QStringList everywhere;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) if (list_->topLevelItem(i)->checkState(2) == Qt::Checked) everywhere.append(list_->topLevelItem(i)->text(0));
    c_->settings().setValue("global_shortcuts", everywhere);
    global_->update();
}

} // namespace lv::ui
