// Messages, questions, and the progress of longer work, as dialogs that the player draws like those of components.
// Each has OK and Cancel, as all of them do.
#include "host.h"

#include <SDK/completion_notify.h>
#include <SDK/popup_message.h>
#include <SDK/threaded_process.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace {

using luvar::control;
using luvar::control_kind;

control make(control_kind kind, const char* id, const char* label, uint32_t flags = 0) {
    control c;
    c.kind = kind;
    c.id = id;
    c.label = label;
    c.flags = flags;
    return c;
}
std::string cut(const char* s, size_t length) { return s ? std::string(s, pfc::strlen_max(s, length)) : ""; }

// ---- Messages and questions ----

using V3 = popup_message_v3;
struct Answer { const char* id; uint32_t button; const char* label; };
constexpr Answer kAnswers[] = {{"ok", V3::buttonOK, "OK"}, {"yes", V3::buttonYes, "Yes"}, {"no", V3::buttonNo, "No"}, {"retry", V3::buttonRetry, "Retry"},
                               {"abort", V3::buttonAbort, "Abort"}, {"ignore", V3::buttonIgnore, "Ignore"}, {"cancel", V3::buttonCancel, "Cancel"}};
uint32_t firstOf(uint32_t buttons, std::initializer_list<uint32_t> wanted) {
    for (const uint32_t b : wanted) if (buttons & b) return b;
    return V3::buttonOK;
}
uint32_t meantByOk(uint32_t buttons) { return firstOf(buttons, {V3::buttonOK, V3::buttonYes, V3::buttonRetry}); }
uint32_t meantByCancel(uint32_t buttons) { return firstOf(buttons, {V3::buttonCancel, V3::buttonNo, V3::buttonAbort, V3::buttonOK}); }

class Question : public luvar::page_instance {
    const luvar::window_host::ptr host_;
    const std::string text_, again_; // again: beside the box that has it not asked any more
    const uint32_t buttons_;
    const bool warns_;
    std::function<void(uint32_t)> reply_;
    bool never_ = false;

    void answer(uint32_t button) { if (auto f = std::exchange(reply_, nullptr)) f(button | (never_ ? uint32_t(V3::flagDoNotAskAgain) : 0)); }

public:
    Question(luvar::window_host::ptr host, std::string text, std::string again, uint32_t buttons, bool warns, std::function<void(uint32_t)> reply)
        : host_(host), text_(std::move(text)), again_(std::move(again)), buttons_(buttons), warns_(warns), reply_(std::move(reply)) {}
    ~Question() { answer(meantByCancel(buttons_)); } // closed
    void describe(luvar::control_sink& to) override {
        to.add(make(control_kind::note, "text", text_.c_str(), warns_ ? uint32_t(luvar::control_warning) : 0));
        if (!again_.empty()) { control c = make(control_kind::toggle, "never", again_.c_str()); c.value = never_ ? "1" : "0"; to.add(c); }
        // The player's own two buttons are enough for most
        if (!(buttons_ & ~uint32_t(V3::buttonOK | V3::buttonCancel))) return;
        bool first = true;
        for (auto& a : kAnswers) if (buttons_ & a.button) to.add(make(control_kind::button, a.id, a.label, std::exchange(first, false) ? 0 : uint32_t(luvar::control_same_row)));
    }
    void changed(const char* id, const char* value) override { if (!strcmp(id, "never")) never_ = !strcmp(value, "1"); }
    void pressed(const char* id) override {
        for (auto& a : kAnswers) if (!strcmp(a.id, id)) { answer(a.button); host_->close(); }
    }
    bool has_changes() override { return false; }
    void apply() override { answer(meantByOk(buttons_)); }
    void reset() override {}
};

void ask(const std::string& title, const std::string& text, const std::string& again, uint32_t buttons, bool warns, std::function<void(uint32_t)> reply) { // main thread
    if (!userIsHere()) { fprintf(stderr, "%s: %s\n", title.c_str(), text.c_str()); if (reply) reply(meantByCancel(buttons)); return; }
    showDialog(title, [&](luvar::window_host::ptr host) { return fb2k::service_new<Question>(host, text, again, buttons, warns, std::move(reply)); });
}

