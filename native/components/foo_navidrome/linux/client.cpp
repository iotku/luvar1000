#include "client.h"
#include "system.h"
#include "CoreBrowserClient.h"
#include "NavidromeAudioMuse.h"
#include "NavidromeDebugLog.h"
#include "NavidromeDiagnostics.h"
#include "NavidromeLibraryPlatform.h"
#include "NavidromeSettings.h"
#include <SDK/http_client.h>
#include <cstdlib>
#include <mutex>
#include <set>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace core = navidrome;

namespace lv::navidrome {
namespace {
using core::ErrorKind;

bool readable(int fd) {
    epoll_event event;
    return fd >= 0 && epoll_wait(fd, &event, 1, 0) > 0;
}

void replace_all(std::string& text, const std::string& what, const char* with) {
    if (what.size() < 3) return; // would take ordinary letters away
    for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += std::strlen(with)) text.replace(at, what.size(), with);
}

int status_of(const file::ptr& from) {
    http_reply::ptr reply;
    if (!(reply &= from)) return 200; // run_ex() throws if there was no answer at all
    pfc::string8 line;
    reply->get_status(line);
    std::string_view text = line.get_ptr();
    if (text.starts_with("HTTP/")) text.remove_prefix(std::min(text.find(' '), text.size() - 1) + 1);
    return std::atoi(std::string(text).c_str());
}

ErrorKind kind_of(const std::exception& e) {
    if (dynamic_cast<const exception_io_net_timeout*>(&e) || dynamic_cast<const exception_io_timeout*>(&e)) return ErrorKind::Timeout;
    if (dynamic_cast<const exception_io_net_security*>(&e)) return ErrorKind::Tls;
    if (dynamic_cast<const exception_io_net_credentials*>(&e)) return ErrorKind::Auth;
    return ErrorKind::Network;
}
} // namespace

time_limit::time_limit(int milliseconds, const abort_callback* parent)
    : limit_(milliseconds), parent_(parent), timer_(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK)), both_(epoll_create1(EPOLL_CLOEXEC)) {
    if (timer_ < 0 || both_ < 0) {
        if (timer_ >= 0) close(timer_);
        if (both_ >= 0) close(both_);
        throw exception_out_of_resources();
    }
    epoll_event event{};
    event.events = EPOLLIN;
    epoll_ctl(both_, EPOLL_CTL_ADD, timer_, &event);
    if (parent_)
        if (const int fd = parent_->get_abort_event(); fd >= 0) epoll_ctl(both_, EPOLL_CTL_ADD, fd, &event);
    restart();
}
time_limit::~time_limit() {
    close(both_);
    close(timer_);
}
void time_limit::restart() {
    itimerspec when{};
    when.it_value.tv_sec = limit_ / 1000;
    when.it_value.tv_nsec = long(limit_ % 1000) * 1000000 + 1; // all zeros would turn it off
    timerfd_settime(timer_, 0, &when, nullptr);
}
bool time_limit::expired() const {
    itimerspec left{};
    timerfd_gettime(timer_, &left);
    return !left.it_value.tv_sec && !left.it_value.tv_nsec;
}
bool time_limit::is_aborting() const { return (parent_ && parent_->is_aborting()) || readable(both_); }
abort_callback_event time_limit::get_abort_event() const { return both_; }

std::string without_secrets(std::string text, const std::string& headers) {
    text = core::dbg::scrubAuth(std::move(text));
    for (const auto& line : core::parseHeaderLines(headers)) {
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        size_t from = line.find_first_not_of(" \t", colon + 1);
        if (from != std::string::npos) replace_all(text, line.substr(from), "***");
    }
    for (auto* secret : {&core::cfg_password, &core::cfg_api_key}) replace_all(text, secret->get().c_str(), "***");
    replace_all(text, core::cfg_audiomuse_token.get().c_str(), "***");
    return text;
}

