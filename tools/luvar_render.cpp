// Makes videos of visualisations from the command line.
#include "convert/batch.h"
#include "core/titleformat.h"
#include "ui/look.h"
#include "ui/render.h"
#include "ui/visualisation.h"

#include <QApplication>
#include <QFileInfo>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace lv;

namespace {

[[noreturn]] void usage(int code) {
    std::fputs("usage: luvar-render [options] FILE VIDEO\n"
               "VIDEO ends in .mp4 (music as AAC) or .mkv (music as FLAC).\n"
               "  -v, --visualisation NAME  spectrum (default), spectrogram, oscilloscope, vu_meter or peak_meter\n"
               "      --component NAME      an installed one, such as foo_vis_example, which has that visualisation. Without -v, lists what\n"
               "                            it has. Needs Wine\n"
               "      --option KEY=N        as its right-click menu has them: bars, range and peaks; speed; ms\n"
               "      --size WxH            default: 1920x1080\n"
               "      --fps N               default: 60\n"
               "      --codec NAME          h264 (default) or av1, which is smaller\n"
               "      --encoder NAME        h264_nvenc, h264_vaapi (AMD, Intel), h264_qsv, libx264, av1_nvenc, av1_vaapi, av1_qsv,\n"
               "                            libsvtav1 or software; default: the first for the codec that works\n"
               "      --light               dark on light\n"
               "      --overwrite           replace the video if it is there\n", code ? stderr : stdout);
    std::exit(code);
}

int run(const QStringList& arguments) {
    ui::RenderSettings settings;
    QStringList files;
    bool light = false, replace = false, named = false;
    std::string component;
    for (int i = 1; i < arguments.size(); ++i) {
        const QString a = arguments[i];
        const auto value = [&] { if (++i >= arguments.size()) usage(2); return arguments[i]; };
        const auto pair = [&](QChar by) { const QStringList p = value().split(by); if (p.size() != 2) usage(2); return p; };
        if (a == "-h" || a == "--help") usage(0);
        else if (a == "-v" || a == "--visualisation") { settings.kind = value(); named = true; }
        else if (a == "--component") component = value().toStdString();
        else if (a == "--option") { const auto p = pair('='); settings.options[p[0]] = p[1].toInt(); }
        else if (a == "--size") { const auto p = pair('x'); settings.video.width = p[0].toInt(); settings.video.height = p[1].toInt(); }
        else if (a == "--fps") settings.video.rate = value().toInt();
        else if (a == "--codec") settings.video.codec = value().toStdString();
        else if (a == "--encoder") settings.video.encoder = value().toStdString();
        else if (a == "--light") light = true;
        else if (a == "--overwrite") replace = true;
        else if (a.size() > 1 && a.startsWith('-')) usage(2);
        else files.append(a);
    }
    if (!component.empty()) {
        std::vector<components::Component> found;
        for (auto& c : components::Store(components::Store::defaultFolder()).list()) if (c.name == component) found.push_back(c);
        if (found.empty()) throw audio::Error("not installed: " + component);
        const auto offers = components::examine(found);
        if (!offers[0].problem.empty()) throw audio::Error(component + ": " + offers[0].problem);
        for (auto& v : offers[0].visuals) {
            if (!v.panel) continue;
            if (!named) std::printf("%s\n", v.name.c_str());
            else if (v.name == settings.kind.toStdString()) settings.component.id = v.id;
        }
        if (!named) return 0;
        if (settings.component.id.empty()) throw audio::Error(component + " has no such visualisation");
        settings.component.open = [c = found[0]](bridge::PageCallbacks calls) { return std::make_shared<components::Host>(c, nullptr, std::move(calls)); };
    }
    if (files.size() != 2) usage(2);
    if (!replace && QFileInfo::exists(files[1])) throw audio::Error(files[1].toStdString() + " exists");
    if (QFileInfo(files[0]) == QFileInfo(files[1])) throw audio::Error("that is the file itself");
    ui::Look look;
    look.theme = light ? "light" : "dark";
    ui::applyLook(look);

    audio::Track track;
    track.path = files[0].toStdString();
    settings.track.path = files[0].toStdString();
    ui::VideoRender render(audio::openNative, track, files[1].toStdString(), settings);
    ui::RenderPace pace;
    std::chrono::steady_clock::time_point told{};
    for (ui::VideoRender::State state; (state = render.go(0.5)) != ui::VideoRender::State::Done;) {
        if (const auto now = std::chrono::steady_clock::now(); now - told > std::chrono::milliseconds(250)) {
            told = now;
            pace.at(render.at());
            const std::string speed = convert::speedText(pace.speed());
            std::fprintf(stderr, "\r%s of %s, %s%s%s\x1b[K", core::formatTime(render.at()).c_str(), core::formatTime(render.length()).c_str(), speed.c_str(), speed.empty() ? "" : ", ",
                         pace.text(render.length() > 0 ? std::max(0.0, render.length() - render.at()) : -1).toUtf8().constData());
        }
        if (state == ui::VideoRender::State::Waiting) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const ui::Rendered& done = render.result();
    std::fputs("\r\x1b[K", stderr);
    for (auto& r : done.refused) std::printf("not used: %s\n", r.c_str());
    std::printf("%zu pictures with %s in %.1f s: %.1f times as fast as it plays. Drawing took %.2f ms each, encoding %.2f\n",
                done.pictures, done.encoder.c_str(), done.took, done.music / done.took, done.drawing * 1000 / double(done.pictures), done.encoding * 1000 / double(done.pictures));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen"); // no windows are shown, so no display is needed
    QApplication app(argc, argv);
    try { return run(app.arguments()); }
    catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
}
