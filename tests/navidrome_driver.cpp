// Drives one component as the player does, for tests/navidrome_test.py: reads a command per line, with tabs between its parts,
// and answers each with a line of JSON. "\t", "\n" and "\\" in a part are written like this.
//
//     navidrome-driver COMPONENT SETTINGS_FOLDER WORKING_FOLDER WORKER...
//
// COMPONENT is named as the worker knows it, so for Wine as a Windows path. The worker's questions of the kind Web are answered here
// as in src/ui/web.cpp, but only by servers on 127.0.0.1.
#include "bridge/worker_client.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cinttypes>
#include <cmath>
#include <csignal>
#include <deque>
#include <fstream>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace lv::bridge;
using Clock = std::chrono::steady_clock;

namespace {

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ---- JSON, only to be written ----

std::string inQuotes(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        char code[8];
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (uint8_t(c) < 32) { std::snprintf(code, sizeof code, "\\u%04x", unsigned(c)); out += code; }
        else out += c;
    }
    return out + "\"";
}
std::string json(double v) {
    if (!std::isfinite(v)) return "null";
    char s[40];
    std::snprintf(s, sizeof s, "%.10g", v);
    return s;
}
std::string json(bool b) { return b ? "true" : "false"; }
template <class T, class F> std::string list(const T& all, F each) {
    std::string out = "[";
    for (auto& one : all) { if (out.size() > 1) out += ","; out += each(one); }
    return out + "]";
}
std::string json(const std::vector<std::string>& all) { return list(all, inQuotes); }
std::string json(const Fields& f) { return list(f, [](auto& p) { return "[" + inQuotes(p.first) + "," + inQuotes(p.second) + "]"; }); }
std::string json(const TrackData& t) {
    std::string out = "{\"path\":" + inQuotes(t.path) + ",\"subsong\":" + std::to_string(t.subsong);
    if (t.known) out += ",\"length\":" + json(t.length) + ",\"gain\":[" + json(t.trackGain) + "," + json(t.albumGain) + "," + json(t.trackPeak) + "," + json(t.albumPeak) + "],\"tech\":" + json(t.tech) + ",\"tags\":" + json(t.tags);
    return out + "}";
}
std::string json(const std::vector<MenuEntry>& all) {
    return list(all, [](auto& e) { return "{\"text\":" + inQuotes(e.text) + ",\"flags\":" + std::to_string(e.flags) + ",\"entries\":" + json(e.entries) + "}"; });
}

// ---- The web, but only this machine ----

struct Given : std::runtime_error { using std::runtime_error::runtime_error; };

class Request { // one, from its start to the end of its body
    int fd_ = -1;
    std::mutex mutex_; // of fd_, which stop() uses from another thread
    std::string ahead_; // read, but not used yet
    enum { Length, Chunked, ToEnd } how_ = ToEnd;
    uint64_t left_ = 0; // of the body, or of the chunk
    bool ended_ = false;
    std::atomic<bool> stopped_{false};
    static constexpr int kPatience = 15000; // as the player's, unless told otherwise

    void more() {
        pollfd p{fd_, POLLIN, 0};
        const auto until = Clock::now() + std::chrono::milliseconds(kPatience);
        while (poll(&p, 1, 50) <= 0) {
            if (stopped_) throw Given("given up");
            if (Clock::now() > until) throw Given("the server does not answer");
        }
        char b[65536];
        const ssize_t n = recv(fd_, b, sizeof b, 0);
        if (stopped_) throw Given("given up");
        if (n < 0) throw Given("Connection closed");
        if (!n) throw Given("Connection closed ");
        ahead_.append(b, size_t(n));
    }
    std::string line() {
        size_t end;
        while ((end = ahead_.find("\r\n")) == ahead_.npos) more();
        std::string s = ahead_.substr(0, end);
        ahead_.erase(0, end + 2);
        return s;
    }

public:
    std::string status, headers;
    ~Request() { if (fd_ >= 0) ::close(fd_); }
    void stop() { stopped_ = true; std::lock_guard l(mutex_); if (fd_ >= 0) ::shutdown(fd_, SHUT_RDWR); }