static thread_local const abort_callback* t_abort = nullptr;
give_up_with::give_up_with(const abort_callback& abort) { t_abort = &abort; }
give_up_with::~give_up_with() { t_abort = nullptr; }

answer send(const request& what) {
    answer out;
    if (!what.url.starts_with("http://") && !what.url.starts_with("https://")) {
        out.error = {ErrorKind::Parse, 0, 0, "Invalid URL"};
        return out;
    }
    time_limit limit(what.answer_ms, what.abort);
    try {
        limit.check();
        http_request::ptr request = http_client::get()->create_request(what.json ? "POST" : "GET");
        for (const auto& line : core::parseHeaderLines(what.headers)) request->add_header(line.c_str());
        if (what.json) {
            http_request_post_v2::ptr post;
            if (!(post &= request)) throw exception_io_unsupported_feature();
            post->set_post_data(what.json->data(), what.json->size(), "application/json");
        }
        file::ptr from = request->run_ex(what.url.c_str(), limit);
        const int status = status_of(from);
        const ErrorKind kind = core::httpStatusToErrorKind(status);
        out.error = {kind, status, 0, kind == ErrorKind::None ? std::string() : "HTTP " + std::to_string(status)};
        pfc::string8 type;
        if (from->get_content_type(type)) out.type = type.get_ptr();
        char part[65536];
        for (;;) {
            limit.restart();
            const size_t got = from->read(part, sizeof(part), limit);
            if (!got) break;
            if (what.to && out.error.ok()) {
                what.to(part, got);
                continue;
            }
            if (got > what.most - out.body.size()) {
                out.too_long = true;
                out.body.clear();
                break;
            }
            out.body.append(part, got);
        }
        limit.check(); // a client may end the stream when it is told to stop
    } catch (const std::exception& e) {
        out.body.clear();
        if (what.abort && what.abort->is_aborting()) out.aborted = true;
        const ErrorKind kind = out.aborted ? ErrorKind::Cancelled : limit.expired() ? ErrorKind::Timeout : kind_of(e);
        std::string text = core::errorKindName(kind);
        if (kind != ErrorKind::Timeout) text += " (" + without_secrets(e.what(), what.headers) + ")";
        out.error = {kind, 0, 0, text};
    }
    return out;
}

