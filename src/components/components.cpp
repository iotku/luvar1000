#include "components.h"
#include "audio/equalizer.h"
#include "audio/resampler_dsp.h"
#include "audio/standard_dsps.h"
#include "bridge/chain_host.h"
#include "archive.h"
#include "core/text.h"
#include "core/query.h"
#include "registry.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <tuple>
#include <elf.h>
#include <sys/stat.h>
#include <unistd.h>

namespace lv::components {

namespace fs = std::filesystem;

namespace {

std::string environment(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }

#if defined(__x86_64__)
constexpr uint16_t kMachine = EM_X86_64;
constexpr const char* kPlatform = "linux-x86_64"; // the folder in a .fb2k-component, as others have x64 and mac
#elif defined(__aarch64__)
constexpr uint16_t kMachine = EM_AARCH64;
constexpr const char* kPlatform = "linux-aarch64";
#else
constexpr uint16_t kMachine = EM_NONE;
constexpr const char* kPlatform = "linux";
#endif

// Nothing for what is no library that a worker can load here
std::optional<Kind> kindOf(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    const auto number = [&](std::streamoff at, int size) {
        uint8_t b[4] = {};
        f.seekg(at);
        f.read(reinterpret_cast<char*>(b), size);
        return f ? uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24 : 0;
    };
    if (number(0, 4) == 0x464C457F) return kMachine != EM_NONE && number(4, 1) == ELFCLASS64 && number(16, 2) == ET_DYN && number(18, 2) == kMachine ? std::optional(Kind::Native) : std::nullopt;
    if (number(0, 2) != 0x5A4D) return {};
    const auto header = std::streamoff(number(0x3C, 4));
    if (number(header, 4) != 0x4550) return {};
    const uint32_t machine = number(header + 4, 2);
    return machine == 0x8664 ? std::optional(Kind::Wine64) : machine == 0x14C ? std::optional(Kind::Wine32) : std::nullopt;
}
bool isLibrary(const fs::path& p) { const std::string e = core::lower(p.extension().string()); return e == ".dll" || e == ".so"; }

// The component's own library among those that came with it.
struct Found {
    std::string name;
    std::array<fs::path, 3> files; // by Kind
    const fs::path& of(Kind k) const { return files[size_t(k)]; }
    bool windows() const { return !of(Kind::Wine64).empty() || !of(Kind::Wine32).empty(); }
};
Found search(const fs::path& folder) {
    std::vector<fs::path> all;
    std::error_code error;
    for (const fs::path& where : {folder, folder / "x64", folder / kPlatform})
        for (fs::directory_iterator i(where, error), end; !error && i != end; i.increment(error))
            if (isLibrary(i->path())) all.push_back(i->path());
    std::sort(all.begin(), all.end());
    const auto named = [](const fs::path& p) { return core::lower(p.filename().string()).rfind("foo_", 0) == 0; };
    if (std::any_of(all.begin(), all.end(), named)) std::erase_if(all, [&](auto& p) { return !named(p); });
    Found out;
    for (auto& p : all) {
        const auto kind = kindOf(p);
        if (!kind || (*kind != Kind::Native && !usesWindows()) || (!out.name.empty() && core::lower(out.name) != core::lower(p.stem().string()))) continue;
        if (out.name.empty()) out.name = p.stem().string();
        fs::path& to = out.files[size_t(*kind)];
        if (to.empty()) to = p;
    }
    return out;
}

// The original's installer puts the 64-bit library in place of the 32-bit one, so components look for their files beside it.
// Only once, as some move them elsewhere, which the worker allows where there is a ".copied".
void copyFiles(const fs::path& folder) {
    std::error_code error, none;
    if (fs::exists(folder / ".copied", none)) return;
    for (fs::directory_iterator i(folder, error), end; !error && i != end; i.increment(error)) {
        const std::string name = i->path().filename().string(), kind = core::lower(name);
        if (name[0] == '.' || kind == "x64" || kind == "arm64ec" || kind == "mac" || kind.starts_with("linux-") || isLibrary(i->path())) continue;
        const fs::path to = folder / "x64" / name;
        if (fs::exists(fs::symlink_status(to, none))) continue; // its own
        fs::copy(i->path(), to, fs::copy_options::recursive, none); // without them, most still work
    }
    if (!error) std::ofstream(folder / ".copied");
}

fs::path programFolder() { std::error_code none; return fs::read_symlink("/proc/self/exe", none).parent_path(); }

std::string workerFile(Kind kind) {
    std::error_code error;
    const fs::path here = programFolder();
    if (kind == Kind::Native) {
        for (const fs::path& p : {here / "../lib/" APP_NAME "/luvar-host", here / "native/component/luvar-host"}) // installed; where this was built
            if (fs::exists(p, error)) return fs::canonical(p, error).string();
        return "";
    }
    const bool wide = kind == Kind::Wine64;
    const std::string name = wide ? "luvar-worker64.exe" : "luvar-worker32.exe", platform = wide ? "x64" : "Win32";
    // As set; installed; in the source folder that this was built in
    std::vector<fs::path> folders{here / "../lib/" APP_NAME "/worker", here / "../worker/build"};
    if (const std::string set = environment("LUVAR_WORKERS"); !set.empty()) folders.insert(folders.begin(), set);
    for (auto& f : folders)
        if (const fs::path p = f / platform / name; fs::exists(p, error)) return fs::canonical(p, error).string();
    return "";
}

} // namespace

// Installing

std::string Store::defaultFolder() {
    const std::string data = environment("XDG_DATA_HOME"), home = environment("HOME");
    if ((data.empty() || data[0] != '/') && home.empty()) throw std::runtime_error("neither XDG_DATA_HOME nor HOME is set");
    return (!data.empty() && data[0] == '/' ? data : home + "/.local/share") + "/" APP_NAME "/components";
}

std::vector<std::string> Store::includedFolders() {
    if (const char* set = std::getenv("LUVAR_INCLUDED_COMPONENTS")) return *set ? std::vector<std::string>{set} : std::vector<std::string>{};
    if (!environment("LUVAR_WORKER").empty()) return {}; // a test, with components of its own
    const fs::path here = programFolder();
    return {(here / "../lib/" APP_NAME "/components").string(), (here / "native/components").string()};
}

std::vector<Component> Store::list(const std::set<std::string>& native) const {
    std::map<std::string, Found> all;
    std::error_code error;
    for (fs::directory_iterator i(folder_, error), end; !error && i != end; i.increment(error)) {
        if (i->path().filename().string()[0] == '.' || !i->is_directory(error)) continue;
        if (Found f = search(i->path()); !f.name.empty()) all.emplace(i->path().filename().string(), std::move(f));
    }
    std::set<std::string> ours; // whose native version is ours
    for (auto& folder : included_) {
        for (fs::directory_iterator i(folder, error), end; !error && i != end; i.increment(error)) {
            const Found f = search(i->path());
            if (f.of(Kind::Native).empty()) continue;
            auto& to = all[f.name];
            if (!to.of(Kind::Native).empty()) continue; // one that was installed goes first, as it is likely newer
            to.name = f.name;
            to.files[size_t(Kind::Native)] = f.of(Kind::Native);
            ours.insert(f.name);
        }
        error.clear();
    }
    std::vector<Component> out;
    const bool any = !environment("LUVAR_WORKER").empty();
    for (auto& [name, f] : all) {
        const bool both = f.windows() && !f.of(Kind::Native).empty();
        Kind kind = Kind::Native;
        if (f.windows() && !(both && native.count(name))) kind = !f.of(Kind::Wine64).empty() && (f.of(Kind::Wine32).empty() || any || !workerFile(Kind::Wine64).empty()) ? Kind::Wine64 : Kind::Wine32;
        const fs::path folder = fs::path(folder_) / name;
        if (kind == Kind::Wine64 && f.of(kind).parent_path() != folder) copyFiles(folder);
        out.push_back({name, f.of(kind).string(), kind, kind == Kind::Native && ours.count(name) > 0, both});
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return core::compareNatural(a.name, b.name) < 0; });
    return out;
}