    void start(const SourceQuestion& q) {
        if (q.method != "GET" && q.method != "POST") throw Given("servers are not asked in this way");
        std::string url = q.path;
        for (int hops = 0;; ++hops) {
            if (hops == 10) throw Given("too many redirects");
            if (url.rfind("http://", 0)) throw Given("the test only knows http");
            const size_t slash = std::min(url.find_first_of("/?", 7), url.size());
            const std::string where = url.substr(7, slash - 7), host = where.substr(0, where.find(':'));
            if (host != "127.0.0.1" && host != "localhost") throw Given("the test only asks this machine, not " + host);
            const std::string target = (slash < url.size() && url[slash] == '/' ? "" : "/") + url.substr(slash, url.find('#') - slash);

            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons(uint16_t(where.size() > host.size() ? std::stoul(where.substr(host.size() + 1)) : 80));
            inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
            {
                std::lock_guard l(mutex_);
                if (fd_ >= 0) ::close(fd_);
                fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            }
            ahead_.clear();
            if (::connect(fd_, reinterpret_cast<sockaddr*>(&to), sizeof to)) throw Given("Connection refused");
            std::string ask = q.method + " " + target + " HTTP/1.1\r\nHost: " + where + "\r\nConnection: close\r\nUser-Agent: " APP_NAME "/test\r\n";
            bool typed = false;
            for (size_t at = 0; at < q.headers.size();) {
                const size_t end = std::min(q.headers.find('\n', at), q.headers.size());
                std::string l = q.headers.substr(at, end - at);
                at = end + 1;
                while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
                const size_t colon = l.find(':');
                if (colon == l.npos || !colon) continue;
                std::string name = l.substr(0, colon);
                for (char& c : name) c = char(std::tolower(uint8_t(c)));
                if (name == "user-agent") ask.erase(ask.rfind("User-Agent")); // its own
                if (name == "accept-encoding" || name == "content-length" || name == "transfer-encoding" || name == "connection" || name == "host") continue;
                typed |= name == "content-type";
                ask += l + "\r\n";
            }
            if (q.method == "POST") {
                if (!typed) ask += "Content-Type: application/x-www-form-urlencoded\r\n";
                ask += "Content-Length: " + std::to_string(q.body.size()) + "\r\n";
            }
            ask += "\r\n";
            ask.append(q.body.begin(), q.body.end());
            for (size_t done = 0; done < ask.size();) {
                const ssize_t n = ::send(fd_, ask.data() + done, ask.size() - done, MSG_NOSIGNAL);
                if (n <= 0) throw Given("Connection closed");
                done += size_t(n);
            }

            const std::string first = line();
            if (first.size() < 12 || first.rfind("HTTP/1.", 0)) throw Given("this is no web server");
            status = first.substr(9);
            headers.clear();
            how_ = ToEnd;
            std::string location;
            for (std::string l; !(l = line()).empty();) {
                headers += l + "\r\n";
                const size_t colon = l.find(':');
                std::string name = l.substr(0, colon), value = colon == l.npos ? "" : l.substr(std::min(l.find_first_not_of(' ', colon + 1), l.size()));
                for (char& c : name) c = char(std::tolower(uint8_t(c)));
                if (name == "content-length" && how_ != Chunked) { how_ = Length; left_ = std::stoull(value); }
                if (name == "transfer-encoding" && value == "chunked") { how_ = Chunked; left_ = 0; }
                if (name == "location") location = value;
            }
            if (status[0] != '3' || location.empty() || q.method != "GET") return;
            url = location[0] == '/' ? "http://" + where + location : location;
        }
    }

