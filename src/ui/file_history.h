// What was done to music files, so that it can be undone, also after a restart. Holds changes of tags and
// pictures, moves and renames; one file on disk for each step, and one for each picture.
#pragma once
#include "library/tag_file.h"

#include <QDateTime>
#include <QFile>
#include <QObject>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace lv::ui {

class Controller;
class ProgressDialog;

class FileHistory : public QObject {
    Q_OBJECT

public:
    static constexpr int kSteps = 20; // older ones are forgotten
    explicit FileHistory(const std::string& folder);

    struct Picture { std::string file, description, mime; int type = 0; }; // file: its name in the history
    struct Pictures { std::vector<Picture> before, after; };                // all of the file
    struct Tagged { std::string path; int64_t added = 0; library::TagChanges before, after; std::optional<Pictures> pictures; }; // only the fields that changed
    struct Contents { std::vector<Tagged> tags; std::map<std::string, std::string> moved; }; // old and new paths

    // A step while it is being done, from one thread at a time. It counts once this is gone, if it holds anything.
    class Step {
    public:
        ~Step();
        void change(const core::Track& track, const std::function<void()>& work, bool pictures = false); // work changes the file's tags, and pictures if it says so
        void moved(const std::map<std::string, std::string>& paths); // in place of what it held: first what is to be done, then what was
        std::string problem() const { return problem_; } // why it cannot be undone

    private:
        friend class FileHistory;
        Step(FileHistory* history, const QString& what);
        void add(const QByteArray& line);
        void begin();
        FileHistory* h_;
        const QString what_;
        QFile file_;
        int number_ = 0, count_ = 0;
        std::string problem_;
    };
    std::shared_ptr<Step> begin(const QString& what) { return std::shared_ptr<Step>(new Step(this, what)); } // from any thread

    struct Entry { int number = 0, files = 0; bool undone = false; QString path, what; QDateTime when; };
    std::optional<Entry> next(bool undo) const; // what would be undone or done again; nothing also while files are being changed
    Contents read(const Entry& e) const;
    std::vector<library::PictureData> load(const std::vector<Picture>& pictures) const; // throws
    void turn(const Entry& e); // it was undone, or done again
    void forget(const Entry& e);

    struct Busy { explicit Busy(FileHistory* h); ~Busy(); Busy(const Busy&) = delete; FileHistory* h; }; // while it exists, nothing else begins

signals:
    void changed(); // from any thread

private:
    std::vector<Entry> entries() const; // by age, without what and when
    Picture store(const library::PictureData& p); // once for all files that have it. Throws
    void tidy(); // pictures that no step needs any more; with the lock
    QString pictures() const { return folder_ + "/pictures/"; }
    const QString folder_;
    mutable std::mutex mutex_;
    std::atomic<int> busy_{0};
};

// Asks first. Does nothing if there is nothing
void askUndoFiles(Controller* c, bool undo, QWidget* parent);
ProgressDialog* undoFiles(Controller* c, bool undo, QWidget* parent); // null if there is nothing

} // namespace lv::ui
