#include "described_page.h"
#include "controller.h"
#include "places.h"
#include "steady.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputMethod>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <deque>
#include <set>
#include <utility>

namespace lv::ui {

using bridge::ViewControl, bridge::ViewEvent, bridge::ViewInput;

namespace {

constexpr int kTyping = 150;  // ms between two that are sent while keys come fast
constexpr int kSettle = 1000; // ms after which an answer to the last one is surely there

// luvar::control_kind and control_flags
enum Kind : uint32_t { kGroup = 1, kNote, kStatus, kText, kLines, kPassword, kNumber, kToggle, kChoice, kButton, kTable, kFolder };
enum Flag : uint32_t { kOff = 1, kSameRow = 2, kChecks = 4, kEdits = 8, kLink = 16, kWarning = 32 };

double toDouble(const std::string& s, double otherwise) {
    double v = 0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
    return error == std::errc() && std::isfinite(v) ? v : otherwise;
}
int decimals(std::initializer_list<double> values) { // that these need
    int n = 0;
    for (const double v : values)
        for (double scaled = v; n < 6 && std::isfinite(v); ++n) {
            scaled = v * std::pow(10, n);
            if (std::abs(scaled - std::round(scaled)) < 1e-6) break;
        }
    return n;
}

bool isLine(uint32_t kind) { return kind == kText || kind == kPassword || kind == kFolder; }
bool hasLabel(uint32_t kind) { return isLine(kind) || kind == kLines || kind == kNumber || kind == kChoice || kind == kTable; }

// The rows of a table. What changes is told in as few steps as possible, so that the selection and an open editor stay
class Cells : public QAbstractTableModel {
public:
    std::function<void(int row, bool on)> checked;
    std::function<void(int row, int column, const QString& text)> edited;
    using QAbstractTableModel::QAbstractTableModel;

    void set(const ViewControl& c) {
        const size_t columns = c.options.size();
        QStringList names;
        for (auto& o : c.options) names.append(qt(o));
        flags_ = c.flags;
        std::vector<Row> rows(columns ? c.cells.size() / columns : 0);
        for (size_t i = 0; i < rows.size(); ++i) {
            for (size_t k = 0; k < columns; ++k) rows[i].cells.push_back(qt(c.cells[i * columns + k]));
            rows[i].on = i < c.checked.size() && c.checked[i];
        }
        if (names != names_) {
            beginResetModel();
            names_ = names;
            rows_ = std::move(rows);
            endResetModel();
            return;
        }
        size_t from = 0, end = 0; // what is the same at both ends
        while (from < std::min(rows.size(), rows_.size()) && rows[from].cells == rows_[from].cells) ++from;
        while (end < std::min(rows.size(), rows_.size()) - from && rows[rows.size() - 1 - end].cells == rows_[rows_.size() - 1 - end].cells) ++end;
        const size_t common = std::min(rows.size(), rows_.size()) - end; // up to here they are changed, after it they come or go
        if (rows_.size() > rows.size()) {
            beginRemoveRows({}, int(common), int(rows_.size() - end) - 1);
            rows_.erase(rows_.begin() + long(common), rows_.end() - long(end));
            endRemoveRows();
        } else if (rows.size() > rows_.size()) {
            beginInsertRows({}, int(common), int(rows.size() - end) - 1);
            rows_.insert(rows_.begin() + long(common), rows.begin() + long(common), rows.end() - long(end));
            endInsertRows();
        }
        for (size_t i = 0; i < rows.size(); ++i)
            for (size_t k = 0; k < columns; ++k)
                if (rows[i].cells[k] != rows_[i].cells[k] || (!k && rows[i].on != rows_[i].on)) {
                    rows_[i].cells[k] = rows[i].cells[k];
                    if (!k) rows_[i].on = rows[i].on;
                    emit dataChanged(index(int(i), int(k)), index(int(i), int(k)));
                }
    }
    int rowCount(const QModelIndex& in = {}) const override { return in.isValid() ? 0 : int(rows_.size()); }
    int columnCount(const QModelIndex& in = {}) const override { return in.isValid() ? 0 : int(names_.size()); }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        return o == Qt::Horizontal && role == Qt::DisplayRole ? QVariant(names_.value(section)) : QVariant();
    }
    QVariant data(const QModelIndex& i, int role) const override {
        const Row& r = rows_[size_t(i.row())];
        if (role == Qt::DisplayRole || role == Qt::EditRole) return r.cells[size_t(i.column())];
        if (role == Qt::CheckStateRole && !i.column() && flags_ & kChecks) return r.on ? Qt::Checked : Qt::Unchecked;
        return {};
    }
    Qt::ItemFlags flags(const QModelIndex& i) const override {
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren | (flags_ & kEdits ? Qt::ItemIsEditable : Qt::NoItemFlags) | (flags_ & kChecks && !i.column() ? Qt::ItemIsUserCheckable : Qt::NoItemFlags);
    }
    bool setData(const QModelIndex& i, const QVariant& v, int role) override {
        Row& r = rows_[size_t(i.row())];
        if (role == Qt::CheckStateRole) { r.on = v.toInt() == Qt::Checked; if (checked) checked(i.row(), r.on); }
        else if (role != Qt::EditRole || v.toString() == r.cells[size_t(i.column())]) return false;
        else { r.cells[size_t(i.column())] = v.toString(); if (edited) edited(i.row(), i.column(), v.toString()); }
        emit dataChanged(i, i);
        return true;
    }

private:
    struct Row { QStringList cells; bool on = false; };
    QStringList names_;
    std::vector<Row> rows_;
    uint32_t flags_ = 0;
};

class CellEditor : public QStyledItemDelegate { // which nothing that comes from the component changes while it is open
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    mutable QPointer<QWidget> open;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& o, const QModelIndex& i) const override { return open = QStyledItemDelegate::createEditor(parent, o, i); }
    void setEditorData(QWidget* editor, const QModelIndex& i) const override {
        if (editor->property("filled").toBool()) return;
        editor->setProperty("filled", true);
        QStyledItemDelegate::setEditorData(editor, i);
    }
    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override { return QStyledItemDelegate::sizeHint(o, i).expandedTo({0, o.fontMetrics.height() + 6}); }
    void finish() { // as Enter does
        if (!open) return;
        emit commitData(open);
        emit closeEditor(open);
    }
};

