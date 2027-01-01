// Windows for foobar2000 components on Linux. Copyright (c) 2026 the luvar1000 authors, MIT License.
//
// A component says what is in a window, and the player draws it: with its own controls, in its own colours, on Wayland as
// on X11. The component runs in another process, so it never gets a window handle, and a crash of it closes nothing.
//
// These are services as those of the SDK, and are registered the same way:
//
//   static service_factory_single_t<MySettings> g_settings;   // class MySettings : public luvar::page
//
// Rules:
//  - Everything is called in the main thread, unless a comment says otherwise. Do not wait for a server there.
//  - Texts are UTF-8. A pointer only has to stay valid until the call returns, for either side.
//  - An id is any text that a component chooses for a control, row or entry. It is unique in its window.
//  - Interfaces never change once a release has them: what is new comes as page_v2 and so on, and in structures at the
//    end. size is for that, and is right without doing anything.
#pragma once
#include <SDK/foobar2000.h>
#include <functional>
#include <string>
#include <utility>

namespace luvar {

// ---- Settings, and dialogs ----

enum class control_kind : uint32_t {
    group = 1, // label is the heading of the controls that follow, until the next group
    note,      // label is only text, in several lines if it is long
    status,    // label is text about how things are, such as "Connected"
    text,      // value
    lines,     // value, with several lines
    password,  // value. It is shown as dots, and never logged
    number,    // value, from least to most, in steps of step; suffix such as "MB"
    toggle,    // value is "1" or "0"
    choice,    // value is the number of an option, as text; options
    button,    // reports pressed()
    table,     // options are the headings of the columns. cells: row by row
    folder,    // value is the path of one on this computer, which the user can also pick
};
enum control_flags : uint32_t {
    control_off = 1,        // greyed out
    control_same_row = 2,   // beside the control before it, for buttons above all
    control_checks = 4,     // table: each row begins with a box to check; checked_rows says which are
    control_edits = 8,      // table: cells can be edited; reports edited()
    control_link = 16,      // note: value is an address that a click opens
    control_warning = 32,   // note, status: something is wrong
};
struct control {
    uint32_t size = sizeof(control);
    control_kind kind = control_kind::note;
    uint32_t flags = 0;
    const char* id = "";
    const char* label = "";
    const char* value = "";
    const char* help = "";    // shown when the mouse rests on it
    const char* suffix = "";
    double least = 0, most = 0, step = 1;
    const char* const* options = nullptr;
    size_t option_count = 0;
    const char* const* cells = nullptr; // option_count to a row
    size_t row_count = 0;
    const bool* checked_rows = nullptr; // row_count of them
};

class NOVTABLE control_sink { // of the host
public:
    virtual void add(const control& what) = 0;

protected:
    ~control_sink() = default;
};

// What an open window can ask of the player. Any thread, and also after the window has closed
class NOVTABLE window_host : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE(window_host, service_base);

public:
    virtual void refresh() = 0; // something changed: describe() is called again soon, once for several of these
    virtual void close() = 0;
};

// An open page or dialog. It keeps what the user changed until apply(). describe() gives values with these changes in them
class NOVTABLE page_instance : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE(page_instance, service_base);

public:
    virtual void describe(control_sink& to) = 0; // all controls, from the top
    virtual void changed(const char* id, const char* value) = 0; // by the user. For a table: which rows are selected, as "0 3 4"
    virtual void pressed(const char* id) = 0;                    // a button
    virtual void checked(const char* id, size_t row, bool on) { (void)id; (void)row; (void)on; }
    virtual void edited(const char* id, size_t row, size_t column, const char* value) { (void)id; (void)row; (void)column; (void)value; }
    virtual bool has_changes() = 0;  // that apply() would save. Asked after each of the calls above
    virtual void apply() = 0;        // also what OK does in a dialog. What it throws is shown, and the dialog stays open
    virtual void reset() = 0;        // sets everything to defaults, not applied yet
};

// A page of the preferences
class NOVTABLE page : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE_ENTRYPOINT(page);

public:
    virtual const char* get_name() = 0;
    virtual GUID get_guid() = 0;
    virtual GUID get_parent_guid() = 0; // preferences_page::guid_tools and so on, or another page
    virtual page_instance::ptr open(window_host::ptr host) = 0;
};

