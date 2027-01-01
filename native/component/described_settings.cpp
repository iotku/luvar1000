// Pages and dialogs from a description beside the component, see description.h. They show settings that the component has anyway, so
// its source needs nothing for them.
//
// The SDK keeps settings in two ways. Older ones are all in one stream, get_config() and set_config(). Today's are in the configStore,
// and the component keeps a copy, which is only right if the component itself writes: set_config() has it do that, too. What is asked
// of the configStore for the first time comes with the default, so that is known without anybody writing it down a second time.
#include "host.h"

#include <SDK/cfg_var.h>
#include <SDK/configStore.h>
#include <SDK/filesystem_helper.h>
#include <SDK/initquit.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

#include "description.h"

using namespace description;

namespace {

GUID guidOf(const Id& id) { GUID g; static_assert(sizeof g == sizeof id); memcpy(&g, id.data(), sizeof g); return g; }

// ---- Settings of a component ----

struct Kept { char type = 0; lv::bridge::Bytes bytes; }; // the types of host_config.cpp; 0: in the stream of older ones
std::mutex g_defaultsMutex;
std::map<std::string, Kept>& defaults() { static std::map<std::string, Kept> all; return all; }
thread_local const char* g_wanted = nullptr;

using Older = std::map<Id, lv::bridge::Bytes>;
Older olderOf(foobar2000_client* client) {
    Older out;
    stream_writer_buffer_simple all;
    client->get_config(&all, fb2k::noAbort);
    const uint8_t* const p = all.m_buffer.get_ptr();
    for (size_t at = 0, end = all.m_buffer.get_size(); end - at >= 20;) {
        Id id;
        uint32_t size;
        memcpy(id.data(), p + at, 16);
        memcpy(&size, p + at + 16, 4);
        at += 20;
        if (size > end - at) break;
        out[id].assign(p + at, p + at + size);
        at += size;
    }
    return out;
}
void give(foobar2000_client* client, const Id& id, const void* data, size_t size) {
    lv::bridge::Bytes all(id.begin(), id.end());
    const auto length = uint32_t(size);
    for (const auto& [from, n] : {std::pair<const void*, size_t>(&length, 4), {data, size}}) all.insert(all.end(), static_cast<const uint8_t*>(from), static_cast<const uint8_t*>(from) + n);
    stream_reader_memblock_ref in(all.data(), all.size());
    client->set_config(&in, fb2k::noAbort);
}
pfc::string8 nameOf(const Id& id) { return cfg_var_modern::cfg_var_common::formatVarName(guidOf(id)); }

// How a setting is kept, and what it is by default. Null if the component has no such setting
std::optional<Kept> find(foobar2000_client* client, const Id& id, const Older& before) {
    if (const auto at = before.find(id); at != before.end()) return Kept{0, at->second};
    const pfc::string8 name = nameOf(id);
    const auto known = [&]() -> std::optional<Kept> {
        std::lock_guard<std::mutex> lock(g_defaultsMutex);
        const auto at = defaults().find(name.c_str());
        return at == defaults().end() ? std::nullopt : std::optional(at->second);
    };
    if (const auto k = known()) return k;
    // It looks up what it has before it takes something else. hear() stops it there
    const uint8_t nothing[4] = {};
    g_wanted = name;
    try { give(client, id, nothing, sizeof nothing); } catch (std::exception const&) {}
    g_wanted = nullptr;
    return known();
}

template <class T> T as(const lv::bridge::Bytes& b) { T v{}; if (b.size() >= sizeof v) memcpy(&v, b.data(), sizeof v); return v; }
template <class T> lv::bridge::Bytes bytesOf(T v) { lv::bridge::Bytes b(sizeof v); memcpy(b.data(), &v, sizeof v); return b; }
template <class T> T whole(double v) { // the nearest that there is
    v = std::round(v);
    if (!(v > double(std::numeric_limits<T>::min()))) return std::numeric_limits<T>::min();
    return v >= double(std::numeric_limits<T>::max()) ? std::numeric_limits<T>::max() : T(v);
}
std::string shortest(float v) { char text[64]; return std::string(text, std::to_chars(text, text + sizeof text, v).ptr); }
double number(const std::string& s) { double v = 0; std::from_chars(s.data(), s.data() + s.size(), v); return std::isfinite(v) ? v : 0; }

// Values are texts here, as the player gives them: "1" or "0" for what is on or off
std::string decode(Type t, const lv::bridge::Bytes& b) {
    switch (t) {
    case Type::Bool: return as<uint8_t>(b) ? "1" : "0";
    case Type::Uint8: return std::to_string(as<uint8_t>(b));
    case Type::Int32: return std::to_string(as<int32_t>(b));
    case Type::Int64: return std::to_string(as<int64_t>(b));
    case Type::Float: return shortest(as<float>(b));
    case Type::Double: return print(as<double>(b));
    default: return std::string(b.begin(), b.end());
    }
}
lv::bridge::Bytes encode(Type t, const std::string& s) {
    switch (t) {
    case Type::Bool: return {uint8_t(number(s) != 0)};
    case Type::Uint8: return {whole<uint8_t>(number(s))};
    case Type::Int32: return bytesOf(whole<int32_t>(number(s)));
    case Type::Int64: return bytesOf(whole<int64_t>(number(s)));
    case Type::Float: return bytesOf(float(number(s)));
    case Type::Double: return bytesOf(number(s));
    default: return lv::bridge::Bytes(s.begin(), s.end());
    }
}

class Values { // of a window
public:
    virtual ~Values() = default;
    virtual std::string get(const Element& e) = 0;
    virtual std::string standard(const Element& e) = 0;
    virtual void set(const Element& e, const std::string& v) = 0;
};
struct Setting { Kept standard; Type type = Type::Unknown; };

class Settings : public Values {
    foobar2000_client* const client_;
    const std::map<Id, Setting> all_;

public:
    Settings(foobar2000_client* client, std::map<Id, Setting> all) : client_(client), all_(std::move(all)) {}
    std::string standard(const Element& e) override { const Setting& s = all_.at(e.setting); return decode(s.type, s.standard.bytes); }
    std::string get(const Element& e) override {
        const Setting& s = all_.at(e.setting);
        const auto& d = s.standard.bytes;
        const pfc::string8 name = nameOf(e.setting);
        const auto store = fb2k::configStore::get();
        switch (s.standard.type) {
        case 'i': return decode(s.type, bytesOf(store->getConfigInt(name, as<int64_t>(d))));
        case 'f': return decode(s.type, bytesOf(store->getConfigFloat(name, as<double>(d))));
        case 's': return store->getConfigString(name, std::string(d.begin(), d.end()).c_str())->c_str();
        default: {
            const Older now = olderOf(client_);
            const auto at = now.find(e.setting);
            return at == now.end() ? standard(e) : decode(s.type, at->second);
        }
        }
    }
    void set(const Element& e, const std::string& v) override {
        const Setting& s = all_.at(e.setting);
        lv::bridge::Bytes b = encode(s.type, v);
        if (s.standard.type == 'i' && as<int64_t>(b) == int32_t(as<int64_t>(b))) b.resize(4); // or a switch would not take it
        give(client_, e.setting, b.data(), b.size());
        if (get(e) != decode(s.type, encode(s.type, v))) throw exception_io_data(pfc::format("the component did not take ", e.label.empty() ? "a value" : e.label.c_str()));
    }
};

class Preset : public Values {
    const dsp_preset_edit_callback_v2::ptr to_;
    const dsp_preset_impl standard_;