class Table : public Steady<QTreeView> {
public:
    using Steady::Steady;
    int rows = 0;
    QSize sizeHint() const override { return {QTreeView::sizeHint().width(), minimumSizeHint().height()}; }
    QSize minimumSizeHint() const override { return {fontMetrics().averageCharWidth() * 20, (fontMetrics().height() + 6) * (std::clamp(rows, 3, 8) + 1) + header()->sizeHint().height() + 2 * frameWidth()}; } // some are seen, and the rest is scrolled to
    void setRows(int n) { if (std::exchange(rows, n) != n) updateGeometry(); }
};

QLabel* words(const QString& name) {
    auto* l = new QLabel;
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
}
QString tip(const std::string& text) { return text.empty() ? QString() : "<p>" + qt(text).toHtmlEscaped().replace("\n", "<br>") + "</p>"; } // as HTML it is wrapped

} // namespace

struct DescribedPage::Field {
    std::string key;
    ViewControl now; // as the component said last
    QWidget* widget = nullptr;
    QLabel* label = nullptr;        // before it, or null
    std::deque<std::string> sent;   // after that, of what is typed
    bool waits = false;             // there is something that was not sent yet
    bool doubted = false;           // the component has said something else since it was sent
    std::function<std::string()> value; // in the widget

    ~Field() {
        for (QWidget* w : std::initializer_list<QWidget*>{widget, label}) {
            if (!w) continue;
            if (auto* t = qobject_cast<QTreeView*>(w)) t->selectionModel()->blockSignals(true);
            w->blockSignals(true);
            w->hide();
            w->deleteLater(); // it may be what is at work now
        }
    }
    // Whether v, which the component says now, is to be put into the widget. Answers to what was typed some letters ago are not
    bool news(const std::string& v, bool trust) {
        if (waits) return false; // the answer to that will come
        const std::string there = value();
        if (v == there) { sent.clear(); doubted = false; return false; }
        if (const auto at = std::find(sent.begin(), sent.end(), v); at != sent.end()) { sent.erase(sent.begin(), at + 1); return false; }
        if (!trust && !sent.empty() && v == now.value && widget->hasFocus()) { doubted = true; return false; } // it was said before that arrived, or it was not taken
        sent.clear();
        doubted = false;
        return true;
    }
};

