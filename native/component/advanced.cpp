// What a component adds to the advanced preferences, described as one page. It gets this without doing anything for it.
#include "host.h"

#include <algorithm>
#include <map>

namespace {

using luvar::control;
using luvar::control_kind;

struct Entry {
    advconfig_entry::ptr entry;
    service_ptr_t<advconfig_branch> branch;        // one of these three
    service_ptr_t<advconfig_entry_checkbox> check;
    service_ptr_t<advconfig_entry_string> text;
    std::string id, name, value, before; // of a check: "1" or "0"
    double least = 0, most = 0;          // of a number
    bool radio = false, number = false;
};

std::string validated(advconfig_entry_string::ptr const& e, const char* value) {
    pfc::string8 v = value;
    if (service_ptr_t<advconfig_entry_string_v2> v2; e->service_query_t(v2)) v2->validate(v);
    return v.c_str();
}

class Advanced : public luvar::page_instance {
    const luvar::window_host::ptr host_;
    std::vector<Entry> all_;

    static std::string read(const Entry& e) {
        if (e.check.is_valid()) return e.check->get_state() ? "1" : "0";
        pfc::string8 v;
        e.text->get_state(v);
        return v.c_str();
    }
    bool sameChoice(const Entry& a, const Entry& b) const { return a.radio && b.radio && a.entry->get_parent() == b.entry->get_parent(); }
    void describe(luvar::control_sink& to, const GUID& branch, const std::string& name) {
        control heading;
        heading.kind = control_kind::group;
        heading.label = name.c_str();
        bool headed = name.empty();
        const auto add = [&](const control& c) { if (!std::exchange(headed, true)) to.add(heading); to.add(c); };
        const auto isTop = [&](const Entry& e) { return std::none_of(all_.begin(), all_.end(), [&](auto& b) { return b.branch.is_valid() && b.entry->get_guid() == e.entry->get_parent(); }); };
        const auto isHere = [&](const Entry& e) { return branch == pfc::guid_null ? isTop(e) : e.entry->get_parent() == branch; };
        for (size_t i = 0; i < all_.size(); ++i) {
            const Entry& e = all_[i];
            if (e.branch.is_valid() || !isHere(e)) continue;
            control c;
            c.id = e.id.c_str();
            c.label = e.name.c_str();
            c.value = e.value.c_str();
            if (!e.radio) {
                c.kind = e.check.is_valid() ? control_kind::toggle : e.number ? control_kind::number : control_kind::text;
                c.least = e.least;
                c.most = e.most;
                add(c);
                continue;
            }
            // Of those in one branch, one is on: so they are one control, where the first of them is
            std::vector<const char*> options;
            size_t on = 0;
            bool first = true;
            for (size_t k = 0; k < all_.size(); ++k) {
                if (!sameChoice(all_[k], e)) continue;
                first &= k >= i;
                if (all_[k].value == "1") on = options.size();
                options.push_back(all_[k].name.c_str());
            }
            if (!first) continue;
            const std::string value = std::to_string(on);
            c.kind = control_kind::choice;
            c.label = name.c_str();
            c.value = value.c_str();
            c.options = options.data();
            c.option_count = options.size();
            headed = true; // its label says the same
            add(c);
        }
        if (name.size() > 1000) return; // branches that are in each other
        for (auto& b : all_) if (b.branch.is_valid() && isHere(b)) describe(to, b.entry->get_guid(), name.empty() ? b.name : name + " / " + b.name);
    }

public:
    Advanced(const std::vector<advconfig_entry::ptr>& entries, luvar::window_host::ptr host) : host_(host) {
        for (auto& a : entries) {
            Entry e;
            e.entry = a;
            if (!a->service_query_t(e.branch) && !a->service_query_t(e.check) && !a->service_query_t(e.text)) continue;
            pfc::string8 name;
            a->get_name(name);
            e.name = name.c_str();
            e.id = idOf(a->get_guid());
            e.radio = e.check.is_valid() && e.check->is_radio();
            if (e.branch.is_empty()) e.value = e.before = read(e);
            if (const uint32_t flags = e.text.is_valid() ? e.text->get_flags() : 0; flags & advconfig_entry_string::flag_is_integer) {
                // It does not say what its limits are, but keeps to them. Larger ones than a number here can hold are none
                e.least = pfc::string_to_float(validated(e.text, flags & advconfig_entry_string::flag_is_signed ? "-1000000000000000" : "0").c_str());
                e.most = pfc::string_to_float(validated(e.text, "1000000000000000").c_str());
                const double now = pfc::string_to_float(e.value.c_str());
                e.number = e.least <= now && now <= e.most;
            }
            all_.push_back(std::move(e));
        }
        std::stable_sort(all_.begin(), all_.end(), [](auto& a, auto& b) { return a.entry->get_sort_priority() < b.entry->get_sort_priority(); });
    }
    void describe(luvar::control_sink& to) override { describe(to, pfc::guid_null, ""); }
    void changed(const char* id, const char* value) override {
        const auto at = std::find_if(all_.begin(), all_.end(), [&](auto& e) { return e.id == id; });
        if (at == all_.end()) return;
        if (!at->radio) { at->value = value; return; }
        for (unsigned long n = 0, on = strtoul(value, nullptr, 10); auto& e : all_) if (sameChoice(e, *at)) e.value = n++ == on ? "1" : "0";
    }
    void pressed(const char*) override {}
    bool has_changes() override { return std::any_of(all_.begin(), all_.end(), [](auto& e) { return e.value != e.before; }); }
    void apply() override { // only what was changed here, as other pages may set the same things
        for (auto& e : all_) {
            if (e.value == e.before) continue;
            if (e.check.is_valid()) e.check->set_state(e.value == "1");
            else e.text->set_state(validated(e.text, e.value.c_str()).c_str());
            e.value = e.before = read(e);
        }
        host_->refresh();
    }
    void reset() override {
        for (auto& e : all_) {
            if (service_ptr_t<advconfig_entry_checkbox_v2> v2; e.check.is_valid() && e.check->service_query_t(v2)) e.value = v2->get_default_state() ? "1" : "0";
            if (service_ptr_t<advconfig_entry_string_v2> v2; e.text.is_valid() && e.text->service_query_t(v2)) { pfc::string8 s; v2->get_default_state(s); e.value = s.c_str(); }
        }
    }
};

} // namespace

luvar::page_instance::ptr openAdvanced(const std::vector<advconfig_entry::ptr>& all, luvar::window_host::ptr host) { return fb2k::service_new<Advanced>(all, host); }