    static std::string read(const dsp_preset& p, const Element& e) {
        const auto* d = static_cast<const uint8_t*>(p.get_data());
        const size_t size = sizeOf(e.type);
        return e.at + size > p.get_data_size() ? "0" : decode(e.type, lv::bridge::Bytes(d + e.at, d + e.at + size));
    }

public:
    Preset(dsp_preset_edit_callback_v2::ptr to, const dsp_preset& standard) : to_(to), standard_(standard) {}
    std::string standard(const Element& e) override { return read(standard_, e); }
    std::string get(const Element& e) override { dsp_preset_impl p; to_->get_preset(p); return read(p, e); }
    void set(const Element& e, const std::string& v) override {
        dsp_preset_impl p;
        to_->get_preset(p);
        const auto* d = static_cast<const uint8_t*>(p.get_data());
        lv::bridge::Bytes all(d, d + p.get_data_size());
        const auto b = encode(e.type, v);
        if (e.at + b.size() > all.size()) { // one that is kept in another way than today's
            d = static_cast<const uint8_t*>(standard_.get_data());
            all.assign(d, d + standard_.get_data_size());
        }
        if (e.at + b.size() > all.size()) return;
        std::copy(b.begin(), b.end(), all.begin() + ptrdiff_t(e.at));
        p.set_data(all.data(), all.size());
        to_->set_preset(p);
    }
};

// ---- What buttons do ----

struct Code {
    std::map<std::string, luvar::window_code::ptr> of; // by the id of the button or the choice. "": after Apply
    luvar::window_texts::ptr texts; // null if there is only one language
    std::string tr(const std::string& english) const {
        if (texts.is_empty() || english.empty()) return english;
        try { pfc::string8 out; texts->translate(english.c_str(), out); return out.c_str(); }
        catch (std::exception const& e) { fprintf(stderr, "translation: %s\n", e.what()); return english; }
    }
};
using Choices = std::vector<luvar::choice>;
class Instance;
struct Link { Instance* to; }; // null once the window is closed. Main thread only
using LinkPtr = std::shared_ptr<Link>;

// A function of the component while it runs. It keeps nothing of the window, which can close meanwhile
class Run : public luvar::button_run, public std::enable_shared_from_this<Run> {
    const LinkPtr window_;
    const size_t button_; // or the choice that is filled
    const std::set<std::string> lists_;
    std::mutex mutex_;
    std::map<std::string, std::string> values_;
    abort_callback_impl abort_;

