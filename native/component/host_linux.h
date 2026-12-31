// What the parts of luvar-host offer each other, besides what is in worker/host.h.
#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>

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

// What a component describes for the player to draw. described.cpp
struct ComponentWindows {
    std::vector<luvar::page::ptr> pages;
    std::vector<luvar::tree::ptr> trees;
    std::vector<luvar::text_panel::ptr> texts;
    std::vector<advconfig_entry::ptr> advanced; // shown as one page
    std::vector<mainmenu_commands::ptr> commands; // among those for visualisations: they open a window
};