// ---- Menus ----

enum menu_flags : uint32_t { menu_off = 1, menu_checked = 2, menu_separator = 4 };
class NOVTABLE menu_sink { // of the host
public:
    virtual void add(const char* id, const char* text, uint32_t flags = 0) = 0;
    virtual void begin(const char* text) = 0; // a submenu: what follows is in it, until end()
    virtual void end() = 0;

protected:
    ~menu_sink() = default;
};

// ---- Trees, such as a browser for the library of a server ----

enum row_flags : uint32_t {
    row_opens = 1,   // it has rows below it, which are only asked for once it is opened
    row_plays = 2,   // get_tracks() has something for it
    row_starred = 4,
    row_problem = 8, // it says what went wrong
    row_bold = 16,
    row_open = 32,   // with row_opens: it is open from the start, such as the groups of what a search found
};
struct row {
    uint32_t size = sizeof(row);
    uint32_t flags = 0;
    const char* id = "";
    const char* text = "";
    const char* detail = "";  // smaller, after the text
    const char* picture = ""; // for get_picture(); empty: none
};
class NOVTABLE row_sink { // of the host
public:
    virtual void add(const row& what) = 0;

protected:
    ~row_sink() = default;
};

class NOVTABLE tree_host : public window_host {
    FB2K_MAKE_SERVICE_INTERFACE(tree_host, window_host);

public:
    virtual void refresh_row(const char* id) = 0; // the rows below it are asked for again if they are shown. "": all
    virtual void status(const char* text, bool warning = false) = 0; // below the tree until the next one, such as "12 artists" or how far something is. "": none
};

class NOVTABLE tree_instance : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE(tree_instance, service_base);

public:
    // These may wait for a server. They run in other threads, several at once, and should give up once abort says so.
    // What they throw is shown in place of the rows
    virtual void get_rows(const char* below, const char* search, row_sink& to, abort_callback& abort) = 0; // below "": the outermost. search: what the user looks for, or ""
    virtual void get_tracks(const char* const* ids, size_t count, metadb_handle_list_ref out, abort_callback& abort) = 0; // to play, to add, and to drag
    virtual album_art_data::ptr get_picture(const char* picture, uint32_t pixels, abort_callback& abort) { (void)picture; (void)pixels; (void)abort; return nullptr; }

    virtual void get_menu(const char* const* ids, size_t count, menu_sink& to) = 0; // after the player's own entries for playing and adding
    virtual void menu_command(const char* command, const char* const* ids, size_t count) = 0;
    virtual void selected(const char* const* ids, size_t count) { (void)ids; (void)count; }
};

class NOVTABLE tree : public service_base { // a panel, and a window from the View menu
    FB2K_MAKE_SERVICE_INTERFACE_ENTRYPOINT(tree);

public:
    virtual const char* get_name() = 0;
    virtual GUID get_guid() = 0;
    virtual tree_instance::ptr open(tree_host::ptr host) = 0;
};

// ---- Text that goes with what plays, such as lyrics ----

struct text_line {
    uint32_t size = sizeof(text_line);
    double from = -1;         // seconds into the track, or below 0 if it is not known. The player marks the line that is due
    const char* text = "";
    const char* below = "";   // such as a translation
};
class NOVTABLE text_sink { // of the host
public:
    virtual void title(const char* text) = 0; // above the lines
    virtual void add(const text_line& line) = 0;

protected:
    ~text_sink() = default;
};

class NOVTABLE text_instance : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE(text_instance, service_base);

public:
    virtual void describe(text_sink& to) = 0;
    virtual void get_menu(menu_sink& to) { (void)to; }
    virtual void menu_command(const char* command) { (void)command; }
};

class NOVTABLE text_panel : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE_ENTRYPOINT(text_panel);

public:
    virtual const char* get_name() = 0;
    virtual GUID get_guid() = 0;
    virtual text_instance::ptr open(window_host::ptr host) = 0;
};

// ---- What a component can have the player show ----

class NOVTABLE player_windows : public service_base {
    FB2K_MAKE_SERVICE_COREAPI(player_windows);

public:
    // A dialog with OK and Cancel. open() is called once, before this returns
    virtual void show_dialog(const char* title, std::function<page_instance::ptr(window_host::ptr)> open) = 0;
    virtual void show(const GUID& which) = 0; // a page, tree or text panel, in its own window if it is not shown yet
};

