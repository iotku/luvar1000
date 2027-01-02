// Windows that a component describes (luvar_ui.h) and the player draws: tells the player what is in them, and the component
// what the user does there.
//
// Pages, dialogs, texts and menus belong to the main thread. What a tree looks up may wait for a server, so that has
// threads of its own, which the thread that reads gives work to directly.
#include "host.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

using namespace lv::bridge;

namespace {

std::string text(const char* s) { return s ? s : ""; }
void tell(const ViewEvent& e) {
    Writer w;
    put(w, e);
    sendEvent(Msg::View, w.data);
}
ViewEvent event(uint32_t view, uint32_t kind, uint32_t number = 0) {
    ViewEvent e;
    e.view = view;
    e.kind = kind;
    e.number = number;
    return e;
}

// ---- Open windows (main thread) ----

struct View {
    luvar::page_instance::ptr page; // one of these
    luvar::tree_instance::ptr tree;
    luvar::text_instance::ptr lines;
    bool changes = false; // as the player knows it
};
std::map<uint32_t, View> g_views;
uint32_t g_lastDialog = kWorkerKeys - 1;
int g_configuring = 0; // the chain has to stay meanwhile

std::mutex g_freshMutex;
std::set<uint32_t> g_fresh; // are described again soon

void describe(uint32_t number);
void describeSoon(uint32_t number) { // any thread
    std::lock_guard<std::mutex> lock(g_freshMutex);
    if (g_fresh.insert(number).second) postToMain([number] { describe(number); });
}
void closeView(uint32_t number);

class Host : public luvar::tree_host {
    const uint32_t number_;
    const bool tree_;

public:
    Host(uint32_t number, bool tree) : number_(number), tree_(tree) {}
    void refresh() override { if (tree_) refresh_row(""); else describeSoon(number_); }
    void close() override {
        postToMain([n = number_] {
            if (!g_views.count(n)) return;
            closeView(n);
            tell(event(n, ViewEvent::Closed));
        });
    }
    void refresh_row(const char* id) override {
        ViewEvent e = event(number_, ViewEvent::RowsChanged);
        e.id = text(id);
        postToMain([e] { if (g_views.count(e.view)) tell(e); });
    }
    void status(const char* what, bool warning) override {
        ViewEvent e = event(number_, ViewEvent::Status);
        e.title = text(what);
        e.changes = warning;
        postToMain([e] { if (g_views.count(e.view)) tell(e); });
    }
};

class Controls : public luvar::control_sink {
    ViewEvent& to_;

    static std::vector<std::string> texts(const char* const* from, size_t count) {
        std::vector<std::string> out;
        for (size_t i = 0; from && i < count; ++i) out.push_back(text(from[i]));
        return out;
    }

public:
    explicit Controls(ViewEvent& to) : to_(to) {}
    void add(const luvar::control& c) override {
        ViewControl v;
        v.kind = uint32_t(c.kind);
        v.flags = c.flags;
        v.id = text(c.id); v.label = text(c.label); v.value = text(c.value); v.help = text(c.help); v.suffix = text(c.suffix);
        v.least = c.least; v.most = c.most; v.step = c.step;
        v.options = texts(c.options, c.option_count);
        v.cells = texts(c.cells, c.option_count * c.row_count);
        if (c.checked_rows && !v.cells.empty()) v.checked.assign(c.checked_rows, c.checked_rows + c.row_count);
        to_.controls.push_back(std::move(v));
    }
};
class Lines : public luvar::text_sink {
    ViewEvent& to_;

public:
    explicit Lines(ViewEvent& to) : to_(to) {}
    void title(const char* s) override { to_.title = text(s); }
    void add(const luvar::text_line& l) override { to_.lines.push_back({l.from, text(l.text), text(l.below)}); }
};
class Rows : public luvar::row_sink {
    ViewEvent& to_;

public:
    explicit Rows(ViewEvent& to) : to_(to) {}
    void add(const luvar::row& r) override { to_.rows.push_back({r.flags, text(r.id), text(r.text), text(r.detail), text(r.picture)}); }
};
class Menu : public luvar::menu_sink {
    std::vector<ViewMenuEntry>* const top_;
    std::vector<ViewMenuEntry> open_; // submenus, from the outside

