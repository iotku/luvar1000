// Makes a video of a visualisation from a file, as fast as the computer can.
#pragma once
#include "convert/video_file.h"

#include <QJsonObject>
#include <QString>

namespace lv::ui {

struct RenderSettings {
    QString kind = "spectrum"; // of Visualisation::kinds()
    QJsonObject options;       // as Visualisation::setOptions() takes them
    convert::VideoSettings video;
};
struct Rendered { // times are in seconds. Drawing and encoding go on at the same time
    size_t pictures = 0;
    double music = 0, took = 0, drawing = 0, encoding = 0; // the last two: without waiting for each other
    std::string encoder;
    std::vector<std::string> refused; // encoders tried before it
};
// In the main thread, as it draws widgets. The file appears only once it is complete. progress: the seconds done; false stops, and nothing is made.
// Throws audio::Error.
Rendered renderVideo(audio::Source& from, const std::string& path, const RenderSettings& settings, const std::function<bool(double)>& progress = {});

} // namespace lv::ui
