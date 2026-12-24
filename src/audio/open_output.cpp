#include "output.h"

namespace lv::audio {

#ifdef HAVE_PIPEWIRE
std::unique_ptr<Output> openPipewire(const std::string& target);
std::vector<Device> listPipewireDevices();
bool pipewireRuns();
#else
static std::unique_ptr<Output> openPipewire(const std::string&) { throw Error("built without PipeWire"); }
static std::vector<Device> listPipewireDevices() { return {}; }
static bool pipewireRuns() { return false; }
#endif
#ifdef HAVE_JACK
std::unique_ptr<Output> openJack();
#else
static std::unique_ptr<Output> openJack() { throw Error("built without JACK"); }
#endif
std::unique_ptr<Output> openAlsa(const std::string& device);
std::vector<Device> listAlsaDevices();

std::unique_ptr<Output> openOutput(const std::string& device) {
    if (device.empty()) return pipewireRuns() ? openPipewire("") : openAlsa("default");
    if (device == "jack") return openJack();
    if (device == "pipewire") return openPipewire("");
    if (device.rfind("pipewire:", 0) == 0) return openPipewire(device.substr(9));
    return openAlsa(device);
}

std::vector<Device> listDevices() {
    auto all = listAlsaDevices();
    for (auto& d : listPipewireDevices()) all.push_back(d);
    return all;
}

} // namespace lv::audio
