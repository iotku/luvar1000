// The library as columns of values, such as genres, artists and albums. Each shows what is left by those before it.
#pragma once
#include "library_actions.h"

#include <QTimer>
#include <QTreeView>
#include <QWidget>

#include <atomic>

class QLineEdit;
class QMenu;
class QSplitter;

namespace lv::ui {

class Facets : public QWidget {
    Q_OBJECT

public:
    using Field = Pattern; // a format that is only a field, such as %genre%, gives a row to each of its values
    static constexpr size_t kMost = 12;
    static const std::vector<Field>& usual();
    static std::vector<Field> stored(const QSettings& s);
    static void store(QSettings& s, const std::vector<Field>& fields);
    explicit Facets(Controller* controller, QWidget* parent = nullptr);
    std::vector<core::TrackRef> selectedTracks() const; // by artist, date and album; all if nothing is chosen
    const std::vector<Field>& fields() const { return fields_; }
    void setFields(std::vector<Field> fields);
    QTreeView* column(size_t i) const;
    bool busy() const { return dirty_ || shown_ != version_ || wait_.isActive(); }
    void fillColumnMenu(QMenu* menu, size_t column);

protected:
    void showEvent(QShowEvent* e) override;

private:
    class View;
    class Model;
    struct Values { // of all tracks, in one column
        std::shared_ptr<const std::vector<core::Track>> library;
        std::string format;
        std::vector<char> text;
        std::vector<uint32_t> names;       // where each value starts in text, in the order of the rows
        std::vector<uint32_t> first, ids;  // of track i: ids[first[i]] up to first[i + 1]
        const char* name(uint32_t id) const { return &text[names[id]]; }
    };
    using ValuesRef = std::shared_ptr<const Values>;
    struct Common { // to all columns
        std::shared_ptr<const std::vector<core::Track>> library;
        std::vector<uint32_t> order; // of the tracks, in a playlist
        std::vector<uint32_t> files; // the number of each track's file
    };
    struct Built {
        std::shared_ptr<const Common> common;
        std::vector<ValuesRef> columns;
        std::shared_ptr<const std::vector<char>> found; // by the filter, one per track; null for all
    };
    static ValuesRef read(std::shared_ptr<const std::vector<core::Track>> library, const std::string& format);
    static std::shared_ptr<const Common> arrange(std::shared_ptr<const std::vector<core::Track>> library);
    void makeColumns();
    void rebuild(); // in the background if there is much
    void show(Built built);
    void narrow(size_t from); // fills this column and those after it
    void chosen(size_t column);
    void send(); // to the playlist for it
    void activate(); // a double-click, or Enter
    QString title() const;

    Controller* c_;
    std::vector<Field> fields_, stored_; // stored_: as last seen in the settings
    QLineEdit* filter_;
    QSplitter* splitter_;
    std::vector<View*> views_;
    Built built_;
    std::vector<char> left_; // which tracks are chosen in all columns
    bool filling_ = false;   // what changes now is not by the user
    bool typed_ = false;     // the filter, since the playlist was filled
    bool wasShown_ = false;
    bool dirty_ = false;     // the library changed while nobody saw this
    std::vector<QStringList> savedNames_; // selection kept while hidden across a library change
    std::shared_ptr<std::atomic<bool>> stop_;
    QTimer wait_, send_;     // while something is typed, or the cursor moves on
    uint64_t version_ = 0, shown_ = 0;
    QThreadPool pool_;       // last, so that it is waited for first
};

} // namespace lv::ui
