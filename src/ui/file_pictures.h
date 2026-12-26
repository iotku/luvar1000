// Pictures inside music files: the page of the Properties dialog that shows and changes them, and what the menus share with it.
#pragma once
#include "controller.h"

#include <QImage>
#include <QThreadPool>
#include <QWidget>

#include <atomic>

class QMenu;
class QPushButton;
class QTreeWidget;

namespace lv::ui {

constexpr int kPictureTypes[] = {library::kFront, library::kBack, library::kDisc, library::kArtist}; // that are offered for new ones
QString pictureName(int type);

using PictureBytes = std::shared_ptr<const std::string>;
PictureBytes loadPicture(const QString& file, QString& problem); // null if it is none, or too large
PictureBytes askForPicture(const std::vector<core::TrackRef>& tracks, QWidget* parent); // beside them, at first

class PicturesPage : public QWidget {
    Q_OBJECT

public:
    PicturesPage(const std::vector<core::TrackRef>& tracks, QWidget* parent = nullptr);
    ~PicturesPage() override { gone_ = true; }
    void set(int type, PictureBytes bytes); // without: remove it. Written only later
    std::vector<library::PictureChange> take(); // what is to be written, which then counts as being there
    void fillMenu(QMenu* menu);
    bool loaded() const { return loaded_; }

protected:
    void showEvent(QShowEvent* e) override;

private:
    struct Look { QImage small; QString about; };
    struct Entry {
        int type = 0;
        PictureBytes bytes; // of the first file that has one
        Look look;
        size_t files = 0; // that have one
        bool differs = false, more = false; // between files; there are several in one
    };
    static Look lookAt(const std::string& bytes);
    void show(); // again
    int chosen() const; // its type, or -1
    void save(); // to a file of its own
    const std::vector<core::TrackRef> tracks_;
    std::vector<std::string> files_;
    std::vector<Entry> found_;
    std::map<int, Entry> changes_; // by type. Without bytes: to be removed
    bool begun_ = false, loaded_ = false;
    QTreeWidget* list_;
    QPushButton *add_, *replace_, *remove_, *save_;
    std::atomic<bool> gone_{false};
    QThreadPool pool_; // last, so that it finishes before the rest goes
};

} // namespace lv::ui