    static inline std::mutex g_mutex;
    static inline std::condition_variable g_ended;
    static inline std::set<Run*> g_all;

    void tell(std::function<void(Instance&)> f) { fb2k::inMainThread([w = window_, f = std::move(f)] { if (w->to) f(*w->to); }); }
    void work(const luvar::window_code::ptr& code);

public:
    Run(LinkPtr window, size_t button, std::map<std::string, std::string> values, std::set<std::string> lists) : window_(std::move(window)), button_(button), lists_(std::move(lists)), values_(std::move(values)) {}
    void start(luvar::window_code::ptr code) {
        { std::lock_guard<std::mutex> lock(g_mutex); g_all.insert(this); }
        try {
            std::thread([self = shared_from_this(), code] {
                self->work(code);
                std::lock_guard<std::mutex> lock(g_mutex);
                g_all.erase(self.get());
                g_ended.notify_all();
            }).detach();
        } catch (...) { std::lock_guard<std::mutex> lock(g_mutex); g_all.erase(this); throw; }
    }
    static void endAll() {
        std::unique_lock<std::mutex> lock(g_mutex);
        for (auto* r : g_all) r->abort_.abort();
        g_ended.wait_for(lock, std::chrono::milliseconds(800), [] { return g_all.empty(); });
    }
    void stop() { abort_.abort(); }

    void say(const char* text) override;
    void get(const char* id, pfc::string_base& out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = values_.find(id);
        if (at == values_.end()) throw std::runtime_error(std::string("this window has no value with the id ") + id);
        out = at->second.c_str();
    }
    void set(const char* id, const char* value) override;
    abort_callback& abort() override { return abort_; }
    void reload(const char* id) override;
};
class EndOfRuns : public initquit { void on_quit() override { Run::endAll(); } };
initquit_factory_t<EndOfRuns> g_endOfRuns;

// Yes or no, before a button does something
class Question : public luvar::page_instance {
    const std::string text_;
    std::function<void(bool)> then_;

public:
    Question(std::string text, std::function<void(bool)> then) : text_(std::move(text)), then_(std::move(then)) {}
    ~Question() { if (then_) then_(false); }
    void describe(luvar::control_sink& to) override { luvar::control c; c.id = "question"; c.label = text_.c_str(); to.add(c); }
    void changed(const char*, const char*) override {}
    void pressed(const char*) override {}
    bool has_changes() override { return true; }
    void apply() override { if (const auto then = std::exchange(then_, nullptr)) then(true); }
    void reset() override {}
};

// ---- A window ----

class Instance : public luvar::page_instance {
    const std::shared_ptr<const Window> what_;
    const luvar::window_host::ptr host_;
    const std::unique_ptr<Values> values_;
    const std::function<void(bool)> done_; // of a dialog: what it changes is heard at once
    const Code code_;
    const LinkPtr link_ = std::make_shared<Link>(Link{this});
    struct Said { std::string text; bool warning = false; };
    std::map<size_t, Said> said_;                   // beside buttons, by the first element of their row
    std::map<size_t, std::shared_ptr<Run>> busy_;   // buttons, and what runs. Null: it still asks
    struct List { Choices all; std::shared_ptr<Run> run; bool spoke = false; };
    std::map<size_t, List> lists_; // choices that the component fills. What was there stays until the new ones have come
    bool ok_ = false, depends_ = false;
    std::vector<std::string> now_, saved_;