DescribedPage::DescribedPage(std::unique_ptr<DescribedView> view, QWidget* parent)
    : QWidget(parent), view_(std::move(view)), text_(words("described_text")), problem_(words("described_problem")), again_(new QPushButton("Try again")), area_(new QScrollArea), inside_(new QWidget) {
    setObjectName("described_page");
    text_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    problem_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    problem_->hide();
    again_->setObjectName("described_again");
    again_->setAutoDefault(false);
    area_->setFrameShape(QFrame::NoFrame);
    area_->setWidgetResizable(true);
    area_->setWidget(inside_);
    new QVBoxLayout(inside_);
    auto* row = new QHBoxLayout;
    row->addWidget(again_);
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const int margin = style()->pixelMetric(QStyle::PM_LayoutLeftMargin);
    for (auto* l : {text_, problem_}) l->setContentsMargins(margin, margin, margin, 0);
    row->setContentsMargins(margin, 6, margin, 0);
    layout->addWidget(text_);
    layout->addLayout(row);
    layout->addWidget(area_, 1);
    layout->addWidget(problem_);
    layout->addStretch();
    colour();
    say("Starting the component...");
    typed_.setSingleShot(true);
    typed_.setInterval(kTyping);
    connect(&typed_, &QTimer::timeout, this, &DescribedPage::flush);
    connect(again_, &QPushButton::clicked, this, &DescribedPage::againWanted);
    view_->listen([this](ViewEvent& e) { if (e.kind == ViewEvent::Controls) fill(e); }, [this](const QString& problem) {
        typed_.stop();
        say(problem.isEmpty() ? "The component has closed this page." : (filled_ ? "The component stopped: " : "This page cannot be shown: ") + problem, true);
        emit closed(problem);
    });
}
DescribedPage::~DescribedPage() { // the widgets go later than what is here, and tell nothing any more
    for (auto& f : order_) {
        f->widget->removeEventFilter(this);
        QObject::disconnect(f->widget, nullptr, this, nullptr);
        if (auto* t = qobject_cast<QTreeView*>(f->widget)) QObject::disconnect(t->selectionModel(), nullptr, this, nullptr);
        f->widget = f->label = nullptr;
    }
}

void DescribedPage::say(const QString& text, bool again) {
    text_->setText(text);
    text_->setVisible(!text.isEmpty());
    again_->setVisible(again);
    area_->setVisible(text.isEmpty());
    if (!text.isEmpty()) complain("");
}
void DescribedPage::complain(const QString& problem) {
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
}
QSize DescribedPage::sizeHint() const {
    const QLayout* l = inside_->layout();
    const int width = std::max(fontMetrics().averageCharWidth() * 72, l->sizeHint().width());
    return {width, (l->hasHeightForWidth() ? l->totalHeightForWidth(width) : l->sizeHint().height()) + (problem_->isHidden() ? 0 : problem_->heightForWidth(width))};
}
void DescribedPage::focusFirst() {
    for (auto& f : order_) if (f->widget->focusPolicy() & Qt::TabFocus && f->widget->isEnabled()) return f->widget->setFocus(Qt::TabFocusReason);
}
void DescribedPage::colour() {
    const QColor warning = warningColour(palette());
    const auto paint = [&](QWidget* w) {
        QPalette p;
        p.setColor(QPalette::WindowText, warning);
        w->setPalette(p);
    };
    paint(problem_);
    for (auto& f : order_) {
        if (f->now.kind != kNote && f->now.kind != kStatus) continue;
        if (f->now.flags & kWarning) paint(f->widget);
        else f->widget->setPalette({});
    }
}
void DescribedPage::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() != QEvent::PaletteChange) return;
    colour();
    for (auto& f : order_) // links have the colour of when they were set
        if (auto* l = qobject_cast<QLabel*>(f->widget); l && l->textFormat() == Qt::RichText) { const QString text = l->text(); l->clear(); l->setText(text); }
}
bool DescribedPage::eventFilter(QObject* watched, QEvent* e) {
    if (e->type() == QEvent::Wheel && !static_cast<QWidget*>(watched)->hasFocus()) { e->ignore(); return true; } // it scrolls the page, and changes nothing by the way
    if (e->type() == QEvent::FocusOut) {
        if (typed_.isActive()) flush();
        // If the component did not take what was typed, that is to be seen. Its answer may be on the way. One that says nothing has taken it:
        // it only answers if something else changes, too
        for (auto& f : order_)
            if (f->widget == watched && !f->sent.empty()) QTimer::singleShot(kSettle, this, [this, weak = std::weak_ptr(f)] {
                const auto f = weak.lock();
                if (!f || f->waits || f->widget->hasFocus() || f->sent.empty()) return;
                if (!std::exchange(f->doubted, false)) f->now.value = f->sent.back();
                f->sent.clear();
                const ViewControl now = f->now;
                quiet_ = true;
                update(*f, now);
                quiet_ = false;
            });
    }
    return QWidget::eventFilter(watched, e);
}

