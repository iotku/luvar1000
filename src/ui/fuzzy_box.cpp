#include "fuzzy_box.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QLineEdit>
#include <QScrollBar>
#include <QStringListModel>
#include <QWheelEvent>

#include <algorithm>

namespace lv::ui {
namespace {

QString plain(const QString& s) { // lower case, without accents, and words apart by one space
    QString out;
    for (const QChar c : s.normalized(QString::NormalizationForm_KD)) {
        if (c.isMark()) continue;
        out += c.isLetterOrNumber() ? c.toLower() : QChar(' ');
    }
    return out.simplified();
}

// How many letters are wrong, missing, too many or swapped, at the start of a word
int mistakes(const QString& typed, const QString& word) {
    const int n = int(typed.size()), m = std::min(int(word.size()), n + 2);
    std::vector<std::vector<int>> d(size_t(n) + 1, std::vector<int>(size_t(m) + 1));
    for (int i = 0; i <= n; ++i)
        for (int j = 0; j <= m; ++j) {
            int& here = d[size_t(i)][size_t(j)];
            if (!i || !j) { here = i + j; continue; }
            here = std::min({d[size_t(i - 1)][size_t(j)] + 1, d[size_t(i)][size_t(j - 1)] + 1, d[size_t(i - 1)][size_t(j - 1)] + (typed[i - 1] != word[j - 1])});
            if (i > 1 && j > 1 && typed[i - 1] == word[j - 2] && typed[i - 2] == word[j - 1]) here = std::min(here, d[size_t(i - 2)][size_t(j - 2)] + 1);
        }
    return *std::min_element(d[size_t(n)].begin(), d[size_t(n)].end());
}

bool inOrder(const QString& letters, const QString& in, qsizetype from, qsizetype to) {
    qsizetype i = 0;
    for (qsizetype k = from; k < std::min(to, in.size()) && i < letters.size(); ++k) if (in[k] == letters[i]) ++i;
    return i == letters.size();
}

} // namespace

int fuzzy(const QString& words, const QString& text) {
    const QString typed = plain(words), all = plain(text);
    if (typed.isEmpty() || all.isEmpty()) return 0;
    if (all == typed) return 9;
    const QStringList has = all.split(' ');
    QString initials;
    for (auto& h : has) initials += h[0];
    if (all.startsWith(typed) || (typed.size() > 1 && initials.startsWith(typed))) return 8; // "uk" is not only the Ukraine
    if (all.contains(" " + typed)) return 7;
    if (all.contains(typed)) return 6;
    const QStringList wanted = typed.split(' ');
    const auto each = [&](auto fits) { return std::all_of(wanted.begin(), wanted.end(), [&](auto& w) { return std::any_of(has.begin(), has.end(), [&](auto& h) { return fits(w, h); }); }); };
    if (each([](auto& w, auto& h) { return h.startsWith(w); })) return 5;
    if (typed.size() > 1 && inOrder(typed, initials, 0, initials.size())) return 4;
    if (each([](auto& w, auto& h) { return mistakes(w, h) <= (w.size() < 4 ? 0 : w.size() < 7 ? 1 : 2); })) return 3;
    const QString letters = QString(typed).remove(' ');
    if (letters.size() > 2) // near each other, from the start of a word on
        for (qsizetype i = 0; i < all.size(); ++i) if (all[i] == letters[0] && (!i || all[i - 1] == ' ') && inOrder(letters, all, i, i + letters.size() * 2 + 1)) return 2;
    return 0;
}

FuzzyBox::FuzzyBox(const QString& any, QWidget* parent) : QComboBox(parent), any_(any), completer_(new QCompleter(this)), suggested_(new QStringListModel(this)) {
    setEditable(true);
    setInsertPolicy(QComboBox::NoInsert);
    setCompleter(nullptr); // it only knows how entries begin
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(14);
    setMaxVisibleItems(20);
    lineEdit()->setPlaceholderText(any);
    lineEdit()->setClearButtonEnabled(true);
    completer_->setModel(suggested_);
    completer_->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    completer_->setMaxVisibleItems(12);
    completer_->setWidget(lineEdit());
    setEntries({}, false);

    connect(lineEdit(), &QLineEdit::textEdited, this, [this](const QString& t) {
        QStringList l;
        for (auto& e : suggestions(t)) l.append(e.text);
        suggested_->setStringList(l);
        if (l.isEmpty()) completer_->popup()->hide();
        else completer_->complete();
    });
    connect(completer_, qOverload<const QString&>(&QCompleter::activated), this, &FuzzyBox::choose);
    connect(this, &QComboBox::activated, this, [this](int i) { if (i > 0) choose(itemText(i)); else set({}); });
    connect(lineEdit(), &QLineEdit::textChanged, this, [this](const QString& t) { if (t.isEmpty() && !last_.isEmpty()) set({}); }); // by its button, too
    const auto done = [this] {
        const auto* p = completer_->popup();
        if (p->isVisible() && p->currentIndex().isValid()) return; // which is chosen in a moment
        if (words() != last_) choose(words());
    };
    connect(lineEdit(), &QLineEdit::returnPressed, this, [this, done] { done(); completer_->popup()->hide(); });
    connect(lineEdit(), &QLineEdit::editingFinished, this, done);
}

void FuzzyBox::setEntries(const std::vector<Entry>& entries, bool sorted) {
    const QString typed = lineEdit()->text();
    entries_ = entries;
    QStringList names;
    for (auto& e : entries_) names.append(e.text);
    if (sorted) std::sort(names.begin(), names.end(), [](auto& a, auto& b) { return a.localeAwareCompare(b) < 0; });
    const QSignalBlocker quiet(this), edit(lineEdit());
    clear();
    addItem(any_);
    addItems(names);
    setCurrentIndex(-1);
    setEditText(typed); // the user may have been faster
    view()->setMinimumWidth(std::min(500, view()->sizeHintForColumn(0) + view()->verticalScrollBar()->sizeHint().width() + 12));
}
std::vector<FuzzyBox::Entry> FuzzyBox::suggestions(const QString& words) const {
    std::vector<std::pair<int, const Entry*>> fit;
    for (auto& e : entries_) if (const int f = fuzzy(words, e.text)) fit.emplace_back(f, &e);
    std::stable_sort(fit.begin(), fit.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<Entry> out;
    for (auto& [f, e] : fit) if (out.size() < 50) out.push_back(*e);
    return out;
}
void FuzzyBox::choose(const QString& words) {
    const QString w = words.simplified();
    for (auto& e : entries_) if (e.text == w) return set(e);
    const auto fit = suggestions(w);
    set(fit.empty() ? Entry{w, {}} : fit[0]);
}
QString FuzzyBox::words() const { return lineEdit()->text().simplified(); }
void FuzzyBox::set(const Entry& entry) {
    value_ = entry.value;
    last_ = entry.text;
    setCurrentIndex(entry.text.isEmpty() ? -1 : findText(entry.text, Qt::MatchExactly | Qt::MatchCaseSensitive));
    setEditText(entry.text);
    lineEdit()->setCursorPosition(0);
    emit chosen();
}
void FuzzyBox::wheelEvent(QWheelEvent* event) { event->ignore(); } // each step would be a search

} // namespace lv::ui
