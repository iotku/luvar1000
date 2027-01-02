#include "gain_page.h"
#include "audio/source.h"
#include "convert/gain_scan.h"
#include "core/titleformat.h"

#include <QAction>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>

namespace lv::ui {
namespace {

constexpr struct { const char *name, *tag; double audio::ReplayGain::*value; bool peak; } kColumns[] = {
    {"Track gain", "replaygain_track_gain", &audio::ReplayGain::trackGain, false}, {"Album gain", "replaygain_album_gain", &audio::ReplayGain::albumGain, false},
    {"Track peak", "replaygain_track_peak", &audio::ReplayGain::trackPeak, true}, {"Album peak", "replaygain_album_peak", &audio::ReplayGain::albumPeak, true}}; // from column 1 on

QString shown(const audio::ReplayGain& g, int column) {
    auto& c = kColumns[column - 1];
    return qt(c.peak ? convert::peakText(g.*c.value) : convert::gainText(g.*c.value));
}

} // namespace

GainPage::GainPage(const std::vector<core::TrackRef>& tracks, QWidget* parent)
    : QWidget(parent), tracks_(tracks), table_(new QTableWidget(int(tracks.size()), 5)), set_(new QPushButton("Set value...")), remove_(new QPushButton("Remove values")) {
    setObjectName("gain_page");
    table_->setObjectName("gains");
    QStringList names{"Name"};
    for (auto& c : kColumns) names.append(c.name);
    table_->setHorizontalHeaderLabels(names);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int i = 1; i < 5; ++i) table_->setColumnWidth(i, 84);
    table_->verticalHeader()->hide();
    std::map<std::string, int> files;
    for (auto& t : tracks_) ++files[t->path];
    static const core::TitleFormat name("[%artist% - ]%title%");
    for (int r = 0; r < int(tracks_.size()); ++r) {
        const core::Track& t = *tracks_[size_t(r)];
        Row row;
        row.before.read(t.tags);
        row.now = row.before;
        if (audio::isAddress(t.path)) row.fixed = "This is not a file";
        else if (!t.sheet().empty() || t.start() > 0 || t.end() > 0) row.fixed = "A track of a cue sheet has no tags of its own";
        else if (files[t.path] > 1) row.fixed = "Several of these tracks are in one file, which has only one set of tags";
        rows_.push_back(row);
        for (int column = 0; column < 5; ++column) {
            auto* i = new QTableWidgetItem(column ? QString() : qt(name(t)));
            if (!column) i->setToolTip(qt(t.path));
            else {
                i->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                const bool none = kColumns[column - 1].peak && !convert::holdsPeaks(t);
                i->setToolTip(none ? "Opus files hold no peaks" : row.fixed);
                if (!none && row.fixed.isEmpty()) { table_->setItem(r, column, i); continue; }
            }
            i->setFlags(i->flags() & ~Qt::ItemIsEditable);
            table_->setItem(r, column, i);
        }
        show(r);
    }
    connect(table_, &QTableWidget::cellChanged, this, [this](int r, int column) {
        if (column) { change(r, column, table_->item(r, column)->text()); show(r); } // as it was, if it is no such value
    });
    auto* key = new QAction(table_);
    key->setShortcut(QKeySequence::Delete);
    key->setShortcutContext(Qt::WidgetShortcut);
    connect(key, &QAction::triggered, this, [this] { set(""); });
    table_->addAction(key);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        QMenu menu;
        fillMenu(&menu);
        menu.exec(table_->viewport()->mapToGlobal(at));
    });
    connect(set_, &QPushButton::clicked, this, &GainPage::ask);
    connect(remove_, &QPushButton::clicked, this, [this] { set(""); });
    const auto update = [this] { for (auto* b : {set_, remove_}) b->setEnabled(!chosen().empty()); };
    connect(table_, &QTableWidget::itemSelectionChanged, this, update);
    update();
    auto* row = new QHBoxLayout;
    for (auto* b : {set_, remove_}) { b->setAutoDefault(false); row->addWidget(b); }
    row->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(table_);
    layout->addLayout(row);
}

std::vector<std::pair<int, int>> GainPage::chosen() const {
    std::vector<std::pair<int, int>> out;
    for (auto* i : table_->selectedItems()) if (i->column() && (i->flags() & Qt::ItemIsEditable)) out.push_back({i->row(), i->column()});
    return out;
}

bool GainPage::change(int r, int column, const QString& text) {
    auto& c = kColumns[column - 1];
    audio::ReplayGain g;
    g.read({{c.tag, std8(text.trimmed())}});
    const double v = g.*c.value;
    if (!text.trimmed().isEmpty() && (std::isnan(v) || std::abs(v) > 100 || (c.peak && v < 0))) return false;
    Row& row = rows_[size_t(r)];
    row.now.*c.value = v;
    if (shown(row.now, column) == shown(row.before, column)) row.now.*c.value = row.before.*c.value;
    return true;
}
void GainPage::show(int r) {
    const QSignalBlocker quiet(table_);
    const Row& row = rows_[size_t(r)];
    for (int column = 1; column < 5; ++column) {
        auto* i = table_->item(r, column);
        i->setText(shown(row.now, column));
        QFont font = table_->font();
        font.setBold(i->text() != shown(row.before, column)); // not written yet
        i->setFont(font);
    }
}
bool GainPage::set(const QString& text) {
    bool all = true;
    for (auto& [r, column] : chosen()) { all &= change(r, column, text); show(r); }
    return all;
}
void GainPage::ask() {
    const auto cells = chosen();
    if (cells.empty()) return;
    auto* d = new QInputDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setObjectName("set_gain");
    d->setWindowTitle("Set value");
    d->setLabelText(cells.size() == 1 ? "Gain in dB, such as -6.50, or a peak, such as 0.98:" : QString("For all %1 selected values. Gain in dB, such as -6.50, or a peak, such as 0.98:").arg(cells.size()));
    d->setTextValue(table_->item(cells[0].first, cells[0].second)->text());
    connect(d, &QInputDialog::textValueSelected, this, [this](const QString& text) {
        if (!set(text)) QMessageBox::warning(this, "Set value", "\"" + text + "\" does not fit all of the selected values. Those stay as they were.");
    });
    d->open();
}

std::vector<library::TagChanges> GainPage::take() {
    if (auto* editor = focusWidget(); editor && table_->isAncestorOf(editor)) table_->setFocus(); // finishes an open edit
    std::vector<library::TagChanges> out;
    for (size_t i = 0; i < rows_.size(); ++i) {
        out.push_back(convert::gainChanges(*tracks_[i], rows_[i].before, rows_[i].now));
        rows_[i].before = rows_[i].now;
        if (!out.back().empty()) show(int(i));
    }
    return out;
}

void GainPage::fillMenu(QMenu* menu) {
    menu->addAction(set_->text(), this, &GainPage::ask)->setEnabled(set_->isEnabled());
    menu->addAction(remove_->text(), this, [this] { set(""); })->setEnabled(remove_->isEnabled());
    menu->addSeparator();
    menu->addAction("Select all", table_, &QTableWidget::selectAll);
    menu->addAction("Discard changes", this, [this] { for (size_t i = 0; i < rows_.size(); ++i) { rows_[i].now = rows_[i].before; show(int(i)); } });
}

} // namespace lv::ui