// What the user does

void DescribedPage::send(ViewInput input) {
    complain("");
    view_->send(std::move(input));
}
void DescribedPage::later(Field& f) {
    if (quiet_) return;
    f.waits = true;
    if (!typed_.isActive()) typed_.start();
}
void DescribedPage::flush() {
    typed_.stop();
    for (auto& f : std::vector(order_)) {
        if (!std::exchange(f->waits, false)) continue;
        ViewInput i;
        i.kind = ViewInput::Changed;
        i.id = f->now.id;
        i.text = f->value();
        if (f->sent.empty() ? i.text == f->now.value : i.text == f->sent.back()) continue; // changed, and back
        f->sent.push_back(i.text);
        f->doubted = false;
        if (f->sent.size() > 100) f->sent.pop_front();
        touched_ |= f->now.kind != kTable;
        send(std::move(i));
    }
}
void DescribedPage::apply(DescribedView::Applied done, bool always) {
    QGuiApplication::inputMethod()->commit();
    for (auto& f : order_) {
        if (f->now.kind == kNumber) static_cast<QDoubleSpinBox*>(f->widget)->interpretText();
        if (f->now.kind == kTable) static_cast<CellEditor*>(static_cast<QTreeView*>(f->widget)->itemDelegate())->finish();
    }
    flush();
    if (!always && !changed_ && !touched_) { if (done) done(""); return; }
    view_->apply([self = QPointer(this), done = std::move(done)](const QString& problem) {
        if (self) {
            self->trust_ = true;
            if (problem.isEmpty()) self->touched_ = false;
            if (!self->view_->closed()) self->complain(problem);
        }
        if (done) done(problem);
    });
}
void DescribedPage::reset() {
    flush();
    ViewInput i;
    i.kind = ViewInput::Reset;
    trust_ = touched_ = true;
    send(std::move(i));
}

// What the component says

