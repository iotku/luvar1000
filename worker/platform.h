// What Windows (under Wine) and Linux do differently, for the files that both the worker and luvar-host are made of.
// platform_windows.cpp, files_windows.cpp, services_windows.cpp and main.cpp here; for Linux the files in native/component/.
// host.h includes it, and after it what only one of them has: host_windows.h or host_linux.h.
#pragma once
#include <SDK/foobar2000.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../src/bridge/protocol.h"

class foobar2000_client;
class foobar2000_api;

// Threads and time
bool inMainThread();
void beginThread();             // at the start of each other one
uint64_t ticks();               // milliseconds since some moment
double exactSeconds();          // the same, exactly
bool inEnvironment(const char* name);
void everySecond(void (*what)()); // in the main thread, from now on. Once for the process

// The main thread and its loop
void postToMain(std::function<void()> what);                        // later, in this order. Any other thread, or the main one
bool postAndWait(std::function<void()> what, int milliseconds);     // whether it was done in time
bool pumpUntil(const std::function<bool()>& done);                  // goes on with everything else meanwhile. False: this process ends
fb2k::hwnd_t mainWindow();
void tidyMemory(); // after something large, so that what is free goes back to the system
[[noreturn]] void endProcess(int code); // at once: ending is a common source of crashes in components

// Pipes to the player. One thread reads, and what writes is locked
bool readPipe(void* to, size_t size);
bool writePipe(const void* from, size_t size);

// The folder for settings of components, named by $LUVAR_COMPONENT_SETTINGS. All workers use it
bool keepsSettings();
extern const char* const kSettingsFile;                       // of those that share one. Wine and Linux have their own, as components may keep paths there
lv::bridge::Bytes readSettings(const std::string& name);      // empty if there are none
bool writeSettings(const std::string& name, const lv::bridge::Bytes& data); // all or nothing, as another worker may read it now
struct SettingsLock { // among all workers
    SettingsLock();
    ~SettingsLock();
    SettingsLock(const SettingsLock&) = delete;

private:
    void* held_ = nullptr;
};
std::string profileFolder(); // where components keep files of their own, as they get it. Makes it

// Components
foobar2000_client* openModule(const std::string& path, foobar2000_api* api); // throws RequestError
foobar2000_client* ownServices(foobar2000_api* api); // what this program itself offers
bool runGuarded(bool (*what)(void*), void* with, bool otherwise); // otherwise: if it crashes, and that can be survived

// Aborts what runs when its time is over
class TimeLimit : public abort_callback {
    abort_callback_event over_;

public:
    explicit TimeLimit(int seconds);
    ~TimeLimit();
    TimeLimit(const TimeLimit&) = delete;
    bool is_aborting() const override;
    abort_callback_event get_abort_event() const override { return over_; }
};

// While a component runs a command, which may open windows, others may run
class Opening {
    struct State;
    std::shared_ptr<State> state_;

public:
    Opening();
    void finish(std::function<void()> then); // once these windows are closed, and nothing goes on in the background. May return before that
};
void chainChanged(); // the DSPs, or their settings
bool windowsOpen(); // for which the chain of DSPs has to stay

// Requests that only one of them knows. Main thread; throws RequestError
struct Request { lv::bridge::Msg type; uint32_t id; lv::bridge::Bytes payload; };
void handleOnPlatform(const Request& q);
bool takeAtOnce(Request& q);  // in the thread that reads: whether it is done with
void soundCame(bool playing); // for visualisations. The same thread
bool filmRuns();              // the panel makes a video, whose time is not that of the clock
