// A file on a web server, copied here while it plays: going back and forth in it does not ask the server for what
// has arrived, and others can read it as well. Inside the audio engine.
#pragma once
#include "stream.h"

#include <memory>
#include <string>

struct AVIOContext;

namespace lv::audio {

// Who may stop what a connection waits for. Outlives it, and changes with who waits
struct Interrupt { Stop stop; };
struct CloseWeb { void operator()(AVIOContext* c) const; };
struct Web { // a connection; the order is that of closing
    std::shared_ptr<Interrupt> interrupt;
    std::unique_ptr<AVIOContext, CloseWeb> io;
};
void setStop(Web& web, Stop stop);
int64_t sizeOf(Web& web);                          // 0 if the server does not say
bool goTo(Web& web, int64_t at);                   // false if it cannot
int readSome(Web& web, uint8_t* out, int size);    // how much; 0 at the end. Throws Error
Web openWeb(const std::string& address, const std::string& headers, const Stop& stop); // throws Error

class Download {
public:
    static constexpr int64_t kMost = int64_t(2) << 30; // bytes. Larger ones are only read as they are played
    // The latest few are kept, for whoever opens them again. Null if there is none
    static std::shared_ptr<Download> find(const std::string& address, const std::string& headers);
    static std::shared_ptr<Download> begin(const std::string& address, const std::string& headers, Web web, int64_t size, bool seekable);
    ~Download();

    void resume(const Stop& stop); // connects again if that is needed. Throws Error
    // What is there of that place, waiting for some. AVERROR if there is none. leads: it is wanted now, so it is
    // fetched next; others wait for their turn, also for somebody to connect again
    int read(int64_t at, uint8_t* out, int size, const Stop& stop, bool leads);
    void enter(); // somebody reads it. While nobody does, no more is fetched
    void leave();
    int64_t size() const;
    bool seekable() const;
    bool usable() const; // false: there is no room for it

private:
    struct State;
    explicit Download(std::shared_ptr<State> state) : state_(std::move(state)) {}
    static void fetch(std::shared_ptr<State> state, Web web);
    const std::shared_ptr<State> state_; // also of the thread that fetches it, which nobody waits for
};

} // namespace lv::audio
