// What the parts of the worker offer each other.
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/advconfig.h>
#include <SDK/component.h>
#include <SDK/filesystem.h>
#include <SDK/library_manager.h>
#include <SDK/metadb_handle.h>
#include <SDK/preferences_page.h>
#include <SDK/ui_element.h>

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

#include "../src/bridge/protocol.h"

// host_files.cpp
std::string takeMissingFile();
std::string playerPath(const char* path); // Linux's name of a file; other addresses stay as they are

// Music that a component leaves to the player's own decoders. remote.cpp
struct Elsewhere { std::string where, headers; };
std::optional<Elsewhere> takeElsewhere(); // what this thread opened last, since the previous call
// Null if a component is to open it here. decodable: whether one can
service_ptr leaveToPlayer(file::ptr hint, const char* path, bool decodable, abort_callback& abort);

// host_player.cpp
metadb_handle_ptr trackAt(const char* path, uint32_t subsong);
void describe(lv::bridge::TrackData& out, const file_info& info);

// The player's playlists and playback, as components see them. host_playlists.cpp, main thread only
void sendCommand(const lv::bridge::PlayerCommand& command); // to the player; main.cpp
void usePlayer(lv::bridge::PlayerState state);              // what the player says of itself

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

// Windows in which a component shows a library of its own. viewer.cpp
struct Viewers {
    std::vector<ui_element::ptr> panels;       // for the player's window; here they get one of their own
    std::vector<library_viewer::ptr> windows; // that a component opens itself
    std::vector<std::string> names() const;
    void show(const std::string& name, const std::string& title) const; // until it is closed, unless the component opens it
};

// Whether messages of components are shown rather than logged. Only while the user works in a window of theirs.
struct Talking { Talking(); ~Talking(); };
