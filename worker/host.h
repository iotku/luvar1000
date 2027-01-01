// What the parts of the worker offer each other, whether it is the one for Wine or luvar-host.
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/advconfig.h>
#include <SDK/album_art.h>
#include <SDK/component.h>
#include <SDK/componentversion.h>
#include <SDK/dsp.h>
#include <SDK/dsp_manager.h>
#include <SDK/contextmenu.h>
#include <SDK/filesystem.h>
#include <SDK/input.h>
#include <SDK/input_file_type.h>
#include <SDK/library_manager.h>
#include <SDK/menu.h>
#include <SDK/metadb_handle.h>
#include <SDK/play_callback.h>
#include <SDK/preferences_page.h>
#include <SDK/titleformat.h>
#include <SDK/ui_element.h>

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/bridge/protocol.h"
#include "../src/core/track.h"
#include "platform.h"

struct RequestError : std::runtime_error { using std::runtime_error::runtime_error; }; // the player gets its text

// files_windows.cpp, files_linux.cpp
std::string takeMissingFile(); // as the player knows it
std::string playerPath(const char* path); // Linux's name of a file; other addresses stay as they are

// Music that a component leaves to the player's own decoders. remote.cpp
struct Elsewhere { std::string where, headers; };
std::optional<Elsewhere> takeElsewhere(); // what this thread opened last, since the previous call
bool& leavesToPlayer(); // whether this thread opens a track for the player, with an input that may only know the way to it
// Null if a component is to open it here. decodable: whether one can
service_ptr leaveToPlayer(file::ptr hint, const char* path, bool decodable, abort_callback& abort);
bool isStandIn(const file::ptr& f); // for an address that is no file. It says nothing about what is there
input_decoder::ptr playersDecoder(const char* path); // the sound comes from the player, when it is asked for
std::vector<uint8_t> playersCover(const metadb_handle_ptr& track, uint32_t which, abort_callback& abort); // a picture file, empty if there is none. which: as SourceQuestion
void endTasks(); // of components, in the background: asks them to stop, and waits a little. services.cpp
void coverChanged(); // as another track plays, or none. services.cpp, main thread only
void answered(lv::bridge::SourceAnswer answer);       // of the player. Any thread

// formatting.cpp
void formatTitle(pfc::string_base& out, const playable_location& location, const file_info* info, const t_filestats& stats, const titleformat_object::ptr& script, titleformat_hook* hook, titleformat_text_filter* filter);
lv::core::Track describeTrack(const playable_location& location, const file_info* info, const t_filestats& stats); // info may be null
class PlayingFields : public titleformat_hook { // of what is played, after those of another hook
    titleformat_hook* const hook_;
    const bool paused_;
    const double position_, length_;

public:
    PlayingFields(titleformat_hook* hook, bool paused, double position, double length) : hook_(hook), paused_(paused), position_(position), length_(length) {}
    bool process_field(titleformat_text_out* out, const char* name, t_size length, bool& found) override;
    bool process_function(titleformat_text_out* out, const char* name, t_size length, titleformat_hook_function_params* parameters, bool& found) override;
};

// host_player.cpp
metadb_handle_ptr trackAt(const char* path, uint32_t subsong); // path: as components or as Windows write it
void learn(const metadb_handle_ptr& track, const file_info& info); // what get_info() says from then on
// The same for tracks that components may show already: those that are interested hear of tags that differ. Main thread only
void relearn(const std::vector<std::pair<metadb_handle_ptr, file_info_impl>>& tracks, bool alsoNew = false); // alsoNew: of those whose tags were not known, too
void describe(lv::bridge::TrackData& out, const file_info& info);
void fill(file_info& out, const lv::bridge::TrackData& track); // the other way round. host_playlists.cpp
lv::bridge::TrackData asTold(const metadb_handle_ptr& track); // with its address, for the player. host_playlists.cpp

// The player's playlists and playback, as components see them. host_playlists.cpp, main thread only
void sendCommand(const lv::bridge::PlayerCommand& command); // to the player; worker.cpp. Only for tellPlayer()
void dropOnPlayer(metadb_handle_list_cref tracks);          // the user let them go somewhere outside of all windows here
void tellPlayer(const lv::bridge::PlayerCommand& command);  // the same, and counts it
void usePlayer(lv::bridge::PlayerState state);              // what the player says of itself. Tells components what is new
const std::vector<std::string>& playersLibrary();           // its folders, as the player named them last. Main thread
bool takeEntries(lv::bridge::Bytes& state);                // a SetPlayer, in the reader's thread: whether a component waits for just that
std::vector<std::string> placeOfPage(const GUID& page);    // of a component's preferences, in the tree; empty if there is none. main.cpp, described.cpp
void postState(const lv::bridge::PlayerState& state);      // as if the player had sent it; worker.cpp
void listenToPlayer(const std::vector<play_callback_static::ptr>& listeners); // these too, from now on
void playerGone();                                         // tells them that playback stopped

