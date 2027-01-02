// Album covers: from inside a file, or next to it.
#pragma once
#include "controller.h"

#include <QCache>
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QThreadPool>

#include <atomic>
#include <functional>

namespace lv::ui {

enum class ArtworkKind { Front, Back, Disc, Artist };
// Slow; null if there is none. A front is any picture if none is said to be one. With components, also for what only those know, which may wait for a server
// until unwanted() says so.
QImage findArtwork(const core::Track& track, const components::Decoders* components = nullptr, const std::function<bool()>& unwanted = {}, ArtworkKind kind = ArtworkKind::Front, QSize target = {}, double* aspect = nullptr);

// The same as a JPEG file, or PNG if some of it is transparent, no larger than components need. which: as bridge::SourceQuestion
bridge::Bytes artworkFile(const core::Track& track, const components::Decoders* components, const std::function<bool()>& unwanted, uint32_t which);

// Which files beside a track are its cover: names in title formatting, separated by ;, and whether they come before pictures inside it.
// True if that is new.
bool setArtworkFiles(const QString& names, bool first);

// Scaled covers for painting. What is not there yet is loaded in the background, one at a time and
// the most recently wanted first, so that scrolling past many albums does not leave a backlog.
class Covers : public QObject {
    Q_OBJECT

public:
    explicit Covers(Controller* controller, QObject* parent = nullptr);
    ~Covers() override { gone_ = true; }
    void begin() { wanted_.clear(); } // of a repaint: forget what was wanted before
    void clear() { cache_.clear(); last_.clear(); outdated_ = !loading_.isEmpty(); }
    const QPixmap* get(const core::TrackRef& track, QSize room); // as large as fits in there. Null for now; empty if it has none
    const QPixmap* last(const core::TrackRef& track) const; // in the room asked for before, to show until then. Null if there is none

signals:
    void ready(const QString& path, double tall); // of the track; its height as a part of its width, or 0 if there is none

private:
    struct Wanted { QString key; core::TrackRef track; QSize room; };
    void next();
    Controller* c_;
    QCache<QString, QPixmap> cache_{20000}; // kilobytes. All that are seen at once have to fit, also on a screen of 3840 pixels that stands upright
    QHash<QString, QString> last_; // by path: the key of the last one
    std::vector<Wanted> wanted_;
    QString loading_; // its key
    bool outdated_ = false; // what is being loaded
    std::atomic<bool> gone_{false};
    QThreadPool pool_; // last, so that it finishes before the rest goes
};

} // namespace lv::ui