Component Store::install(const std::string& file) {
    fs::create_directories(folder_);
    std::string temporary = folder_ + "/.new-XXXXXX";
    if (!mkdtemp(temporary.data())) throw std::runtime_error("cannot write in " + folder_);
    try {
        if (isLibrary(file)) {
            fs::copy_file(file, fs::path(temporary) / fs::path(file).filename());
            const fs::path windows = fs::path(file).replace_extension(".qml"); // which describes them
            if (std::error_code none; kindOf(file) == Kind::Native && fs::is_regular_file(windows, none)) fs::copy_file(windows, fs::path(temporary) / windows.filename());
        }
        else unpackZip(file, temporary);
        const Found f = search(temporary);
        if (f.name.empty() || f.name[0] == '.') throw std::runtime_error((usesWindows() ? "there is no component in " : "this " APP_NAME " was built without Wine, and there is no component for Linux in ") + file);
        const fs::path to = fs::path(folder_) / f.name, old = temporary + "-old";
        std::error_code none;
        chmod(temporary.c_str(), 0755);
        fs::rename(to, old, none); // there may be none
        try { fs::rename(temporary, to); } catch (...) { fs::rename(old, to, none); throw; }
        fs::remove_all(old, none);
        for (auto& c : list()) if (c.name == f.name) return c;
        throw std::runtime_error("cannot install " + file);
    } catch (...) {
        std::error_code none;
        fs::remove_all(temporary, none);
        throw;
    }
}