DescribedPage::FieldRef DescribedPage::make(const ViewControl& c, QWidget* parent) {
    const auto made = std::make_shared<Field>();
    Field* f = made.get(); // the widgets go with it
    f->now.kind = c.kind;
    f->now.id = c.id;
    f->now.step = 0; // so that all is new
    f->value = [f] { return f->now.value; };
    const auto one = [this, f](uint32_t kind, const std::string& text = "", uint32_t row = 0, uint32_t column = 0) {
        if (quiet_) return;
        flush(); // first what was typed before
        ViewInput i;
        i.kind = kind;
        i.id = f->now.id;
        i.text = text;
        i.row = row;
        i.column = column;
        trust_ = touched_ = true; // the rest may change with it
        send(std::move(i));
    };
    switch (c.kind) {
    case kText: case kPassword: case kFolder: {
        auto* w = new QLineEdit(parent);
        if (c.kind == kFolder) {
            auto* pick = w->addAction(QIcon::fromTheme("document-open-folder", style()->standardIcon(QStyle::SP_DirOpenIcon)), QLineEdit::TrailingPosition);
            pick->setText("Choose a folder");
            connect(pick, &QAction::triggered, this, [this, w] {
                const QPointer<QLineEdit> to = w; // the component may end meanwhile
                if (const QString folder = lasting(QFileDialog::getExistingDirectory(this, "Choose a folder", w->text())); to && !folder.isEmpty()) to->setText(folder);
            });
        }
        if (c.kind == kPassword) w->setEchoMode(QLineEdit::Password);
        f->value = [w] { return std8(w->text()); };
        connect(w, &QLineEdit::textChanged, this, [this, f] { later(*f); });
        f->widget = w;
        break;
    }
    case kLines: {
        auto* w = new QPlainTextEdit(parent);
        w->setTabChangesFocus(true);
        w->setFixedHeight(w->fontMetrics().lineSpacing() * 5 + int(w->document()->documentMargin() * 2) + w->frameWidth() * 2);
        f->value = [w] { return std8(w->toPlainText()); };
        connect(w, &QPlainTextEdit::textChanged, this, [this, f] { later(*f); });
        f->widget = w;
        break;
    }
    case kNumber: {
        auto* w = new QDoubleSpinBox(parent);
        w->setFocusPolicy(Qt::StrongFocus);
        w->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
        f->value = [w] { return std8(QString::number(w->value(), 'f', w->decimals())); };
        connect(w, &QDoubleSpinBox::valueChanged, this, [this, f] { later(*f); });
        f->widget = w;
        break;
    }
    case kToggle: {
        auto* w = new QCheckBox(parent);
        connect(w, &QCheckBox::toggled, this, [one](bool on) { one(ViewInput::Changed, on ? "1" : "0"); });
        f->widget = w;
        break;
    }
    case kChoice: {
        auto* w = new QComboBox(parent);
        w->setFocusPolicy(Qt::StrongFocus);
        w->setMinimumContentsLength(6);
        w->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        connect(w, &QComboBox::activated, this, [one](int i) { one(ViewInput::Changed, std::to_string(i)); });
        f->widget = w;
        break;
    }
    case kButton: {
        auto* w = new QPushButton(parent);
        w->setAutoDefault(false);
        connect(w, &QPushButton::clicked, this, [one] { one(ViewInput::Pressed); });
        f->widget = w;
        break;
    }
    case kTable: {
        auto* w = new Table(parent);
        auto* cells = new Cells(w);
        w->setModel(cells);
        w->setItemDelegate(new CellEditor(w));
        w->setRootIsDecorated(false);
        w->setItemsExpandable(false);
        w->setUniformRowHeights(true);
        w->setAlternatingRowColors(true);
        w->setAllColumnsShowFocus(true);
        w->setSelectionMode(QAbstractItemView::ExtendedSelection);
        w->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        cells->checked = [one](int row, bool on) { one(ViewInput::Checked, "", uint32_t(row), on); };
        cells->edited = [one](int row, int column, const QString& text) { one(ViewInput::Edited, std8(text), uint32_t(row), uint32_t(column)); };
        f->value = [w] {
            std::set<int> rows;
            for (auto& i : w->selectionModel()->selectedRows()) rows.insert(i.row());
            std::string out;
            for (const int row : rows) out += (out.empty() ? "" : " ") + std::to_string(row);
            return out;
        };
        connect(w->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this, f] { later(*f); });
        f->widget = w;
        break;
    }
    default: { // text, also of kinds that are newer than this
        auto* w = words("");
        w->setParent(parent);
        w->setOpenExternalLinks(true);
        f->widget = w;
    }
    }
    if (f->widget->focusPolicy() != Qt::NoFocus) f->widget->installEventFilter(this);
    if (c.kind != kGroup) f->widget->setObjectName("described_" + qt(c.id));
    const bool before = hasLabel(c.kind);
    if (before && !c.label.empty()) {
        f->label = new QLabel(parent);
        f->label->setBuddy(f->widget);
    }
    return made;
}

