// utils, include() and the few objects of Windows that scripts ask for with new ActiveXObject(). Files are those of the panel only
#include "host.h"
#include "../covers.h"
#include "library/tag_file.h"

#include <QApplication>
#include <QColorDialog>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QInputDialog>
#include <QProcess>
#include <QRegularExpression>
#include <QScreen>
#include <QStyle>
#include <QUrl>

namespace lv::ui::script {

namespace {
QString duration(double seconds) {
    qint64 s = qint64(std::max(0.0, seconds));
    QString out;
    if (s >= 604800) out += QString("%1wk ").arg(s / 604800);
    if (s >= 86400) out += QString("%1d ").arg(s % 604800 / 86400);
    s %= 86400;
    const QString rest = QString("%1:%2").arg(s % 3600 / 60).arg(s % 60, 2, 10, QChar('0'));
    return out + (s >= 3600 ? QString("%1:%2").arg(s / 3600).arg(rest, 5, QChar('0')) : rest);
}
QString bytesText(double n) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    for (; std::abs(n) >= 1024 && u < 4; ++u) n /= 1024;
    return QString("%1 %2").arg(n, 0, u ? 'g' : 'f', u ? 3 : 0).arg(units[u]);
}

struct Ini { // lines, so that what is not known stays
    QStringList lines;
    std::pair<int, int> find(const QString& section, const QString& key) const { // the line of the key, or -1 and where it would go
        bool in = false;
        int end = -1;
        for (int i = 0; i < lines.size(); ++i) {
            const QString l = lines[i].trimmed();
            if (l.startsWith('[') && l.endsWith(']')) { in = !l.mid(1, l.size() - 2).trimmed().compare(section, Qt::CaseInsensitive); if (in) end = i + 1; continue; }
            if (!in || l.isEmpty()) continue;
            end = i + 1;
            if (!l.startsWith(';') && !l.section('=', 0, 0).trimmed().compare(key, Qt::CaseInsensitive) && l.contains('=')) return {i, end};
        }
        return {-1, end};
    }
};

class FileSystem : public HostObject { public: static constexpr char kKind[] = "FileSystemObject"; const char* kind() const override { return kKind; } };
class File : public HostObject { // or a folder
public:
    static constexpr char kKind[] = "File";
    explicit File(QString p) : path(std::move(p)) {}
    const char* kind() const override { return kKind; }
    QString path; // as the script writes it
};
class TextStream : public HostObject {
public:
    static constexpr char kKind[] = "TextStream";
    const char* kind() const override { return kKind; }
    QString path, text;
    qsizetype at = 0;
    bool writes = false, open = true;
};
class Shell : public HostObject { public: static constexpr char kKind[] = "WScriptShell"; const char* kind() const override { return kKind; } };
class Request : public HostObject, public std::enable_shared_from_this<Request> {
public:
    static constexpr char kKind[] = "XMLHttpRequest";
    const char* kind() const override { return kKind; }
    ~Request() override { if (stop) *stop = true; }
    QString address, text;
    Function changed;
    int state = 0, status = 0, id = 0; // id: in asked_
    std::shared_ptr<std::atomic<bool>> stop;
};
} // namespace

std::function<QImage()> Host::art(const Args& a, size_t at, bool wait) {
    const auto h = a.object<Handle>(at);
    const int kind = a.whole(at + 1, 0);
    if (kind != 0) return [] { return QImage(); }; // the player only knows front covers
    const core::TrackRef t = h->track;
    if (!wait && audio::isAddress(t->path)) throw Error("covers of music servers are only available through utils.GetAlbumArtAsync() and GetAlbumArtAsyncV2()");
    return [t, components = c_->decoders(), gone = gone_] { return findArtwork(*t, components.get(), [gone] { return bool(*gone); }); };
}

void Host::include(const QString& path) {
    QString file;
    try { file = files_.find(path); } catch (const Error&) {}
    const QString name = QString(path).replace('\\', '/').section('/', -1).toLower();
    QByteArray bytes;
    if (!file.isEmpty() && QFileInfo::exists(file)) {
        if (!included_.insert(file).second) return;
        bytes = files_.read(path);
    } else if (name == "flags.js" || name == "helpers.js" || name == "helpers.txt") { // of the component. Ours have the same names in them
        QFile ours(name == "flags.js" ? ":/script/flags.js" : ":/script/helpers.js");
        if (!included_.insert(ours.fileName()).second || !ours.open(QIODevice::ReadOnly)) return;
        bytes = ours.readAll();
    } else {
        files_.find(path);
        throw Error("there is no file \"" + path.left(200) + "\" in the folder of this panel");
    }
    if (!engine_) throw Error("there is no JavaScript engine");
    if (included_.size() > 1000) throw Error("too many files are included");
    engine_->run(Files::text(bytes), name);
}