void Store::remove(const std::string& name) {
    if (name.empty() || name[0] == '.' || name.find('/') != name.npos) throw std::runtime_error("there is no component " + name);
    fs::remove_all(fs::path(folder_) / name);
}

// Workers

bool usesWindows() {
#ifdef WITHOUT_WINDOWS_COMPONENTS
    return !environment("LUVAR_WORKER").empty(); // a test, which has something in place of Wine
#else
    return true;
#endif
}

const char* nameOf(Kind kind) { return kind == Kind::Native ? "native" : kind == Kind::Wine64 ? "64-bit" : "32-bit"; }

bridge::WorkerOptions workerOptions(Kind kind) {
    bridge::WorkerOptions o;
    if (const std::string set = environment("LUVAR_WORKER"); !set.empty()) {
        for (size_t at = 0; at < set.size();) {
            const size_t end = std::min(set.find(' ', at), set.size());
            if (end > at) o.command.push_back(set.substr(at, end - at));
            at = end + 1;
        }
        return o;
    }
    const std::string worker = workerFile(kind);
    o.native = kind == Kind::Native;
    if (worker.empty()) throw std::runtime_error(o.native ? "the program that runs native components, luvar-host, is not installed" : std::string("the ") + nameOf(kind) + " component worker is not installed; tools/build-worker.sh makes it");
    o.command = o.native ? std::vector{worker} : std::vector<std::string>{"wine", worker};
    o.settingsFolder = (fs::path(Store::defaultFolder()).parent_path() / "component-settings").string();
    return o;
}

std::vector<Offer> examine(const std::vector<Component>& which) {
    std::vector<Offer> out;
    std::unique_ptr<bridge::WorkerClient> workers[3];
    std::string problems[3]; // why there is no such worker, so that it is not tried again and again
    for (auto& c : which) {
        Offer o;
        o.component = c;
        auto& worker = workers[size_t(c.kind)];
        auto& problem = problems[size_t(c.kind)];
        try {
            if (!worker && problem.empty()) {
                try { worker = std::make_unique<bridge::WorkerClient>(workerOptions(c.kind)); }
                catch (const std::exception& e) { problem = e.what(); }
            }
            if (!worker) throw std::runtime_error(problem);
            const std::string& path = c.path;
            o.dsps = worker->listDsps(path);
            o.versions = worker->listVersions(path);
            const auto inputs = worker->listInputs(path);
            try { o.settings = worker->listSettings(path); }
            catch (const bridge::WorkerError&) {} // the rest works without
            try { auto v = worker->listViewers(path); o.viewers = std::move(v.names); o.folder = std::move(v.folder); }
            catch (const bridge::WorkerError&) {}
            try { o.visuals = worker->listVisuals(path); }
            catch (const bridge::WorkerError&) {}
            try { o.commands = worker->listCommands(path); }
            catch (const bridge::WorkerError&) {}
            try { o.main = worker->listMain(path); }
            catch (const bridge::WorkerError&) {}
            o.listens = worker->listens(path);
            if (c.kind == Kind::Native) { // it has no other pages than those described
                o.described = worker->listDescribed(path);
                o.settings.clear();
            }
            for (auto& d : o.described) {
                if (d.kind == bridge::Described::Page) o.settings.push_back(d.place.empty() ? bridge::SettingsPage{"Tools", d.name} : d.place);
                else o.visuals.push_back({d.id, d.name, true, false});
                if (d.kind == bridge::Described::Tree) o.viewers.push_back(d.name);
            }
            for (auto& i : inputs.inputs) o.decoders.push_back(i.name);
            for (auto& mask : inputs.masks)
                for (size_t at = 0; at < mask.size();) {
                    const size_t end = std::min(mask.find(';', at), mask.size());
                    const std::string one = core::lower(mask.substr(at, end - at));
                    const size_t dot = one.rfind('.');
                    if (dot != one.npos && dot + 1 < one.size() && one.find_first_of("*?/", dot) == one.npos) o.extensions.push_back(one.substr(dot + 1));
                    at = end + 1;
                }
        } catch (const std::exception& e) {
            o.problem = e.what();
            if (worker && !worker->alive()) worker.reset(); // the next one gets another
        }
        out.push_back(std::move(o));
    }
    return out;
}

