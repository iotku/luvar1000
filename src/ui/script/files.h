// The files a script can reach: those in the folder of its panel, and nothing else. It can only write in "data" there.
//
// Scripts write paths as in Windows, relative to that folder: "images\cover.png", ".\data\settings.json".
#pragma once
#include "value.h"

#include <QByteArray>
#include <QStringList>

namespace lv::ui::script {

class Files {
public:
    static constexpr qint64 kLargest = 64 << 20;  // file that is read
    static constexpr qint64 kMost = 100 << 20;    // that all in "data" may take
    static constexpr char kRoot[] = ".\\", kData[] = ".\\data\\"; // as scripts are told

    explicit Files(const QString& folder) : root_(folder) {}
    const QString& folder() const { return root_; }

    // The real path. These throw Error for what is outside. Upper and lower case may be mixed up, as in Windows
    QString find(const QString& path) const;    // which may not exist
    QString writable(const QString& path) const; // in "data", in a folder that exists
    QByteArray read(const QString& path) const;
    void write(const QString& path, const QByteArray& bytes) const;
    void makeFolder(const QString& path) const;
    void remove(const QString& path) const; // a file, or an empty folder
    bool exists(const QString& path) const; // also false for what is outside
    bool isFile(const QString& path) const;
    bool isFolder(const QString& path) const;
    QStringList matching(const QString& pattern) const; // files in one folder, by * and ?
    QString shown(const QString& real) const;   // as the script would write it

    static QString text(const QByteArray& bytes, int codepage = 0); // 0: finds out
    static int codepageOf(const QByteArray& bytes);

private:
    void makeRoom(qint64 bytes, const QString& instead) const;
    QString root_;
};

} // namespace lv::ui::script
