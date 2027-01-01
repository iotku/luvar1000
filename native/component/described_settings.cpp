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

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>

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

// ---- A window ----

class Instance : public luvar::page_instance {
    const std::shared_ptr<const Window> what_;
    const luvar::window_host::ptr host_;
    const std::unique_ptr<Values> values_;
    const std::function<void(bool)> done_; // of a dialog: what it changes is heard at once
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
            const auto& values = what_->elements[i].values;
            return !values.empty() && std::holds_alternative<std::string>(values[0]) ? Value(now_[i]) : Value(number(now_[i]));
        }));
    }
    void load() {
        for (size_t i = 0; i < now_.size(); ++i) if (what_->elements[i].stored) saved_[i] = values_->get(what_->elements[i]);
        now_ = saved_;
    }

public:
    Instance(std::shared_ptr<const Window> what, luvar::window_host::ptr host, std::unique_ptr<Values> values, std::function<void(bool)> done = {})
        : what_(std::move(what)), host_(host), values_(std::move(values)), done_(std::move(done)), now_(what_->elements.size()), saved_(what_->elements.size()) {
        for (auto& e : what_->elements) depends_ |= e.enabled.kind != Expression::Constant || e.visible.kind != Expression::Constant;
        load();
    }
    ~Instance() { if (done_) done_(ok_); }

    void describe(luvar::control_sink& to) override {
        static const std::map<Kind, luvar::control_kind> kKinds{
            {Kind::Group, luvar::control_kind::group}, {Kind::Note, luvar::control_kind::note}, {Kind::Link, luvar::control_kind::note}, {Kind::Text, luvar::control_kind::text}, {Kind::Lines, luvar::control_kind::lines},
            {Kind::Password, luvar::control_kind::password}, {Kind::Folder, luvar::control_kind::folder}, {Kind::Number, luvar::control_kind::number}, {Kind::Toggle, luvar::control_kind::toggle}, {Kind::Choice, luvar::control_kind::choice}};
        bool groupOff = false, groupHidden = false;
        for (size_t i = 0; i < now_.size(); ++i) {
            const Element& e = what_->elements[i];
            const bool on = holds(e.enabled), seen = holds(e.visible);
            if (e.kind == Kind::Group) { groupOff = !on; groupHidden = !seen; }
            if (!seen || groupHidden) continue;
            const std::string id = idOf(i);
            std::string value = now_[i];
            std::vector<const char*> options;
            luvar::control c;
            c.kind = kKinds.at(e.kind);
            c.flags = (on && !groupOff ? 0u : uint32_t(luvar::control_off)) | (e.sameRow ? uint32_t(luvar::control_same_row) : 0u) | (e.warning ? uint32_t(luvar::control_warning) : 0u);
            if (e.kind == Kind::Link) { c.flags |= luvar::control_link; value = e.url; }
            if (e.kind == Kind::Choice) {
                for (auto& o : e.options) options.push_back(o.c_str());
                value = "-1"; // it is none of these
                for (size_t k = 0; k < e.options.size(); ++k) if (option(e, k) == now_[i]) { value = std::to_string(k); break; }
            }
            c.id = id.c_str(); c.label = e.label.c_str(); c.help = e.help.c_str(); c.suffix = e.suffix.c_str(); c.value = value.c_str();
            c.least = e.from; c.most = e.to; c.step = e.step;
            c.options = options.data(); c.option_count = options.size();
            to.add(c);
        }
    }
    void changed(const char* id, const char* value) override {
        const size_t i = find(id);
        if (i >= now_.size() || !what_->elements[i].stored) return;
        const Element& e = what_->elements[i];
        if (e.kind == Kind::Number) now_[i] = print(number(value)); // it may have zeros at its end
        else if (e.kind != Kind::Choice) now_[i] = value;
        else if (const double at = number(value); at >= 0 && at < double(e.options.size())) now_[i] = option(e, size_t(at));
        if (done_) values_->set(e, now_[i]);
        if (depends_) host_->refresh();
    }
    void pressed(const char*) override {}
    bool has_changes() override { return now_ != saved_; }
    void apply() override {
        ok_ = true;
        if (done_) return;
        for (size_t i = 0; i < now_.size(); ++i) if (what_->elements[i].stored && now_[i] != saved_[i]) { values_->set(what_->elements[i], now_[i]); saved_[i] = now_[i]; }
        load(); // as it is kept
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

class Page : public luvar::page {
    const std::shared_ptr<const Window> what_;
    foobar2000_client* const client_;
    const std::map<Id, Setting> settings_;
    GUID parent_;

public:
    Page(std::shared_ptr<const Window> what, foobar2000_client* client, std::map<Id, Setting> settings) : what_(std::move(what)), client_(client), settings_(std::move(settings)) {
        static const std::map<std::string, GUID> kPlaces{{"tools", preferences_page::guid_tools}, {"input", preferences_page::guid_input}, {"output", preferences_page::guid_output}, {"display", preferences_page::guid_display},
            {"playback", preferences_page::guid_playback}, {"dsp", preferences_page::guid_dsp}, {"library", preferences_page::guid_media_library}, {"tagging", preferences_page::guid_tagging},
            {"visualisations", preferences_page::guid_visualisations}, {"root", preferences_page::guid_root}};
        if (const auto at = kPlaces.find(what_->parent); at != kPlaces.end()) parent_ = at->second;
        else for (size_t i = 0; i < 16; ++i) std::from_chars(what_->parent.data() + i * 2, what_->parent.data() + i * 2 + 2, reinterpret_cast<uint8_t*>(&parent_)[i], 16);
    }
    const char* get_name() override { return what_->name.c_str(); }
    GUID get_guid() override { return guidOf(what_->guid); }
    GUID get_parent_guid() override { return parent_; }
    luvar::page_instance::ptr open(luvar::window_host::ptr host) override { return fb2k::service_new<Instance>(what_, host, std::make_unique<Settings>(client_, settings_)); }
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
std::map<GUID, std::shared_ptr<const Window>, Before> g_dialogs;

// The type of a setting, or what is wrong
std::string typeOf(const Element& e, const Kept& k, Type& to) {
    const bool text = e.kind == Kind::Text || e.kind == Kind::Lines || e.kind == Kind::Password || e.kind == Kind::Folder;
    const bool textValues = e.kind == Kind::Choice && !e.values.empty() && std::holds_alternative<std::string>(e.values[0]);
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
    for (auto& w : d.read.windows) {
        std::map<Id, Setting> settings;
        size_t size = 0;
        if (w.dialog) {
            const auto dsp = std::find_if(dsps.begin(), dsps.end(), [&](auto& e) { return e->get_guid() == guidOf(w.guid); });
            dsp_preset_impl standard;
            if (dsp == dsps.end() || !(*dsp)->get_default_preset(standard)) { problems.push_back({w.line, "the component has no DSP with this GUID"}); continue; }
            size = standard.get_data_size();
        }
        std::erase_if(w.elements, [&](const Element& e) {
            if (!e.stored) return false;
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
        const auto what = std::make_shared<const Window>(std::move(w));
        if (what->dialog) g_dialogs[guidOf(what->guid)] = what;
        else {
            std::erase_if(to.pages, [&](auto& p) { return p->get_guid() == guidOf(what->guid); }); // it is described better
            to.pages.push_back(fb2k::service_new<Page>(what, client, std::move(settings)));
        }
    }
    if (problems.empty()) return;
    std::stable_sort(problems.begin(), problems.end(), [](auto& a, auto& b) { return a.line < b.line; });
    std::vector<std::string> lines;
    for (auto& p : problems) {
        if (lines.size() == 100) break;
        lines.push_back(d.file + ", line " + std::to_string(p.line) + ": " + p.text);
        fprintf(stderr, "%s\n", lines.back().c_str());
    }
    to.pages.push_back(fb2k::service_new<Problems>(d.file, std::move(lines)));
}

bool describesDsp(const GUID& dsp) { return g_dialogs.count(dsp) != 0; }
void showDescribedDsp(const GUID& dsp, dsp_preset_edit_callback_v2::ptr to) {
    const auto what = g_dialogs.at(dsp);
    dsp_preset_impl standard;
    dsp_entry::g_get_interface(dsp)->get_default_preset(standard);
    showDialog(what->name, [&](luvar::window_host::ptr host) {
        return fb2k::service_new<Instance>(what, host, std::make_unique<Preset>(to, standard), [to](bool ok) { to->dsp_dialog_done(ok); });
    });
}
