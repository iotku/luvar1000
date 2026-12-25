#include "covers.h"
#include "core/text.h"
#include "library/tag_file.h"

#include <algorithm>
#include <filesystem>

namespace lv::ui {

QImage findArtwork(const core::Track& track, const components::Decoders* components, const std::function<bool()>& unwanted) {
    namespace fs = std::filesystem;
    if (audio::isAddress(track.path)) {
        const auto bytes = components ? components->artwork(track.path, unwanted) : bridge::Bytes{};
        return QImage::fromData(bytes.data(), int(bytes.size()));
    }
    try {
        auto inside = library::readPictures(track.path);
        std::stable_sort(inside.begin(), inside.end(), [](auto& a, auto& b) { return a.front > b.front; });
        for (auto& p : inside)
            if (const QImage i = QImage::fromData(QByteArray::fromRawData(p.bytes.data(), qsizetype(p.bytes.size()))); !i.isNull()) return i;
    } catch (const std::exception&) {} // no tags to read
    // Next to the file, whatever the case of the name
    std::map<std::string, std::string> files;
    std::error_code e;
    for (fs::directory_iterator i(fs::path(track.path).parent_path(), e), end; !e && i != end; i.increment(e)) files[core::lower(i->path().filename().string())] = i->path().string();
    static const core::TitleFormat patterns[] = {core::TitleFormat("front"), core::TitleFormat("cover"), core::TitleFormat("%filename%"), core::TitleFormat("%album%"), core::TitleFormat("folder")};
    for (auto& name : patterns)
        for (auto* type : {".jpg", ".jpeg", ".png", ".gif", ".bmp"})
            if (const auto f = files.find(core::lower(name(track)) + type); f != files.end())
                if (const QImage i(qt(f->second)); !i.isNull()) return i;
    return {};
}

Covers::Covers(Controller* controller, QObject* parent) : QObject(parent), c_(controller) { pool_.setMaxThreadCount(1); }

const QPixmap* Covers::get(const core::TrackRef& track, int size) {
    const QString key = QString::number(size) + "/" + qt(track->path);
    if (const QPixmap* p = cache_.object(key)) return p;
    if (key != loading_) wanted_.push_back({key, track, size});
    next();
    return nullptr;
}

void Covers::next() {
    if (!loading_.isEmpty() || wanted_.empty()) return;
    loading_ = wanted_.front().key;
    const Wanted w = wanted_.front();
    wanted_.erase(wanted_.begin());
    pool_.start([this, w, components = c_->decoders()] {
        QImage image = findArtwork(*w.track, components.get(), [this] { return bool(gone_); });
        if (!image.isNull()) image = image.scaled(w.size, w.size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(this, [this, w, image] {
            loading_.clear();
            if (std::exchange(outdated_, false)) { wanted_.insert(wanted_.begin(), w); return next(); }
            cache_.insert(w.key, new QPixmap(QPixmap::fromImage(image)), 1 + int(image.sizeInBytes() / 1024));
            emit ready(qt(w.track->path), !image.isNull());
            next();
        });
    });
}

} // namespace lv::ui