const bridge::Described* Offer::describedAs(const std::string& id) const {
    const auto i = std::find_if(described.begin(), described.end(), [&](auto& d) { return d.id == id; });
    return i == described.end() ? nullptr : &*i;
}
const bridge::Described* Offer::describedPage(size_t n) const {
    for (auto& d : described) if (d.kind == bridge::Described::Page && !n--) return &d;
    return nullptr;
}
bool Offer::onlyVisual() const {
    return !visuals.empty() && std::all_of(visuals.begin(), visuals.end(), [](auto& v) { return v.visual; }) && dsps.empty() && decoders.empty() && viewers.empty() && commands.empty() && folder.empty();
}

Host::Host(const Component& c, bridge::WorkerClient::CommandCallback onCommand, bridge::PageCallbacks pages, Supply supply, std::shared_ptr<Given> given, bridge::WorkerClient::ViewCallback onView)
    : component_(c), given_(given ? std::move(given) : std::make_shared<Given>()),
      sources_(std::move(supply), given_, [this](const bridge::SourceAnswer& a) { worker_.answer(a); }),
      worker_(workerOptions(c.kind), {}, std::move(onCommand), std::move(pages), {}, [this](bridge::SourceQuestion q) { sources_.ask(std::move(q)); }, std::move(onView)) {}
std::vector<bridge::TrackData> Host::give(const std::vector<std::shared_ptr<const core::Track>>& tracks) {
    std::vector<bridge::TrackData> all;
    all.reserve(tracks.size());
    for (auto& t : tracks) if (t) all.push_back(given_->add(*t));
    return all;
}
void Host::tellLibrary(const std::shared_ptr<const std::vector<core::Track>>& tracks) {
    constexpr size_t kPart = 4u << 20;
    std::vector<std::pair<uint64_t, uint64_t>> now;
    now.reserve(tracks->size());
    bridge::LibraryPart part;
    size_t size = 0;
    const auto send = [&](bool last) {
        part.last = last;
        worker_.setLibrary(part);
        part = {};
        size = 0;
    };
    const auto before = [&](uint64_t key) { const auto i = std::lower_bound(toldLibrary_.begin(), toldLibrary_.end(), key, [](auto& e, uint64_t k) { return e.first < k; }); return i == toldLibrary_.end() || i->first != key ? nullptr : &*i; };
    for (auto& t : *tracks) {
        uint64_t all = bridge::hashOf(std::to_string(t.length));
        size_t letters = 64;
        for (auto* fields : {&t.info, &t.tags}) {
            for (auto& [name, value] : *fields) { all = bridge::hashOf(value, bridge::hashOf(name, all)); letters += name.size() + value.size() + 8; }
            all = bridge::hashOf("", all);
        }
        const uint64_t key = bridge::trackKey(t.path, t.subsong());
        now.emplace_back(key, all);
        if (const auto* b = before(key); b && b->second == all) continue;
        part.tracks.push_back(fromTrack(t));
        if ((size += letters + part.tracks.back().path.size()) > kPart) send(false);
    }
    std::sort(now.begin(), now.end());
    for (auto& [key, all] : toldLibrary_) {
        const auto i = std::lower_bound(now.begin(), now.end(), key, [](auto& e, uint64_t k) { return e.first < k; });
        if (i == now.end() || i->first != key) part.gone.push_back(key);
    }
    const bool first = toldLibrary_.empty();
    toldLibrary_ = std::move(now);
    if (first || size || !part.gone.empty() || !part.tracks.empty()) send(true);
}
std::vector<bridge::MenuEntry> Host::listEntries(const std::string& id, const std::vector<std::shared_ptr<const core::Track>>& tracks) { return worker_.listEntries(component_.path, id, give(tracks)); }
void Host::runCommand(const std::string& id, const std::vector<std::shared_ptr<const core::Track>>& tracks, const bridge::MenuWay& way) { worker_.runCommand(component_.path, id, give(tracks), way); }
std::vector<bridge::MainCommand> Host::runMain(const std::string& id) { return worker_.runMain(component_.path, id); }
void Host::showPage(uint32_t page, uint32_t width, uint32_t height) { worker_.showPage(component_.path, page, width, height); }
bool Host::openSettings(uint32_t page) { return worker_.openSettings(component_.path, component_.name + " settings", page); }
void Host::openViewer(const std::string& viewer) { worker_.openViewer(component_.path, viewer, viewer); }
void Host::openVisual(const std::string& id) { worker_.openVisual(component_.path, id); }
void Host::showPanel(const std::string& id, const bridge::Bytes& settings, uint32_t width, uint32_t height) { worker_.showPanel(component_.path, id, settings, width, height); }
bool Host::listFolder(const std::string& address, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& progress) {
    core::Packer packer(4096); // small blocks so discarded tracks release memory immediately
    const auto keep = [&](bridge::TrackData&& data) {
        take(toTrack(data, packer));
    };
    return worker_.listFolder(component_.path, address, keep, progress);
}
std::optional<std::vector<core::Track>> Host::listFolder(const std::string& address, const std::function<void(size_t)>& progress) {
    std::vector<core::Track> out;
    if (!listFolder(address, [&](core::Track&& t) { out.push_back(std::move(t)); }, progress)) return {};
    return out;
}
void Host::listen() { worker_.listen(component_.path); }