void DescribedPage::update(Field& f, const ViewControl& c) {
    const ViewControl& was = f.now;
    const bool fresh = !was.step;
    if (f.label) {
        if (const QString text = withoutLetters(c.label); f.label->text() != text) f.label->setText(text);
        f.widget->setAccessibleName(qt(c.label));
    }
    const bool off = c.flags & kOff;
    if (f.widget->isEnabled() == off || fresh) {
        f.widget->setEnabled(!off);
        if (f.label) f.label->setEnabled(!off);
    }
    if (fresh || c.help != was.help) { f.widget->setToolTip(tip(c.help)); if (f.label) f.label->setToolTip(tip(c.help)); }
    switch (c.kind) {
    case kText: case kPassword: case kFolder: {
        auto* w = static_cast<QLineEdit*>(f.widget);
        if (!f.news(c.value, trust_)) break;
        const int at = w->cursorPosition(), from = w->selectionStart(), length = w->selectionLength();
        const bool atEnd = at == w->text().size();
        w->setText(qt(c.value));
        if (fresh) w->setCursorPosition(0); // a long one is seen from its beginning
        else if (from >= 0) w->setSelection(from == at ? from + length : from, from == at ? -length : length);
        else if (!atEnd) w->setCursorPosition(at);
        break;
    }
    case kLines: {
        auto* w = static_cast<QPlainTextEdit*>(f.widget);
        if (!f.news(c.value, trust_)) break;
        const QTextCursor before = w->textCursor();
        const int scrolled = w->verticalScrollBar()->value(), anchor = before.anchor(), at = before.position();
        w->setPlainText(qt(c.value));
        const int most = std::max(0, w->document()->characterCount() - 1);
        QTextCursor now = w->textCursor();
        now.setPosition(std::min(anchor, most));
        now.setPosition(std::min(at, most), QTextCursor::KeepAnchor);
        w->setTextCursor(now);
        w->verticalScrollBar()->setValue(scrolled);
        break;
    }
    case kNumber: {
        auto* w = static_cast<QDoubleSpinBox*>(f.widget);
        const bool limits = c.most > c.least;
        if (fresh || c.least != was.least || c.most != was.most || c.step != was.step) {
            const double step = std::isfinite(c.step) && c.step > 0 ? c.step : 1;
            w->setDecimals(decimals({step, c.least, toDouble(c.value, 0)}));
            w->setRange(limits ? c.least : -1e9, limits ? c.most : 1e9);
            w->setSingleStep(step);
        }
        if (fresh || c.suffix != was.suffix) w->setSuffix(c.suffix.empty() ? QString() : " " + qt(c.suffix));
        const double value = toDouble(c.value, w->value());
        if (f.news(std8(QString::number(std::clamp(value, w->minimum(), w->maximum()), 'f', w->decimals())), trust_)) w->setValue(value);
        break;
    }
    case kToggle: {
        auto* w = static_cast<QCheckBox*>(f.widget);
        if (const QString text = withoutLetters(c.label); w->text() != text) w->setText(text);
        w->setChecked(c.value == "1");
        break;
    }
    case kChoice: {
        auto* w = static_cast<QComboBox*>(f.widget);
        if (fresh || c.options != was.options) {
            w->clear();
            for (auto& o : c.options) w->addItem(qt(o));
        }
        const double at = toDouble(c.value, -1);
        w->setCurrentIndex(at >= 0 && at < w->count() ? int(at) : -1);
        break;
    }
    case kButton:
        if (auto* w = static_cast<QPushButton*>(f.widget); w->text() != withoutLetters(c.label)) w->setText(withoutLetters(c.label));
        break;
    case kTable: {
        auto* w = static_cast<QTreeView*>(f.widget);
        auto* cells = static_cast<Cells*>(w->model());
        cells->set(c);
        if (fresh || c.options != was.options) {
            for (int i = 0; i < cells->columnCount(); ++i) {
                w->resizeColumnToContents(i);
                w->setColumnWidth(i, std::min(w->columnWidth(i) + 16, fontMetrics().averageCharWidth() * 40));
            }
        }
        static_cast<Table*>(w)->setRows(cells->rowCount());
        if (c.value != was.value && f.news(c.value, true)) {
            QItemSelection rows;
            for (const auto& part : qt(c.value).split(' ', Qt::SkipEmptyParts))
                if (const int i = part.toInt(); i >= 0 && i < cells->rowCount()) rows.select(cells->index(i, 0), cells->index(i, cells->columnCount() - 1));
            w->selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect);
        }
        break;
    }
    default: {
        auto* w = static_cast<QLabel*>(f.widget);
        const QUrl to(qt(c.value), QUrl::StrictMode);
        const bool link = c.flags & kLink && to.isValid() && (to.scheme() == "http" || to.scheme() == "https" || to.scheme() == "mailto"); // nothing that starts a program
        const QString text = link ? "<a href=\"" + to.toString(QUrl::FullyEncoded).toHtmlEscaped() + "\">" + qt(c.label).toHtmlEscaped() + "</a>" : qt(c.label);
        if (w->text() == text) break;
        w->setTextFormat(link ? Qt::RichText : Qt::PlainText);
        w->setText(text);
        w->setTextInteractionFlags(link ? Qt::TextBrowserInteraction : c.kind == kStatus || c.flags & kWarning ? Qt::TextSelectableByMouse : Qt::NoTextInteraction);
        if (link && c.help.empty()) w->setToolTip(to.toDisplayString().toHtmlEscaped());
    }
    }
    f.now = c;
    if (!f.now.step) f.now.step = 1;
}

