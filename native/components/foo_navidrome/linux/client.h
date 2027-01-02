// What talks to servers, on the player's own HTTP client: that one has the settings for proxies and certificates
#pragma once
#include "AudioMuse.h"
#include "MediaEnrichmentLogic.h"
#include "SubsonicCore.h"
#include <SDK/foobar2000.h>
#include <functional>
#include <string>
#include <vector>

namespace lv::navidrome {

// An abort_callback that also gives up by itself once nothing has come for a while. The SDK's client has no time limits
class time_limit final : public abort_callback {
public:
    time_limit(int milliseconds, const abort_callback* parent = nullptr);
    ~time_limit();
    void restart(); // something came
    bool expired() const;
    bool is_aborting() const override;
    abort_callback_event get_abort_event() const override;

private:
    const int limit_;
    const abort_callback* parent_;
    int timer_ = -1, both_ = -1; // both_ is readable once the timer or the parent's event is
};

struct request {
    std::string url;
    std::string headers;               // a line each
    const std::string* json = nullptr; // sent with POST
    int answer_ms = 30000;             // longest wait for the answer to begin, and for each part of it
    size_t most = size_t(-1);          // bytes
    std::function<void(const char*, size_t)> to; // gets the body if the server said 2XX, in place of answer::body
    const abort_callback* abort = nullptr;
};
struct answer {
    ::navidrome::Error error; // kind None: the server said 2XX. The text has no secrets in it
    std::string type, body;   // the body also with an error status
    bool aborted = false, too_long = false;
};
answer send(const request& what);

// While it exists, what the core asks for in this thread gives up along with it: its functions take no abort_callback
class give_up_with {
public:
    explicit give_up_with(const abort_callback& abort);
    ~give_up_with();
};

std::string without_secrets(std::string text, const std::string& headers); // for errors and logs
void install_library_path_resolver(); // replaces upstream's std::map lookup with a read-only mmap over foo_navidrome-library.tsv

} // namespace lv::navidrome
