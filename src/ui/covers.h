// Album covers: from inside a file, or next to it.
#pragma once
#include "controller.h"

#include <QCache>
#include <QImage>
#include <QPixmap>
#include <QThreadPool>

namespace lv::ui {

QImage findArtwork(const core::Track& track); // slow; null if there is none

// Scaled covers for painting. What is not there yet is loaded in the background, one at a time and
// the most recently wanted first, so that scrolling past many albums does not leave a backlog.
class Covers : public QObject {
    Q_OBJECT

public:
    explicit Covers(QObject* parent = nullptr);
    void begin() { wanted_.clear(); } // of a repaint: forget what was wanted before
    void clear() { cache_.clear(); }
    const QPixmap* get(const core::TrackRef& track, int size); // null for now; empty if it has none

signals:
    void ready(const QString& path, bool found); // of the track

private:
    struct Wanted { QString key; core::TrackRef track; int size; };
    void next();
    QCache<QString, QPixmap> cache_{200000}; // kilobytes
    std::vector<Wanted> wanted_;
    QString loading_; // its key
    QThreadPool pool_; // last, so that it finishes before the rest goes
};

} // namespace lv::ui