void DescribedPage::fill(const ViewEvent& e) {
    quiet_ = true; // what changes now is not the user's doing
    std::map<std::string, int> seen;
    std::vector<std::string> shape;
    std::vector<FieldRef> all;
    bool same = true;
    for (auto& c : e.controls) {
        std::string key = std::to_string(c.kind) + ":" + (c.kind == kGroup && c.id.empty() ? c.label : c.id);
        if (const int n = seen[key]++) key += "#" + std::to_string(n); // of those without an id, or with one that is taken
        shape.push_back(key + (c.flags & kSameRow ? "+" : "") + (c.label.empty() ? "" : "l"));
        FieldRef& f = fields_[key];
        const bool labelled = f && f->label;
        if (!f || (f->widget && labelled == c.label.empty() && hasLabel(c.kind))) {
            f = make(c, inside_);
            f->key = key;
            same = false;
        }
        update(*f, c);
        all.push_back(f);
    }
    if (!same || shape != shape_ || !filled_) {
        std::erase_if(fields_, [&](auto& f) { return std::find(all.begin(), all.end(), f.second) == all.end(); });
        shape_ = std::move(shape);
        arrange(all);
    }
    for (auto& f : all) {
        if (f->now.kind != kGroup) continue;
        auto* box = static_cast<QGroupBox*>(groups_.at(f->key).box);
        box->setTitle(withoutLetters(f->now.label));
        box->setEnabled(!(f->now.flags & kOff));
    }
    order_ = std::move(all);
    colour();
    quiet_ = false;
    trust_ = false;
    if (!text_->isHidden()) say("");
    if (std::exchange(changed_, e.changes) != changed_) emit changedChanged(changed_);
    if (!std::exchange(filled_, true)) emit filledFirst();
}