    std::vector<ViewMenuEntry>& here() { return open_.empty() ? *top_ : open_.back().entries; }

public:
    explicit Menu(ViewEvent& to) : top_(&to.menu) {}
    ~Menu() { while (!open_.empty()) end(); }
    void add(const char* id, const char* s, uint32_t flags) override { here().push_back({text(id), text(s), flags, {}}); }
    void begin(const char* s) override { open_.push_back({"", text(s), 0, {}}); }
    void end() override {
        if (open_.empty()) return;
        ViewMenuEntry done = std::move(open_.back());
        open_.pop_back();
        if (open_.size() < size_t(kDeepestMenu)) here().push_back(std::move(done)); // the player refuses more
    }
};

void describe(uint32_t number) {
    { std::lock_guard<std::mutex> lock(g_freshMutex); g_fresh.erase(number); }
    const auto at = g_views.find(number);
    if (at == g_views.end()) return;
    const View v = at->second; // it may close meanwhile
    ViewEvent e = event(number, v.page.is_valid() ? ViewEvent::Controls : ViewEvent::Lines);
    try {
        if (v.page.is_valid()) {
            Controls to(e);
            v.page->describe(to);
            e.changes = v.page->has_changes();
        } else if (v.lines.is_valid()) {
            Lines to(e);
            v.lines->describe(to);
        } else return;
    } catch (std::exception const& x) { // rather this than an empty window
        ViewControl note;
        note.kind = uint32_t(luvar::control_kind::note);
        note.flags = luvar::control_warning;
        note.label = x.what();
        if (v.page.is_valid()) e.controls = {note}; else e.lines = {{-1, x.what(), ""}};
    }
    if (const auto now = g_views.find(number); now != g_views.end()) { now->second.changes = e.changes; tell(e); }
}

// ---- What trees look up ----

struct Job {
    ViewInput input;
    luvar::tree_instance::ptr tree;
    abort_callback_impl stop;
    bool isPicture() const { return input.kind == ViewInput::Picture; }
};
std::mutex g_jobsMutex; // for all of these
std::condition_variable g_jobsCame;
std::deque<std::shared_ptr<Job>> g_jobs;       // not begun
std::vector<std::shared_ptr<Job>> g_running;
std::map<uint32_t, luvar::tree_instance::ptr> g_trees; // the same as in g_views
size_t g_workers = 0;
constexpr size_t kWorkers = 4;

ViewEvent lookUp(Job& job) {
    const ViewInput& i = job.input;
    ViewEvent e = event(i.view, i.kind == ViewInput::Rows ? ViewEvent::Rows : i.kind == ViewInput::Tracks ? ViewEvent::Tracks : ViewEvent::Picture, i.number);
    try {
        if (i.kind == ViewInput::Rows) {
            Rows to(e);
            job.tree->get_rows(i.id.c_str(), i.text.c_str(), to, job.stop);
        } else if (i.kind == ViewInput::Tracks) {
            std::vector<const char*> ids;
            for (auto& id : i.ids) ids.push_back(id.c_str());
            metadb_handle_list tracks;
            job.tree->get_tracks(ids.data(), ids.size(), tracks, job.stop);
            for (size_t n = 0; n < tracks.get_count(); ++n) {
                e.tracks.push_back(asTold(tracks[n]));
                e.tracks.back().known = tracks[n]->is_info_loaded();
            }
        } else if (const auto picture = job.tree->get_picture(i.id.c_str(), i.row, job.stop); picture.is_valid() && picture->size() < kMaxPayload / 2) {
            const auto* data = static_cast<const uint8_t*>(picture->data());
            e.picture.assign(data, data + picture->size());
        }
    } catch (std::exception const& x) {
        e = event(e.view, e.kind, e.number);
        if (!job.isPicture()) e.problem = *x.what() ? x.what() : "unknown error";
    }
    return e;
}
void work() {
    beginThread();
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lock(g_jobsMutex);
            g_jobsCame.wait(lock, [] { return !g_jobs.empty(); });
            job = g_jobs.front();
            g_jobs.pop_front();
            g_running.push_back(job);
        }
        ViewEvent e = lookUp(*job);
        {
            std::lock_guard<std::mutex> lock(g_jobsMutex);
            std::erase(g_running, job);
        }
        const bool large = e.rows.size() > 1000 || e.tracks.size() > 1000 || e.picture.size() > (1u << 20);
        if (!job->stop.is_aborting()) {
            try { tell(e); } catch (ProtocolError const& x) { // too large
                e = event(e.view, e.kind, e.number);
                e.problem = x.what();
                tell(e);
            }
        }
        e = {};
        if (large) tidyMemory();
        postToMain([tree = std::move(job->tree)] {}); // it may be the last to hold it, and components expect to end there
    }
}
void giveUp(const std::function<bool(const ViewInput&)>& which) {
    std::vector<std::shared_ptr<Job>> stopped;
    {
        std::lock_guard<std::mutex> lock(g_jobsMutex);
        for (auto& j : g_running) if (which(j->input)) stopped.push_back(j);
        for (auto at = g_jobs.begin(); at != g_jobs.end();) if (which((*at)->input)) { stopped.push_back(*at); at = g_jobs.erase(at); } else ++at;
    }
    for (auto& j : stopped) j->stop.abort(); // this may call the component
    postToMain([stopped] {});
}

