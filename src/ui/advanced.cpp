#include "advanced.h"
#include "controller.h"
#include "steady.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>

namespace lv::ui {

namespace {
constexpr int kIndex = Qt::UserRole; // among the options; groups have none
constexpr int kValue = Qt::UserRole + 1;

const AdvancedOption& optionOf(const char* key) {
    for (auto& o : advancedOptions()) if (std::string_view(o.key) == key) return o;
    std::abort(); // a slip of ours
}
QVariant within(const AdvancedOption& o, QVariant v) {
    if (!v.convert(o.standard.metaType())) return o.standard;
    if (o.standard.typeId() == QMetaType::Int) return std::clamp(v.toInt(), int(o.lowest), int(o.highest));
    if (o.standard.typeId() == QMetaType::Double) return std::clamp(v.toDouble(), o.lowest, o.highest);
    return v;
}

class Editor : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& i) const override {
        const QVariant n = i.siblingAtColumn(0).data(kIndex);
        if (i.column() != 1 || !n.isValid()) return nullptr;
        const auto& o = advancedOptions()[n.toUInt()];
        const auto number = [&](auto* box) { using T = decltype(box->value()); box->setRange(T(o.lowest), T(o.highest)); box->setSuffix(QString(" ") + o.unit); return box; };
        if (!o.choices.isEmpty()) {
            auto* box = new QComboBox(parent);
            box->addItems(o.choices);
            auto* self = const_cast<Editor*>(this); // a choice is final at once
            connect(box, &QComboBox::activated, self, [self, box] { emit self->commitData(box); emit self->closeEditor(box); });
            return box;
        }
        if (o.standard.typeId() == QMetaType::Bool) return nullptr;
        if (o.standard.typeId() == QMetaType::Int) return number(new QSpinBox(parent));
        if (o.standard.typeId() == QMetaType::Double) { auto* b = number(new QDoubleSpinBox(parent)); b->setDecimals(1); return b; }
        return new QLineEdit(parent);
    }
    void setEditorData(QWidget* w, const QModelIndex& i) const override {
        const QVariant v = i.data(kValue);
        if (auto* b = qobject_cast<QSpinBox*>(w)) b->setValue(v.toInt());
        else if (auto* d = qobject_cast<QDoubleSpinBox*>(w)) d->setValue(v.toDouble());
        else if (auto* c = qobject_cast<QComboBox*>(w)) c->setCurrentIndex(v.toInt());
        else if (auto* e = qobject_cast<QLineEdit*>(w)) e->setText(v.toString());
    }
    void setModelData(QWidget* w, QAbstractItemModel* m, const QModelIndex& i) const override {
        QVariant v;
        if (auto* b = qobject_cast<QSpinBox*>(w)) { b->interpretText(); v = b->value(); }
        else if (auto* d = qobject_cast<QDoubleSpinBox*>(w)) { d->interpretText(); v = d->value(); }
        else if (auto* c = qobject_cast<QComboBox*>(w)) v = c->currentIndex();
        else if (auto* e = qobject_cast<QLineEdit*>(w)) v = e->text();
        m->setData(i, v, kValue);
    }
};

void write(QTreeWidgetItem* i) { // what its value looks like
    const auto& o = advancedOptions()[i->data(0, kIndex).toUInt()];
    const QVariant v = i->data(1, kValue);
    if (o.standard.typeId() == QMetaType::Bool) i->setCheckState(0, v.toBool() ? Qt::Checked : Qt::Unchecked);
    else if (!o.choices.isEmpty()) i->setText(1, o.choices.value(v.toInt()));
    else i->setText(1, (v.toString() + " " + o.unit).trimmed());
    QFont f = i->treeWidget()->font();
    f.setBold(v != o.standard);
    i->setFont(0, f);
    i->setFont(1, f);
}
} // namespace

std::span<const AdvancedOption> advancedOptions() {
    static const AdvancedOption all[] = {
        {"Display / Album covers", "Names of picture files, separated by ;", "cover_names", "front;cover;%filename%;%album%;folder", 0, 0, "", "The first that exists beside the track is shown. Title formatting may be used"},
        {"Display / Album covers", "Prefer picture files to pictures inside the track", "cover_files_first", false},
        {"Networking", "Attempts to connect again when a connection breaks", "attempts", 10, 0, 100},
        {"Networking", "Wait for a server that does not answer", "patience", 15, 3, 120, "s"},
        {"Playback / Statistics", "Count a track as played after", "played_after", 60, 1, 3600, "s", "Of listening. A shorter track counts at its end"},
        {"Playback / Read ahead", "Files", "ahead_files", 2.0, 1, 30, "s", "More helps with slow disks and network shares, and takes memory"},
        {"Playback / Read ahead", "Stations and music servers", "ahead_servers", 10.0, 4, 60, "s", "More helps with slow connections"},
        {"Tagging / MP3", "Kinds of tags for files that have none", "mp3_tags", 0, 0, 3, "", "Files that have tags keep their kinds. Tagging > MP3 tag types, in the menu of a track, changes them",
         {"ID3v2 + ID3v1", "ID3v2", "APEv2", "APEv2 + ID3v1"}},
        {"Tagging / MP3", "Write ID3v2.3 to them, for older programs and devices", "mp3_old_id3v2", false, 0, 0, "", "Otherwise ID3v2.4. What the older one cannot hold is still written as the newer"},
        {"Tools / ReplayGain scan", "Also find peaks between the samples (true peak)", "true_peak", false, 0, 0, "", "Takes longer. Prevent clipping then also counts what a device makes of the samples"},
    };
    return all;
}
QVariant advanced(const QSettings& settings, const char* key) {
    const auto& o = optionOf(key);
    return within(o, settings.value(QString("advanced/") + key, o.standard));
}