// DSPs

using Set = std::function<void(const bridge::Bytes&)>; // changes the settings while it runs
using Make = std::unique_ptr<bridge::Processor> (*)(const bridge::Bytes& preset, Set& set);

template <class Dsp, class Settings> static std::unique_ptr<bridge::Processor> make(const bridge::Bytes& preset, Set& set) {
    auto own = std::make_unique<Dsp>(Settings::from(preset));
    set = [p = own.get()](const bridge::Bytes& now) { p->set(Settings::from(now)); };
    return own;
}
template <audio::PlainDsp::Change change> static std::unique_ptr<bridge::Processor> plain(const bridge::Bytes&, Set&) { return std::make_unique<audio::PlainDsp>(change); }

struct Own { const char* guid; const char* name; Make make; bridge::Bytes preset; const char* about; }; // the preset is empty if there is nothing to set
static const std::vector<Own>& own() {
    static const std::vector<Own> all{
        {"limiter", "Advanced limiter", [](const bridge::Bytes&, Set&) -> std::unique_ptr<bridge::Processor> { return std::make_unique<audio::Limiter>(); }, {},
         "Turns the volume down shortly before a peak that would be cut off, and up again after it. Anything else stays as it is."},
        {"surround-to-stereo", "Convert 5.1 to stereo", plain<audio::surroundToStereo>, {}, "Mixes any number of channels above two into two. The bass channel is left out, as usual."},
        {"mono-to-stereo", "Convert mono to stereo", plain<audio::monoToStereo>, {}, "Puts the one channel on both sides."},
        {"stereo-to-four", "Convert stereo to 4 channels", plain<audio::stereoToFour>, {}, "Plays both channels at the back, too."},
        {"stereo-to-mono", "Convert stereo to mono", plain<audio::stereoToMono>, {}, "The average of both channels."},
        {"crossfader", "Crossfader", make<audio::Crossfader, audio::CrossfaderSettings>, audio::CrossfaderSettings{}.preset(), "The end of each track fades out while the next one fades in."},
        {"equalizer", "Equalizer", make<audio::Equalizer, audio::EqualizerBands>, audio::EqualizerBands{}.preset(), "An 18-band graphic equalizer without delay."},
        {"soft-limiter", "Hard -6dB limiter", plain<audio::softLimit>, {}, "Bends whatever is above -6 dB so that it stays below 0 dB. Simple, and it changes the sound of loud music."},
        {"resampler", "Resampler (SoX)", make<audio::ResamplerDsp, audio::ResamplerSettings>, audio::ResamplerSettings{}.preset(),
         "Converts sample rates with libsoxr, the SoX Resampler library, by Rob Sykes. License: LGPL 2.1 or later.\nhttps://sourceforge.net/projects/soxr/"},
        {"swap-stereo", "Reverse stereo channels", plain<audio::swapStereo>, {}, "Swaps left and right."},
        {"skip-silence", "Skip silence", make<audio::SkipSilence, audio::SkipSilenceSettings>, audio::SkipSilenceSettings{}.preset(), "Shortens long silences, within tracks and between them."},
    };
    return all;
}
static const Own* findOwn(const std::string& guid) {
    for (auto& o : own()) if (guid == o.guid) return &o;
    return nullptr;
}
const Offer& builtIn() {
    static const Offer offer = [] {
        Offer o;
        o.component = {"built-in", "built-in:", Kind::Native, true};
        for (auto& d : own()) o.dsps.push_back({o.component.path, d.guid, d.name, !d.preset.empty(), d.preset});
        for (auto& d : native::dsps()) o.dsps.push_back({o.component.path, d.id, d.name, !d.settings.empty(), native::Settings(d.settings).preset()});
        std::sort(o.dsps.begin(), o.dsps.end(), [](auto& a, auto& b) { return a.name < b.name; });
        return o;
    }();
    return offer;
}
bool isBuiltIn(const Component& component) { return component.path == builtIn().component.path; }
std::string aboutBuiltIn(const std::string& guid) {
    if (const auto* o = findOwn(guid)) return o->about;
    const auto* plugin = native::findDsp(guid);
    return plugin ? plugin->about : "";
}
const bridge::DspInfo& builtIn(const std::string& guid) {
    for (auto& d : builtIn().dsps) if (d.guid == guid) return d;
    throw std::logic_error("no DSP " + guid);
}
const bridge::DspInfo& equalizer() { return builtIn("equalizer"); }
const bridge::DspInfo& resampler() { return builtIn("resampler"); }