void closeView(uint32_t number) {
    { std::lock_guard<std::mutex> lock(g_jobsMutex); g_trees.erase(number); }
    giveUp([&](auto& i) { return i.view == number; });
    const auto at = g_views.find(number);
    if (at == g_views.end()) return;
    const bool wasTree = at->second.tree.is_valid();
    {
        const View gone = std::move(at->second); // it ends when nothing here knows it any more
        g_views.erase(at);
    }
    if (wasTree) tidyMemory();
}

// ---- Which there are ----

std::vector<PlacedPage> placed(const ComponentWindows& w) {
    std::vector<PlacedPage> out;
    for (auto& p : w.pages) out.push_back({p->get_guid(), p->get_parent_guid(), text(p->get_name())});
    return out;
}
bool hasAdvanced(const ComponentWindows& w) {
    return std::any_of(w.advanced.begin(), w.advanced.end(), [](auto& a) { service_ptr_t<advconfig_branch> b; return !a->service_query_t(b); });
}
std::string advancedId(const std::string& path) { // has none of its own
    uint64_t a = 14695981039346656037u;
    for (const char c : path) a = (a ^ uint8_t(c)) * 1099511628211u;
    GUID id = {0x6c75, 0x7661, 0x7241, {}};
    memcpy(id.Data4, &a, sizeof a);
    return idOf(id);
}
std::vector<Described> listDescribed(const std::string& path) {
    const ComponentWindows& w = component(path).windows;
    std::vector<Described> out;
    const auto pages = placed(w);
    for (size_t i = 0; i < pages.size(); ++i) out.push_back({Described::Page, idOf(pages[i].id), pages[i].name, placeAmong(pages, i)});
    if (hasAdvanced(w)) {
        const auto place = placeOfAdvanced(w.advanced);
        out.push_back({Described::Page, advancedId(path), place.back(), place});
    }
    for (auto& t : w.trees) out.push_back({Described::Tree, idOf(t->get_guid()), text(t->get_name()), {}});
    for (auto& t : w.texts) out.push_back({Described::Text, idOf(t->get_guid()), text(t->get_name()), {}});
    return out;
}
uint32_t openDescribed(const std::string& path, const std::string& id) {
    static uint32_t last = 0;
    const uint32_t number = ++last;
    const auto& c = component(path);
    announceStart(); // some only know from then on what to show
    if (!c.windows.texts.empty() || !c.windows.trees.empty()) listenToPlayer(c.listeners);
    const Talking talking;
    View v;
    for (auto& p : c.windows.pages) if (idOf(p->get_guid()) == id) v.page = p->open(fb2k::service_new<Host>(number, false));
    if (hasAdvanced(c.windows) && advancedId(path) == id) v.page = openAdvanced(c.windows.advanced, fb2k::service_new<Host>(number, false));
    for (auto& t : c.windows.trees) if (idOf(t->get_guid()) == id) v.tree = t->open(fb2k::service_new<Host>(number, true));
    for (auto& t : c.windows.texts) if (idOf(t->get_guid()) == id) v.lines = t->open(fb2k::service_new<Host>(number, false));
    if (v.page.is_empty() && v.tree.is_empty() && v.lines.is_empty()) throw RequestError("the component has no such window");
    if (v.tree.is_valid()) { std::lock_guard<std::mutex> lock(g_jobsMutex); g_trees[number] = v.tree; }
    g_views[number] = v;
    return number;
}

// ---- What the user does ----