    std::string idOf(size_t i) const { const auto& id = what_->elements[i].id; return id.empty() ? "#" + std::to_string(i) : id; }
    size_t find(const std::string& id) const { size_t i = 0; while (i < now_.size() && idOf(i) != id) ++i; return i; }
    static std::string text(const Value& v) {
        if (auto* b = std::get_if<bool>(&v)) return *b ? "1" : "0";
        if (auto* n = std::get_if<double>(&v)) return print(*n);
        return std::get<std::string>(v);
    }
    static std::string option(const Element& e, size_t i) { return i < e.values.size() ? text(e.values[i]) : std::to_string(i); } // what it stands for
    bool holds(const Expression& e) const {
        return isTrue(evaluate(e, [this](const std::string& id) -> Value {
            const size_t i = find(id);
            if (i >= now_.size()) return false;
            const Kind k = what_->elements[i].kind;
            if (k == Kind::Toggle) return now_[i] == "1";
            if (k == Kind::Number) return number(now_[i]);
            if (k != Kind::Choice) return now_[i];
            if (what_->elements[i].listed) return what_->elements[i].type == Type::Text ? Value(now_[i]) : Value(number(now_[i]));
            const auto& values = what_->elements[i].values;
            return !values.empty() && std::holds_alternative<std::string>(values[0]) ? Value(now_[i]) : Value(number(now_[i]));
        }));
    }
    void load() {
        for (size_t i = 0; i < now_.size(); ++i) if (what_->elements[i].stored) saved_[i] = values_->get(what_->elements[i]);
        now_ = saved_;
    }
    size_t rowOf(size_t i) const { while (i && what_->elements[i].sameRow) --i; return i; }
    void take(size_t i, const std::string& value) {
        now_[i] = value;
        if (done_) values_->set(what_->elements[i], now_[i]);
    }
    void start(size_t i) {
        said_.erase(rowOf(i));
        try {
            if (what_->elements[i].saves) { apply(); saveConfig(); }
            const auto run = makeRun(i);
            busy_[i] = run;
            run->start(code_.of.at(what_->elements[i].id));
        } catch (std::exception const& e) { ended(i, e.what(), true); }
        host_->refresh();
    }
    std::shared_ptr<Run> makeRun(size_t i) {
        std::map<std::string, std::string> values;
        for (size_t k = 0; k < now_.size(); ++k) if (what_->elements[k].stored) values[idOf(k)] = now_[k];
        std::set<std::string> lists;
        for (auto& e : what_->elements) if (e.listed) lists.insert(e.id);
        return std::make_shared<Run>(link_, i, std::move(values), std::move(lists));
    }
    void fill(size_t i) {
        List& l = lists_[i];
        if (l.run) l.run->stop();
        l.run = makeRun(i);
        try { l.run->start(code_.of.at(what_->elements[i].id)); } catch (std::exception const& e) { filled(i, l.run.get(), {}, e.what()); }
    }
    void fillAll() { for (size_t i = 0; i < now_.size(); ++i) if (what_->elements[i].listed) fill(i); }

public:
    void saidBy(size_t i, const Run* run, std::string text) {
        if (const auto l = lists_.find(i); l != lists_.end()) { if (l->second.run.get() != run) return; l->second.spoke = true; }
        say(i, std::move(text));
    }
    void filled(size_t i, const Run* run, Choices all, std::string problem) {
        List& l = lists_[i];
        if (l.run.get() != run) return; // there is a newer one
        l.run = nullptr;
        if (std::exchange(l.spoke, !problem.empty())) said_.erase(rowOf(i));
        if (!problem.empty()) return say(i, std::move(problem), true);
        if (what_->elements[i].type != Type::Text) for (auto& c : all) c.value = print(number(c.value)); // as settings are written here
        l.all = std::move(all);
        host_->refresh();
    }
    void reload(const std::string& id) { if (const size_t i = find(id); i < now_.size() && what_->elements[i].listed) fill(i); }
    void say(size_t i, std::string text, bool warning = false) { said_[rowOf(i)] = {std::move(text), warning}; host_->refresh(); }
    void ended(size_t i, std::string text, bool failed) { busy_.erase(i); say(i, std::move(text), failed); }
    void set(const std::string& id, const std::string& value) {
        const size_t i = find(id);
        if (i >= now_.size() || !what_->elements[i].stored) return;
        const Element& e = what_->elements[i];
        if (e.kind == Kind::Number) {
            double v = number(value);
            if (e.to > e.from) v = std::clamp(v, e.from, e.to);
            take(i, print(v));
        } else take(i, value);
        host_->refresh();
    }
    Instance(std::shared_ptr<const Window> what, luvar::window_host::ptr host, std::unique_ptr<Values> values, Code code, std::function<void(bool)> done = {})
        : what_(std::move(what)), host_(host), values_(std::move(values)), done_(std::move(done)), code_(std::move(code)), now_(what_->elements.size()), saved_(what_->elements.size()) {
        for (auto& e : what_->elements) depends_ |= e.enabled.kind != Expression::Constant || e.visible.kind != Expression::Constant;
        load();
        fillAll();
    }
    ~Instance() {
        link_->to = nullptr;
        for (auto& [i, run] : busy_) if (run) run->stop();
        for (auto& [i, l] : lists_) if (l.run) l.run->stop();
        if (done_) done_(ok_);
    }

