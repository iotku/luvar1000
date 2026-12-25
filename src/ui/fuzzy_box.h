// A drop-down list that finds its entries while one types, also from initials, with letters left out or mistyped.
#pragma once
#include <QComboBox>

#include <vector>

class QCompleter;
class QStringListModel;

namespace lv::ui {

int fuzzy(const QString& words, const QString& text); // how well they fit; 0: not at all

class FuzzyBox : public QComboBox {
    Q_OBJECT

public:
    struct Entry { QString text, value; };
    explicit FuzzyBox(const QString& any, QWidget* parent = nullptr); // any: shown while nothing is chosen
    // Of those that fit equally well, the earlier one is suggested first
    void setEntries(const std::vector<Entry>& entries, bool sorted); // sorted: by name in the list
    bool filled() const { return !entries_.empty(); }
    std::vector<Entry> suggestions(const QString& words) const;
    void choose(const QString& words); // the best that fits, or these words as they are
    QString words() const;             // what is chosen
    QString value() const { return value_; } // of its entry; empty if it is none

signals:
    void chosen();

protected:
    void wheelEvent(QWheelEvent* event) override;

private:
    void set(const Entry& entry);
    const QString any_;
    std::vector<Entry> entries_;
    QString value_, last_; // last_: the words that were chosen
    QCompleter* completer_;
    QStringListModel* suggested_;
};

} // namespace lv::ui