void handle(const ViewInput& i) {
    const auto at = g_views.find(i.view);
    if (at == g_views.end()) return; // it has just closed
    const View v = at->second;
    std::vector<const char*> ids;
    for (auto& id : i.ids) ids.push_back(id.c_str());
    const auto keep = [](Opening& opening) { opening.finish([] { saveConfig(); }); }; // what it opens may still change settings
    switch (i.kind) {
    case ViewInput::Close:
        closeView(i.view);
        saveConfig();
        return;
    case ViewInput::Menu: {
        ViewEvent e = event(i.view, ViewEvent::Menu, i.number);
        try {
            Menu to(e);
            if (v.tree.is_valid()) v.tree->get_menu(ids.data(), ids.size(), to);
            if (v.lines.is_valid()) v.lines->get_menu(to);
        } catch (std::exception const& x) { e.problem = x.what(); }
        tell(e);
        return;
    }
    case ViewInput::Command: {
        Opening opening;
        if (v.tree.is_valid()) v.tree->menu_command(i.id.c_str(), ids.data(), ids.size());
        if (v.lines.is_valid()) v.lines->menu_command(i.id.c_str());
        keep(opening);
        return;
    }
    case ViewInput::Selected:
        if (v.tree.is_valid()) v.tree->selected(ids.data(), ids.size());
        return;
    default: break;
    }
    if (v.page.is_empty()) return;
    if (i.kind == ViewInput::Apply) {
        ViewEvent e = event(i.view, ViewEvent::Applied, i.number);
        const bool dialog = i.view >= kWorkerKeys;
        Opening opening;
        try { v.page->apply(); } catch (std::exception const& x) { e.problem = *x.what() ? x.what() : "unknown error"; }
        saveConfig();
        tell(e);
        if (dialog && e.problem.empty()) closeView(i.view); else describeSoon(i.view);
        keep(opening);
        return;
    }
    Opening opening;
    try {
        if (i.kind == ViewInput::Changed) v.page->changed(i.id.c_str(), i.text.c_str());
        if (i.kind == ViewInput::Pressed) v.page->pressed(i.id.c_str());
        if (i.kind == ViewInput::Checked) v.page->checked(i.id.c_str(), i.row, i.column != 0);
        if (i.kind == ViewInput::Edited) v.page->edited(i.id.c_str(), i.row, i.column, i.text.c_str());
        if (i.kind == ViewInput::Reset) v.page->reset();
        // While somebody types, only if the player has to know of it, as what it gets is a little behind
        if (const auto now = g_views.find(i.view); now != g_views.end() && (i.kind != ViewInput::Changed || v.page->has_changes() != now->second.changes)) describeSoon(i.view);
    } catch (...) { describeSoon(i.view); keep(opening); throw; }
    keep(opening);
}
void handleSafely(const ViewInput& i) {
    try { handle(i); }
    catch (std::exception const& e) { popup_message::g_show(e.what(), "Error", popup_message::icon_error); }
}

// In the thread that reads
void takeInput(ViewInput i) {
    switch (i.kind) {
    case ViewInput::GiveUp:
        giveUp([&](auto& other) { return other.view == i.view && other.number == i.number; });
        return;
    case ViewInput::Close:
        giveUp([&](auto& other) { return other.view == i.view; }); // the main thread may be busy
        break;
    case ViewInput::Rows:
    case ViewInput::Tracks:
    case ViewInput::Picture: {
        const auto job = std::make_shared<Job>();
        std::unique_lock<std::mutex> lock(g_jobsMutex);
        const auto tree = g_trees.find(i.view);
        if (tree == g_trees.end()) return;
        job->tree = tree->second;
        job->input = std::move(i);
        // Pictures come last, as nobody can go on without the others
        const auto before = job->isPicture() ? g_jobs.end() : std::find_if(g_jobs.begin(), g_jobs.end(), [](auto& j) { return j->isPicture(); });
        g_jobs.insert(before, job);
        if (g_workers < kWorkers && g_jobs.size() + g_running.size() > g_workers) { ++g_workers; std::thread(work).detach(); }
        lock.unlock();
        g_jobsCame.notify_one();
        return;
    }
    default: break;
    }
    postToMain([i = std::move(i)] { handleSafely(i); });
}

