// What components ask servers for, such as lyrics
#pragma once
#include "bridge/protocol.h"

#include <functional>
#include <memory>

namespace lv::ui {

// Fills in the answer to a question of the kind Web, also if the server refuses. With the proxy and the check of certificates
// that are set in the preferences. Throws audio::Error if there is no answer. In any thread, which waits
void askServer(const bridge::SourceQuestion& question, bridge::SourceAnswer& answer, const std::function<bool()>& unwanted);

// The same for questions with parts, whose answers may be files of any size. One of these for each worker. Everything happens in a thread
// of its own, which starts with the first question. No more than a few megabytes of each answer are read before the worker asks for them
class WebParts {
public:
    using Answer = std::function<void(const bridge::SourceAnswer&)>; // in that thread. It may wait
    explicit WebParts(Answer answer);
    ~WebParts(); // gives up all. No answers any more
    WebParts(const WebParts&) = delete;
    WebParts& operator=(const WebParts&) = delete;
    // Whether the question is one of these: a Web with parts, its More, or its Close. Any thread, and does not wait. Others are for whoever answers the rest
    bool ask(const bridge::SourceQuestion& question);

private:
    struct Shared;
    const std::unique_ptr<Shared> shared_;
};

} // namespace lv::ui
