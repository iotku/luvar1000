#include "watcher.h"
#include "library.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace lv::library {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static bool isLink(const std::string& path) { std::error_code ignored; return fs::is_symlink(path, ignored); } // it may be gone, or not for us

Watcher::Watcher(std::vector<std::string> folders, std::function<void()> changed, int quiet, const std::atomic<bool>* cancel)
    : folders_(std::move(folders)), changed_(std::move(changed)), quiet_(quiet), cancel_(cancel) {
    stop_ = eventfd(0, EFD_CLOEXEC);
    notify_ = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (stop_ < 0 || notify_ < 0) {
        const std::string why = std::strerror(errno);
        if (stop_ >= 0) close(stop_);
        if (notify_ >= 0) close(notify_);
        throw Error("cannot watch folders: " + why);
    }
    watchAll();
    thread_ = std::thread([this] { run(); });
}

Watcher::~Watcher() {
    ending_ = true;
    const uint64_t one = 1;
    if (write(stop_, &one, sizeof one) < 0) {} // cannot fail for an eventfd at 0
    thread_.join();
    close(stop_);
    if (notify_ >= 0) close(notify_);
}

void Watcher::watch(const std::string& folder) {
    std::vector<std::string> pending{folder};
    while (!pending.empty() && !ending_ && !(cancel_ && *cancel_)) {
        const std::string at = std::move(pending.back());
        pending.pop_back();
        const int id = inotify_add_watch(notify_, at.c_str(), IN_CLOSE_WRITE | IN_CREATE | IN_MOVE | IN_DELETE | IN_DELETE_SELF | IN_ATTRIB | IN_ONLYDIR);
        if (id < 0) { if (errno == ENOSPC || errno == ENOMEM) complete_ = false; continue; }
        if (!watched_.emplace(id, at).second) continue; // seen already, by another link
        std::error_code error;
        for (fs::directory_iterator i(at, error), end; !error && i != end; i.increment(error)) {
            std::error_code ignored;
            if (i->path().filename().string()[0] != '.' && i->is_directory(ignored)) pending.push_back(i->path().string());
        }
    }
}

void Watcher::watchAll() {
    watched_.clear();
    complete_ = true;
    for (auto& f : folders_) {
        watch(f);
        // Sees a missing folder, or a drive's empty mount point, come to life where the system tells.
        const std::string parent = fs::path(f).parent_path();
        const int id = inotify_add_watch(notify_, parent.c_str(), IN_CREATE | IN_MOVED_TO | IN_ONLYDIR | IN_MASK_ADD);
        if (id >= 0) watched_.emplace(id, parent);
    }
}

void Watcher::run() {
    bool dirty = false, rebuild = false;
    Clock::time_point first, last;
    for (;;) {
        int wait = -1;
        if (dirty) {
            const auto quiet = std::chrono::milliseconds(quiet_), now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch());
            const auto due = std::min(last + quiet, first + quiet * 10).time_since_epoch();
            wait = int(std::max<int64_t>(0, std::chrono::ceil<std::chrono::milliseconds>(due).count() - now.count()));
        }
        pollfd fds[] = {{notify_, POLLIN, 0}, {stop_, POLLIN, 0}};
        if (poll(fds, 2, wait) < 0 && errno != EINTR) return;
        if (fds[1].revents) return;
        if (dirty && !wait) {
            dirty = false;
            if (rebuild) { // a folder was moved, and the paths below it are out of date
                const int fresh = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
                if (fresh >= 0) { close(notify_); notify_ = fresh; watchAll(); }
                rebuild = false;
            }
            changed_();
            continue;
        }
        alignas(inotify_event) char buffer[16384];
        const ssize_t size = read(notify_, buffer, sizeof buffer);
        for (ssize_t at = 0; at < size;) {
            const auto* e = reinterpret_cast<const inotify_event*>(buffer + at);
            at += ssize_t(sizeof *e + e->len);
            const std::string name = e->len ? e->name : "";
            const auto folder = watched_.find(e->wd);
            const std::string path = folder == watched_.end() ? "" : fs::path(folder->second) / name;
            bool matters = false;
            if (e->mask & IN_Q_OVERFLOW) matters = rebuild = true;
            else if (e->mask & IN_IGNORED) { if (folder != watched_.end()) watched_.erase(folder); }
            else if (path.empty() || (!name.empty() && name[0] == '.')) {}
            else if (e->mask & IN_ISDIR) {
                bool ours = false; // not a neighbour of a library folder
                for (auto& f : folders_) ours |= path == f || (path.size() > f.size() && path.compare(0, f.size(), f) == 0 && (f == "/" || path[f.size()] == '/'));
                if (ours && !(e->mask & IN_ATTRIB)) {
                    matters = true;
                    if (e->mask & IN_MOVE) rebuild = true;
                    else if (e->mask & IN_CREATE) watch(path);
                }
            }
            // A new file is complete once it is closed; a link never is, so it counts at once.
            else if (isAudioFile(name) && !(e->mask & IN_CREATE && !isLink(path))) matters = true;
            if (!matters) continue;
            last = Clock::now();
            if (!dirty) first = last;
            dirty = true;
        }
    }
}

} // namespace lv::library