    void describe(luvar::control_sink& to) override {
        static const std::map<Kind, luvar::control_kind> kKinds{
            {Kind::Group, luvar::control_kind::group}, {Kind::Note, luvar::control_kind::note}, {Kind::Link, luvar::control_kind::note}, {Kind::Text, luvar::control_kind::text}, {Kind::Lines, luvar::control_kind::lines},
            {Kind::Password, luvar::control_kind::password}, {Kind::Folder, luvar::control_kind::folder}, {Kind::Number, luvar::control_kind::number}, {Kind::Toggle, luvar::control_kind::toggle}, {Kind::Choice, luvar::control_kind::choice}, {Kind::Button, luvar::control_kind::button}};
        bool groupOff = false, groupHidden = false, buttons = false;
        const auto endRow = [&](size_t next) { // what buttons said is at its end
            if (!std::exchange(buttons, false)) return;
            const size_t row = rowOf(next - 1);
            const auto at = said_.find(row);
            const std::string id = "#said" + std::to_string(row);
            luvar::control c;
            c.kind = luvar::control_kind::status;
            c.id = id.c_str();
            c.flags = luvar::control_same_row;
            if (at != said_.end()) { c.label = at->second.text.c_str(); if (at->second.warning) c.flags |= luvar::control_warning; }
            to.add(c);
        };
        for (size_t i = 0; i < now_.size(); ++i) {
            const Element& e = what_->elements[i];
            if (!e.sameRow) endRow(i);
            const bool on = holds(e.enabled), seen = holds(e.visible);
            if (e.kind == Kind::Group) { groupOff = !on; groupHidden = !seen; }
            if (!seen || groupHidden) continue;
            const std::string id = idOf(i);
            std::string value = now_[i];
            buttons |= e.kind == Kind::Button || e.listed;
            std::vector<std::string> names;
            std::vector<const char*> options;
            const std::string label = code_.tr(e.label), help = code_.tr(e.help), suffix = code_.tr(e.suffix);
            luvar::control c;
            c.kind = kKinds.at(e.kind);
            c.flags = (on && !groupOff && !busy_.count(i) ? 0u : uint32_t(luvar::control_off)) | (e.sameRow ? uint32_t(luvar::control_same_row) : 0u) | (e.warning ? uint32_t(luvar::control_warning) : 0u);
            if (e.kind == Kind::Link) { c.flags |= luvar::control_link; value = e.url; }
            if (e.kind == Kind::Choice) {
                value = "-1"; // it is none of these
                if (e.listed) {
                    const Choices& all = lists_[i].all;
                    if (all.empty()) c.flags |= luvar::control_off;
                    for (size_t k = 0; k < all.size(); ++k) { names.push_back(all[k].label); if (value == "-1" && all[k].value == now_[i]) value = std::to_string(k); }
                    if (value == "-1" && !now_[i].empty()) { value = std::to_string(names.size()); names.push_back(now_[i]); } // such as a device that is not connected
                } else {
                    for (auto& o : e.options) names.push_back(code_.tr(o));
                    for (size_t k = 0; k < e.options.size(); ++k) if (option(e, k) == now_[i]) { value = std::to_string(k); break; }
                }
                for (auto& n : names) options.push_back(n.c_str());
            }
            c.id = id.c_str(); c.label = label.c_str(); c.help = help.c_str(); c.suffix = suffix.c_str(); c.value = value.c_str();
            c.least = e.from; c.most = e.to; c.step = e.step;
            c.options = options.data(); c.option_count = options.size();
            to.add(c);
        }
        endRow(now_.size());
    }
    void changed(const char* id, const char* value) override {
        const size_t i = find(id);
        if (i >= now_.size() || !what_->elements[i].stored) return;
        const Element& e = what_->elements[i];
        if (e.kind == Kind::Number) take(i, print(number(value))); // it may have zeros at its end
        else if (e.kind != Kind::Choice) take(i, value);
        else if (e.listed) {
            const Choices& all = lists_[i].all;
            if (const double at = number(value); at >= 0 && at < double(all.size())) take(i, std::string(all[size_t(at)].value));
        }
        else if (const double at = number(value); at >= 0 && at < double(e.options.size())) take(i, option(e, size_t(at)));
        if (depends_) host_->refresh();
    }
    void pressed(const char* id) override {
        const size_t i = find(id);
        if (i >= now_.size() || what_->elements[i].kind != Kind::Button || busy_.count(i)) return;
        const std::string question = code_.tr(what_->elements[i].question);
        if (question.empty()) return start(i);
        busy_[i] = nullptr;
        showDialog(code_.tr(what_->name), [&](luvar::window_host::ptr) {
            return fb2k::service_new<Question>(question, [link = link_, i](bool yes) {
                if (!link->to) return;
                link->to->busy_.erase(i);
                if (yes) link->to->start(i); else link->to->host_->refresh();
            });
        });
    }
    bool has_changes() override { return now_ != saved_; }
    void apply() override {
        ok_ = true;
        if (done_) return;
        const bool different = has_changes();
        for (size_t i = 0; i < now_.size(); ++i) if (what_->elements[i].stored && now_[i] != saved_[i]) { values_->set(what_->elements[i], now_[i]); saved_[i] = now_[i]; }
        load(); // as it is kept
        if (const auto at = code_.of.find(""); at != code_.of.end()) { pfc::string8 none; at->second->run(nullptr, none); }
        if (different) fillAll();
    }
    void reset() override {
        for (size_t i = 0; i < now_.size(); ++i) {
            const Element& e = what_->elements[i];
            if (!e.stored) continue;
            now_[i] = values_->standard(e);
            if (done_) values_->set(e, now_[i]);
        }
        host_->refresh();
    }
};

void Run::say(const char* text) { tell([self = shared_from_this(), s = std::string(text)](Instance& w) { w.saidBy(self->button_, self.get(), s); }); }
void Run::reload(const char* id) {
    if (!lists_.count(id)) throw std::runtime_error(std::string("this window has no luvar::choices with the id ") + id);
    tell([id = std::string(id)](Instance& w) { w.reload(id); });
}
void Run::set(const char* id, const char* value) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = values_.find(id);
        if (at == values_.end()) throw std::runtime_error(std::string("this window has no value with the id ") + id);
        at->second = value;
    }
    tell([id = std::string(id), v = std::string(value)](Instance& w) { w.set(id, v); });
}
void Run::work(const luvar::window_code::ptr& code) {
    std::string result;
    bool failed = true;
    struct Sink : luvar::choice_sink {
        Choices all;
        void add(const char* label, const char* value) override { all.push_back({label, value}); }
    } sink;
    luvar::window_list::ptr list;
    const bool fills = list &= code;
    try {
        pfc::string8 out;
        if (fills) list->fill(*this, sink); else code->run(this, out);
        result = out.c_str();
        failed = false;
    } catch (std::exception const& e) { result = *e.what() ? e.what() : "unknown error"; }
    catch (...) { result = "unknown error"; }
    if (fills) return tell([self = shared_from_this(), all = std::move(sink.all), result](Instance& w) { w.filled(self->button_, self.get(), all, result); });
    tell([i = button_, result, failed](Instance& w) { w.ended(i, result, failed); });
}