class Popup : public popup_message {
public:
    void show_ex(const char* text, size_t textLength, const char* title, size_t titleLength, t_icon icon) override { // returns at once, as in the player
        fb2k::inMainThread([text = cut(text, textLength), title = cut(title, titleLength), icon] { ask(title, text, "", V3::buttonOK, icon == icon_error, nullptr); });
    }
};
class PopupV2 : public popup_message_v2 {
public:
    void show(fb2k::hwnd_t, const char* text, size_t textLength, const char* title, size_t titleLength) override { popup_message::g_show_ex(text, textLength, title, titleLength); }
};
class Questions : public popup_message_v3 {
    static void ask(const query_t& q, std::function<void(uint32_t)> reply) {
        ::ask(cut(q.title, SIZE_MAX), cut(q.msg, SIZE_MAX), cut(q.msgDoNotAskAgain, SIZE_MAX), q.buttons, q.icon == iconWarning || q.icon == iconError, std::move(reply));
    }

public:
    void show_query(const query_t& q) override {
        fb2k::inMainThread([title = cut(q.title, SIZE_MAX), text = cut(q.msg, SIZE_MAX), again = cut(q.msgDoNotAskAgain, SIZE_MAX), q = query_t(q)]() mutable {
            q.title = title.c_str();
            q.msg = text.c_str();
            q.msgDoNotAskAgain = again.c_str();
            ask(q, [reply = q.reply](uint32_t answer) { if (reply.is_valid()) reply->on_completion(answer); });
        });
    }
    uint32_t show_query_modal(const query_t& q) override {
        const auto answer = std::make_shared<uint32_t>(0);
        ask(q, [answer](uint32_t a) { *answer = a; });
        pumpUntil([&] { return *answer != 0; });
        return *answer;
    }
};

// ---- Work in the background ----

int g_working = 0;

class Progress : public threaded_process_status, public std::enable_shared_from_this<Progress> {
    const threaded_process_callback::ptr work_;
    const unsigned flags_;
    abort_callback_impl abort_;
    luvar::window_host::ptr host_; // main thread, as is timer_
    std::shared_ptr<void> timer_;
    std::mutex mutex_; // for what follows
    std::string item_, title_;
    size_t at_ = 0, second_ = 0;
    bool news_ = false;

    template <class F> void change(F f) { std::lock_guard<std::mutex> lock(mutex_); f(); news_ = true; }

    class Page : public luvar::page_instance {
        const std::shared_ptr<Progress> all_;
        bool stays_ = false; // it goes on without the dialog

    public:
        explicit Page(std::shared_ptr<Progress> all) : all_(std::move(all)) {}
        ~Page() { all_->host_.release(); if (!stays_ && (all_->flags_ & threaded_process::flag_show_abort)) all_->abort_.abort(); }
        void describe(luvar::control_sink& to) override {
            std::unique_lock<std::mutex> lock(all_->mutex_);
            const std::string title = all_->title_, item = all_->item_;
            const auto share = [](size_t n) { return std::to_string(n * 100 / progress_max) + "%"; };
            const std::string first = share(all_->at_), second = share(all_->second_);
            lock.unlock();
            const unsigned f = all_->flags_;
            to.add(make(control_kind::group, "", title.c_str()));
            if (!item.empty()) to.add(make(control_kind::status, "item", item.c_str()));
            if (f & (threaded_process::flag_show_progress | threaded_process::flag_show_progress_dual)) to.add(make(control_kind::status, "progress", first.c_str()));
            if (f & threaded_process::flag_show_progress_dual) to.add(make(control_kind::status, "progress2", second.c_str()));
            const bool stopping = all_->abort_.is_aborting();
            if (f & threaded_process::flag_show_abort) to.add(make(control_kind::button, "cancel", stopping ? "Stopping…" : "Stop", stopping ? uint32_t(luvar::control_off) : 0));
            to.add(make(control_kind::note, "", "With OK, this goes on in the background."));
        }
        void changed(const char*, const char*) override {}
        void pressed(const char* id) override { if (!strcmp(id, "cancel")) { all_->abort_.abort(); if (all_->host_.is_valid()) all_->host_->refresh(); } }
        bool has_changes() override { return false; }
        void apply() override { stays_ = true; }
        void reset() override {}
    };