namespace {
struct Shared : bridge::Processor { // of a worker that another chain may have, too
    explicit Shared(std::shared_ptr<bridge::ChainHost> h) : host(std::move(h)) {}
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags) override { return host->process(in, flags); }
    void reset() override { host->reset(); }
    std::shared_ptr<bridge::ChainHost> host;
};
} // namespace
static fs::file_time_type ageOf(const std::string& path) { std::error_code none; return fs::last_write_time(path, none); }

Chain::Chain(const std::vector<Dsp>& dsps, bool strict, const std::function<void(size_t, bool)>& onSwitched, const Chain* before, const std::set<std::string>& changed) {
    // Which of the workers there are can go on: each for the group that has most of its components, of those that no other goes on for
    std::map<size_t, Worker> goOn; // by where the group begins
    if (before && !strict) {
        std::map<size_t, std::set<std::string>> groups;
        for (size_t i = 0, from = 0; i < dsps.size(); ++i) {
            if (isBuiltIn(dsps[i].component)) continue;
            if (!i || isBuiltIn(dsps[i - 1].component) || dsps[i - 1].component.kind != dsps[i].component.kind) from = i;
            groups[from].insert(dsps[i].component.path);
        }
        for (auto& w : before->workers_) {
            size_t most = 0, best = 0;
            bool old = false, wanted = false;
            for (auto& [from, paths] : groups) {
                const auto n = size_t(std::count_if(paths.begin(), paths.end(), [&](auto& p) { return w.loaded.count(p) > 0; }));
                if (!n || dsps[from].component.kind != w.kind) continue;
                wanted = true;
                if (n > most && !goOn.count(from)) { most = n; best = from; }
            }
            for (auto& [path, age] : w.loaded) old |= changed.count(path) || ageOf(path) != age;
            if (most && !old) goOn.emplace(best, w);
            else if (wanted) w.host->end();
        }
    }
    for (size_t from = 0, to; from < dsps.size(); from = to) {
        if (isBuiltIn(dsps[from].component)) {
            auto& [host, index, set] = where_.emplace_back();
            if (dsps[from].off) { to = from + 1; continue; }
            if (const auto* o = findOwn(dsps[from].guid)) parts_.push_back(o->make(dsps[from].preset, set));
            else if (const auto* plugin = native::findDsp(dsps[from].guid)) {
                auto made = native::makeDsp(*plugin, dsps[from].preset);
                set = [plugin, p = made.get()](const bridge::Bytes& now) { p->set(native::Settings::from(now, plugin->settings)); };
                parts_.push_back(std::move(made));
            } else throw std::runtime_error("unknown DSP: " + dsps[from].name); // from a newer version
            to = from + 1;
            continue;
        }
        const Kind kind = dsps[from].component.kind;
        std::vector<bridge::Stage> stages;
        for (to = from; to < dsps.size() && dsps[to].component.kind == kind && !isBuiltIn(dsps[to].component); ++to) stages.push_back({dsps[to].component.path, dsps[to].preset, dsps[to].off});
        if (strict) {
            auto worker = std::make_unique<bridge::WorkerClient>(workerOptions(kind));
            worker->setChain(stages);
            parts_.push_back(std::move(worker));
            where_.resize(to);
            continue;
        }
        const auto tell = [from, onSwitched](uint32_t stage, bool off) { if (onSwitched) onSwitched(from + stage, off); };
        Worker worker{nullptr, kind, {}};
        if (const auto had = goOn.find(from); had != goOn.end()) {
            if (had->second.host->use(stages, tell)) worker = had->second;
            else had->second.host->end();
        }
        for (size_t i = from; i < to; ++i) worker.loaded.emplace(dsps[i].component.path, ageOf(dsps[i].component.path));
        if (!worker.host) worker.host = std::make_shared<bridge::ChainHost>(workerOptions(kind), stages, tell);
        for (size_t i = 0; i < stages.size(); ++i) where_.push_back({worker.host.get(), uint32_t(i), {}});
        parts_.push_back(std::make_unique<Shared>(worker.host));
        workers_.push_back(std::move(worker));
    }
}
bridge::ProcessResult Chain::process(const std::vector<bridge::Chunk>& in, uint32_t flags) {
    bridge::ProcessResult r{0, in};
    for (auto& p : parts_) {
        auto next = p->process(r.chunks, flags);
        next.latency += r.latency;
        r = std::move(next);
    }
    return r;
}
void Chain::reset() { for (auto& p : parts_) p->reset(); }
bool Chain::redirect(uint32_t from, uint32_t to) {
    bool any = false; // the last that converts decides
    for (size_t i = parts_.size(); i-- > 0 && !any;) any = parts_[i]->redirect(from, to);
    return any;
}
bridge::Bytes Chain::configure(size_t dsp) {
    const auto& at = where_.at(dsp);
    if (!at.host) throw std::runtime_error("it has no window here");
    return at.host->configure(at.index);
}
void Chain::raiseWindow(size_t dsp) {
    const auto& at = where_.at(dsp);
    if (!at.host) throw std::runtime_error("it has no window here");
    at.host->raiseWindow(at.index);
}
void Chain::set(size_t dsp, const bridge::Bytes& preset) { if (auto& set = where_.at(dsp).set) set(preset); }
void Chain::kill() { for (auto& w : workers_) w.host->kill(); }
std::optional<size_t> Chain::find(const Chain& other, size_t dsp) const {
    const auto& at = other.where_.at(dsp);
    for (size_t i = 0; at.host && i < where_.size(); ++i) if (where_[i].host == at.host && where_[i].index == at.index) return i;
    return {};
}
void Chain::closeAllBut(const Chain* next) {
    for (auto& w : workers_)
        if (w.host->open() && (!next || std::none_of(next->workers_.begin(), next->workers_.end(), [&](auto& n) { return n.host == w.host; }))) w.host->end();
}
std::string Chain::lastError() const {
    for (auto& w : workers_) if (w.host->state() != bridge::ChainHost::State::Running) return w.host->lastError();
    return "";
}