// The player's clipboard, which uSetClipboardString() uses. From any thread
class NOVTABLE player_clipboard : public service_base {
    FB2K_MAKE_SERVICE_COREAPI(player_clipboard);

public:
    virtual void set_text(const char* text) = 0;
};

// ---- Code for windows that a file describes ----
//
// foo_x.qml beside foo_x.so says what is in a window, and keeps its settings. What a button in it does is said here:
//
//   static luvar::button g_test(kPageGuid, "test", [](luvar::button_run& run) -> std::string {
//       if (!answers(run.value("server"), run.abort())) throw std::runtime_error("The server does not answer");
//       return "Connected";
//   });
//
// It runs in a thread of its own, so it may wait for a server. What belongs to the main thread, such as playback_control, is
// reached with fb2k::inMainThreadSynchronous(..., run.abort()). What it returns is shown beside the button, and what it throws, too.

class NOVTABLE button_run { // of the host, as long as the function runs. Any thread
public:
    virtual void say(const char* text) = 0; // shown beside the button, until there is something else
    virtual void get(const char* id, pfc::string_base& out) = 0; // what an element had as the button was pressed
    virtual void set(const char* id, const char* value) = 0; // as if the user had changed it. A toggle has "1" or "0"
    virtual abort_callback& abort() = 0; // the window was closed, or the player ends
    virtual void reload(const char* id) = 0; // has the choices of that element filled again

    std::string value(const char* id) { pfc::string8 out; get(id, out); return out.c_str(); }

protected:
    ~button_run() = default;
};

class NOVTABLE window_code : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE_ENTRYPOINT(window_code);

public:
    virtual GUID get_guid() = 0;         // of the page, or of the DSP whose dialog it is
    virtual const char* get_button() = 0; // its id. "": this runs after Apply
    virtual void run(button_run* with, pfc::string_base& result) = 0; // after Apply: nullptr, in the main thread
};

class button_code : public window_code {
public:
    using function = std::function<std::string(button_run&)>;
    button_code(const GUID& window, const char* id, function f) : window_(window), id_(id), f_(std::move(f)) {}
    GUID get_guid() override { return window_; }
    const char* get_button() override { return id_.c_str(); }
    void run(button_run* with, pfc::string_base& result) override { result = f_(*with).c_str(); }

private:
    const GUID window_;
    const std::string id_;
    const function f_;
};
class apply_code : public window_code {
public:
    apply_code(const GUID& page, std::function<void()> f) : page_(page), f_(std::move(f)) {}
    GUID get_guid() override { return page_; }
    const char* get_button() override { return ""; }
    void run(button_run*, pfc::string_base&) override { f_(); }

private:
    const GUID page_;
    const std::function<void()> f_;
};
// The entries of a Choice without options. The function runs as that of a button does: as the window opens, after an Apply that changed
// something, and after reload(). What is kept is the value of an entry, as a text, also if the setting is a number:
//
//   static luvar::choices g_devices(kPageGuid, "device", [](luvar::button_run& run) -> std::vector<luvar::choice> {
//       return {{"Default", ""}, {"Speakers", "hw:0"}};
//   });
struct choice { std::string label, value; };

class NOVTABLE choice_sink { // of the host
public:
    virtual void add(const char* label, const char* value) = 0;

protected:
    ~choice_sink() = default;
};
class NOVTABLE window_list : public window_code { // get_button() is the id of the Choice
    FB2K_MAKE_SERVICE_INTERFACE(window_list, window_code);

public:
    virtual void fill(button_run& with, choice_sink& to) = 0;
};
class choices_code : public window_list {
public:
    using function = std::function<std::vector<choice>(button_run&)>;
    choices_code(const GUID& window, const char* id, function f) : window_(window), id_(id), f_(std::move(f)) {}
    GUID get_guid() override { return window_; }
    const char* get_button() override { return id_.c_str(); }
    void run(button_run*, pfc::string_base&) override {}
    void fill(button_run& with, choice_sink& to) override { for (auto& c : f_(with)) to.add(c.label.c_str(), c.value.c_str()); }

private:
    const GUID window_;
    const std::string id_;
    const function f_;
};

