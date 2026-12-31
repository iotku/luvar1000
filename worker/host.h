// What the parts of the worker offer each other.
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/advconfig.h>
#include <SDK/component.h>
#include <SDK/contextmenu.h>
#include <SDK/filesystem.h>
#include <SDK/input.h>
#include <SDK/library_manager.h>
#include <SDK/menu.h>
#include <SDK/metadb_handle.h>
#include <SDK/play_callback.h>
#include <SDK/preferences_page.h>
#include <SDK/titleformat.h>
#include <SDK/ui_element.h>

#include <windows.h>
#include <ole2.h>

#include <functional>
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
bool isStandIn(const file::ptr& f); // for an address that is no file. It says nothing about what is there
input_decoder::ptr playersDecoder(const char* path); // the sound comes from the player, when it is asked for
std::vector<uint8_t> playersCover(const metadb_handle_ptr& track, uint32_t which, abort_callback& abort); // a picture file, empty if there is none. which: as SourceQuestion
void endTasks(); // of components, in the background: asks them to stop, and waits a little. services.cpp
void coverChanged(); // as another track plays, or none. services.cpp, main thread only
void answered(lv::bridge::SourceAnswer answer);       // of the player. Any thread

// runtime.cpp
void fillRuntime(HMODULE component); // once it is loaded, and before anything in it is called
void* replaceImport(HMODULE module, const char* from, const char* function, void* ours); // what it called until now, or null if it does not call that

// Trees with many rows, under Wine. trees.cpp
void fasterTrees();

// For components in place of a function of comctl32.dll, which most import by number; null for any other. subclass.cpp
void* subclassFunction(const void* theirs);

// For components in place of DoDragDrop(). drag.cpp
HRESULT WINAPI dragDrop(IDataObject* data, IDropSource* source, DWORD allowed, DWORD* effect);

// shaders.cpp
bool compilesShaders(); // whether this process was started for only that
int compileShaders();   // its main()

// A visualisation that stands still is told on the console. stall.cpp, any thread
void stallDrawn();              // there is a new picture
void stallAlive();              // the main thread is at work, as it always is while a panel is shown. The first time begins to watch
void stallWanted(bool on);      // whether the player waits for a picture
void stallHeard(bool playing);  // sound came for it
std::string atPreset();         // " at the preset C:\\x.milk", the last that MilkDrop opened, or empty
errno_t __cdecl openFile(FILE** out, const wchar_t* path, const wchar_t* how); // for components, in place of _wfopen_s()
std::string placeOf(const void* address);                       // as "file.dll+1234". main.cpp
std::vector<const void*> callsFrom(const CONTEXT& at, int most); // that led there, the last one first. main.cpp
DWORD mainThread(); // main.cpp

// fonts.cpp
bool chooseFonts(); // for Japanese, Chinese and Korean. True if something is new, which only processes started afterwards know

// formatting.cpp
void formatTitle(pfc::string_base& out, const playable_location& location, const file_info* info, const t_filestats& stats, const titleformat_object::ptr& script, titleformat_hook* hook, titleformat_text_filter* filter);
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

// The player's playlists and playback, as components see them. host_playlists.cpp, main thread only
void sendCommand(const lv::bridge::PlayerCommand& command); // to the player; main.cpp. Only for tellPlayer()
void dropOnPlayer(metadb_handle_list_cref tracks);          // the user let them go somewhere outside of all windows here
void tellPlayer(const lv::bridge::PlayerCommand& command);  // the same, and counts it
void usePlayer(lv::bridge::PlayerState state);              // what the player says of itself. Tells components what is new
bool takeEntries(lv::bridge::Bytes& state);                // a SetPlayer, in the reader's thread: whether a component waits for just that
std::vector<std::string> placeOfPage(const GUID& page);    // of a component's preferences, in the tree; empty if there is none. main.cpp
void postState(const lv::bridge::PlayerState& state);      // as if the player had sent it; main.cpp
void listenToPlayer(const std::vector<play_callback_static::ptr>& listeners); // these too, from now on
void playerGone();                                         // tells them that playback stopped

// Settings that components keep, in the folder named by $LUVAR_COMPONENT_SETTINGS, where all workers
// find them. Without it they last as long as the process. host_config.cpp, main thread only.
std::wstring configFile(const std::string& name); // a path in that folder, or empty
void loadConfig(foobar2000_client* component, const std::string& name); // when the component is loaded
bool saveConfig(); // of all components; true if something was new

// The preferences of one component: its own pages, and its entries among the advanced ones. settings.cpp
struct Settings {
    std::vector<preferences_page::ptr> pages;
    std::vector<advconfig_entry::ptr> advanced;
    std::vector<std::string> names() const; // of the tabs
    std::vector<std::string> place(size_t tab) const; // where it is in the player's tree of preferences, itself included
    void show(const std::string& title, HWND owner, size_t tab) const; // until it is closed
};