// Decoders

std::shared_ptr<Host> Decoders::Own::get(const Component& component, const Start& start) {
    std::lock_guard lock(mutex);
    if (old.exchange(false)) host.reset();
    if (!host || !host->alive()) host = start(component);
    if (!host) throw audio::Error("the program is ending");
    return host;
}

Decoders::Decoders(const std::vector<Offer>& offers, Start start, const Decoders* before) : start_(std::move(start)) {
    const auto add = [&](std::unique_ptr<audio::ComponentDecoders> decoders, const std::string& folder) { all_.emplace_back(folder, std::move(decoders)); return all_.back().second.get(); };
    std::map<const Offer*, audio::ComponentDecoders*> users;
    for (const Kind kind : {Kind::Wine64, Kind::Wine32, Kind::Native}) {
        const auto alone = [&](const Offer& o) { return start_ && o.listens; };
        std::vector<std::string> together;
        for (auto& o : offers) if (o.component.kind == kind && !o.decoders.empty() && !alone(o)) together.push_back(o.component.path);
        audio::ComponentDecoders* shared = nullptr;
        if (!together.empty()) try { shared = add(std::make_unique<audio::ComponentDecoders>(workerOptions(kind), together), ""); } catch (const std::exception&) {} // no worker any more
        for (auto& o : offers) {
            if (o.component.kind != kind) continue;
            audio::ComponentDecoders* to = shared;
            if (alone(o)) {
                auto& own = own_[o.component.path];
                if (before) if (const auto old = before->own_.find(o.component.path); old != before->own_.end()) own = old->second;
                if (!own) own = std::make_shared<Own>();
                if (o.decoders.empty()) continue;
                to = add(std::make_unique<audio::ComponentDecoders>([own, start = start_, component = o.component] {
                    const auto host = own->get(component, start);
                    return std::shared_ptr<bridge::WorkerClient>(host, &host->worker_);
                }, std::vector{o.component.path}), o.folder);
            }
            if (to && !o.decoders.empty()) users[&o] = to;
        }
    }
    for (auto& o : offers) if (const auto u = users.find(&o); u != users.end()) for (auto& e : o.extensions) by_.emplace(e, u->second); // the first one gets them
}
std::shared_ptr<Host> Decoders::host(const Component& component) const {
    const auto own = own_.find(component.path);
    if (own == own_.end()) throw audio::Error(component.name + " is not installed any more");
    return own->second->get(component, start_);
}
void Decoders::renew(const std::string& component) const {
    for (auto& [path, own] : own_) if (component.empty() || path == component) own->old = true;
}
void Decoders::tidy() const {
    for (auto& [path, own] : own_) {
        std::lock_guard lock(own->mutex);
        if (own->old.exchange(false)) own->host.reset();
    }
}
Decoders::~Decoders() = default;

