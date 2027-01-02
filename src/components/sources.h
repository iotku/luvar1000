// Gives a component the sound of tracks that only the player can decode, and knows which tracks it was given.
#pragma once
#include "audio/source.h"
#include "bridge/worker_client.h"
#include "core/track.h"

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace lv::components {

using Open = std::function<std::unique_ptr<audio::Source>(const audio::Track&)>; // throws; from any thread

using Cover = std::function<bridge::Bytes(const core::Track&, uint32_t which, const std::function<bool()>& unwanted)>; // a JPEG or PNG file, or nothing. The same
using Web = std::function<void(const bridge::SourceQuestion&, bridge::SourceAnswer&, const std::function<bool()>& unwanted)>; // asks a server; throws. The same
using Taker = std::function<bool(const bridge::SourceQuestion&)>; // whether it answers this one. Does not wait
using Parts = std::function<Taker(std::function<void(const bridge::SourceAnswer&)> answer)>; // for files of any size from servers, see ui::WebParts. The end of the taker waits, and then no answer comes
struct Supply { Open open{}; Cover cover{}; Web web{}; Parts parts{}; };

// The tracks that a component got with a command, and the one that plays. It names them by a file and a number. Thread-safe
class Given {
    mutable std::mutex mutex_;
    std::map<std::pair<std::string, uint32_t>, core::Track> tracks_;
    std::deque<std::pair<std::string, uint32_t>> order_;
    std::optional<core::Track> playing_;

public:
    bridge::TrackData add(const core::Track& track); // as the component gets it
    void play(const core::Track& track); // it gets this one as fromTrack() makes it
    std::optional<core::Track> find(const std::string& path, uint32_t subsong) const; // path: of a Linux file, or an address
};

// Answers the questions of one worker, in a thread of its own that starts with the first
class Sources {
public:
    using Answer = std::function<void(const bridge::SourceAnswer&)>;
    Sources(Supply supply, std::shared_ptr<const Given> given, Answer answer);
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