void showSettingsTab(size_t tab); // in the open window

// One of these pages, inside a window
struct SettingsTab {
    HWND window = nullptr;
    SIZE room = {}; // that it needs
    std::function<void()> apply, reset, close;
};
SettingsTab makeSettingsTab(const Settings& settings, size_t tab, HWND parent);

// Pages that the player shows in its window, as pictures. mirror.cpp
SIZE showMirror(const Settings& settings, size_t tab, SIZE size); // the least size it needs
void mirrorInput(const lv::bridge::PageInput& input);
void applyMirror();
void resetMirror();
void mirrorPanel(const std::function<HWND(HWND parent)>& make, SIZE size, const std::string& file, uint32_t number); // file: for its pictures, see PagePicture. Instead of pages, from now on
// A menu that the component opens on what the player shows, which then shows that as well. None: it is not there
std::optional<int> mirrorMenu(HMENU menu, UINT flags, POINT at, HWND owner);
void sendEvent(lv::bridge::Msg type, const lv::bridge::Bytes& payload); // main.cpp
void sendFilmDrawn(uint32_t number, uint32_t width, uint32_t height, const std::function<void(uint32_t*)>& fill); // fill: puts all the pixels there; none if there is no new picture

void useColours(const lv::bridge::Colours& colours); // for all windows, also those that are open. colours.cpp

// Windows in which a component shows a library of its own. viewer.cpp
struct Viewers {
    std::vector<ui_element::ptr> panels;       // for the player's window; here they get one of their own
    std::vector<library_viewer::ptr> windows; // that a component opens itself
    std::vector<std::string> names() const;
    void show(const std::string& name, const std::string& title) const; // until it is closed, unless the component opens it
};

bool isTypedInto(HWND window); // a component said that keys there are text. services.cpp
int workInBackground(); // of components, that is not done yet

// What components offer in the menu of tracks. commands.cpp, main thread only
struct Commands {
    std::vector<contextmenu_item::ptr> items;
    std::vector<lv::bridge::TrackCommand> list() const;
    std::vector<lv::bridge::MenuEntry> entries(const std::string& id, metadb_handle_list_cref tracks) const; // of one that is a group; throws
    void run(const std::string& id, metadb_handle_list_cref tracks, const lv::bridge::MenuWay& way) const; // throws
};
bool isFiltered(MSG& m); // and done with, by a component that has a look at all messages
// Has the player change the files of those for which change() returns true. done: later, or at once if there is nothing to change.
// The user may refuse, and the tags of some may not be known
void changeTags(metadb_handle_list_cref tracks, const std::function<bool(size_t track, file_info& info)>& change, std::function<void(metadb_io::t_update_info_state)> done);
void tagsAnswered(uint32_t number, uint32_t result); // by the player
bool tagsWait(); // for that

// Pictures that components draw past the window. capture.cpp
void watchDrawing(HWND window);          // in it, from now on. Again and again, as they may load what they draw with at any time
void awaitDrawing();                     // once a component is loaded: notices when Direct3D is first used. Main thread only
void addDrawing(HWND window, HDC to);    // the latest ones, where they belong
BOOL WINAPI swapBuffers(HDC dc);         // for the component in place of that of Windows
HRESULT WINAPI directDraw(GUID* which, void** out, IUnknown* outer); // likewise, and so are these
HRESULT WINAPI directDraw7(GUID* which, void** out, REFIID kind, IUnknown* outer);
BOOL WINAPI copyBits(HDC to, int x, int y, int w, int h, HDC from, int fromX, int fromY, DWORD how);
BOOL WINAPI stretchBits(HDC to, int x, int y, int w, int h, HDC from, int fromX, int fromY, int fromW, int fromH, DWORD how);
int WINAPI stretchPixels(HDC to, int x, int y, int w, int h, int fromX, int fromY, int fromW, int fromH, const void* pixels, const BITMAPINFO* about, UINT use, DWORD how);
FARPROC WINAPI findFunction(HMODULE module, LPCSTR name); // likewise, for GetProcAddress. capture_vulkan.cpp
bool isWatched(HWND window);
std::vector<uint32_t> newPixels(size_t count); // with anything in them
void sparePixels(std::vector<uint32_t>&& pixels); // which newPixels() can use again
std::vector<uint32_t> wholeDrawing(HWND window, SIZE size); // all of it, as the player gets it. For a film: may take it away
bool isWatched(HWND window);
void slowDrawing(HWND window, DWORD least);   // waits until so many milliseconds have passed since its last picture, and longer if the player does not need the next one yet
void wantDrawing(bool on, bool seen = true);  // whether the player waits for a picture of its panel. seen: if not, nobody will soon. Any thread
void keepDrawing(HWND window, int width, int height, const std::function<void(uint32_t*)>& fill); // the new one, as 0xRRGGBB. fill: puts all of it there, and calls nothing of these
uint32_t rgbOf(uint32_t r, uint32_t g, uint32_t b);
uint32_t fromHalf(uint16_t half);             // 0 to 1, linear, as 0 to 255