    // The next part of the body, at most that long. Empty at the end
    Bytes read(size_t most) {
        if (ended_) return {};
        if (how_ == Chunked && !left_) {
            left_ = std::stoull(line(), nullptr, 16);
            if (!left_) { while (!line().empty()) {} ended_ = true; return {}; }
        }
        if (how_ == Length && !left_) { ended_ = true; return {}; }
        if (ahead_.empty()) {
            try { more(); }
            catch (const Given& e) { if (how_ != ToEnd || std::string(e.what()) != "Connection closed ") throw; ended_ = true; return {}; }
        }
        size_t n = std::min(most, ahead_.size());
        if (how_ != ToEnd) n = size_t(std::min<uint64_t>(n, left_));
        Bytes out(ahead_.begin(), ahead_.begin() + std::ptrdiff_t(n));
        ahead_.erase(0, n);
        left_ -= how_ == ToEnd ? 0 : n;
        if (how_ == Chunked && !left_ && !line().empty()) throw Given("a chunk is longer than it says");
        return out;
    }
};

// ---- The player ----

class Player {
    struct List { uint32_t key; std::string name; std::vector<TrackData> tracks; };
    std::recursive_mutex mutex_;
    WorkerClient* worker_ = nullptr;
    PlayerState state_;
    std::vector<List> lists_;
    Clock::time_point since_ = Clock::now(); // that the position is from
    std::vector<std::string> events_;
    std::map<uint32_t, std::shared_ptr<Request>> open_; // that have parts, or are not answered yet
    std::vector<std::thread> threads_;

    void note(const std::string& what) { events_.push_back(what); }

    void web(SourceQuestion q) {
        SourceAnswer a;
        a.number = q.number;
        std::shared_ptr<Request> r;
        const uint32_t key = q.kind == SourceQuestion::More ? q.source : q.number;
        {
            std::lock_guard l(mutex_);
            if (const auto at = open_.find(key); at != open_.end()) r = at->second;
        }
        bool over = !q.parts;
        try {
            if (!r) throw Given("nobody asked for this");
            if (q.kind == SourceQuestion::More) {
                a.body = r->read(1 << 18);
                over = a.body.empty();
            } else {
                r->start(q);
                a.status = r->status;
                a.headers = r->headers;
                while (!q.parts) {
                    const Bytes part = r->read(1 << 20);
                    if (part.empty()) break;
                    a.body.insert(a.body.end(), part.begin(), part.end());
                    if (a.body.size() > 16u << 20) throw Given("too much at " + q.path);
                }
            }
        } catch (const std::exception& e) {
            a = {};
            a.number = q.number;
            a.problem = e.what();
            while (!a.problem.empty() && a.problem.back() == ' ') a.problem.pop_back();
            over = true;
        }
        std::lock_guard l(mutex_);
        if (over) open_.erase(key);
        if (q.kind == SourceQuestion::Web || !a.problem.empty())
            note("{\"web\":" + inQuotes(q.path) + ",\"method\":" + inQuotes(q.method) + ",\"headers\":" + inQuotes(q.headers) + ",\"parts\":" + json(q.parts) + ",\"status\":" + inQuotes(a.status) + ",\"problem\":" + inQuotes(a.problem) + ",\"size\":" + std::to_string(a.body.size()) + "}");
        if (worker_ && worker_->alive()) worker_->answer(a);
    }

public:
    void attach(WorkerClient* w) { std::lock_guard l(mutex_); worker_ = w; }
    ~Player() { giveUp(); }
    void giveUp() {
        { std::lock_guard l(mutex_); worker_ = nullptr; for (auto& [n, r] : open_) r->stop(); }
        for (auto& t : threads_) t.join();
        threads_.clear();
    }