// Puts the widgets where they belong. Those that stay in their group keep the focus, and it is given back to one that does not
void DescribedPage::arrange(const std::vector<FieldRef>& all) {
    const QPointer<QWidget> focus = QApplication::focusWidget();
    const bool ours = focus && isAncestorOf(focus);
    const int scrolled = area_->verticalScrollBar()->value();
    auto* page = static_cast<QVBoxLayout*>(inside_->layout());
    while (auto* item = page->takeAt(0)) delete item; // not the widgets
    for (auto& [key, g] : groups_) g.used = false;

    int leading = 0; // how wide labels are, in all groups, so that all fields begin at the same place
    for (auto& f : all) if (f->label && f->now.kind != kTable && !(f->now.flags & kSameRow)) leading = std::max(leading, f->label->sizeHint().width());
    bool stretched = false;
    QWidget* last = nullptr;
    for (size_t i = 0; i < all.size();) {
        const bool titled = all[i]->now.kind == kGroup;
        const std::string name = titled ? all[i]->key : "";
        Group& g = groups_[name];
        if (!g.box) g.box = titled ? new QGroupBox(inside_) : new QWidget(inside_);
        g.used = true;
        if (titled) {
            all[i]->widget->hide(); // the title is all of it
            ++i;
        }
        size_t end = i;
        bool labelled = false, tall = false;
        for (; end < all.size() && all[end]->now.kind != kGroup; ++end) { labelled |= all[end]->label && all[end]->now.kind != kTable; tall |= all[end]->now.kind == kTable; }
        delete g.box->layout();
        auto* grid = new QGridLayout(g.box);
        if (!titled) grid->setContentsMargins(0, 0, 0, 0);
        grid->setColumnStretch(1, 1);
        if (labelled) grid->setColumnMinimumWidth(0, leading);
        const int gap = std::max(style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing), 6);
        grid->setHorizontalSpacing(gap + 4);
        for (int row = 0; i < end; ++row) {
            auto* line = new QHBoxLayout;
            line->setSpacing(gap);
            const uint32_t kind = all[i]->now.kind;
            const bool wide = kind == kTable || kind == kNote || !labelled; // from the left edge
            if (kind == kTable && all[i]->label) grid->addWidget(all[i]->label, row++, 0, 1, 2);
            else if (all[i]->label) {
                grid->addWidget(all[i]->label, row, 0, kind == kLines ? Qt::AlignTop : Qt::AlignVCenter);
                all[i]->label->setContentsMargins(0, kind == kLines ? 4 : 0, 0, 0);
            }
            bool filled = false;
            const size_t first = i;
            do {
                Field& f = *all[i];
                if (f.widget->parentWidget() != g.box) f.widget->setParent(g.box);
                if (f.label && f.label->parentWidget() != g.box) f.label->setParent(g.box);
                const bool grows = f.now.kind <= kPassword || f.now.kind == kFolder || f.now.kind == kTable;
                if (f.label && i > first) line->addWidget(f.label);
                line->addWidget(f.widget, grows ? 1 : 0);
                f.widget->show();
                if (f.label) f.label->show();
                filled |= grows;
                if (last) setTabOrder(last, f.widget);
                last = f.widget;
                ++i;
            } while (i < end && all[i]->now.flags & kSameRow);
            if (!filled) line->addStretch(1);
            grid->addLayout(line, row, wide ? 0 : 1, 1, wide ? 2 : 1);
            if (kind == kTable) grid->setRowStretch(row, 1);
        }
        page->addWidget(g.box, tall);
        g.box->show();
        stretched |= tall;
    }
    if (!stretched) page->addStretch(1);
    for (auto i = groups_.begin(); i != groups_.end();) if (i->second.used) ++i; else { i->second.box->hide(); i->second.box->deleteLater(); i = groups_.erase(i); }
    area_->verticalScrollBar()->setValue(scrolled);
    if (ours && focus && QApplication::focusWidget() != focus && isAncestorOf(focus)) focus->setFocus(Qt::OtherFocusReason);
}

// The dialog

DescribedDialog::DescribedDialog(std::unique_ptr<DescribedView> view, const QString& title, QWidget* parent)
    : QDialog(parent), page_(new DescribedPage(std::move(view))), buttons_(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("described_dialog");
    setWindowTitle(title);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(page_, 1);
    const int margin = style()->pixelMetric(QStyle::PM_LayoutBottomMargin);
    buttons_->setContentsMargins(margin, margin, margin, margin);
    layout->addWidget(buttons_);
    connect(buttons_, &QDialogButtonBox::accepted, this, &DescribedDialog::ok);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    const auto appear = [this] {
        if (isVisible()) return;
        const QSize most = screen()->availableSize() * 4 / 5, wanted = page_->sizeHint() + QSize(0, buttons_->sizeHint().height());
        resize(wanted.boundedTo(most));
        QDialog::show();
        page_->focusFirst();
        fit();
    };
    connect(page_, &DescribedPage::filledFirst, this, appear);
    connect(page_, &DescribedPage::closed, this, [this](const QString& problem) {
        if (!isVisible()) return deleteLater();
        if (problem.isEmpty()) return reject();
        buttons_->button(QDialogButtonBox::Ok)->setEnabled(false); // it says why
    });
    if (page_->filled()) appear();
}
void DescribedDialog::fit() {
    QTimer::singleShot(0, this, [this] { // once all of it has its place
        const int most = screen()->availableSize().height() * 4 / 5;
        if (const int hidden = page_->area_->verticalScrollBar()->maximum(); hidden > 0 && height() < most) resize(width(), std::min(height() + hidden, most));
    });
}
void DescribedDialog::ok() {
    auto* button = buttons_->button(QDialogButtonBox::Ok);
    button->setEnabled(false); // until it is known
    page_->apply([self = QPointer(this)](const QString& problem) {
        if (!self) return;
        if (problem.isEmpty()) return self->accept();
        self->buttons_->button(QDialogButtonBox::Ok)->setEnabled(!self->page_->view_->closed());
        self->fit(); // the reason needs room, too
    }, true);
}

} // namespace lv::ui
