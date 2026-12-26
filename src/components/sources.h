// Gives a component the sound of tracks that only the player can decode, and knows which tracks it was given.
#pragma once
#include "audio/source.h"
#include "bridge/worker_client.h"
#include "core/track.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lv::components {

using Open = std::function<std::unique_ptr<audio::Source>(const audio::Track&)>; // throws; from any thread

// The tracks that a component got with a command. It names them by a file and a number. Thread-safe
class Given {
    mutable std::mutex mutex_;
    std::map<std::pair<std::string, uint32_t>, core::Track> tracks_;

public:
    bridge::TrackData add(const core::Track& track); // as the component gets it
    std::optional<core::Track> find(const std::string& path, uint32_t subsong) const; // path: of a Linux file, or an address
};

// Answers the questions of one worker, in a thread of its own that starts with the first
class Sources {
public:
    using Answer = std::function<void(const bridge::SourceAnswer&)>;
    Sources(Open open, std::shared_ptr<const Given> given, Answer answer);
    ~Sources() { stop(); }
    void stop(); // no answers any more
    void ask(bridge::SourceQuestion question);

private:
    struct State;
    static void run(const std::shared_ptr<State>& state);
    const std::shared_ptr<State> state_;
    std::thread thread_;
};

} // namespace lv::components
