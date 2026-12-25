// What the parts of the worker offer each other.
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/advconfig.h>
#include <SDK/component.h>
#include <SDK/preferences_page.h>

#include <string>
#include <vector>

std::string takeMissingFile(); // host_files.cpp

// Settings that components keep, in the folder named by $LUVAR_COMPONENT_SETTINGS, where all workers
// find them. Without it they last as long as the process. host_config.cpp, main thread only.
void loadConfig(foobar2000_client* component, const std::string& name); // when the component is loaded
bool saveConfig(); // of all components; true if something was new

// The preferences of one component: its own pages, and its entries among the advanced ones. settings.cpp
struct Settings {
    std::vector<preferences_page::ptr> pages;
    std::vector<advconfig_entry::ptr> advanced;
    std::vector<std::string> names() const; // of the tabs
    void show(const std::string& title, HWND owner) const; // until it is closed
};
