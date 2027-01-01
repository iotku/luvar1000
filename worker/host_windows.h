// What the parts of the worker for Wine offer each other, besides what is in host.h.
#pragma once
#include <windows.h>
#include <ole2.h>

// Not std::condition_variable: with the C++ runtime of Wine 10, its wait_for() keeps the mutex
class Monitor {
    SRWLOCK lock_ = SRWLOCK_INIT;
    CONDITION_VARIABLE news_ = CONDITION_VARIABLE_INIT;

public:
    void lock() { AcquireSRWLockExclusive(&lock_); }
    void unlock() { ReleaseSRWLockExclusive(&lock_); }
    void wait(uint64_t milliseconds) { SleepConditionVariableSRW(&news_, &lock_, DWORD(milliseconds), 0); } // locked
    void wakeAll() { WakeAllConditionVariable(&news_); }
};

bool takePipes(); // from stdin and stdout. platform_windows.cpp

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
void sendFilmDrawn(uint32_t number, uint32_t width, uint32_t height, const std::function<void(uint32_t*)>& fill); // fill: puts all the pixels there; none if there is no new picture

void useColours(const lv::bridge::Colours& colours); // for all windows, also those that are open. colours.cpp

// Windows in which a component shows a library of its own. viewer.cpp
struct Viewers {
    std::vector<ui_element::ptr> panels;       // for the player's window; here they get one of their own
    std::vector<library_viewer::ptr> windows; // that a component opens itself
    std::vector<std::string> names() const;
    void show(const std::string& name, const std::string& title) const; // until it is closed, unless the component opens it
};

bool isTypedInto(HWND window); // a component said that keys there are text. services_windows.cpp
bool isFiltered(MSG& m); // and done with, by a component that has a look at all messages. services_windows.cpp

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

bool isForDialog(MSG& m); // and done with, for windows of components without a loop of their own. services_windows.cpp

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

void addComponentFolder(const char* dll); // before it is used. files_windows.cpp
void toFront(HWND window); // also where the desktop ignores a window that merely asks for that. main.cpp

// Visualisations and other panels. visual.cpp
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

inline bool describesDsp(const GUID&) { return false; } // those for Windows bring their own windows
inline void heardDefault(char, const char*, const void*, size_t) {}
constexpr bool kTellsAll = false; // what a component notes about tracks, to all that listen. And a server is asked at once, so that a component learns what it says: components for Windows have been used with a player that only does the necessary

struct ComponentWindows {
    Settings settings;
    Viewers viewers;
    Visuals visuals;
};

class PlayersDsps : public dsp_config_manager_v3 { // see ConfigManager in worker.cpp
public:
    bool configure_popup(dsp_chain_config&, fb2k::hwnd_t, const char*) override { return false; }
    fb2k::hwnd_t configure_embedded(const dsp_chain_config&, fb2k::hwnd_t, unsigned, bool) override { throw pfc::exception_not_implemented(); }
    void configure_embedded_retrieve(fb2k::hwnd_t, dsp_chain_config&) override { throw pfc::exception_not_implemented(); }
    void configure_embedded_change(fb2k::hwnd_t, const dsp_chain_config&) override { throw pfc::exception_not_implemented(); }
};

// Panels whose pictures go into a video. film.cpp. filmRuns(): from the first picture on. Until then the panel works as any other
constexpr UINT WM_FILM = WM_APP + 23; // to the window that holds the panel: finish drawing, then filmLooked()
bool filming();                           // from beginFilm() on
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