static std::string extensionOf(const std::string& path) {
    const std::string e = fs::path(path).extension().string();
    return e.empty() ? "" : core::lower(e.substr(1));
}
bool Decoders::handles(const std::string& path) const { return audio::isAddress(path) ? !audio::isStream(path) : by_.count(extensionOf(path)) > 0; }
bool Decoders::plays(const std::string& path) const { try { return handles(path) && find(path); } catch (const std::exception&) { return false; } }
std::vector<std::string> Decoders::extensions() const {
    std::vector<std::string> out;
    for (auto& [e, d] : by_) out.push_back(e);
    return out;
}
audio::ComponentDecoders* Decoders::find(const std::string& path) const {
    if (audio::isAddress(path)) {
        // First whoever is known for it, so that no others start
        for (const bool known : {true, false})
            for (auto& [folder, d] : all_) if ((!folder.empty() && core::lower(path).starts_with(core::lower(folder))) == known && d->handles(path)) return d.get();
    } else if (const auto found = by_.find(extensionOf(path)); found != by_.end()) return found->second;
    throw audio::Error("no component plays " + path);
}
std::unique_ptr<audio::Source> Decoders::open(const audio::Track& track, bool dsd) { return find(track.path)->open(track, dsd); }

void Decoders::fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const audio::Tell& tell) { find(address)->fetch(address, to, cancelled, tell); }

bridge::Bytes Decoders::artwork(const std::string& address, const std::function<bool()>& unwanted) const {
    if (!audio::isAddress(address) || audio::isStream(address)) return {};
    try { return find(address)->artwork(address, unwanted); }
    catch (const std::exception&) { return {}; }
}

static void describe(core::Track& t, const bridge::Fields& tech, const bridge::Fields& theirs) {
    core::Fields::List about, tags;
    for (auto& [name, value] : tech)
        for (const char* known : {"codec", "codec_profile", "bitrate", "samplerate", "channels", "bitspersample", "encoding"})
            if (core::lower(name) == known && !value.empty()) about.emplace_back(known, value);
    for (auto& [name, value] : theirs) tags.emplace_back(core::lower(name), value);
    t.info = about;
    t.tags = tags;
}

std::vector<core::Track> Decoders::read(const std::string& path) {
    std::vector<core::Track> out;
    struct stat s{};
    const bool there = stat(path.c_str(), &s) == 0;
    auto* decoders = find(path);
    for (uint32_t i = 0, count = 1; i < count; ++i) {
        const audio::TrackInfo info = decoders->about({path, i});
        count = std::min(info.subsongs, 10000u);
        core::Track t;
        t.path = path;
        t.setSubsong(i);
        t.length = info.length;
        if (there) { t.size = int64_t(s.st_size); t.modified = int64_t(s.st_mtime); }
        describe(t, info.tech, info.tags);
        out.push_back(std::move(t));
    }
    return out;
}

static void appendPacked(std::string& out, std::string_view name, std::string_view value) {
    out.append(name.substr(0, name.find('\0'))) += '\0';
    out.append(value.substr(0, value.find('\0'))) += '\0';
}

core::Track toTrack(const bridge::TrackData& data, core::Packer& packer) {
    core::Track t;
    t.path = packer.path(data.path);
    t.setSubsong(data.subsong);
    if (!data.known) return t;
    t.length = std::isfinite(data.length) && data.length > 0 ? data.length : 0;
    std::string info, tags;
    for (auto& [name, value] : data.tech) {
        if (value.empty()) continue;
        const std::string low = core::lower(name);
        for (const char* known : {"codec", "codec_profile", "bitrate", "samplerate", "channels", "bitspersample", "encoding"})
            if (low == known) { appendPacked(info, known, value); break; }
    }
    for (auto& [name, value] : data.tags) appendPacked(tags, core::lower(name), value);
    for (auto [name, value, unit] : {std::tuple{"replaygain_track_gain", data.trackGain, " dB"}, {"replaygain_track_peak", data.trackPeak, ""},
                                     {"replaygain_album_gain", data.albumGain, " dB"}, {"replaygain_album_peak", data.albumPeak, ""}})
        if (std::isfinite(value)) {
            char text[400];
            const auto end = std::to_chars(text, text + sizeof text, value, std::chars_format::fixed, *unit ? 2 : 6).ptr;
            std::string s(text, end);
            s += unit;
            appendPacked(tags, name, s);
        }
    t.info = packer.fields(info);
    t.tags = packer.fields(tags);
    return t;
}

core::Track toTrack(const bridge::TrackData& data) {
    core::Packer packer(0);
    return toTrack(data, packer);
}

bridge::TrackData fromTrack(const core::Track& t) {
    bridge::TrackData out;
    out.path = t.path;
    out.subsong = t.subsong();
    out.known = true;
    out.length = t.length;
    for (auto& [name, value] : t.info) out.tech.emplace_back(name, value);
    for (auto& [name, value] : t.tags) out.tags.emplace_back(name, value);
    return out;
}

} // namespace lv::components