void Host::addUtilities(Members m) {
    m.method("", "include", [this](const Args& a) { include(a.text(0)); return Value(); });
    m.get("utils", "Version", [] { return Value("1.6.1"); }); // whose calls are followed
    m.method("utils", "CheckComponent", [this](const Args& a) {
        const QString name = a.text(0).toLower();
        if (name == "foo_spider_monkey_panel" || name == "foo_playcount") return Value(true); // what they do is built in
        for (auto& o : c_->offers()) if (!qt(o.component.name).compare(name, Qt::CaseInsensitive)) return Value(true);
        return Value(false);
    });
    m.method("utils", "CheckFont", [](const Args& a) { return Value(QFontDatabase::families().contains(a.text(0), Qt::CaseInsensitive)); });
    m.method("utils", "FormatDuration", [](const Args& a) { return Value(duration(a.number(0))); });
    m.method("utils", "FormatFileSize", [](const Args& a) { return Value(bytesText(a.number(0))); });
    m.method("utils", "GetSysColour", [](const Args& a) {
        const QPalette p = QApplication::palette();
        static const std::map<int, QPalette::ColorRole> roles{{5, QPalette::Base}, {8, QPalette::Text}, {13, QPalette::Highlight}, {14, QPalette::HighlightedText}, {15, QPalette::Button}, {16, QPalette::Dark}, {18, QPalette::ButtonText},
                                                              {20, QPalette::Light}, {23, QPalette::ToolTipText}, {24, QPalette::ToolTipBase}, {26, QPalette::Link}, {4, QPalette::Window}, {7, QPalette::WindowText}};
        const int which = a.whole(0);
        if (which == 17) return Value(argb(p.color(QPalette::Disabled, QPalette::Text)));
        const auto i = roles.find(which);
        return i == roles.end() ? Value(0) : Value(argb(p.color(i->second)));
    });
    m.method("utils", "GetSystemMetrics", [](const Args& a) {
        const auto* s = QGuiApplication::primaryScreen();
        switch (a.whole(0)) {
        case 0: return Value(s ? s->size().width() : 0);
        case 1: return Value(s ? s->size().height() : 0);
        case 2: case 3: return Value(QApplication::style()->pixelMetric(QStyle::PM_ScrollBarExtent));
        case 36: case 37: return Value(4); // how far apart the clicks of a double-click may be
        case 68: case 69: return Value(QApplication::startDragDistance());
        default: return Value(0);
        }
    });
    m.method("utils", "IsKeyPressed", [this](const Args& a) {
        const auto held = QGuiApplication::keyboardModifiers();
        const auto buttons = QGuiApplication::mouseButtons();
        switch (const int k = a.whole(0)) {
        case 1: return Value(bool(buttons & Qt::LeftButton));
        case 2: return Value(bool(buttons & Qt::RightButton));
        case 4: return Value(bool(buttons & Qt::MiddleButton));
        case 0x10: return Value(bool(held & Qt::ShiftModifier));
        case 0x11: return Value(bool(held & Qt::ControlModifier));
        case 0x12: return Value(bool(held & Qt::AltModifier));
        case 0x5b: return Value(bool(held & Qt::MetaModifier));
        default: return Value(keys.contains(k)); // only while the panel has the focus
        }
    });
    m.method("utils", "MapString", [](const Args& a) {
        const int flags = a.whole(2);
        if (flags & 0x100) return Value(a.text(0).toLower());
        if (flags & 0x200) return Value(a.text(0).toUpper());
        throw Error("only changing to lower or upper case is supported");
    });
    m.method("utils", "PathWildcardMatch", [](const Args& a) {
        const QString pattern = QRegularExpression::escape(a.text(0)).replace("\\*", ".*").replace("\\?", ".");
        return Value(QRegularExpression("^(?:" + pattern + ")$", QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption).match(a.text(1)).hasMatch());
    });
    m.method("utils", "ColourPicker", [this](const Args& a) {
        const Clock::Pause pause(clock());
        const QPointer<QWidget> panel = panel_;
        const QColor c = QColorDialog::getColor(colourOf(a.number(1)), panel_, name() + ": choose a colour");
        if (!panel) throw Stopped("the panel was closed");
        return Value(c.isValid() ? argb(c) : a.number(1));
    });
    m.method("utils", "InputBox", [this](const Args& a) {
        const Clock::Pause pause(clock());
        const QPointer<QWidget> panel = panel_;
        bool ok = false;
        const QString text = QInputDialog::getText(panel_, name() + (a.has(2) ? ": " + a.text(2).left(200) : QString()), a.text(1, "").left(2000), QLineEdit::Normal, a.text(3, ""), &ok); // it says who asks
        if (!panel) throw Stopped("the panel was closed");
        if (!ok && a.flag(4)) throw Error("the user pressed Cancel");
        return Value(ok ? text : a.text(3, ""));
    });
    m.missing("utils", {"ShowHtmlDialog"}, "there is no browser inside the player");
    m.missing("utils", {"EditTextFile"}, "use an editor of your own");
    m.method("utils", "GetPackageInfo", [](const Args& a) { a.text(0); return Value(nullptr); });
    m.missing("utils", {"GetPackagePath"}, "there are no packages");

    // Covers. __host.albumArt(handle, kind, done): done(picture)
    m.method("utils", "GetAlbumArtV2", [this](const Args& a) { const QImage i = art(a, 0, false)(); return i.isNull() ? Value(nullptr) : Value(std::make_shared<Bitmap>(i, pictures_)); });
    m.method("utils", "GetAlbumArtEmbedded", [this](const Args& a) {
        QString path = a.text(0);
        if (path.startsWith("file://")) path = path.mid(7);
        const auto all = c_->library().tracks();
        bool known = std::any_of(all->begin(), all->end(), [p = std8(path)](auto& t) { return t.path == p; });
        for (auto& l : c_->lists().all()) known = known || std::any_of(l.items.begin(), l.items.end(), [p = std8(path)](auto& i) { return i.track->path == p; });
        const std::string file = std8(known ? path : files_.find(path));
        if (a.whole(1, 0) != 0) return Value(nullptr);
        try {
            auto inside = library::readPictures(file);
            std::stable_sort(inside.begin(), inside.end(), [](auto& x, auto& y) { return x.front() > y.front(); });
            for (auto& p : inside) if (const QImage i = QImage::fromData(QByteArray::fromStdString(p.bytes)); !i.isNull()) return Value(std::make_shared<Bitmap>(i, pictures_));
        } catch (const Error&) { throw; } catch (const std::exception&) {} // no tags to read
        return Value(nullptr);
    });
    m.method("__host", "albumArt", [this](const Args& a) {
        const auto load = art(a, 0, true);
        const Function done = a.function(2);
        const auto image = std::make_shared<QImage>();
        background([load, image] { *image = load(); }, [this, done, image] {
            std::shared_ptr<Bitmap> b;
            try { if (!image->isNull()) b = std::make_shared<Bitmap>(*image, pictures_); } catch (const Error& e) { log(e.text()); }
            send(done, {b});
        });
        return Value();
    });
}

