#include "file_history.h"
#include "file_dialogs.h"
#include "library/file_operations.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>

namespace lv::ui {

namespace {
// Paths may hold any bytes: each becomes one character
QString whole(const std::string& s) { return QString::fromLatin1(s.data(), qsizetype(s.size())); }
std::string bytes(const QJsonValue& v) { return v.toString().toLatin1().toStdString(); }

QJsonObject write(const library::TagChanges& c) {
    QJsonObject o;
    for (auto& [name, values] : c) {
        QJsonArray a;
        for (auto& v : values) a.append(whole(v));
        o[whole(name)] = a;
    }
    return o;
}
library::TagChanges readChanges(const QJsonObject& o) {
    library::TagChanges c;
    for (auto i = o.begin(); i != o.end(); ++i) {
        auto& values = c[i.key().toLatin1().toStdString()];
        for (const QJsonValue v : i.value().toArray()) values.push_back(bytes(v));
    }
    return c;
}
QJsonArray write(const std::vector<FileHistory::Picture>& all) {
    QJsonArray a;
    for (auto& p : all) a.append(QJsonObject{{"file", whole(p.file)}, {"type", p.type}, {"description", whole(p.description)}, {"mime", whole(p.mime)}});
    return a;
}
std::vector<FileHistory::Picture> readPictures(const QJsonValue& v) {
    std::vector<FileHistory::Picture> out;
    for (const QJsonValue p : v.toArray()) out.push_back({bytes(p["file"]), bytes(p["description"]), bytes(p["mime"]), p["type"].toInt()});
    return out;
}
QByteArray line(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'; }
// WMA files keep several values as one
bool same(const library::TagChanges& a, const library::TagChanges& b) {
    const auto joined = [](const std::vector<std::string>& values) { std::string s; for (auto& v : values) s += (s.empty() ? "" : "; ") + v; return s; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](auto& x, auto& y) { return x.first == y.first && joined(x.second) == joined(y.second); });
}
bool there(const std::string& path) { const QFileInfo i(QFile::decodeName(path.c_str())); return i.exists() || i.isSymLink(); }
} // namespace

// NUMBER.open while it is being done, then NUMBER.FILES.done or .undone. The first line says what it is.
FileHistory::FileHistory(const std::string& folder) : folder_(qt(folder)) {
    for (auto& i : QDir(folder_).entryInfoList({"*.open"}, QDir::Files)) { // the player was stopped meanwhile
        QFile f(i.filePath());
        int count = -1;
        if (f.open(QIODevice::ReadOnly)) while (!f.atEnd()) count += f.readLine().endsWith('\n');
        f.close();
        if (count > 0) f.rename(folder_ + "/" + i.baseName() + "." + QString::number(count) + ".done");
        else f.remove();
    }
    tidy();
}
FileHistory::Picture FileHistory::store(const library::PictureData& p) {
    const QByteArray data = QByteArray::fromRawData(p.bytes.data(), qsizetype(p.bytes.size()));
    const QString name = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    const std::lock_guard lock(mutex_);
    QDir().mkpath(pictures());
    if (const QFileInfo there(pictures() + name); !there.exists() || there.size() != data.size()) {
        QSaveFile f(pictures() + name);
        if (!f.open(QIODevice::WriteOnly) || !f.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || f.write(data) != data.size() || !f.commit())
            throw library::Error(f.fileName().toStdString() + ": " + f.errorString().toStdString());
    }
    return {name.toStdString(), p.description, p.mime, p.type};
}
std::vector<library::PictureData> FileHistory::load(const std::vector<Picture>& all) const {
    std::vector<library::PictureData> out;
    for (auto& p : all) {
        QFile f(pictures() + qt(p.file));
        if (!f.open(QIODevice::ReadOnly)) throw library::Error("the picture to put back is gone: " + f.fileName().toStdString());
        out.push_back({f.readAll().toStdString(), p.type, p.description, p.mime});
    }
    return out;
}
void FileHistory::tidy() {
    const QStringList kept = QDir(pictures()).entryList(QDir::Files);
    if (kept.isEmpty()) return;
    QSet<QString> used;
    for (auto& i : QDir(folder_).entryInfoList(QDir::Files)) {
        QFile f(i.filePath());
        if (!f.open(QIODevice::ReadOnly)) return; // it may need any of them
        while (!f.atEnd()) {
            const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
            for (auto* key : {"pictures_before", "pictures_after"}) for (const QJsonValue p : o[key].toArray()) used.insert(p["file"].toString());
        }
    }
    for (auto& name : kept) if (!used.contains(name)) QFile::remove(pictures() + name);
}
std::vector<FileHistory::Entry> FileHistory::entries() const {
    std::vector<Entry> all;
    for (auto& i : QDir(folder_).entryInfoList({"*.done", "*.undone"}, QDir::Files))
        if (const QStringList parts = i.fileName().split('.'); parts.size() == 3) all.push_back({parts[0].toInt(), parts[1].toInt(), parts[2] == "undone", i.filePath(), {}, {}});
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.number < b.number; });
    return all;
}
std::optional<FileHistory::Entry> FileHistory::next(bool undo) const {
    if (busy_) return {};
    const std::lock_guard lock(mutex_);
    std::optional<Entry> found;
    for (auto& e : entries()) if (e.undone != undo && (undo || !found)) found = e; // the last that is done, or the first that is not
    if (!found) return {};
    QFile f(found->path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QJsonObject head = QJsonDocument::fromJson(f.readLine()).object();
    found->what = head["what"].toString();
    found->when = QDateTime::fromSecsSinceEpoch(qint64(head["when"].toDouble()));
    return found;
}
FileHistory::Contents FileHistory::read(const Entry& e) const {
    Contents c;
    QFile f(e.path);
    if (!f.open(QIODevice::ReadOnly)) throw library::Error("cannot open " + e.path.toStdString());
    f.readLine();
    while (!f.atEnd()) {
        const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
        if (o.contains("to")) c.moved[bytes(o["from"])] = bytes(o["to"]);
        else if (o.contains("path")) {
            c.tags.push_back({bytes(o["path"]), int64_t(o["added"].toDouble()), readChanges(o["before"].toObject()), readChanges(o["after"].toObject()), {}});
            if (o.contains("pictures_before")) c.tags.back().pictures = Pictures{readPictures(o["pictures_before"]), readPictures(o["pictures_after"])};
        }
    }
    return c;
}
void FileHistory::turn(const Entry& e) {
    {
        const std::lock_guard lock(mutex_);
        QFile::rename(e.path, folder_ + QString("/%1.%2.%3").arg(e.number).arg(e.files).arg(e.undone ? "done" : "undone"));
    }
    emit changed();
}
void FileHistory::forget(const Entry& e) {
    {
        const std::lock_guard lock(mutex_);
        QFile::remove(e.path);
        if (!busy_) tidy(); // else a step may have stored what it did not write down yet
    }
    emit changed();
}
FileHistory::Busy::Busy(FileHistory* history) : h(history) { ++h->busy_; emit h->changed(); }
FileHistory::Busy::~Busy() { --h->busy_; emit h->changed(); }

FileHistory::Step::Step(FileHistory* history, const QString& what) : h_(history), what_(what) { ++h_->busy_; emit h_->changed(); }
void FileHistory::Step::begin() {
    const std::lock_guard lock(h_->mutex_);
    QDir().mkpath(h_->folder_);
    for (auto& i : QDir(h_->folder_).entryInfoList(QDir::Files)) number_ = std::max(number_, i.baseName().toInt());
    ++number_;
    file_.setFileName(h_->folder_ + "/" + QString::number(number_) + ".open");
    if (!file_.open(QIODevice::WriteOnly)) { problem_ = "This cannot be undone: " + file_.fileName().toStdString() + ": " + file_.errorString().toStdString(); return; }
    file_.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file_.write(line({{"what", what_}, {"when", double(QDateTime::currentSecsSinceEpoch())}}));
}
void FileHistory::Step::add(const QByteArray& text) {
    if (!number_) begin();
    if (!problem_.empty()) return;
    if (file_.write(text) != text.size() || !file_.flush()) problem_ = "Not all of this can be undone: " + file_.errorString().toStdString();
    else ++count_;
}
void FileHistory::Step::change(const core::Track& t, const std::function<void()>& work, bool pictures) {
    const auto before = library::readTags(t.path);
    const auto shown = pictures ? library::readPictures(t.path) : std::vector<library::PictureData>{};
    std::exception_ptr failed; // perhaps halfway
    try { work(); } catch (...) { failed = std::current_exception(); }
    const auto after = library::readTags(t.path);
    QJsonObject o;
    if (before && after)
        if (const auto now = library::difference(*before, *after); !now.empty()) o = {{"before", write(library::difference(*after, *before))}, {"after", write(now)}};
    if (pictures)
        if (const auto now = library::readPictures(t.path); !library::samePictures(shown, now)) {
            Pictures p;
            try {
                for (auto& x : shown) p.before.push_back(h_->store(x));
                for (auto& x : now) p.after.push_back(h_->store(x));
                o["pictures_before"] = write(p.before);
                o["pictures_after"] = write(p.after);
            } catch (const std::exception& e) { problem_ = std::string("Not all of this can be undone: ") + e.what(); }
        }
    if (!o.isEmpty()) {
        o["path"] = whole(t.path);
        o["added"] = double(t.added);
        add(line(o));
    }
    if (failed) std::rethrow_exception(failed);
}
void FileHistory::Step::moved(const std::map<std::string, std::string>& paths) {
    if (file_.isOpen()) { file_.close(); file_.remove(); }
    number_ = count_ = 0;
    for (auto& [from, to] : paths) add(line({{"from", whole(from)}, {"to", whole(to)}}));
}
FileHistory::Step::~Step() {
    if (file_.isOpen()) {
        const std::lock_guard lock(h_->mutex_);
        file_.close();
        if (count_) {
            file_.rename(h_->folder_ + QString("/%1.%2.done").arg(number_).arg(count_));
            auto all = h_->entries();
            std::erase_if(all, [](auto& e) { if (e.undone) QFile::remove(e.path); return e.undone; }); // it takes the place of what was undone
            for (size_t i = 0; i + size_t(kSteps) < all.size(); ++i) QFile::remove(all[i].path);
        } else file_.remove();
    }
    {
        const std::lock_guard lock(h_->mutex_);
        if (!--h_->busy_) h_->tidy();
    }
    emit h_->changed();
}

ProgressDialog* undoFiles(Controller* c, bool undo, QWidget* parent) {
    FileHistory& history = c->fileHistory();
    const auto entry = history.next(undo);
    if (!entry) return nullptr;
    struct State {
        explicit State(FileHistory* h) : busy(h) {}
        FileHistory::Busy busy;
        std::vector<core::Track> fresh;
        std::map<std::string, std::string> moved;
        bool any = false, problem = false, pictures = false;
    };
    const auto s = std::make_shared<State>(&history);
    auto* p = new ProgressDialog(QString(undo ? "Undo: %1" : "Redo: %1").arg(entry->what), parent);
    p->run([p, c, s, undo, e = *entry, keep = c->library().folders()] {
        const auto problem = [&](const std::string& text) { s->problem = true; p->problem(qt(text)); };
        FileHistory::Contents all;
        try { all = c->fileHistory().read(e); } catch (const std::exception& error) { problem(error.what()); return; }
        std::vector<library::FileMove> moves;
        for (auto& [old, now] : all.moved) {
            const auto& from = undo ? now : old, &to = undo ? old : now;
            if (!there(from) && there(to)) s->any = true; // it is there already
            else moves.push_back({from, to, ""});
        }
        if (!moves.empty()) {
            auto r = library::runMoves(moves, false, keep, [&](size_t n, size_t total) { p->step(n, total, QString("%1 of %2 files").arg(n).arg(total)); }, p->cancelled());
            for (auto& text : r.errors) problem(text);
            s->any |= !r.done.empty();
            s->moved = std::move(r.done);
        }
        size_t done = 0;
        for (auto& t : all.tags) {
            if (*p->cancelled()) return;
            const auto &expected = undo ? t.after : t.before, &wanted = undo ? t.before : t.after;
            try {
                const auto changed = [&] { return library::Error("changed since, so it stays as it is: " + t.path); };
                bool tags = false;
                if (!expected.empty() || !wanted.empty()) {
                    const auto now = library::readTags(t.path);
                    if (!now) throw library::Error("cannot read the tags of " + t.path);
                    library::TagChanges current;
                    for (auto& [name, values] : expected) current[name];
                    for (auto& [name, value] : *now) if (const auto at = current.find(name); at != current.end()) at->second.push_back(value);
                    tags = !same(current, wanted);
                    if (tags && !same(current, expected)) throw changed();
                }
                std::optional<std::vector<library::PictureData>> pictures;
                if (t.pictures) {
                    const auto now = library::readPictures(t.path);
                    auto want = c->fileHistory().load(undo ? t.pictures->before : t.pictures->after);
                    if (!library::samePictures(now, want)) {
                        if (!library::samePictures(now, c->fileHistory().load(undo ? t.pictures->after : t.pictures->before))) throw changed();
                        pictures = std::move(want);
                    }
                }
                if (tags || pictures) {
                    core::Track track;
                    track.path = t.path;
                    track.added = t.added;
                    for (auto& f : c->changeNow(track, [&](const std::string& path) {
                             if (pictures) library::writePictures(path, *pictures);
                             if (tags) library::writeTags(path, wanted);
                         })) s->fresh.push_back(std::move(f));
                }
                s->pictures |= t.pictures.has_value();
                s->any = true;
            } catch (const std::exception& error) { problem(error.what()); }
            p->step(++done, all.tags.size(), qt(t.path));
        }
    }, [p, c, s, e = *entry] {
        // Stopped halfway, or nothing worked, as when a network share is away: the same can be tried again
        if (!*p->cancelled() && (s->any || !s->problem)) c->fileHistory().turn(e);
        c->tagsWritten(s->fresh);
        if (s->pictures) emit c->artworkChanged();
        if (!s->moved.empty()) c->filesMoved(s->moved);
        if (p->problems().isEmpty()) p->close();
    });
    p->show();
    return p;
}

void askUndoFiles(Controller* c, bool undo, QWidget* parent) {
    const auto e = c->fileHistory().next(undo);
    if (!e) return;
    const QString verb = undo ? "Undo" : "Redo", files = e->files == 1 ? "1 file" : QString("%1 files").arg(e->files);
    auto* ask = new QMessageBox(QMessageBox::Question, verb + " file changes", QString("%1 \"%2\" of %3, from %4?").arg(verb, e->what, files, QLocale().toString(e->when, QLocale::ShortFormat)), QMessageBox::Cancel, parent);
    ask->setObjectName("undo_files");
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setInformativeText("Files that were changed again since stay as they are.");
    auto* yes = ask->addButton(verb, QMessageBox::AcceptRole);
    auto* forget = ask->addButton("Forget it", QMessageBox::DestructiveRole);
    forget->setToolTip("Leaves the files as they are, and goes on to the change before it");
    ask->setDefaultButton(yes);
    QObject::connect(ask, &QMessageBox::buttonClicked, c, [=, number = e->number](QAbstractButton* b) {
        const auto now = c->fileHistory().next(undo);
        if (!now || now->number != number) return; // something else was done meanwhile
        if (b == yes) undoFiles(c, undo, parent);
        else if (b == forget) c->fileHistory().forget(*now);
    });
    ask->open();
}

} // namespace lv::ui
