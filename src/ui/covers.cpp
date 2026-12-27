#include "covers.h"
#include "core/text.h"
#include "library/tag_file.h"

#include <QBuffer>

#include <algorithm>
#include <filesystem>
#include <mutex>

namespace lv::ui {

namespace {
struct ArtworkFiles { QString names; bool first; std::vector<core::TitleFormat> patterns; };
std::shared_ptr<const ArtworkFiles> readNames(const QString& names, bool first) {
    auto f = std::make_shared<ArtworkFiles>(ArtworkFiles{names, first, {}});
    for (auto& n : names.split(';', Qt::SkipEmptyParts)) if (!n.trimmed().isEmpty()) f->patterns.emplace_back(std8(n.trimmed()));
    return f;
}
std::shared_ptr<const ArtworkFiles> artworkFiles = readNames("front;cover;%filename%;%album%;folder", false);
std::mutex artworkFilesMutex; // as several threads read them
std::shared_ptr<const ArtworkFiles> artworkFilesNow() { std::lock_guard lock(artworkFilesMutex); return artworkFiles; }

QImage beside(const core::Track& track, const ArtworkFiles& wanted) { // whatever the case of the name
    namespace fs = std::filesystem;
    std::map<std::string, std::string> files;
    std::error_code e;
    for (fs::directory_iterator i(fs::path(track.path.str()).parent_path(), e), end; !e && i != end; i.increment(e)) files[core::lower(i->path().filename().string())] = i->path().string();
    for (auto& name : wanted.patterns)
        for (auto* type : {".jpg", ".jpeg", ".png", ".gif", ".bmp"})
            if (const auto f = files.find(core::lower(name(track)) + type); f != files.end())
                if (const QImage i(qt(f->second)); !i.isNull()) return i;
    return {};
}
// Not the front: only pictures that are said to be it
QImage otherArtwork(const core::Track& track, ArtworkKind kind) {
    static const ArtworkFiles names[] = {*readNames("back;%album% back;back cover", false), *readNames("disc;cd;media;%album% disc", false), *readNames("artist;%album artist%;%artist%", false)};
    if (audio::isAddress(track.path)) return {}; // components only know of one
    try {
        for (auto& p : library::readPictures(track.path))
            if (kind == ArtworkKind::Back ? p.type == 4 : kind == ArtworkKind::Disc ? p.type == 6 : p.type >= 7 && p.type <= 10)
                if (const QImage i = QImage::fromData(QByteArray::fromRawData(p.bytes.data(), qsizetype(p.bytes.size()))); !i.isNull()) return i;
    } catch (const std::exception&) {} // no tags to read
    return beside(track, names[int(kind) - 1]);
}
} // namespace

bool setArtworkFiles(const QString& names, bool first) {
    const auto now = artworkFilesNow();
    if (now->names == names && now->first == first) return false;
    auto fresh = readNames(names, first);
    std::lock_guard lock(artworkFilesMutex);
    artworkFiles = std::move(fresh);
    return true;
}

QImage findArtwork(const core::Track& track, const components::Decoders* components, const std::function<bool()>& unwanted, ArtworkKind kind) {
    if (kind != ArtworkKind::Front) return otherArtwork(track, kind);
    if (audio::isAddress(track.path)) {
        const auto bytes = components ? components->artwork(track.path, unwanted) : bridge::Bytes{};
        return QImage::fromData(bytes.data(), int(bytes.size()));
    }
    const auto files = artworkFilesNow();
    if (files->first) if (const QImage i = beside(track, *files); !i.isNull()) return i;
    try {
        auto inside = library::readPictures(track.path);
        std::stable_sort(inside.begin(), inside.end(), [](auto& a, auto& b) { return a.front() > b.front(); });
        for (auto& p : inside)
            if (const QImage i = QImage::fromData(QByteArray::fromRawData(p.bytes.data(), qsizetype(p.bytes.size()))); !i.isNull()) return i;
    } catch (const std::exception&) {} // no tags to read
    return files->first ? QImage() : beside(track, *files);
}

bridge::Bytes artworkFile(const core::Track& track, const components::Decoders* components, const std::function<bool()>& unwanted, uint32_t which) {
    if (which > uint32_t(ArtworkKind::Artist)) return {};
    QImage i = findArtwork(track, components, unwanted, ArtworkKind(which));
    if (i.isNull()) return {};
    constexpr int kMost = 1500;
    if (std::max(i.width(), i.height()) > kMost) i = i.scaled(kMost, kMost, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QByteArray out;
    QBuffer to(&out);
    if (i.hasAlphaChannel() || !i.save(&to, "JPG", 92)) {
        out.clear();
        to.seek(0);
        i.save(&to, "PNG");
    }
    return {out.begin(), out.end()};
}

Covers::Covers(Controller* controller, QObject* parent) : QObject(parent), c_(controller) { pool_.setMaxThreadCount(1); }

const QPixmap* Covers::get(const core::TrackRef& track, QSize room) {
    const QString key = QString("%1x%2/").arg(room.width()).arg(room.height()) + qt(track->path);
    if (const QPixmap* p = cache_.object(key)) return p;
    if (key != loading_) wanted_.push_back({key, track, room});
    next();
    return nullptr;
}

const QPixmap* Covers::last(const core::TrackRef& track) const {
    const QPixmap* p = cache_.object(last_.value(qt(track->path)));
    return p && !p->isNull() ? p : nullptr;
}

void Covers::next() {
    if (!loading_.isEmpty() || wanted_.empty()) return;
    loading_ = wanted_.front().key;
    const Wanted w = wanted_.front();
    wanted_.erase(wanted_.begin());
    pool_.start([this, w, components = c_->decoders()] {
        QImage image = findArtwork(*w.track, components.get(), [this] { return bool(gone_); });
        const double tall = image.isNull() ? 0 : double(image.height()) / image.width();
        if (!image.isNull()) image = image.scaled(image.size().scaled(w.room, Qt::KeepAspectRatio).expandedTo({1, 1}), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(this, [this, w, image, tall] {
            loading_.clear();
            if (std::exchange(outdated_, false)) { wanted_.insert(wanted_.begin(), w); return next(); }
            cache_.insert(w.key, new QPixmap(QPixmap::fromImage(image)), 1 + int(image.sizeInBytes() / 1024));
            last_[qt(w.track->path)] = w.key;
            emit ready(qt(w.track->path), tall);
            next();
        });
    });
}

} // namespace lv::ui