class Page : public luvar::page {
    const std::shared_ptr<const Window> what_;
    foobar2000_client* const client_;
    const std::map<Id, Setting> settings_;
    const Code code_;
    std::string name_; // as it was given last
    GUID parent_;

public:
    Page(std::shared_ptr<const Window> what, foobar2000_client* client, std::map<Id, Setting> settings, Code code) : what_(std::move(what)), client_(client), settings_(std::move(settings)), code_(std::move(code)) {
        static const std::map<std::string, GUID> kPlaces{{"tools", preferences_page::guid_tools}, {"input", preferences_page::guid_input}, {"output", preferences_page::guid_output}, {"display", preferences_page::guid_display},
            {"playback", preferences_page::guid_playback}, {"dsp", preferences_page::guid_dsp}, {"library", preferences_page::guid_media_library}, {"tagging", preferences_page::guid_tagging},
            {"visualisations", preferences_page::guid_visualisations}, {"root", preferences_page::guid_root}};
        if (const auto at = kPlaces.find(what_->parent); at != kPlaces.end()) parent_ = at->second;
        else for (size_t i = 0; i < 16; ++i) std::from_chars(what_->parent.data() + i * 2, what_->parent.data() + i * 2 + 2, reinterpret_cast<uint8_t*>(&parent_)[i], 16);
    }
    const char* get_name() override { name_ = code_.tr(what_->name); return name_.c_str(); }
    GUID get_guid() override { return guidOf(what_->guid); }
    GUID get_parent_guid() override { return parent_; }
    luvar::page_instance::ptr open(luvar::window_host::ptr host) override { return fb2k::service_new<Instance>(what_, host, std::make_unique<Settings>(client_, settings_), code_); }
};