    void question(SourceQuestion q) {
        std::lock_guard l(mutex_);
        if (q.kind == SourceQuestion::Close) {
            if (const auto at = open_.find(q.source); at != open_.end()) { at->second->stop(); open_.erase(at); note("{\"gave_up\":" + std::to_string(q.source) + "}"); }
            return;
        }
        if (q.kind == SourceQuestion::Web) open_[q.number] = std::make_shared<Request>();
        if (q.kind == SourceQuestion::Web || q.kind == SourceQuestion::More) { threads_.emplace_back([this, q] { web(q); }); return; }
        note("{\"question\":" + std::to_string(q.kind) + ",\"path\":" + inQuotes(q.path) + "}");
        SourceAnswer a;
        a.number = q.number;
        if (q.kind != SourceQuestion::Cover) a.problem = "the test decodes nothing";
        if (worker_) worker_->answer(a);
    }

    void command(PlayerCommand c) {
        using K = PlayerCommand;
        std::lock_guard l(mutex_);
        static const char* names[] = {"", "Create", "Remove", "Rename", "Insert", "Erase", "Activate", "Focus", "Play", "Resume", "Stop", "Pause", "Next", "Previous", "Random", "Seek", "Tag", "Preferences", "Entries", "Help", "Selection", "Dropped"};
        const auto at = std::find_if(lists_.begin(), lists_.end(), [&](auto& x) { return x.key == c.list; });
        const auto place = std::find_if(lists_.begin(), lists_.end(), [&](auto& x) { return x.key == c.list; }) - lists_.begin();
        note("{\"command\":" + inQuotes(c.kind < std::size(names) ? names[c.kind] : std::to_string(c.kind)) + ",\"list\":" + (at == lists_.end() ? "null" : std::to_string(place)) + ",\"index\":" + (c.index == kEnd ? "null" : std::to_string(c.index)) +
             ",\"name\":" + inQuotes(c.name) + ",\"entries\":" + list(c.entries, [](uint32_t i) { return std::to_string(i); }) + ",\"tracks\":" + list(c.tracks, [](auto& t) { return json(t); }) + ",\"seconds\":" + json(c.seconds) + "}");
        if (c.kind == K::Entries) state_.entries = true;
        else if (c.kind == K::Selection) state_.chooses = true;
        else ++state_.commands;
        const bool there = at != lists_.end();
        if (c.kind == K::Create) lists_.insert(lists_.begin() + std::ptrdiff_t(std::min<size_t>(c.index, lists_.size())), List{c.list, c.name, {}});
        if (c.kind == K::Remove && there) lists_.erase(at);
        if (c.kind == K::Rename && there) at->name = c.name;
        if (c.kind == K::Insert && there) at->tracks.insert(at->tracks.begin() + std::ptrdiff_t(std::min<size_t>(c.index, at->tracks.size())), c.tracks.begin(), c.tracks.end());
        if (c.kind == K::Erase && there) {
            std::sort(c.entries.rbegin(), c.entries.rend());
            for (const uint32_t i : c.entries) if (i < at->tracks.size()) at->tracks.erase(at->tracks.begin() + std::ptrdiff_t(i));
        }
        if (c.kind == K::Activate) state_.active = c.list;
        if (c.kind == K::Tag && worker_) worker_->answerTags(c.index, TagResult::Written);
        tell();
    }

    void tell() { // all of it each time, so that nothing has to be repeated
        std::lock_guard l(mutex_);
        ++state_.number;
        if (state_.on && !state_.paused) { state_.position += since(since_); }
        since_ = Clock::now();
        state_.lists.clear();
        for (auto& x : lists_) {
            PlayerState::List s;
            s.key = x.key; s.name = x.name; s.count = uint32_t(x.tracks.size()); s.changed = true;
            for (uint32_t i = 0; i < s.count; ++i) {
                if (x.tracks[i].path.find("://") == std::string::npos) continue;
                if (state_.entries) s.addresses.push_back({i, x.tracks[i]}); else s.more = true;
            }
            state_.lists.push_back(std::move(s));
        }
        if (worker_) worker_->setPlayer(state_);
    }