AdvancedPage::AdvancedPage(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), tree_(new Steady<QTreeWidget>) {
    auto* filter = new QLineEdit;
    filter->setObjectName("advanced_filter");
    filter->setPlaceholderText("Filter");
    filter->setClearButtonEnabled(true);
    tree_->setObjectName("advanced");
    tree_->setHeaderLabels({"Option", "Value"});
    tree_->setItemDelegate(new Editor(tree_));
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers); // see below: only the value
    QMap<QString, QTreeWidgetItem*> groups;
    const auto options = advancedOptions();
    for (uint n = 0; n < options.size(); ++n) {
        const auto& o = options[n];
        QTreeWidgetItem* at = nullptr;
        QString path;
        for (auto& name : QString(o.group).split(" / ")) {
            path += "/" + name;
            auto*& g = groups[path];
            if (!g) { g = at ? new QTreeWidgetItem(at, {name}) : new QTreeWidgetItem(tree_, {name}); g->setFlags(Qt::ItemIsEnabled); }
            at = g;
        }
        auto* i = new QTreeWidgetItem(at, {o.title});
        i->setData(0, kIndex, n);
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (o.standard.typeId() == QMetaType::Bool ? Qt::ItemIsUserCheckable : Qt::ItemIsEditable));
        i->setData(1, kValue, advanced(c_->settings(), o.key));
        write(i);
        for (int column : {0, 1}) i->setToolTip(column, o.about);
    }
    tree_->expandAll();
    tree_->header()->setStretchLastSection(true);
    tree_->resizeColumnToContents(0);
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i, int column) {
        if (!i->data(0, kIndex).isValid()) return;
        const QSignalBlocker quiet(tree_);
        if (column == 0 && i->data(0, Qt::CheckStateRole).isValid()) i->setData(1, kValue, i->checkState(0) == Qt::Checked);
        write(i);
        tree_->viewport()->update();
    });
    const auto edit = [this](QTreeWidgetItem* i) { if (i && i->flags() & Qt::ItemIsEditable) tree_->editItem(i, 1); };
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, edit);
    connect(tree_, &QTreeWidget::itemClicked, this, [edit](QTreeWidgetItem* i, int column) { if (column == 1) edit(i); });
    connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        const std::function<bool(QTreeWidgetItem*, bool)> show = [&](QTreeWidgetItem* i, bool above) { // above: a group of it matches
            const bool mine = above || i->text(0).contains(text.trimmed(), Qt::CaseInsensitive);
            bool any = mine;
            for (int k = 0; k < i->childCount(); ++k) any |= show(i->child(k), mine);
            i->setHidden(!any);
            return any;
        };
        for (int k = 0; k < tree_->topLevelItemCount(); ++k) show(tree_->topLevelItem(k), false);
    });
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(filter);
    layout->addWidget(tree_, 1);
}

void AdvancedPage::reset() {
    for (QTreeWidgetItemIterator i(tree_); *i; ++i) if (const QVariant n = (*i)->data(0, kIndex); n.isValid()) (*i)->setData(1, kValue, advancedOptions()[n.toUInt()].standard);
}
void AdvancedPage::apply() {
    for (auto* open : tree_->viewport()->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) { // what is still being edited
        emit tree_->itemDelegate()->commitData(open);
        emit tree_->itemDelegate()->closeEditor(open);
    }
    bool any = false;
    for (QTreeWidgetItemIterator i(tree_); *i; ++i) {
        const QVariant n = (*i)->data(0, kIndex);
        if (!n.isValid()) continue;
        const auto& o = advancedOptions()[n.toUInt()];
        const QVariant v = within(o, (*i)->data(1, kValue));
        if (v == advanced(c_->settings(), o.key)) continue;
        any = true;
        const QString key = QString("advanced/") + o.key;
        if (v == o.standard) c_->settings().remove(key); else c_->settings().setValue(key, v); // so that a later version may have a better one
    }
    if (any) c_->applyAdvanced();
}

} // namespace lv::ui