// What is wrong with a description, for who writes it
class Problems : public luvar::page {
    struct Open : luvar::page_instance {
        const std::vector<std::string> all;
        explicit Open(std::vector<std::string> a) : all(std::move(a)) {}
        void describe(luvar::control_sink& to) override {
            for (size_t i = 0; i < all.size(); ++i) {
                const std::string id = "problem" + std::to_string(i);
                luvar::control c;
                c.id = id.c_str();
                c.label = all[i].c_str();
                c.flags = luvar::control_warning;
                to.add(c);
            }
        }
        void changed(const char*, const char*) override {}
        void pressed(const char*) override {}
        bool has_changes() override { return false; }
        void apply() override {}
        void reset() override {}
    };
    const std::string name_;
    const std::vector<std::string> all_;
    GUID id_ = {0x6c75, 0x7661, 0x7250, {}};

public:
    Problems(const std::string& file, std::vector<std::string> all) : name_("Problems in " + file), all_(std::move(all)) {
        uint64_t a = 14695981039346656037u;
        for (const char c : name_) a = (a ^ uint8_t(c)) * 1099511628211u;
        memcpy(id_.Data4, &a, sizeof a);
    }
    const char* get_name() override { return name_.c_str(); }
    GUID get_guid() override { return id_; }
    GUID get_parent_guid() override { return preferences_page::guid_tools; }
    luvar::page_instance::ptr open(luvar::window_host::ptr) override { return fb2k::service_new<Open>(all_); }
};

// ---- Reading ----

struct Description { std::string file; File read; std::optional<Older> before; };
std::map<foobar2000_client*, Description> g_descriptions; // of those whose windows were not collected yet
struct Before { bool operator()(const GUID& a, const GUID& b) const { return memcmp(&a, &b, sizeof a) < 0; } };
struct Dialog { std::shared_ptr<const Window> what; Code code; };
std::map<GUID, Dialog, Before> g_dialogs;

// The type of a setting, or what is wrong
std::string typeOf(const Element& e, const Kept& k, Type& to) {
    const bool text = e.kind == Kind::Text || e.kind == Kind::Lines || e.kind == Kind::Password || e.kind == Kind::Folder;
    const bool textValues = e.kind == Kind::Choice && !e.values.empty() && std::holds_alternative<std::string>(e.values[0]);
    if (e.listed && (k.type == 's' || (!k.type && e.type == Type::Unknown))) { to = Type::Text; return ""; }
    switch (k.type) {
    case 'i': if (text || textValues) return "this setting is a number or a switch, and no text"; to = Type::Int64; return "";
    case 'f': if (text || textValues) return "this setting is a number, and no text"; to = Type::Double; return "";
    case 's': if (!text && !textValues) return "this setting is a text"; to = Type::Text; return "";
    case 'b': return "this setting is a block of data, which has to be shown by the component itself";
    default: break;
    }
    if (text || textValues) { to = Type::Text; return ""; } // older ones do not say what they are
    const size_t size = k.bytes.size();
    to = e.type != Type::Unknown ? e.type : size == 1 ? Type::Bool : size == 4 ? Type::Int32 : size == 8 ? Type::Int64 : Type::Unknown;
    if (sizeOf(to) == size) return "";
    return e.type == Type::Unknown ? "this setting is a text, or something else that this element cannot show" : "this setting has " + std::to_string(size) + " bytes, and its type has " + std::to_string(sizeOf(to));
}

} // namespace

// Of host_config.cpp, when somebody asks for a setting
void heardDefault(char type, const char* name, const void* data, size_t size) {
    if (strncmp(name, "cfg_var.", 8)) return;
    {
        std::lock_guard<std::mutex> lock(g_defaultsMutex);
        const auto* d = static_cast<const uint8_t*>(data);
        defaults().try_emplace(name, Kept{type, lv::bridge::Bytes(d, d + size)});
    }
    if (g_wanted && !strcmp(g_wanted, name)) throw exception_io_data(); // the SDK passes over this one
}

void readDescription(const std::string& path, foobar2000_client* client) {
    const size_t dot = path.rfind('.');
    const std::string file = path.substr(0, dot) + ".qml";
    std::ifstream in(file, std::ios::binary);
    if (!in) return;
    std::ostringstream all;
    all << in.rdbuf();
    Description d{file.substr(file.rfind('/') + 1), description::read(all.str()), {}};
    try { d.before = olderOf(client); } catch (std::exception const& e) { fprintf(stderr, "settings of a component: %s\n", e.what()); }
    g_descriptions[client] = std::move(d);
}

