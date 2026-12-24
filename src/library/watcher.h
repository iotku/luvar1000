// Notices changes in the library's folders.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace lv::library {

class Watcher {
public:
    // changed() comes from another thread once things have been quiet for a moment, or at the latest
    // after ten such moments. A scan then finds out what changed. Throws Error.
    // Goes through all folders first, unless cancelled.
    Watcher(std::vector<std::string> folders, std::function<void()> changed, int quietMilliseconds = 2000, const std::atomic<bool>* cancel = nullptr);
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    bool complete() const { return complete_; } // false if the system allows too few watches to see everything

private:
    void watch(const std::string& folder);
    void watchAll();
    void run();

    std::vector<std::string> folders_;
    std::function<void()> changed_;
    int quiet_, notify_ = -1, stop_ = -1;
    std::map<int, std::string> watched_;
    const std::atomic<bool>* cancel_;
    std::atomic<bool> complete_{true}, ending_{false};
    std::thread thread_;
};

} // namespace lv::library