namespace {
struct transport final : core::IHttpTransport {
    core::HttpResult getOnce(const std::string& url) override {
        request what;
        what.url = url;
        what.headers = core::cfg_custom_headers.get().c_str();
        what.abort = t_abort;
        answer got = send(what);
        if (!got.error.ok()) got.body.clear();
        return {std::move(got.body), std::move(got.error)};
    }
    void onAuthRejected() override { core::warnAuthRejectedOnce(); }
};

struct settings final : core::ISettingsProvider {
    core::SubsonicSettings load() const override {
        core::SubsonicSettings s;
        s.serverUrl = core::cfg_server_url.get().c_str();
        s.username = core::cfg_username.get().c_str();
        s.password = core::cfg_password.get().c_str();
        s.apiKey = core::cfg_api_key.get().c_str();
        s.salt = core::effectiveSalt(core::cfg_salt.get().c_str());
        s.streamFormat = core::cfg_stream_format.get().c_str();
        s.maxBitrate = static_cast<int>(core::cfg_max_bitrate.get());
        s.libraryFilter = core::cfg_library_filter.get();
        s.libraryIdsCsv = core::cfg_library_ids.get().c_str();
        return s;
    }
};

// AudioMuse-AI is another server: it never gets the headers and passwords meant for Navidrome
struct poster final : core::audiomuse::IJsonPoster {
    core::HttpResult postJson(const std::string& url, const std::string& body, const std::string& token, int timeout) override {
        return run(url, &body, token, timeout);
    }
    core::HttpResult getJson(const std::string& url, const std::string& token, int timeout) override { return run(url, nullptr, token, timeout); }
    static core::HttpResult run(const std::string& url, const std::string* body, const std::string& token, int timeout) {
        request what;
        what.url = url;
        what.headers = "Accept: application/json";
        if (!token.empty()) what.headers += "\nAuthorization: Bearer " + token;
        what.json = body;
        what.answer_ms = timeout;
        answer got = send(what);
        if (got.error.kind == ErrorKind::Parse) got.error.message = "Invalid AudioMuse-AI URL";
        return {std::move(got.body), std::move(got.error)}; // with the body also if it failed: it says why
    }
};

core::FetchClass fetch_cover(const std::string& id, int size, abort_callback& abort, std::vector<uint8_t>& out) {
    constexpr size_t most = 20u * 1024 * 1024;
    request what;
    what.url = core::libraryCore().coverArtURL(id, size);
    what.headers = core::cfg_custom_headers.get().c_str();
    what.most = most;
    what.abort = &abort;
    if (what.url.empty()) return core::FetchClass::Transport;
    std::vector<uint8_t> bytes;
    bool too_long = false;
    what.to = [&](const char* data, size_t n) {
        if (n > most - bytes.size()) {
            too_long = true;
            bytes.clear();
            throw std::runtime_error("cover too large");
        }
        bytes.insert(bytes.end(), reinterpret_cast<const uint8_t*>(data), reinterpret_cast<const uint8_t*>(data) + n);
    };
    const answer got = send(what);
    if (got.aborted) return core::FetchClass::Aborted;
    if (too_long || got.too_long) return core::FetchClass::InvalidContent;
    if (!got.error.http) {
        NAVIDROME_WARN("HTTP", "cover request failed: " + got.error.message);
        return core::FetchClass::Transport;
    }
    if (got.error.http != 200) return core::classifyHttpStatus(uint32_t(got.error.http));
    const auto result = core::classifyBody(got.type, bytes, most);
    if (result == core::FetchClass::Ok) out = std::move(bytes);
    return result;
}

void log_cover_error(core::FetchClass what, const std::string& id) { // once for each cover
    const char* text = nullptr;
    switch (what) {
    case core::FetchClass::Auth: text = "Cover art fetch: authentication failed"; break;
    case core::FetchClass::ServerError: text = "Cover art fetch: server error"; break;
    case core::FetchClass::Transport: text = "Cover art fetch: network transport error"; break;
    case core::FetchClass::InvalidContent: text = "Cover art fetch: invalid content"; break;
    default: return;
    }
    static std::mutex mutex;
    static std::set<std::pair<core::FetchClass, std::string>> seen;
    std::lock_guard lock(mutex);
    if (seen.size() >= 1024) seen.clear();
    if (seen.emplace(what, id).second) console::print(text);
}
} // namespace

} // namespace lv::navidrome

navidrome::SubsonicCore& navidrome::libraryCore() {
    // Never destroyed: threads of the core may still ask it while the player ends
    static auto& core = *new SubsonicCore(*new lv::navidrome::transport, *new lv::navidrome::settings);
    return core;
}

navidrome::IBrowserClient& navidrome::libraryClient() {
    static auto& client = *new CoreBrowserClient(libraryCore(), [] { return parseHiddenCategories(cfg_browser_hidden_categories.get().c_str()); });
    return client;
}

navidrome::audiomuse::IJsonPoster& navidrome::audioMusePoster() {
    static lv::navidrome::poster poster;
    return poster;
}

std::vector<uint8_t> navidrome::libraryFetchCoverFromServer(const std::string& id, int size, abort_callback& abort) {
    std::vector<uint8_t> bytes;
    const FetchClass result = lv::navidrome::fetch_cover(id, size, abort, bytes);
    if (result == FetchClass::Aborted) throw exception_aborted();
    if (result != FetchClass::Ok) lv::navidrome::log_cover_error(result, id);
    return bytes;
}

void navidrome::serverSettingsChanged() {
    CoverCache::instance().clear();
    libraryCore().refreshMusicFolders();
    lv::navidrome::reload_browsers();
}
