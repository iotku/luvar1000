// What the parts of luvar-host offer each other, besides what is in worker/host.h.
#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>

#include <SDK/menu.h>

#include "luvar_ui.h"

class Monitor {
    std::mutex mutex_;
    std::condition_variable news_;

public:
    void lock() { mutex_.lock(); }
    void unlock() { mutex_.unlock(); }
    void wait(uint64_t milliseconds) { // locked
        std::unique_lock<std::mutex> held(mutex_, std::adopt_lock);
        news_.wait_for(held, std::chrono::milliseconds(milliseconds));
        held.release();
    }
    void wakeAll() { news_.notify_all(); }
};

// main_linux.cpp
std::shared_ptr<void> addTimer(double seconds, std::function<void()> what); // again and again in the main thread, until this is let go. Any thread
bool someoneTalks(); // see Talking
void whenIdle(std::function<bool()> what); // asked after everything that the main thread does, until it returns true. Main thread only

// What a component notes about tracks goes to all that listen. And a server is asked at once, so that a component learns what
// it says: see worker/host_windows.h
constexpr bool kTellsAll = true;

// What a component describes for the player to draw. described.cpp
struct ComponentWindows {
    std::vector<luvar::page::ptr> pages;
    std::vector<luvar::tree::ptr> trees;
    std::vector<luvar::text_panel::ptr> texts;
    std::vector<advconfig_entry::ptr> advanced; // shown as one page
    std::vector<mainmenu_commands::ptr> commands; // among those for visualisations: they open a window
};
using PlayersDsps = dsp_config_manager_v3; // see ConfigManager in worker.cpp

uint32_t showDialog(const std::string& title, const std::function<luvar::page_instance::ptr(luvar::window_host::ptr)>& open); // its number. Main thread only
uint32_t lastDialog(); // the number of the one that was opened last
bool dialogsSince(uint32_t number); // whether one that was opened after it is still there
bool userIsHere(); // a window of a component is open, so that messages have somebody to read them

luvar::page_instance::ptr openAdvanced(const std::vector<advconfig_entry::ptr>& all, luvar::window_host::ptr host); // advanced.cpp

// Windows from a description beside a component. described_settings.cpp
void readDescription(const std::string& path, foobar2000_client* client); // before its settings are loaded
void collectDescribed(ComponentWindows& to, foobar2000_client* client);
bool describesDsp(const GUID& dsp);
void showDescribedDsp(const GUID& dsp, dsp_preset_edit_callback_v2::ptr to);
void heardDefault(char type, const char* name, const void* data, size_t size); // a component asks for a setting, and would have this if there is none

void useColours(const lv::bridge::Colours& colours); // services_linux.cpp

void takeLibrary(lv::bridge::Bytes part); // from the player. library.cpp, any thread