// Settings that components keep, where all workers find them; see platform.h. Without such a folder they last as long as
// the process. host_config.cpp, main thread only.
void loadConfig(foobar2000_client* component, const std::string& name); // when the component is loaded
bool saveConfig(); // of all components; true if something was new

int workInBackground(); // of components, that is not done yet

// What components offer in the menu of tracks. commands.cpp, main thread only
struct Commands {
    std::vector<contextmenu_item::ptr> items;
    std::vector<lv::bridge::TrackCommand> list() const;
    std::vector<lv::bridge::MenuEntry> entries(const std::string& id, metadb_handle_list_cref tracks) const; // of one that is a group; throws
    void run(const std::string& id, metadb_handle_list_cref tracks, const lv::bridge::MenuWay& way) const; // throws
};
// What they have in the menus of the player's window. The same file and thread
struct MainMenu {
    std::vector<mainmenu_commands::ptr> items;
    std::vector<lv::bridge::MainCommand> list() const;
    void run(const std::string& id) const; // throws
};
// Has the player change the files of those for which change() returns true. done: later, or at once if there is nothing to change.
// The user may refuse, and the tags of some may not be known
void changeTags(metadb_handle_list_cref tracks, const std::function<bool(size_t track, file_info& info)>& change, std::function<void(metadb_io::t_update_info_state)> done);
void tagsAnswered(uint32_t number, uint32_t result); // by the player
bool tagsWait(); // for that

// The sound that visualisations show. sound.cpp, any thread
void useSound(lv::bridge::SoundData data);
void soundOver(); // nothing plays any more

// Whether messages of components are shown rather than logged. Only while the user works in a window of theirs.
struct Talking { Talking(); ~Talking(); };

// Where preferences are in the player's tree of them, themselves included. places.cpp
struct PlacedPage { GUID id, parent; std::string name; };
std::vector<std::string> placeAmong(const std::vector<PlacedPage>& all, size_t which); // all: of the component, as one may be below another
std::vector<std::string> placeOfAdvanced(const std::vector<advconfig_entry::ptr>& all);

#ifdef _WIN32
#include "host_windows.h"
#else
#include "host_linux.h"
#endif

// worker.cpp
std::string idOf(const GUID& id); // as the player gets it
void send(lv::bridge::Msg type, uint32_t id, const lv::bridge::Bytes& payload = {});
void sendEvent(lv::bridge::Msg type, const lv::bridge::Bytes& payload);
void sendParts(const void* a, size_t aSize, const void* b, size_t bSize); // a whole frame
struct Component {
    std::vector<dsp_entry::ptr> dsps;
    std::vector<input_entry::ptr> inputs;
    std::vector<input_file_type::ptr> fileTypes;
    ComponentWindows windows;
    Commands commands;
    MainMenu menu;
    std::vector<componentversion::ptr> versions;
    std::vector<play_callback_static::ptr> listeners;
    std::vector<album_art_extractor::ptr> pictures;
};
template <class Service> void collect(foobar2000_client* client, std::vector<service_ptr_t<Service>>& list) { // those of that kind
    for (auto f = client->get_service_list(); f; f = f->__internal__next) {
        if (f->get_class_guid() != Service::class_guid) continue;
        service_ptr_t<service_base> base;
        f->instance_create(base);
        service_ptr_t<Service> e;
        if (base.is_valid() && base->cast(e)) list.push_back(e);
    }
}
void collectWindows(ComponentWindows& to, foobar2000_client* client); // main.cpp, described.cpp
const Component& component(const std::string& path); // loads it, if it is not. Main thread only
inline const Component& componentIn(lv::bridge::Reader& r) { return component(r.str()); } // which a request begins with
void eachComponent(const std::function<void(const std::string& path, const Component& c)>& what);
std::string folderOf(const std::string& path); // how addresses of its own folders begin, or empty
GUID lastMissing(); // the service that was asked for last of those that are not here
bool callbacksWait();
class OneAtATime { // while it exists, no other worker starts its components. Only if they have files to move. files_windows.cpp
    void* mutex_ = nullptr;
    bool mine_ = false;
public:
    OneAtATime();
    ~OneAtATime();
    OneAtATime(const OneAtATime&) = delete;
};
void announceStart(); // components that show something expect to be told that the player has started
void sendPreset(lv::bridge::Msg type, uint32_t id, uint32_t stage, const dsp_preset& preset);
dsp_preset_impl stagePreset(uint32_t stage);
void setStagePreset(uint32_t stage, const dsp_preset& preset);
void startWorker(); // the services of this program, and all threads but the main one
