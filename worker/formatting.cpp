// Title formatting for components: the player's own, with the fields of the SDK's tracks and of the component's hooks.

#include "host.h"

#include <SDK/titleformat.h>

#include "../src/core/titleformat.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

using lv::core::Value;
using Hook = titleformat_hook;
using Filter = titleformat_text_filter;
using Info = metadb_info_container::ptr;

class Text : public titleformat_text_out {
    Filter* const filter_;

public:
    std::string text;
    explicit Text(Filter* filter) : filter_(filter) {}
    void write(const GUID& kind, const char* data, t_size length) override {
        length = pfc::strlen_max(data, length);
        if (!filter_) { text.append(data, length); return; }
        pfc::string8 out;
        filter_->write(kind, out, data, length);
        text += out.c_str();
    }
};

class Script : public titleformat_object_v2 {
    FB2K_MAKE_SERVICE_INTERFACE(Script, titleformat_object_v2);

public:
    virtual const std::string& source() const = 0;
    virtual std::string format(const lv::core::Track* track, Hook* hook, Filter* filter) const = 0;
};
const GUID Script::class_guid = {0x7c0d1f52, 0x3a8b, 0x4e0c, {0x9b, 0x1d, 0x52, 0xe6, 0x0f, 0x77, 0xa4, 0x31}};

class Compiled : public Script {
    const std::string source_;
    const lv::core::TitleFormat script_;
    std::vector<std::string> fields_, functions_;

public:
    explicit Compiled(std::string source) : source_(std::move(source)), script_(source_) {
        for (size_t at = 0; (at = source_.find_first_of("%$'", at)) != source_.npos;) {
            const char kind = source_[at++];
            const size_t end = source_.find(kind == '$' ? '(' : kind, at);
            if (end == source_.npos) break;
            if (kind != '\'') (kind == '%' ? fields_ : functions_).push_back(source_.substr(at, end - at));
            at = end + 1;
        }
    }
    const std::string& source() const override { return source_; }
    std::string format(const lv::core::Track* track, Hook* hook, Filter* filter) const override {
        static const lv::core::Track none;
        return script_(track ? *track : none, [&](std::string_view name) -> std::optional<Value> {
            if (hook) {
                Text out(filter);
                bool found = false;
                if (hook->process_field(&out, name.data(), name.size(), found)) return Value{std::move(out.text), found};
            }
            if (!track) return Value{"?", false};
            if (!filter) return std::nullopt;
            const Value v = lv::core::trackField(*track, name);
            Text out(filter);
            out.write(titleformat_inputtypes::meta, v.text.data(), v.text.size());
            return Value{std::move(out.text), v.truth};
        });
    }
    void run(Hook* hook, pfc::string_base& out, Filter* filter) override { out = format(nullptr, hook, filter).c_str(); }
    const char* enum_used_fields(size_t i) override { return i < fields_.size() ? fields_[i].c_str() : nullptr; }
    const char* enum_used_functions(size_t i) override { return i < functions_.size() ? functions_[i].c_str() : nullptr; }
    bool requires_metadb_info() override { return !fields_.empty(); }
};

class Compiler : public titleformat_compiler_v2 {
public:
    bool compile(titleformat_object::ptr& out, const char* source) override {
        out = new service_impl_t<Compiled>(source); // mistakes are seen in what comes out
        return true;
    }
    titleformat_object::ptr concat(pfc::list_base_const_t<titleformat_object::ptr> const& all) override {
        std::string source;
        for (t_size i = 0; i < all.get_count(); ++i) {
            service_ptr_t<Script> one;
            if (!all[i]->service_query_t(one)) throw pfc::exception_not_implemented();
            source += one->source();
        }
        return new service_impl_t<Compiled>(source);
    }
};

// What the SDK's own hooks ask
class Common : public titleformat_common_methods {
public:
    bool process_field(const file_info& info, const playable_location& location, titleformat_text_out* out, const char* name, t_size length, bool& found) override {
        std::string wanted(name, pfc::strlen_max(name, length));
        for (char& c : wanted) c = pfc::ascii_tolower(c);
        const Value v = lv::core::trackField(describeTrack(location, &info, filestats_invalid), wanted);
        found = v.truth;
        if (!v.truth) return false;
        out->write(titleformat_inputtypes::meta, v.text.data(), v.text.size());
        return true;
    }
    bool process_function(const file_info&, const playable_location&, titleformat_text_out*, const char*, t_size, titleformat_hook_function_params*, bool& found) override { return found = false; }
    bool remap_meta(const file_info& info, t_size& index, const char* name, t_size length) override {
        index = info.meta_find_ex(name, length);
        return index != SIZE_MAX;
    }
};

service_factory_single_t<Compiler> g_compiler;
service_factory_single_t<Common> g_common;

} // namespace

lv::core::Track describeTrack(const playable_location& location, const file_info* info, const t_filestats& stats) {
    lv::core::Track t;
    try { t.path = playerPath(location.get_path()); } catch (std::exception const&) { t.path = std::string(location.get_path()); }
    t.setSubsong(location.get_subsong());
    if (stats.m_size != filesize_invalid) t.size = int64_t(stats.m_size);
    if (stats.m_timestamp != filetimestamp_invalid) t.modified = int64_t(stats.m_timestamp / 10000000) - 11644473600;
    if (!info) return t;
    lv::bridge::TrackData about;
    describe(about, *info);
    for (auto* all : {&about.tags, &about.tech}) for (auto& [name, value] : *all) for (char& c : name) c = pfc::ascii_tolower(c);
    t.tags = lv::core::Fields(about.tags);
    t.info = lv::core::Fields(about.tech);
    t.length = about.length;
    return t;
}

void formatTitle(pfc::string_base& out, const playable_location& location, const file_info* info, const t_filestats& stats, const titleformat_object::ptr& script, Hook* hook, Filter* filter) {
    service_ptr_t<Script> ours;
    if (script->service_query_t(ours)) {
        const auto track = describeTrack(location, info, stats);
        out = ours->format(&track, hook, filter).c_str();
    } else script->run(hook, out, filter);
}

bool PlayingFields::process_field(titleformat_text_out* out, const char* name, t_size length, bool& found) {
    if (hook_ && hook_->process_field(out, name, length, found)) return true;
    const std::string wanted(name, pfc::strlen_max(name, length));
    const auto is = [&](const char* other) { return !pfc::stringCompareCaseInsensitive(wanted.c_str(), other); };
    const auto say = [&](const std::string& text, bool truth) { out->write(titleformat_inputtypes::unknown, text.c_str()); found = truth; return true; };
    if (is("isplaying")) return say("1", true);
    if (is("ispaused")) return say(paused_ ? "1" : "", paused_);
    const bool left = is("playback_time_remaining") || is("playback_time_remaining_seconds"), seconds = is("playback_time_seconds") || is("playback_time_remaining_seconds");
    if (!left && !seconds && !is("playback_time")) { found = false; return false; }
    if (left && length_ <= 0) return say("?", false);
    const double t = std::floor(left ? std::max(0.0, length_ - position_) : position_);
    return say(seconds ? std::to_string(std::llround(t)) : lv::core::formatTime(t), true);
}
bool PlayingFields::process_function(titleformat_text_out* out, const char* name, t_size length, titleformat_hook_function_params* parameters, bool& found) {
    found = false;
    return hook_ && hook_->process_function(out, name, length, parameters, found);
}