    void playlist(uint32_t key, const std::string& name, std::vector<TrackData> tracks) {
        std::lock_guard l(mutex_);
        std::erase_if(lists_, [&](auto& x) { return x.key == key; });
        lists_.push_back({key, name, std::move(tracks)});
        state_.active = key;
        tell();
    }
    void play(const TrackData& t, double position) {
        std::lock_guard l(mutex_);
        state_.on = true; state_.paused = false; state_.canSeek = true; state_.position = position; state_.track = t;
        state_.playing = 0; state_.index = kEnd;
        for (auto& x : lists_) for (uint32_t i = 0; i < x.tracks.size(); ++i) if (x.key == state_.active && x.tracks[i].path == t.path && state_.index == kEnd) { state_.playing = x.key; state_.index = i; }
        ++state_.started;
        since_ = Clock::now();
        tell();
    }
    void pause(bool paused) { std::lock_guard l(mutex_); tell(); state_.paused = paused; tell(); }
    void seek(double to) { std::lock_guard l(mutex_); state_.position = to; since_ = Clock::now(); tell(); }
    void stop() { std::lock_guard l(mutex_); state_.on = false; state_.playing = 0; state_.index = kEnd; tell(); }

    std::string events() { std::lock_guard l(mutex_); std::string out = list(events_, [](auto& s) { return s; }); events_.clear(); return out; }
    std::string lists() {
        std::lock_guard l(mutex_);
        return list(lists_, [&](auto& x) { return "{\"name\":" + inQuotes(x.name) + ",\"active\":" + json(x.key == state_.active) + ",\"tracks\":" + list(x.tracks, [](auto& t) { return inQuotes(t.path); }) + "}"; });
    }
};

std::vector<std::string> parts(const std::string& line) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\t') out.emplace_back();
        else if (line[i] == '\\' && i + 1 < line.size()) { const char c = line[++i]; out.back() += c == 't' ? '\t' : c == 'n' ? '\n' : c; }
        else out.back() += line[i];
    }
    return out;
}

// As whole numbers of 32 bits, which hold what a decoder of up to 32 bits gives
Bytes samples(const std::vector<Chunk>& chunks) {
    Bytes out;
    for (auto& c : chunks) for (const double s : c.samples) {
        const auto v = int32_t(std::clamp(std::nearbyint(s * 2147483648.0), -2147483648.0, 2147483647.0));
        const auto* b = reinterpret_cast<const uint8_t*>(&v);
        out.insert(out.end(), b, b + 4);
    }
    return out;
}