class PlayerWindows : public luvar::player_windows {
    static void inMain(std::function<void()> what) { // now
        if (inMainThread()) what(); else main_thread_callback_manager_v2::get()->run_synchronously(fb2k::service_new<Call>(std::move(what)));
    }
    struct Call : main_thread_callback {
        std::function<void()> what;
        explicit Call(std::function<void()> w) : what(std::move(w)) {}
        void callback_run() override { what(); }
    };

public:
    void show_dialog(const char* title, std::function<luvar::page_instance::ptr(luvar::window_host::ptr)> open) override { inMain([&] { showDialog(text(title), open); }); }
    void show(const GUID& which) override {
        ViewEvent e = event(0, ViewEvent::Show);
        e.id = idOf(which);
        tell(e);
    }
};
service_factory_single_t<PlayerWindows> g_playerWindows;

class PlayerClipboard : public luvar::player_clipboard {
    void set_text(const char* what) override {
        PlayerCommand c;
        c.kind = PlayerCommand::Copy;
        c.name = text(what);
        sendCommand(c); // which is not counted
    }
};
service_factory_single_t<PlayerClipboard> g_playerClipboard;

// ---- Settings of a DSP, for which it opens a dialog ----

class PresetEditor : public dsp_preset_edit_callback_v2 {
    const uint32_t stage_;
    const dsp_preset_impl before_;

public:
    explicit PresetEditor(uint32_t stage) : stage_(stage), before_(stagePreset(stage)) {}
    void get_preset(dsp_preset& out) override { out = stagePreset(stage_); }
    void set_preset(const dsp_preset& p) override { // heard at once
        setStagePreset(stage_, p);
        chainChanged();
        sendPreset(Msg::PresetChanged, 0, stage_, p);
    }
    void dsp_dialog_done(bool ok) override { // often called as the dialog ends, where nothing may be thrown
        try { if (!ok) set_preset(before_); } catch (std::exception const& e) { fprintf(stderr, "settings of a DSP: %s\n", e.what()); }
    }
};
void configure(uint32_t id, uint32_t stage) {
    const auto entry = dsp_entry::g_get_interface(stagePreset(stage).get_owner());
    const bool described = entry.is_valid() && describesDsp(entry->get_guid());
    if (entry.is_empty() || (!described && !entry->have_config_popup())) throw RequestError("this DSP has no settings");
    if (g_configuring) throw RequestError("the settings of a DSP are already open");
    Opening opening;
    service_ptr kept;
    if (described) showDescribedDsp(entry->get_guid(), fb2k::service_new<PresetEditor>(stage));
    else kept = entry->show_config_popup(nullptr, fb2k::service_new<PresetEditor>(stage));
    ++g_configuring;
    opening.finish([id, stage, kept] {
        --g_configuring;
        saveConfig(); // what it keeps apart from the preset
        sendPreset(Msg::Preset, id, stage, stagePreset(stage));
    });
}

// ---- Visualisations that open windows themselves ----

struct Command { std::string id, name; mainmenu_commands::ptr commands; t_uint32 number; };
std::vector<Command> commandsOf(const ComponentWindows& w) {
    std::vector<Command> out;
    for (auto& c : w.commands)
        for (t_uint32 i = 0, n = c->get_command_count(); i < n; ++i) {
            pfc::string8 name;
            t_uint32 flags = 0;
            if (c->get_display(i, name, flags) && !(flags & (mainmenu_commands::flag_defaulthidden | mainmenu_commands::flag_disabled))) out.push_back({idOf(c->get_command(i)), name.c_str(), c, i});
        }
    return out;
}

} // namespace

uint32_t lastDialog() { return g_lastDialog; }
bool dialogsSince(uint32_t number) { const auto last = g_views.rbegin(); return last != g_views.rend() && last->first >= kWorkerKeys && last->first > number; }
bool windowsOpen() { return g_configuring > 0; }
bool userIsHere() { return someoneTalks() || !g_views.empty(); }

uint32_t showDialog(const std::string& title, const std::function<luvar::page_instance::ptr(luvar::window_host::ptr)>& open) {
    const uint32_t number = ++g_lastDialog;
    View v;
    v.page = open(fb2k::service_new<Host>(number, false));
    if (v.page.is_empty()) return number;
    g_views[number] = v;
    ViewEvent e = event(number, ViewEvent::Dialog);
    e.title = title;
    tell(e);
    describe(number);
    return number;
}

