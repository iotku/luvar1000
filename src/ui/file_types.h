// Which files the desktop opens with this program, as in the "MIME Application Associations" of freedesktop.org.
#pragma once
#include <QStringList>

#include <vector>

namespace lv::ui {

struct FileType {
    QString title;     // such as "FLAC audio"
    QStringList names; // audio/flac and what else it is called
    bool ours;         // is opened with this program
};
QString whyNoFileTypes();          // why they cannot be changed from here, or empty
std::vector<FileType> fileTypes(); // that the program's menu entry lists, without folders
void setFileTypes(const QStringList& ours, const QStringList& others); // by their names; throws std::runtime_error. Others go back to what had them before

} // namespace lv::ui