void Host::addFiles(Members m) {
    m.method("utils", "ReadTextFile", [this](const Args& a) { QString t = Files::text(files_.read(a.text(0)), a.whole(1, 0)); return Value(t.startsWith(QChar(0xfeff)) ? t.mid(1) : t); });
    m.method("utils", "WriteTextFile", [this](const Args& a) { files_.write(a.text(0), (a.flag(2, true) ? QByteArray("\xef\xbb\xbf") : QByteArray()) + a.text(1).toUtf8()); return Value(true); });
    m.method("utils", "DetectCharset", [this](const Args& a) { return Value(files_.isFile(a.text(0)) ? Files::codepageOf(files_.read(a.text(0))) : 0); });
    m.method("utils", "FileExists", [this](const Args& a) { return Value(files_.exists(a.text(0))); });
    m.method("utils", "IsFile", [this](const Args& a) { return Value(files_.isFile(a.text(0))); });
    m.method("utils", "IsDirectory", [this](const Args& a) { return Value(files_.isFolder(a.text(0))); });
    m.method("utils", "GetFileSize", [this](const Args& a) { return Value(QFileInfo(files_.find(a.text(0))).size()); });
    m.method("utils", "Glob", [this](const Args& a) { List out; for (auto& f : files_.matching(a.text(0))) out.push_back(f); return Value(out); });
    const auto split = [](const QString& path) {
        const qsizetype cut = std::max(path.lastIndexOf('\\'), path.lastIndexOf('/')) + 1;
        const QString file = path.mid(cut);
        const qsizetype dot = file.lastIndexOf('.');
        return Value(List{path.left(cut), dot < 0 ? file : file.left(dot), dot < 0 ? QString() : file.mid(dot)});
    };
    m.method("utils", "SplitFilePath", [split](const Args& a) { return split(a.text(0)); });
    m.method("utils", "FileTest", [this, split](const Args& a) {
        const QString path = a.text(0), what = a.text(1);
        if (what == "e") return Value(files_.exists(path));
        if (what == "s") return Value(QFileInfo(files_.find(path)).size());
        if (what == "d") return Value(files_.isFolder(path));
        if (what == "split") return split(path);
        if (what == "chardet") return Value(files_.isFile(path) ? Files::codepageOf(files_.read(path)) : 0);
        throw Error("the second argument has to be e, s, d, split or chardet");
    });
    m.method("utils", "ReadINI", [this](const Args& a) {
        if (!files_.isFile(a.text(0))) { files_.find(a.text(0)); return Value(a.text(3, "")); }
        const Ini ini{Files::text(files_.read(a.text(0))).split(QRegularExpression("\r?\n"))};
        const int i = ini.find(a.text(1), a.text(2)).first;
        return Value(i < 0 ? a.text(3, "") : ini.lines[i].section('=', 1).trimmed());
    });
    m.method("utils", "WriteINI", [this](const Args& a) {
        Ini ini;
        if (files_.isFile(a.text(0))) ini.lines = Files::text(files_.read(a.text(0))).split(QRegularExpression("\r?\n"));
        while (!ini.lines.isEmpty() && ini.lines.back().isEmpty()) ini.lines.removeLast();
        for (const size_t i : {1, 2, 3}) if (a.text(i).contains(QRegularExpression("[\r\n]"))) throw Error("lines cannot be broken in here");
        const QString line = a.text(2) + "=" + a.text(3);
        const auto [at, end] = ini.find(a.text(1), a.text(2));
        if (at >= 0) ini.lines[at] = line;
        else if (end >= 0) ini.lines.insert(end, line);
        else ini.lines << "[" + a.text(1) + "]" << line;
        files_.write(a.text(0), (ini.lines.join("\r\n") + "\r\n").toUtf8());
        return Value(true);
    });

    m.method("__host", "activeX", [this](const Args& a) -> Value {
        const QString name = a.text(0).toLower();
        if (name == "scripting.filesystemobject") return std::make_shared<FileSystem>();
        if (name == "wscript.shell" || name == "shell.application") return std::make_shared<Shell>();
        if (name == "microsoft.xmlhttp" || name.startsWith("msxml2.xmlhttp") || name.startsWith("winhttp.winhttprequest")) {
            if (!setup_.rights.network) throw Error(a.text(0) + " is refused, as this panel may not use the network. The user can allow it in the window of the script");
            return std::make_shared<Request>();
        }
        throw Error("\"" + a.text(0).left(100) + "\" is an object of Windows that is not available here");
    });

    // Scripting.FileSystemObject
    using S = FileSystem;
    m.method<S>("FileExists", [this](S&, const Args& a) { return Value(files_.isFile(a.text(0))); });
    m.method<S>("FolderExists", [this](S&, const Args& a) { return Value(files_.isFolder(a.text(0))); });
    m.method<S>("GetFile", [this](S&, const Args& a) { if (!files_.isFile(a.text(0))) { files_.find(a.text(0)); throw Error("there is no such file"); } return Value(std::make_shared<File>(a.text(0))); });
    m.method<S>("GetFolder", [this](S&, const Args& a) { if (!files_.isFolder(a.text(0))) { files_.find(a.text(0)); throw Error("there is no such folder"); } return Value(std::make_shared<File>(a.text(0))); });
    m.method<S>("CreateFolder", [this](S&, const Args& a) { files_.makeFolder(a.text(0)); return Value(std::make_shared<File>(a.text(0))); });
    m.method<S>("DeleteFile", [this](S&, const Args& a) { files_.remove(a.text(0)); return Value(); });
    m.method<S>("DeleteFolder", [this](S&, const Args& a) { files_.remove(a.text(0)); return Value(); });
    m.method<S>("CopyFile", [this](S&, const Args& a) { files_.write(a.text(1), files_.read(a.text(0))); return Value(); });
    m.method<S>("MoveFile", [this](S&, const Args& a) { files_.writable(a.text(0)); files_.write(a.text(1), files_.read(a.text(0))); files_.remove(a.text(0)); return Value(); });
    const auto part = [&](const char* name, std::function<QString(const QString& folder, const QString& file)> which) {
        m.method<S>(name, [which](S&, const Args& a) {
            const QString p = QString(a.text(0)).replace('/', '\\');
            const qsizetype cut = p.lastIndexOf('\\');
            return Value(which(p.left(std::max<qsizetype>(cut, 0)), p.mid(cut + 1)));
        });
    };
    part("GetFileName", [](auto&, auto& file) { return file; });
    part("GetBaseName", [](auto&, auto& file) { const auto dot = file.lastIndexOf('.'); return dot < 0 ? file : file.left(dot); });
    part("GetExtensionName", [](auto&, auto& file) { const auto dot = file.lastIndexOf('.'); return dot < 0 ? QString() : file.mid(dot + 1); });
    part("GetParentFolderName", [](auto& folder, auto&) { return folder; });
    m.method<S>("BuildPath", [](S&, const Args& a) { const QString p = a.text(0); return Value(p + (p.isEmpty() || p.endsWith('\\') || p.endsWith('/') ? "" : "\\") + a.text(1)); });
    const auto open = [this](const QString& path, int mode, bool create) { // 1: reads, 2: writes, 8: adds
        auto s = std::make_shared<TextStream>();
        s->path = path;
        s->writes = mode != 1;
        if (mode != 2 && (files_.isFile(path) || !create)) s->text = Files::text(files_.read(path));
        if (s->writes) files_.writable(path); // refused now, rather than at the end
        return Value(s);
    };
    m.method<S>("OpenTextFile", [open](S&, const Args& a) { return open(a.text(0), a.whole(1, 1), a.flag(2)); });
    m.method<S>("CreateTextFile", [this, open](S&, const Args& a) { if (!a.flag(1, true) && files_.isFile(a.text(0))) throw Error("this file already exists"); return open(a.text(0), 2, true); });

    const auto info = [this](File& f) { return QFileInfo(files_.find(f.path)); };
    m.get<File>("Path", [](File& f) { return Value(f.path); });
    m.get<File>("Name", [info](File& f) { return Value(info(f).fileName()); });
    m.get<File>("Size", [info](File& f) { return Value(info(f).size()); });
    m.get<File>("DateLastModified", [info](File& f) { return Value(info(f).lastModified().toString("yyyy-MM-dd HH:mm:ss")); });
    const auto inside = [this](File& f, QDir::Filters which) {
        List out;
        const QString real = files_.find(f.path);
        for (auto& n : QDir(real).entryList(which | QDir::NoDotAndDotDot, QDir::Name)) out.push_back(std::make_shared<File>(files_.shown(real + "/" + n)));
        return Value(out);
    };
    m.get<File>("Files", [inside](File& f) { return inside(f, QDir::Files); });
    m.get<File>("SubFolders", [inside](File& f) { return inside(f, QDir::Dirs); });
    m.method<File>("Delete", [this](File& f, const Args&) { files_.remove(f.path); return Value(); });
    m.method<File>("OpenAsTextStream", [open](File& f, const Args& a) { return open(f.path, a.whole(0, 1), false); });

    using T = TextStream;
    const auto usable = [](T& t, bool writing) { if (!t.open) throw Error("this file was closed"); if (t.writes != writing) throw Error(writing ? "this file was opened for reading" : "this file was opened for writing"); };
    const auto write = [usable](T& t, const QString& text) { usable(t, true); if ((t.text += text).size() > Files::kLargest / 4) throw Error("this file gets too large"); return Value(); };
    m.method<T>("Write", [write](T& t, const Args& a) { return write(t, a.text(0)); });
    m.method<T>("WriteLine", [write](T& t, const Args& a) { return write(t, a.text(0, "") + "\r\n"); });
    m.method<T>("ReadAll", [usable](T& t, const Args&) { usable(t, false); return Value(t.text.mid(std::exchange(t.at, t.text.size()))); });
    m.method<T>("ReadLine", [usable](T& t, const Args&) {
        usable(t, false);
        if (t.at >= t.text.size()) throw Error("this is the end of the file");
        const qsizetype end = t.text.indexOf('\n', t.at);
        QString line = t.text.mid(t.at, end < 0 ? -1 : end - t.at);
        t.at = end < 0 ? t.text.size() : end + 1;
        if (line.endsWith('\r')) line.chop(1);
        return Value(line);
    });
    m.get<T>("AtEndOfStream", [](T& t) { return Value(t.at >= t.text.size()); });
    m.method<T>("Close", [this](T& t, const Args&) { if (std::exchange(t.open, false) && t.writes) files_.write(t.path, t.text.toUtf8()); return Value(); });

    // WScript.Shell
    m.method<Shell>("Run", [this](Shell&, const Args& a) {
        const QString what = a.text(0).trimmed();
        if (const QUrl url(what); url.scheme() == "http" || url.scheme() == "https") {
            if (!setup_.rights.network) throw Error("opening " + what.left(200) + " is refused, as this panel may not use the network. The user can allow it in the window of the script");
            return Value(QDesktopServices::openUrl(url) ? 0 : 1);
        }
        if (!setup_.rights.programs) throw Error("running \"" + what.left(200) + "\" is refused, as this panel may not start programs. The user can allow it in the window of the script");
        QStringList parts = QProcess::splitCommand(what);
        if (parts.isEmpty()) throw Error("there is nothing to run");
        const QString program = parts.takeFirst();
        if (!QProcess::startDetached(program, parts, files_.folder())) throw Error("cannot start " + program.left(200));
        log("Started " + what.left(500));
        return Value(0);
    });
    m.missing(Shell::kKind, {"RegRead", "RegWrite", "RegDelete", "Exec", "SendKeys", "ExpandEnvironmentStrings", "ShellExecute", "SpecialFolders", "CreateShortcut", "Popup"}, "this stand-in for the shell of Windows can only Run()");

    // XMLHttpRequest: only GET, and only in the background
    using R = Request;
    m.method<R>("open", [this](R& r, const Args& a) {
        if (a.text(0).toUpper() != "GET") throw Error("only GET is supported");
        if (!a.flag(2, true)) throw Error("waiting for an answer would freeze the player: the third argument of open() has to be true");
        const QUrl url(a.text(1));
        if (url.scheme() != "http" && url.scheme() != "https") throw Error("only http and https are supported");
        if (r.stop) *r.stop = true;
        asked_.erase(r.id); // no answer comes any more
        r.address = a.text(1);
        r.state = 1;
        return Value();
    });
    m.method<R>("send", [this](R& r, const Args&) {
        if (r.state != 1) throw Error("open() comes first");
        if (!setup_.rights.network) throw Error("this panel may not use the network");
        r.stop = std::make_shared<std::atomic<bool>>(false);
        const int id = r.id = nextCookie_++;
        asked_[id] = r.shared_from_this(); // it lives until the answer is there. Only the number goes to other threads
        r.state = 2;
        c_->fetch({r.address}, "", r.stop, [host = weak_from_this(), id, stop = r.stop](const QByteArray& bytes, const QString& problem) {
            const auto h = host.lock();
            if (!h) return;
            const auto found = h->asked_.extract(id);
            if (!h->running_ || *stop || !found) return;
            auto& r = dynamic_cast<Request&>(*found.mapped());
            r.text = problem.isEmpty() ? Files::text(bytes) : problem;
            r.status = problem.isEmpty() ? 200 : 0;
            r.state = 4;
            if (r.changed) h->send(Function(r.changed));
        });
        return Value();
    });
    m.method<R>("abort", [this](R& r, const Args&) { if (r.stop) *r.stop = true; asked_.erase(r.id); r.state = 0; return Value(); });
    m.method<R>("setRequestHeader", [this](R&, const Args& a) { log("XMLHttpRequest: the header " + a.text(0).left(100) + " is not sent"); return Value(); });
    m.set<R>("onreadystatechange", [](R& r, const Args& a) { r.changed = a.has(0) ? a.function(0) : Function(); return Value(); });
    m.get<R>("onreadystatechange", [](R& r) { return r.changed ? Value(r.changed) : Value(nullptr); });
    m.get<R>("readyState", [](R& r) { return Value(r.state); });
    m.get<R>("status", [](R& r) { return Value(r.status); });
    m.get<R>("responseText", [](R& r) { return Value(r.text); });
}

} // namespace lv::ui::script