    void show() { // or show what is new
        if (host_.is_empty()) {
            timer_ = addTimer(0.2, [this] {
                { std::lock_guard<std::mutex> lock(mutex_); if (!std::exchange(news_, false)) return; }
                if (host_.is_valid()) host_->refresh();
            });
            showDialog(title_, [&](luvar::window_host::ptr host) { host_ = host; return fb2k::service_new<Page>(shared_from_this()); });
        }
    }

public:
    bool over = false, aborted = false; // main thread

    Progress(threaded_process_callback::ptr work, unsigned flags, std::string title) : work_(work), flags_(flags), title_(std::move(title)) {}
    void set_progress(t_size at) override { change([&] { at_ = std::min<size_t>(at, progress_max); }); }
    void set_progress_secondary(t_size at) override { change([&] { second_ = std::min<size_t>(at, progress_max); }); }
    void set_item(const char* s, t_size n) override { change([&] { item_ = cut(s, n); }); }
    void set_item_path(const char* s, t_size n) override {
        pfc::string8 shown;
        filesystem::g_get_display_path(cut(s, n).c_str(), shown);
        change([&] { item_ = shown.c_str(); });
    }
    void set_title(const char* s, t_size n) override { change([&] { title_ = cut(s, n); }); }
    bool process_pause() override { return !abort_.is_aborting(); }

    // over is set, in the main thread, once everything is done
    static std::shared_ptr<Progress> start(threaded_process_callback::ptr work, unsigned flags, const std::string& title) {
        const auto p = std::make_shared<Progress>(work, flags, title);
        work->on_init(nullptr);
        ++g_working;
        if (!(flags & threaded_process::flag_silent)) {
            if (flags & threaded_process::flag_show_delayed) p->timer_ = addTimer(0.5, [q = p.get()] { const auto keep = std::exchange(q->timer_, nullptr); q->show(); });
            else p->show();
        }
        std::thread([p] {
            beginThread();
            try { p->work_->run(*p, p->abort_); }
            catch (exception_aborted const&) {}
            catch (std::exception const& e) { fprintf(stderr, "background work: %s\n", e.what()); }
            fb2k::inMainThread([p] {
                p->timer_.reset();
                p->aborted = p->abort_.is_aborting();
                const auto host = p->host_;
                const Talking talking; // what it says at the end is for whoever began it
                try { p->work_->on_done(nullptr, p->aborted); } catch (std::exception const& e) { fprintf(stderr, "background work: %s\n", e.what()); }
                p->over = true;
                --g_working;
                if (host.is_valid()) host->close();
            });
        }).detach();
        return p;
    }
};

class Processes : public threaded_process {
public:
    bool run_modeless(threaded_process_callback::ptr work, unsigned flags, fb2k::hwnd_t, const char* title, t_size length) override {
        Progress::start(work, flags, cut(title, length));
        return true;
    }
    bool run_modal(threaded_process_callback::ptr work, unsigned flags, fb2k::hwnd_t, const char* title, t_size length) override {
        const auto p = Progress::start(work, flags, cut(title, length));
        pumpUntil([&] { return p->over; });
        return !p->aborted;
    }
};

service_factory_single_t<Popup> g_popup;
service_factory_single_t<PopupV2> g_popupV2;
service_factory_single_t<Questions> g_questions;
service_factory_single_t<Processes> g_processes;

} // namespace

int workInBackground() { return g_working; }