// Other languages. All texts of the description go through the function each time they are shown, in the main thread. It gives back
// what it does not know. What functions of the component say is its own to translate:
//
//   static luvar::translation g_translation([](const std::string& english) -> std::string { return tr(english); });
class NOVTABLE window_texts : public service_base {
    FB2K_MAKE_SERVICE_INTERFACE_ENTRYPOINT(window_texts);

public:
    virtual void translate(const char* english, pfc::string_base& out) = 0;
};
class texts_code : public window_texts {
public:
    explicit texts_code(std::function<std::string(const std::string&)> f) : f_(std::move(f)) {}
    void translate(const char* english, pfc::string_base& out) override { out = f_(english).c_str(); }

private:
    const std::function<std::string(const std::string&)> f_;
};

using choices = service_factory_single_t<choices_code>;   // choices(window, id, function)
using translation = service_factory_single_t<texts_code>; // translation(function): one for the whole component
using button = service_factory_single_t<button_code>;     // button(window, id, function)
using after_apply = service_factory_single_t<apply_code>; // after_apply(page, function): once its settings are saved

FOOGUIDDECL inline const GUID window_code::class_guid = {0x8c2d51e6, 0x47fa, 0x4b03, {0x9e, 0xd8, 0x15, 0x6a, 0xf3, 0x70, 0xbc, 0x49}};
FOOGUIDDECL inline const GUID window_list::class_guid = {0x61f0a8d7, 0x2e5b, 0x4c94, {0xb1, 0x7d, 0x9a, 0x04, 0xe6, 0x3c, 0x58, 0x2f}};
FOOGUIDDECL inline const GUID window_texts::class_guid = {0xd73e5b09, 0x18ac, 0x4f62, {0x87, 0xe1, 0x40, 0xcb, 0x95, 0x2d, 0x6f, 0xa8}};
FOOGUIDDECL inline const GUID window_host::class_guid = {0x2f7a6c14, 0x8d3e, 0x4b51, {0x9a, 0x07, 0x5e, 0xc1, 0x38, 0xd4, 0x72, 0xb6}};
FOOGUIDDECL inline const GUID page_instance::class_guid = {0x71b0e95d, 0x3c28, 0x4f6a, {0xb4, 0x1e, 0x06, 0x9d, 0xa7, 0x53, 0xf8, 0x2c}};
FOOGUIDDECL inline const GUID page::class_guid = {0xc46d18a3, 0x05f7, 0x49e2, {0x86, 0xbb, 0xd1, 0x3f, 0x60, 0x2a, 0x9e, 0x74}};
FOOGUIDDECL inline const GUID tree_host::class_guid = {0x9e03d7b8, 0x614a, 0x4c9f, {0xa5, 0x72, 0x2b, 0xe8, 0x0c, 0x46, 0x1d, 0xf3}};
FOOGUIDDECL inline const GUID tree_instance::class_guid = {0x38c5f2e1, 0xb796, 0x4d08, {0x8f, 0x3a, 0x74, 0x1b, 0xe9, 0xc0, 0x5d, 0xa2}};
FOOGUIDDECL inline const GUID tree::class_guid = {0xe5178b4c, 0x2ad9, 0x4637, {0x93, 0xc6, 0x8f, 0x40, 0xb2, 0x7e, 0x01, 0xd5}};
FOOGUIDDECL inline const GUID text_instance::class_guid = {0x04ba9f63, 0xe871, 0x4a2d, {0xbd, 0x58, 0xc3, 0x16, 0xf5, 0x89, 0x2e, 0x07}};
FOOGUIDDECL inline const GUID text_panel::class_guid = {0xad62c03e, 0x4f15, 0x48b9, {0x97, 0xe0, 0x3a, 0xd8, 0x6b, 0x14, 0xc7, 0x5f}};
FOOGUIDDECL inline const GUID player_clipboard::class_guid = {0x0e7d3b92, 0x6c1f, 0x4a85, {0x94, 0x3e, 0x58, 0xb0, 0x2f, 0xc9, 0x71, 0xd6}};
FOOGUIDDECL inline const GUID player_windows::class_guid = {0x5b94e7d0, 0x903c, 0x4e18, {0xa2, 0x6f, 0xe7, 0x05, 0x4d, 0xb1, 0x83, 0x9a}};

} // namespace luvar