std::vector<std::string> placeOfPage(const GUID& page) {
    std::vector<std::string> place;
    eachComponent([&](const std::string&, const Component& c) {
        const auto pages = placed(c.windows);
        for (size_t i = 0; i < pages.size(); ++i) if (pages[i].id == page) place = placeAmong(pages, i);
        if (!place.empty() || !hasAdvanced(c.windows)) return;
        for (auto& a : c.windows.advanced) if (a->get_guid() == page) place = placeOfAdvanced(c.windows.advanced);
    });
    if (!place.empty()) return place;
    place = placeAmong({{pfc::guid_null, page, ""}}, 0); // one of the player's own
    place.pop_back();
    if (page != preferences_page::guid_tools && place == std::vector<std::string>{"Tools"}) place.clear(); // that is where unknown ones go
    return place;
}

void collectWindows(ComponentWindows& to, foobar2000_client* client) {
    collect(client, to.pages);
    collectDescribed(to, client);
    collect(client, to.trees);
    collect(client, to.texts);
    collect(client, to.advanced);
    collect(client, to.commands);
    std::vector<GUID> groups{mainmenu_groups::view_visualisations}; // and those in it
    std::vector<mainmenu_group::ptr> own;
    collect(client, own);
    for (auto& g : own) if (g->get_parent() == groups[0]) groups.push_back(g->get_guid());
    std::erase_if(to.commands, [&](auto& m) { return std::find(groups.begin(), groups.end(), m->get_parent()) == groups.end(); });
}

bool takeAtOnce(Request& q) {
    if (q.type == Msg::SetLibrary) { takeLibrary(std::move(q.payload)); return true; }
    if (q.type != Msg::ViewInput) return false;
    try {
        Reader r(q.payload);
        ViewInput input;
        get(r, input);
        r.end();
        takeInput(std::move(input));
    } catch (ProtocolError const& e) { fprintf(stderr, "bad input for a window: %s\n", e.what()); }
    return true;
}
void handleOnPlatform(const Request& q) {
    Reader r(q.payload);
    Writer w;
    switch (q.type) {
    case Msg::Configure: {
        const uint32_t stage = r.u32();
        r.end();
        configure(q.id, stage);
        return;
    }
    case Msg::ListDescribed: {
        const auto all = listDescribed(r.str());
        r.end();
        w.u32(uint32_t(all.size()));
        for (auto& d : all) put(w, d);
        send(Msg::DescribedList, q.id, w.data);
        return;
    }
    case Msg::OpenDescribed: {
        const std::string path = r.str(), id = r.str();
        r.end();
        const uint32_t number = openDescribed(path, id);
        w.u32(number);
        send(Msg::ViewOpened, q.id, w.data);
        describe(number);
        return;
    }
    case Msg::SetColours: {
        Colours colours;
        get(r, colours);
        r.end();
        useColours(colours);
        return; // no reply
    }
    case Msg::SetScreen: return; // where windows of Wine open. No reply
    case Msg::ListSettings: // those are described, see ListDescribed
        componentIn(r);
        r.end();
        w.u32(0);
        send(Msg::SettingsList, q.id, w.data);
        return;
    case Msg::ListViewers: {
        const std::string path = r.str();
        r.end();
        component(path);
        w.u32(0);
        w.str(folderOf(path));
        send(Msg::ViewerList, q.id, w.data);
        return;
    }
    case Msg::ListVisuals: {
        const auto& windows = componentIn(r).windows;
        r.end();
        if (!windows.commands.empty()) announceStart(); // some only find out then which there are
        const auto all = commandsOf(windows);
        w.u32(uint32_t(all.size()));
        for (auto& c : all) { w.str(c.id); w.str(c.name); w.u32(0); }
        send(Msg::VisualList, q.id, w.data);
        return;
    }
    case Msg::OpenVisual: {
        const auto& c = componentIn(r);
        const std::string id = r.str();
        r.end();
        Opening opening;
        announceStart();
        listenToPlayer(c.listeners);
        const auto all = commandsOf(c.windows);
        const auto one = std::find_if(all.begin(), all.end(), [&](auto& e) { return e.id == id; });
        if (one == all.end()) throw RequestError("the component has no such visualisation");
        one->commands->execute(one->number, nullptr);
        opening.finish([id = q.id] {
            saveConfig();
            send(Msg::Ok, id);
        });
        return;
    }
    default: throw RequestError("components for Linux have no such window"); // all others are about windows of Wine
    }
}