void collectDescribed(ComponentWindows& to, foobar2000_client* client) {
    const auto found = g_descriptions.extract(client);
    if (!found) return;
    Description& d = found.mapped();
    auto& problems = d.read.problems;
    std::vector<dsp_entry::ptr> dsps;
    collect(client, dsps);
    std::vector<luvar::window_code::ptr> all;
    collect(client, all);
    std::vector<luvar::window_texts::ptr> texts;
    collect(client, texts);
    if (texts.size() > 1) problems.push_back({0, "there is more than one luvar::translation"});
    const bool complete = problems.empty(); // or some windows and buttons may be missing
    const auto isList = [](const luvar::window_code::ptr& c) { luvar::window_list::ptr l; return l &= c; };
    const auto nameOfCode = [&](auto& c) { const std::string b = c->get_button(); return b.empty() ? std::string("after_apply") : (isList(c) ? "the function for the choice " : "the function for the button ") + b; };
    for (auto& w : d.read.windows) {
        std::map<Id, Setting> settings;
        size_t size = 0;
        if (w.dialog) {
            const auto dsp = std::find_if(dsps.begin(), dsps.end(), [&](auto& e) { return e->get_guid() == guidOf(w.guid); });
            dsp_preset_impl standard;
            if (dsp == dsps.end() || !(*dsp)->get_default_preset(standard)) { problems.push_back({w.line, "the component has no DSP with this GUID"}); continue; }
            size = standard.get_data_size();
        }
        Code code; // of this window
        if (!texts.empty()) code.texts = texts[0];
        std::erase_if(all, [&](auto& c) {
            if (c->get_guid() != guidOf(w.guid) || (w.dialog && !*c->get_button())) return false;
            if (!code.of.emplace(c->get_button(), c).second) problems.push_back({0, nameOfCode(c) + " is there twice"});
            return true;
        });
        std::set<std::string> used{""};
        std::erase_if(w.elements, [&](const Element& e) {
            if (e.kind == Kind::Button) {
                used.insert(e.id);
                if (const auto c = code.of.find(e.id); c != code.of.end() && !isList(c->second)) return false;
                problems.push_back({e.line, "the component has no luvar::button for " + e.id});
                return true;
            }
            if (!e.stored) return false;
            if (e.listed) {
                used.insert(e.id);
                if (const auto c = code.of.find(e.id); c == code.of.end() || !isList(c->second)) { problems.push_back({e.line, "the component has no luvar::choices for " + e.id + ", and there are no options"}); return true; }
            }
            if (w.dialog) {
                if (e.at + sizeOf(e.type) <= size) return false;
                problems.push_back({e.line, "the preset of this DSP has only " + std::to_string(size) + " bytes"});
                return true;
            }
            const auto kept = d.before ? find(client, e.setting, *d.before) : std::nullopt;
            if (!kept) { problems.push_back({e.line, "the component has no setting with the GUID " + std::string(pfc::print_guid(guidOf(e.setting)))}); return true; }
            Setting s{*kept, {}};
            const std::string wrong = typeOf(e, *kept, s.type);
            if (!wrong.empty()) { problems.push_back({e.line, wrong}); return true; }
            if (!settings.emplace(e.setting, s).second) { problems.push_back({e.line, "another element has the same setting"}); return true; }
            return false;
        });
        for (auto& e : w.elements) if (e.listed && !w.dialog) e.type = settings.at(e.setting).type;
        if (complete) for (auto& [id, c] : code.of) if (!used.count(id)) problems.push_back({0, nameOfCode(c) + (isList(c) ? " has no such choice in " : " has no such button in ") + w.name});
        const auto what = std::make_shared<const Window>(std::move(w));
        if (what->dialog) g_dialogs[guidOf(what->guid)] = {what, std::move(code)};
        else {
            std::erase_if(to.pages, [&](auto& p) { return p->get_guid() == guidOf(what->guid); }); // it is described better
            to.pages.push_back(fb2k::service_new<Page>(what, client, std::move(settings), std::move(code)));
        }
    }
    if (complete) for (auto& c : all) problems.push_back({0, nameOfCode(c) + " belongs to no page or dialog with the GUID " + std::string(pfc::print_guid(c->get_guid()))});
    if (problems.empty()) return;
    std::stable_sort(problems.begin(), problems.end(), [](auto& a, auto& b) { return a.line < b.line; });
    std::vector<std::string> lines;
    for (auto& p : problems) {
        if (lines.size() == 100) break;
        lines.push_back(d.file + (p.line ? ", line " + std::to_string(p.line) : "") + ": " + p.text);
        fprintf(stderr, "%s\n", lines.back().c_str());
    }
    to.pages.push_back(fb2k::service_new<Problems>(d.file, std::move(lines)));
}

bool describesDsp(const GUID& dsp) { return g_dialogs.count(dsp) != 0; }
void showDescribedDsp(const GUID& dsp, dsp_preset_edit_callback_v2::ptr to) {
    const auto& [what, code] = g_dialogs.at(dsp);
    dsp_preset_impl standard;
    dsp_entry::g_get_interface(dsp)->get_default_preset(standard);
    showDialog(code.tr(what->name), [&](luvar::window_host::ptr host) {
        return fb2k::service_new<Instance>(what, host, std::make_unique<Preset>(to, standard), code, [to](bool ok) { to->dsp_dialog_done(ok); });
    });
}