bool isForDialog(MSG& m); // and done with, for windows of components without a loop of their own. services.cpp

// Where the player is, and for components in place of what Windows has. screens.cpp
RECT playerScreen(); // the part that windows may cover
void useScreen(uint32_t x, uint32_t y, HWND owner); // see lv::bridge::Screen. Dialogs open around their owner
bool putInFront(HWND window); // above the player and other windows of components, if one of these is used
void keepInFront(bool used); // the windows of components, while the player or one of them is used
HMONITOR WINAPI monitorOfWindow(HWND window, DWORD otherwise);
HMONITOR WINAPI monitorAt(POINT p, DWORD otherwise);
HMONITOR WINAPI monitorAround(LPCRECT r, DWORD otherwise);
BOOL WINAPI mousePosition(LPPOINT p);
HWND WINAPI putInto(HWND w, HWND parent);
bool inMirror(HWND window);   // mirror.cpp
bool mirrorMouse(POINT& p);   // where the mouse is, if it is in what the player shows

void addComponentFolder(const char* dll); // before it is used. host_files.cpp
void toFront(HWND window); // also where the desktop ignores a window that merely asks for that. main.cpp

// Visualisations and other panels. visual.cpp
std::string idOf(const GUID& id); // as the player gets it
struct Visual { std::string id, name; bool panel, visual; }; // visual: a visualisation
struct Visuals {
    std::vector<ui_element::ptr> panels;
    std::vector<mainmenu_commands::ptr> commands; // that open a window
    std::vector<Visual> list() const;
    void open(const std::string& id) const;
    SIZE show(const std::string& id, const lv::bridge::Bytes& settings, SIZE size, const std::string& file, uint32_t number) const; // the least size it needs
};
void keepPanel();             // tells the player its settings, and saves those of the component
void seePanel(bool on);       // whether anybody sees it
void recolourPanel(bool dark);

// The sound that visualisations show. sound.cpp, any thread
void useSound(lv::bridge::SoundData data);
void soundOver(); // nothing plays any more

// Whether messages of components are shown rather than logged. Only while the user works in a window of theirs.
struct Talking { Talking(); ~Talking(); };

// Panels whose pictures go into a video. film.cpp
constexpr UINT WM_FILM = WM_APP + 23; // to the window that holds the panel: finish drawing, then filmLooked()
bool filming();                           // from beginFilm() on
bool filmRuns();                          // from the first picture on. Until then the panel works as any other
void beginFilm();                         // before the component is loaded
void filmWindow(HWND window, SIZE size);  // once the panel is there, and when it has another size
void filmFrom(uint32_t rate);             // before the first picture is wanted. rate: pictures a second
void sizePanel(SIZE size);                // mirror.cpp
void filmStep(uint32_t number, lv::bridge::SoundData&& sound); // the next picture is wanted, with that number and what is heard then. Any thread
// keepDrawing() has a new picture. Returns when the next one is wanted, so nothing may be locked. which: it is not there, but what
// readDrawing() has by that number. late: it cannot be read before filmFetched(), which comes at the next picture or by fetchDrawing()
void filmDrawn(HWND window, int which = -1, bool late = false);
void filmFetched(int which, bool good);    // good: it can be read now. Otherwise it is lost
bool fetchDrawing();                       // the one that is late, if there still is one. While nothing draws
void readDrawing(int which, uint32_t* to); // each once. nullptr: it is not needed. Any thread, also while the next one is drawn
constexpr int kVulkanDrawings = 100, kWindowDrawings = 200; // from which on these are others than those of Direct3D 11
void readVulkan(int which, uint32_t* to);  // without that number
bool isWholeFilm(HWND window, int width, int height); // whether a picture of that size there was all of the film, last time
void filmLooked(uint32_t which, std::vector<uint32_t>&& pixels); // which: the wParam of that message. pixels: empty unless filmNeedsLook()
bool filmNeedsLook();                     // no picture went through keepDrawing() so far
void* filmFunction(const char* name);     // ours, in place of a function of Windows that has to do with time; null if there is none, or no film
enum class FilmPart { Draw, None, Read, Copy, Show, Send, Count };
void filmSpent(FilmPart part, double seconds); // for LUVAR_TRACE_FILM
struct FilmClock { // from here to the end of the block
    const FilmPart part;
    const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    explicit FilmClock(FilmPart p) : part(p) {}
    ~FilmClock() { if (filmRuns()) filmSpent(part, std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count()); }
};
