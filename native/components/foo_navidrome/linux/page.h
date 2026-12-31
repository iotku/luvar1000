// What the settings pages have in common
#pragma once
#include "luvar_ui.h"
#include "I18n.h"
#include "NavidromeDebugLog.h"
#include "SubsonicModels.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lv::navidrome {
using ::navidrome::tr;
using ::navidrome::trf;

// Runs work() in a thread, and then(result) in the main thread. self is what they use: it stays until both are done, and is
// let go of in the main thread. It is in a box since the thread's copy of the function could otherwise be the last to go
template <class Work, class Then> void in_background(service_ptr_t<service_base> self, const char* what, Work work, Then then) {
    std::thread([box = std::make_shared<service_ptr_t<service_base>>(std::move(self)), what, work = std::move(work), then = std::move(then)]() mutable {
        bool sent = false;
        ::navidrome::dbg::runGuarded("UI", what, [&] {
            auto result = work();
            fb2k::inMainThread([box, then = std::move(then), result = std::move(result)]() mutable {
                const auto self = std::move(*box);
                then(std::move(result));
            });
            sent = true;
        });
        if (!sent) fb2k::inMainThread([box] { box->release(); });
    }).detach();
}

// Asks for what a radio station has, beginning with what this one has
void ask_station(const char* title, const ::navidrome::RadioStation& station, std::function<void(::navidrome::RadioStation)> then);

// A page whose values are texts, by the ids of their controls
class form : public luvar::page_instance {
public:
    explicit form(luvar::window_host::ptr host) : host_(std::move(host)) {}
    virtual void opened() {} // the constructor cannot hand out references to the page yet
    void describe(luvar::control_sink& to) override {
        to_ = &to;
        draw();
        to_ = nullptr;
    }
    void changed(const char* id, const char* value) override {
        const auto at = values_.find(id);
        if (at != values_.end()) at->second = value;
    }
    void pressed(const char*) override {}
    bool has_changes() override { return values_ != saved_; }
    void apply() override {}
    void reset() override {
        for (const auto& [id, value] : defaults()) values_[id] = value;
        host_->refresh();
    }

protected:
    using values = std::map<std::string, std::string>;
    virtual void draw() = 0; // with the functions below
    virtual values defaults() { return {}; }

    void load(values now) { saved_ = values_ = std::move(now); }
    void saved() { saved_ = values_; }
    const std::string& value(const char* id) const { return values_.at(id); }
    bool on(const char* id) const { return value(id) == "1"; }
    int number(const char* id) const { return std::atoi(value(id).c_str()); }
    static uint32_t off(bool really) { return really ? uint32_t(luvar::control_off) : 0; }
    static std::string flag(bool on) { return on ? "1" : "0"; }

    void add(luvar::control_kind kind, const char* id, const std::string& label, uint32_t flags = 0, const std::string& text = {}) {
        luvar::control c;
        c.kind = kind;
        c.id = id;
        c.label = label.c_str();
        c.flags = flags;
        c.value = text.c_str();
        to_->add(c);
    }
    void heading(const std::string& text) { add(luvar::control_kind::group, "", text); }
    void note(const std::string& text) { add(luvar::control_kind::note, "", text); }
    void status(const char* id, const std::string& text, uint32_t flags = 0) { add(luvar::control_kind::status, id, text, flags); }
    void button(const char* id, const std::string& text, uint32_t flags = 0) { add(luvar::control_kind::button, id, text, flags); }
    void field(luvar::control_kind kind, const char* id, const std::string& label, uint32_t flags = 0) { add(kind, id, label, flags, value(id)); }
    void number_field(const char* id, const std::string& label, double least, double most, const std::string& suffix = {}) {
        luvar::control c;
        c.kind = luvar::control_kind::number;
        c.id = id;
        c.label = label.c_str();
        c.value = value(id).c_str();
        c.suffix = suffix.c_str();
        c.least = least;
        c.most = most;
        to_->add(c);
    }
    void choice(const char* id, const std::string& label, const std::vector<std::string>& options, const std::string& chosen) {
        std::vector<const char*> texts;
        for (const auto& o : options) texts.push_back(o.c_str());
        luvar::control c;
        c.kind = luvar::control_kind::choice;
        c.id = id;
        c.label = label.c_str();
        c.value = chosen.c_str();
        c.options = texts.data();
        c.option_count = texts.size();
        to_->add(c);
    }
    void choice(const char* id, const std::string& label, const std::vector<std::string>& options) { choice(id, label, options, value(id)); }
    void table(const char* id, uint32_t flags, const std::vector<std::string>& headings, const std::vector<std::string>& cells, const std::vector<char>& checks = {}) {
        std::vector<const char*> names, texts;
        for (const auto& h : headings) names.push_back(h.c_str());
        for (const auto& c : cells) texts.push_back(c.c_str());
        const auto rows = cells.size() / headings.size();
        const auto checked = std::make_unique<bool[]>(rows + 1);
        for (size_t i = 0; i < rows && i < checks.size(); ++i) checked[i] = checks[i];
        luvar::control c;
        c.kind = luvar::control_kind::table;
        c.id = id;
        c.flags = flags;
        c.options = names.data();
        c.option_count = names.size();
        c.cells = texts.data();
        c.row_count = rows;
        if (flags & luvar::control_checks) c.checked_rows = checked.get();
        to_->add(c);
    }

    const luvar::window_host::ptr host_;
    values values_, saved_;

private:
    luvar::control_sink* to_ = nullptr;
};

template <class Instance> class page_of : public luvar::page {
public:
    page_of(const char* name, const GUID& id, const GUID& parent) : name_(name), id_(id), parent_(parent) {}
    const char* get_name() override { return tr(name_); }
    GUID get_guid() override { return id_; }
    GUID get_parent_guid() override { return parent_; }
    luvar::page_instance::ptr open(luvar::window_host::ptr host) override {
        auto page = fb2k::service_new<Instance>(std::move(host));
        page->opened();
        return page;
    }

private:
    const char* const name_;
    const GUID id_, parent_;
};
} // namespace lv::navidrome
