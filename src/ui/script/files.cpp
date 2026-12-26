#include "files.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>

namespace lv::ui::script {

static QString slashes(QString path) { return path.replace('\\', '/'); }
static Error outside(const QString& path) { return Error(QString("access to \"%1\" is refused: a script can only reach the folder of its own panel").arg(path.left(200))); }

QString Files::find(const QString& path) const {
    if (path.contains(QChar(0))) throw outside(path);
    const QString p = slashes(path.trimmed());
    static const QRegularExpression absolute("^(/|[A-Za-z]:|~)");
    if (absolute.match(p).hasMatch()) throw outside(path);
    const QString root = QDir(root_).canonicalPath();
    if (root.isEmpty()) throw Error("the folder of this panel is missing");
    QString at = root;
    for (const QString& part : p.split('/', Qt::SkipEmptyParts)) {
        if (part == ".") continue;
        if (part == "..") {
            if (at == root) throw outside(path);
            at = at.left(at.lastIndexOf('/'));
            continue;
        }
        QString next = at + "/" + part;
        if (!QFileInfo::exists(next))
            for (const QString& name : QDir(at).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) if (!name.compare(part, Qt::CaseInsensitive)) { next = at + "/" + name; break; }
        const QFileInfo i(next);
        if (i.isSymLink() || i.exists()) { // a link may lead anywhere
            const QString real = i.canonicalFilePath();
            if (real != root && !real.startsWith(root + "/")) throw outside(path);
            next = real;
        }
        at = next;
    }
    return at;
}
QString Files::writable(const QString& path) const {
    QDir(root_).mkpath("data");
    const QString real = find(path), data = find("data");
    if (!real.startsWith(data + "/")) throw Error(QString("\"%1\" cannot be changed: a script can only write in the folder \"data\" of its panel").arg(path.left(200)));
    if (!QFileInfo(QFileInfo(real).path()).isDir()) throw Error(QString("the folder of \"%1\" does not exist").arg(path.left(200)));
    return real;
}
QByteArray Files::read(const QString& path) const {
    QFile f(find(path));
    if (!f.open(QIODevice::ReadOnly)) throw Error(QString("cannot read \"%1\": %2").arg(path.left(200), f.errorString()));
    if (f.size() > kLargest) throw Error(QString("\"%1\" is too large to be read").arg(path.left(200)));
    return f.read(kLargest);
}
void Files::makeRoom(qint64 bytes, const QString& instead) const {
    for (QDirIterator i(find("data"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); i.hasNext();) if (i.next() != instead) bytes += i.fileInfo().size() + 512; // many empty ones count, too
    if (bytes > kMost) throw Error(QString("the files of this panel would take more than %1 MB").arg(kMost >> 20));
}
void Files::write(const QString& path, const QByteArray& bytes) const {
    const QString real = writable(path);
    makeRoom(bytes.size(), real);
    QSaveFile f(real);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) throw Error(QString("cannot write \"%1\": %2").arg(path.left(200), f.errorString()));
}
void Files::makeFolder(const QString& path) const {
    const QString real = writable(path);
    makeRoom(0, {});
    if (!QFileInfo(real).isDir() && !QDir().mkdir(real)) throw Error(QString("cannot make the folder \"%1\"").arg(path.left(200)));
}
void Files::remove(const QString& path) const {
    const QString real = writable(path);
    if (!(QFileInfo(real).isDir() ? QDir().rmdir(real) : QFile::remove(real))) throw Error(QString("cannot remove \"%1\"").arg(path.left(200)));
}
bool Files::exists(const QString& path) const { try { return QFileInfo::exists(find(path)); } catch (const Error&) { return false; } }
bool Files::isFile(const QString& path) const { try { return QFileInfo(find(path)).isFile(); } catch (const Error&) { return false; } }
bool Files::isFolder(const QString& path) const { try { return QFileInfo(find(path)).isDir(); } catch (const Error&) { return false; } }
QStringList Files::matching(const QString& pattern) const {
    const QString p = slashes(pattern);
    const qsizetype cut = p.lastIndexOf('/');
    const QString folder = find(p.left(cut + 1));
    QStringList out;
    for (auto& i : QDir(folder).entryInfoList({p.mid(cut + 1)}, QDir::Files, QDir::Name)) out.append(shown(folder + "/" + i.fileName()));
    return out;
}
QString Files::shown(const QString& real) const {
    const QString root = QDir(root_).canonicalPath();
    return real == root ? kRoot : kRoot + QDir(root).relativeFilePath(real).replace('/', '\\');
}

int Files::codepageOf(const QByteArray& b) {
    if (b.startsWith("\xef\xbb\xbf")) return 65001;
    if (b.startsWith("\xff\xfe")) return 1200;
    if (b.startsWith("\xfe\xff")) return 1201;
    QStringDecoder utf8(QStringDecoder::Utf8);
    [[maybe_unused]] const QString s = utf8(b + ' '); // so that half a letter at the end counts
    return utf8.hasError() ? 1252 : 65001;
}
QString Files::text(const QByteArray& bytes, int codepage) {
    const auto with = [&](QStringConverter::Encoding e) { QStringDecoder d(e); return QString(d(bytes)); };
    switch (codepage ? codepage : codepageOf(bytes)) {
    case 65001: return with(QStringConverter::Utf8);
    case 1200: return with(QStringConverter::Utf16LE);
    case 1201: return with(QStringConverter::Utf16BE);
    case 1252: case 28591: case 20127: case 1: case 3: return with(QStringConverter::Latin1);
    default: throw Error(QString("the codepage %1 is not known here").arg(codepage));
    }
}

} // namespace lv::ui::script
