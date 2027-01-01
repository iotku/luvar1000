// As much of a player as the tests need: it stands in for the services that a component asks for
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/component.h>
#include <SDK/http_client.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>
#include "luvar_ui.h"

namespace stand_in {

extern std::atomic<int> failures;
#define CHECK(what) do { if (!(what)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #what); ++stand_in::failures; } } while (0)
inline void same(const char* file, int line, const std::string& is, const std::string& wanted) {
    if (is == wanted) return;
    std::fprintf(stderr, "%s:%d: is \"%s\", not \"%s\"\n", file, line, is.c_str(), wanted.c_str());
    ++failures;
}
#define SAME(is, wanted) stand_in::same(__FILE__, __LINE__, is, wanted)

struct asked { // what a server gets
    std::string method, url, body, content_type;
    std::vector<std::string> headers;
};
struct reply {
    int status = 200;
    std::string type = "application/json";
    std::string body = {};
    int wait_ms = 0;        // before it begins
    int part_wait_ms = 0;   // before each part of the body
    size_t part = 65536;
    std::function<void()> fail = {}; // throws, in place of an answer
};
class answering { // to set it waits until none of its calls is left, so that these may use what is on the stack of a test
public:
    void operator=(std::function<reply(const asked&)> how) {
        std::unique_lock lock(mutex_);
        how_ = std::move(how);
    }
    reply operator()(const asked& what) {
        std::shared_lock lock(mutex_);
        return how_ ? how_(what) : reply{.status = 404};
    }

private:
    std::shared_mutex mutex_;
    std::function<reply(const asked&)> how_;
};
extern answering& server;

extern std::map<std::string, std::string> settings; // configStore: a letter for the type, then the name. Numbers as text
extern std::string printed;                           // on the console
extern std::string profile;                           // a new folder
extern std::vector<std::string> missing;              // services that were asked for, and are not here

struct dialog { std::string title; luvar::page_instance::ptr page; };
extern std::string copied;                            // what is on the clipboard
extern std::vector<dialog> dialogs;                   // open ones
extern std::vector<GUID> shown;
extern std::vector<std::string> messages;             // popups

extern std::vector<std::string> hinted;               // titles that the player was told, by the last list
void play(const std::string& path);                   // tells who listens. "": stops

void start();                                         // makes this thread the main one
void add_services(service_factory_base* list);        // of a loaded component
void run(const std::function<bool()>& until);         // calls back in the main thread; gives up after 10 seconds
void stop_calls();                                    // waits until nothing is left to call
void stop();                                          // waits until nothing is left to call
foobar2000_api* api();

// What a window shows
struct shown_control { luvar::control_kind kind; uint32_t flags; std::string id, label, value; std::vector<std::string> options, cells; std::vector<bool> checks; };
std::vector<shown_control> look(luvar::page_instance& page);
const shown_control& find(const std::vector<shown_control>& all, const std::string& id);

class window : public luvar::tree_host { // counts what it is told
public:
    std::atomic<int> refreshes = 0, closes = 0;
    std::vector<std::string> rows;
    std::string said() { std::lock_guard lock(mutex); return all.empty() ? "" : all.back(); } // a warning begins with "!"
    size_t times(const std::string& text) { std::lock_guard lock(mutex); return size_t(std::count(all.begin(), all.end(), text)); }
    void refresh() override { ++refreshes; }
    void close() override { ++closes; }
    void refresh_row(const char* id) override { rows.push_back(id); }
    void status(const char* text, bool warning) override { std::lock_guard lock(mutex); all.push_back((warning ? "!" : "") + std::string(text)); }

private:
    std::mutex mutex; // from any thread
    std::vector<std::string> all;
};
} // namespace stand_in