void save(const std::string& file, const Bytes& data) {
    std::ofstream f(file, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (!f) throw std::runtime_error("cannot write " + file);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) { std::cerr << "usage: navidrome-driver COMPONENT SETTINGS_FOLDER WORKING_FOLDER WORKER...\n"; return 2; }
    const std::string component = argv[1];
    WorkerOptions opt;
    opt.settingsFolder = argv[2];
    opt.workingDir = argv[3];
    opt.command.assign(argv + 4, argv + argc);
    opt.native = std::string(argv[1]).ends_with(".so");
    opt.callTimeout = std::chrono::minutes(2); // Wine may be emulated

    Player player;
    std::unique_ptr<WorkerClient> worker;
    std::vector<TrackData> tracks; // of the last folder, by which commands name them
    struct Running { std::thread thread; std::atomic<bool> done{false}; std::string problem; double seconds = 0; };
    std::deque<Running> running; // commands of the component
    const auto chosen = [&](const std::string& numbers) {
        std::vector<TrackData> out;
        for (size_t at = 0; at < numbers.size(); at = std::min(numbers.find(',', at), numbers.size() - 1) + 1) out.push_back(tracks.at(std::stoul(numbers.substr(at))));
        return out;
    };

    for (std::string line; std::getline(std::cin, line);) {
        std::vector<std::string> a = parts(line);
        const std::string what = a[0];
        a.resize(8);
        std::string out;
        const auto began = Clock::now();
        try {
            if (what == "start") {
                worker = std::make_unique<WorkerClient>(opt, WorkerClient::PresetCallback{}, [&](PlayerCommand c) { player.command(std::move(c)); }, PageCallbacks{}, WorkerClient::SwitchCallback{}, [&](SourceQuestion q) { player.question(std::move(q)); });
                player.attach(worker.get());
                player.tell();
                out = "\"ident\":" + inQuotes(worker->ident()) + ",\"bits\":" + std::to_string(worker->pointerBits()) + ",\"pid\":" + std::to_string(worker->pid());
            } else if (what == "quit") {
                std::cout << "{\"ok\":true}" << std::endl;
                break;
            } else if (!worker) throw std::runtime_error("start first");
            else if (what == "versions") out = "\"versions\":" + list(worker->listVersions(component), [](auto& v) { return json(std::vector<std::string>{v.name, v.version, v.about}); });
            else if (what == "inputs") {
                const InputList l = worker->listInputs(component);
                out = "\"inputs\":" + list(l.inputs, [](auto& i) { return "[" + inQuotes(i.guid) + "," + inQuotes(i.name) + "]"; }) + ",\"masks\":" + json(l.masks);
            } else if (what == "dsps") out = "\"dsps\":" + list(worker->listDsps(component), [](auto& d) { return "[" + inQuotes(d.guid) + "," + inQuotes(d.name) + "," + json(d.hasConfig) + "]"; });
            else if (what == "settings") out = "\"settings\":" + list(worker->listSettings(component), [](auto& p) { return json(p); });
            else if (what == "viewers") { const ViewerList v = worker->listViewers(component); out = "\"names\":" + json(v.names) + ",\"folder\":" + inQuotes(v.folder); }
            else if (what == "visuals") out = "\"visuals\":" + list(worker->listVisuals(component), [](auto& v) { return "[" + inQuotes(v.id) + "," + inQuotes(v.name) + "," + json(v.panel) + "," + json(v.visual) + "]"; });
            else if (what == "commands") out = "\"commands\":" + list(worker->listCommands(component), [](auto& c) { return "{\"id\":" + inQuotes(c.id) + ",\"name\":" + inQuotes(c.name) + ",\"about\":" + inQuotes(c.about) + ",\"menu\":" + json(c.menu) + ",\"usual\":" + json(c.usual) + ",\"group\":" + json(c.group) + "}"; });
            else if (what == "described") out = "\"described\":" + list(worker->listDescribed(component), [](auto& d) { return "[" + std::to_string(d.kind) + "," + inQuotes(d.id) + "," + inQuotes(d.name) + "," + json(d.place) + "]"; });
            else if (what == "listens") out = "\"listens\":" + json(worker->listens(component));
            else if (what == "listen") worker->listen(component);
            else if (what == "plays") out = "\"plays\":" + json(worker->plays(component, a[1]));
            else if (what == "folder") { // address; "brief": without the tracks
                std::vector<TrackData> found;
                double first = 0;
                const bool known = worker->listFolder(component, a[1], [&](TrackData&& t) { if (found.empty()) first = since(began); found.push_back(std::move(t)); });
                if (known) tracks = std::move(found);
                out = "\"known\":" + json(known) + ",\"count\":" + std::to_string(known ? tracks.size() : 0) + ",\"first\":" + json(first);
                if (a[2] != "brief" && known) out += ",\"tracks\":" + list(tracks, [](auto& t) { return json(t); });
            } else if (what == "open") { // file or #number, flags
                const OpenedInput o = worker->openInput(component, a[1][0] == '#' ? tracks.at(std::stoul(a[1].substr(1))).path : a[1], 0, a[2].empty() ? uint32_t(kPlayback) : uint32_t(std::stoul(a[2])));
                out = "\"handle\":" + std::to_string(o.handle) + ",\"subsongs\":" + std::to_string(o.subsongs) + ",\"can_seek\":" + json(o.canSeek) + ",\"length\":" + json(o.length) + ",\"gain\":[" + json(o.trackGain) + "," + json(o.albumGain) + "," + json(o.trackPeak) + "," + json(o.albumPeak) +
                      "],\"tech\":" + json(o.tech) + ",\"tags\":" + json(o.tags) + ",\"elsewhere\":" + inQuotes(o.elsewhere) + ",\"headers\":" + inQuotes(o.headers);
            } else if (what == "read") { // handle, how many frames at least or 0 for all, file for them
                const size_t least = std::stoul(a[2]);
                Bytes all;
                size_t frames = 0;
                bool ended = false;
                std::vector<std::string> formats;
                while (!ended && (!least || frames < least)) {
                    const auto chunks = worker->readInput(uint32_t(std::stoul(a[1])), 4096);
                    ended = chunks.empty();
                    for (auto& c : chunks) {
                        frames += c.frames();
                        const std::string f = std::to_string(c.rate) + " " + std::to_string(c.channels) + " " + std::to_string(c.channelMask);
                        if (formats.empty() || formats.back() != f) formats.push_back(f);
                    }
                    const Bytes more = samples(chunks);
                    all.insert(all.end(), more.begin(), more.end());
                }
                save(a[3], all);
                out = "\"frames\":" + std::to_string(frames) + ",\"ended\":" + json(ended) + ",\"formats\":" + json(formats);
            } else if (what == "seek") worker->seekInput(uint32_t(std::stoul(a[1])), std::stod(a[2]));
            else if (what == "close") worker->closeInput(uint32_t(std::stoul(a[1])));
            else if (what == "cover") { // address or #number, file for it
                const Bytes b = worker->findArtwork(component, a[1][0] == '#' ? tracks.at(std::stoul(a[1].substr(1))).path : a[1]);
                save(a[2], b);
                out = "\"size\":" + std::to_string(b.size());
            } else if (what == "entries") out = "\"entries\":" + json(worker->listEntries(component, a[1], chosen(a[2])));
            else if (what == "run") { // id, tracks, seconds to wait. It goes on after that
                Running& r = running.emplace_back();
                r.thread = std::thread([&r, w = worker.get(), component, id = a[1], t = chosen(a[2])] {
                    const auto begun = Clock::now();
                    try { w->runCommand(component, id, t); } catch (const std::exception& e) { r.problem = e.what(); }
                    r.seconds = since(begun);
                    r.done = true;
                });
                const double most = a[3].empty() ? 30 : std::stod(a[3]);
                while (!r.done && since(began) < most) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                out = "\"done\":" + json(bool(r.done)) + ",\"problem\":" + inQuotes(r.done ? r.problem : "");
            } else if (what == "list") player.playlist(uint32_t(std::stoul(a[1])), a[2], chosen(a[3])); // key, name, tracks
            else if (what == "play") player.play(chosen(a[1]).at(0), a[2].empty() ? 0 : std::stod(a[2]));
            else if (what == "pause") player.pause(true);
            else if (what == "resume") player.pause(false);
            else if (what == "position") player.seek(std::stod(a[1]));
            else if (what == "stop") player.stop();
            else if (what == "events") out = "\"events\":" + player.events() + ",\"lists\":" + player.lists();
            else throw std::runtime_error("no such command: " + what);
            out = "{\"ok\":true,\"seconds\":" + json(since(began)) + (out.empty() ? "" : ",") + out + "}";
        } catch (const WorkerGone& e) {
            out = "{\"ok\":false,\"gone\":true,\"problem\":" + inQuotes(e.what()) + "}";
        } catch (const std::exception& e) {
            out = "{\"ok\":false,\"problem\":" + inQuotes(e.what()) + "}";
        }
        std::cout << out << std::endl;
    }
    // Commands that still run hold on to the worker
    if (worker && std::any_of(running.begin(), running.end(), [](auto& r) { return !r.done; })) worker->kill();
    for (auto& r : running) r.thread.join();
    player.giveUp();
    worker.reset();
}
